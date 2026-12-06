#include "uni_audio.h"

#include <math.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "es8311_codec.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

namespace {

constexpr const char *TAG = "UNI_AUDIO";

constexpr int AUDIO_SAMPLE_RATE = 16000;
constexpr i2s_port_t AUDIO_I2S_PORT = I2S_NUM_0;
constexpr int AUDIO_MCLK_GPIO = 16;
constexpr int AUDIO_BCLK_GPIO = 41;
constexpr int AUDIO_WS_GPIO = 45;
constexpr int AUDIO_DOUT_GPIO = 40;
constexpr int AUDIO_PA_GPIO = 46;
constexpr int ES8311_I2C_ADDR_7BIT = 0x18;
constexpr int ES8311_I2C_FREQ_HZ = 100000;
constexpr int MAX_TONE_MS = 2000;
constexpr int TONE_QUEUE_LEN = 4;
constexpr int TONE_TASK_STACK = 4096;
constexpr int TONE_TASK_PRIORITY = 5;
constexpr int TONE_CHUNK_SAMPLES = 512;

struct ToneCommand {
    int freq_hz;
    int duration_ms;
};

i2c_master_bus_handle_t s_bus;
int s_i2c_port = 0;

i2s_chan_handle_t s_i2s_tx;
esp_codec_dev_handle_t s_codec;
bool s_ready;
bool s_i2s_enabled;
bool s_pa_enabled;
int s_volume = 30;

SemaphoreHandle_t s_lock;
QueueHandle_t s_tone_queue;
TaskHandle_t s_tone_task;
int16_t s_tone_chunk[TONE_CHUNK_SAMPLES];

void audio_pa_set(bool enabled)
{
    if (s_pa_enabled == enabled) {
        return;
    }
    gpio_set_level((gpio_num_t)AUDIO_PA_GPIO, enabled ? 1 : 0);
    s_pa_enabled = enabled;
}

esp_err_t audio_pa_init(void)
{
    gpio_config_t cfg = {};
    cfg.pin_bit_mask = 1ULL << AUDIO_PA_GPIO;
    cfg.mode = GPIO_MODE_OUTPUT;
    cfg.pull_up_en = GPIO_PULLUP_DISABLE;
    cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    cfg.intr_type = GPIO_INTR_DISABLE;
    esp_err_t err = gpio_config(&cfg);
    if (err != ESP_OK) {
        return err;
    }
    gpio_set_level((gpio_num_t)AUDIO_PA_GPIO, 0);
    s_pa_enabled = false;
    return ESP_OK;
}

esp_err_t audio_i2s_enable(bool enable)
{
    if (!s_i2s_tx || s_i2s_enabled == enable) {
        return ESP_OK;
    }
    esp_err_t err = enable ? i2s_channel_enable(s_i2s_tx)
                           : i2s_channel_disable(s_i2s_tx);
    if (err == ESP_OK) {
        s_i2s_enabled = enable;
    }
    return err;
}

void audio_tone_task(void *arg)
{
    (void)arg;
    for (;;) {
        ToneCommand cmd;
        if (xQueueReceive(s_tone_queue, &cmd, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (uni_audio_ensure_init() != ESP_OK) {
            continue;
        }

        const int samples = AUDIO_SAMPLE_RATE * cmd.duration_ms / 1000;
        if (samples <= 0) {
            continue;
        }
        const float two_pi = 6.28318530717958647692f;
        const float phase_step = two_pi * (float)cmd.freq_hz /
                                 (float)AUDIO_SAMPLE_RATE;
        const int fade = AUDIO_SAMPLE_RATE * 20 / 1000;

        xSemaphoreTake(s_lock, portMAX_DELAY);
        audio_i2s_enable(true);
        audio_pa_set(true);
        vTaskDelay(pdMS_TO_TICKS(20));
        esp_codec_dev_set_out_vol(s_codec, s_volume);
        xSemaphoreGive(s_lock);

        float phase = 0.0f;
        int done = 0;
        int wr = ESP_CODEC_DEV_OK;
        while (done < samples) {
            int count = samples - done;
            if (count > TONE_CHUNK_SAMPLES) {
                count = TONE_CHUNK_SAMPLES;
            }
            for (int i = 0; i < count; i++) {
                const int index = done + i;
                float env = 1.0f;
                if (index < fade) {
                    env = (float)index / (float)fade;
                } else if (index > samples - fade) {
                    env = (float)(samples - index) / (float)fade;
                }
                s_tone_chunk[i] = (int16_t)(sinf(phase) * env * 12000.0f);
                phase += phase_step;
                if (phase >= two_pi) {
                    phase -= two_pi;
                }
            }
            xSemaphoreTake(s_lock, portMAX_DELAY);
            wr = esp_codec_dev_write(s_codec, s_tone_chunk,
                                     count * (int)sizeof(int16_t));
            xSemaphoreGive(s_lock);
            if (wr != ESP_CODEC_DEV_OK) {
                break;
            }
            done += count;
        }
        ESP_LOGI(TAG, "tone %d Hz %d ms vol=%d write=%d", cmd.freq_hz,
                 cmd.duration_ms, s_volume, wr);

        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

esp_err_t audio_start_tone_task(void)
{
    if (s_tone_task) {
        return ESP_OK;
    }
    if (!s_tone_queue) {
        s_tone_queue = xQueueCreate(TONE_QUEUE_LEN, sizeof(ToneCommand));
        if (!s_tone_queue) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (xTaskCreatePinnedToCore(audio_tone_task, "uni_audio", TONE_TASK_STACK,
                                nullptr, TONE_TASK_PRIORITY, &s_tone_task, 0) != pdPASS) {
        s_tone_task = nullptr;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

}  // namespace

esp_err_t uni_audio_bind_i2c(i2c_master_bus_handle_t bus, int port)
{
    if (!bus) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) {
            return ESP_ERR_NO_MEM;
        }
    }
    s_bus = bus;
    s_i2c_port = port;
    return ESP_OK;
}

bool uni_audio_is_ready(void)
{
    return s_ready;
}

int uni_audio_volume(void)
{
    return s_volume;
}

esp_err_t uni_audio_ensure_init(void)
{
    if (s_ready) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        const esp_err_t enable = audio_i2s_enable(true);
        xSemaphoreGive(s_lock);
        return enable;
    }
    if (!s_bus) {
        ESP_LOGW(TAG, "I2C bus is not bound");
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) {
            return ESP_ERR_NO_MEM;
        }
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_ready) {
        xSemaphoreGive(s_lock);
        return ESP_OK;
    }

    esp_err_t ret = ESP_OK;
    i2c_master_dev_handle_t probe = nullptr;
    i2c_device_config_t probe_cfg = {};
    probe_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    probe_cfg.device_address = ES8311_I2C_ADDR_7BIT;
    probe_cfg.scl_speed_hz = ES8311_I2C_FREQ_HZ;
    if (i2c_master_bus_add_device(s_bus, &probe_cfg, &probe) == ESP_OK) {
        uint8_t chip_id = 0;
        const uint8_t reg = 0x00;
        if (i2c_master_transmit_receive(probe, &reg, 1, &chip_id, 1, 100) == ESP_OK) {
            ESP_LOGI(TAG, "ES8311 chip_id=0x%02X on I2C 0x%02X", chip_id,
                     ES8311_I2C_ADDR_7BIT);
        } else {
            ESP_LOGW(TAG, "ES8311 does not respond on I2C 0x%02X",
                     ES8311_I2C_ADDR_7BIT);
            ret = ESP_ERR_NOT_FOUND;
        }
        i2c_master_bus_rm_device(probe);
    } else {
        ESP_LOGW(TAG, "Failed to add ES8311 probe device");
        ret = ESP_ERR_NOT_FOUND;
    }
    if (ret != ESP_OK) {
        xSemaphoreGive(s_lock);
        return ret;
    }

    i2s_chan_config_t chan_cfg =
        I2S_CHANNEL_DEFAULT_CONFIG(AUDIO_I2S_PORT, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    ret = i2s_new_channel(&chan_cfg, &s_i2s_tx, nullptr);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "i2s_new_channel failed: %s", esp_err_to_name(ret));
        s_i2s_tx = nullptr;
        xSemaphoreGive(s_lock);
        return ret;
    }

    i2s_std_config_t std_cfg = {};
    std_cfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE);
    std_cfg.slot_cfg =
        I2S_STD_PHILIP_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                           I2S_SLOT_MODE_MONO);
    std_cfg.gpio_cfg.mclk = (gpio_num_t)AUDIO_MCLK_GPIO;
    std_cfg.gpio_cfg.bclk = (gpio_num_t)AUDIO_BCLK_GPIO;
    std_cfg.gpio_cfg.ws = (gpio_num_t)AUDIO_WS_GPIO;
    std_cfg.gpio_cfg.dout = (gpio_num_t)AUDIO_DOUT_GPIO;
    std_cfg.gpio_cfg.din = GPIO_NUM_NC;
    ret = i2s_channel_init_std_mode(s_i2s_tx, &std_cfg);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "i2s init failed: %s", esp_err_to_name(ret));
        i2s_del_channel(s_i2s_tx);
        s_i2s_tx = nullptr;
        xSemaphoreGive(s_lock);
        return ret;
    }
    ret = i2s_channel_enable(s_i2s_tx);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "i2s enable failed: %s", esp_err_to_name(ret));
        i2s_del_channel(s_i2s_tx);
        s_i2s_tx = nullptr;
        xSemaphoreGive(s_lock);
        return ret;
    }
    s_i2s_enabled = true;

    do {
    audio_codec_i2c_cfg_t i2c_cfg = {};
    i2c_cfg.port = (uint8_t)s_i2c_port;
    i2c_cfg.addr = ES8311_CODEC_DEFAULT_ADDR;
    i2c_cfg.bus_handle = s_bus;
    const audio_codec_ctrl_if_t *ctrl_if = audio_codec_new_i2c_ctrl(&i2c_cfg);
    if (!ctrl_if) {
        ESP_LOGW(TAG, "audio_codec_new_i2c_ctrl failed");
        ret = ESP_ERR_NO_MEM;
        break;
    }

    audio_codec_i2s_cfg_t i2s_cfg = {};
    i2s_cfg.port = (int)AUDIO_I2S_PORT;
    i2s_cfg.tx_handle = s_i2s_tx;
    i2s_cfg.rx_handle = nullptr;
    const audio_codec_data_if_t *data_if = audio_codec_new_i2s_data(&i2s_cfg);
    if (!data_if) {
        ESP_LOGW(TAG, "audio_codec_new_i2s_data failed");
        ret = ESP_ERR_NO_MEM;
        break;
    }

    es8311_codec_cfg_t codec_cfg = {};
    codec_cfg.ctrl_if = ctrl_if;
    codec_cfg.gpio_if = audio_codec_new_gpio();
    codec_cfg.codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC;
    codec_cfg.pa_pin = -1;
    codec_cfg.pa_reverted = false;
    codec_cfg.master_mode = false;
    codec_cfg.use_mclk = true;
    codec_cfg.digital_mic = false;
    codec_cfg.invert_mclk = false;
    codec_cfg.invert_sclk = false;
    codec_cfg.hw_gain.pa_voltage = 5.0f;
    codec_cfg.hw_gain.codec_dac_voltage = 3.3f;
    codec_cfg.no_dac_ref = false;
    codec_cfg.mclk_div = 256;
    const audio_codec_if_t *codec_if = es8311_codec_new(&codec_cfg);
    if (!codec_if) {
        ESP_LOGW(TAG, "es8311_codec_new failed");
        ret = ESP_ERR_NO_MEM;
        break;
    }

    esp_codec_dev_cfg_t dev_cfg = {};
    dev_cfg.dev_type = ESP_CODEC_DEV_TYPE_OUT;
    dev_cfg.codec_if = codec_if;
    dev_cfg.data_if = data_if;
    s_codec = esp_codec_dev_new(&dev_cfg);
    if (!s_codec) {
        ESP_LOGW(TAG, "esp_codec_dev_new failed");
        ret = ESP_ERR_NO_MEM;
        break;
    }

    esp_codec_dev_sample_info_t fs = {};
    fs.bits_per_sample = 16;
    fs.channel = 1;
    fs.channel_mask = 0;
    fs.sample_rate = AUDIO_SAMPLE_RATE;
    fs.mclk_multiple = 256;
    if (esp_codec_dev_open(s_codec, &fs) != ESP_CODEC_DEV_OK) {
        ESP_LOGW(TAG, "esp_codec_dev_open failed");
        s_codec = nullptr;
        ret = ESP_FAIL;
        break;
    }

    ret = audio_pa_init();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "PA GPIO init failed: %s", esp_err_to_name(ret));
        s_codec = nullptr;
        break;
    }

    esp_codec_dev_set_out_vol(s_codec, 0);
    s_ready = true;
    ESP_LOGI(TAG, "ES8311 ready: 16 kHz, mono, 16-bit, volume=%d%%", s_volume);
    } while (0);

    if (s_ready) {
        xSemaphoreGive(s_lock);
        return ESP_OK;
    }

    audio_pa_set(false);
    if (s_i2s_tx) {
        i2s_channel_disable(s_i2s_tx);
        i2s_del_channel(s_i2s_tx);
        s_i2s_tx = nullptr;
    }
    s_i2s_enabled = false;
    s_ready = false;
    xSemaphoreGive(s_lock);
    return ret;
}

void uni_audio_set_volume(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    s_volume = percent;
}

void uni_audio_play_tone(int freq_hz, int duration_ms)
{
    if (freq_hz <= 0) freq_hz = 1000;
    if (freq_hz < 100) freq_hz = 100;
    if (freq_hz > 4000) freq_hz = 4000;
    if (duration_ms < 20) duration_ms = 20;
    if (duration_ms > MAX_TONE_MS) duration_ms = MAX_TONE_MS;

    if (uni_audio_ensure_init() != ESP_OK) {
        return;
    }
    if (audio_start_tone_task() != ESP_OK) {
        return;
    }
    ToneCommand cmd = {freq_hz, duration_ms};
    if (xQueueSend(s_tone_queue, &cmd, pdMS_TO_TICKS(20)) != pdTRUE) {
        ESP_LOGW(TAG, "tone queue full");
    }
}

void uni_audio_set_pa(bool enabled)
{
    if (!s_lock) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    audio_pa_set(enabled);
    xSemaphoreGive(s_lock);
}

void uni_audio_suspend(void)
{
    if (!s_lock) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_ready && s_codec) {
        esp_codec_dev_set_out_vol(s_codec, 0);
    }
    audio_pa_set(false);
    audio_i2s_enable(false);
    xSemaphoreGive(s_lock);
}
