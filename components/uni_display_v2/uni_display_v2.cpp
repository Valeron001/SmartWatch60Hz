/*
 * Uni display backend v2.
 *
 * Clean implementation on top of the ESP-IDF esp_lcd API and the
 * Apache-2.0 SH8601 panel driver.  It is an independent implementation and
 * does not use the reference watch display engine:
 *   - QSPI bus and SH8601 panel are configured through esp_lcd;
 *   - the frame task owns a small ring of internal DMA band buffers;
 *   - esp_lcd_panel_io's on_color_trans_done callback frees a buffer slot;
 *   - TE (GPIO13) is used only to pace the start of a frame.
 */

#include "uni_display_v2.h"

#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_sh8601.h"
#include "soc/gpio_reg.h"
#include "soc/soc.h"

static const char *UNI_V2_TAG = "UNI_V2";

#define UNI_V2_PIN_SD0  4
#define UNI_V2_PIN_SD1  5
#define UNI_V2_PIN_SD2  6
#define UNI_V2_PIN_SD3  7
#define UNI_V2_PIN_SCLK 11
#define UNI_V2_PIN_CS   12
#define UNI_V2_PIN_RST  8
#define UNI_V2_PIN_TE   13

#define UNI_V2_MAX_BUFS 4
#define UNI_V2_BAND_BYTES (UNI_DISPLAY_V2_WIDTH * UNI_DISPLAY_V2_BAND_ROWS * 2)

static esp_lcd_panel_io_handle_t uni_v2_io;
static esp_lcd_panel_handle_t uni_v2_panel;

static uint16_t *uni_v2_bufs[UNI_V2_MAX_BUFS];
static int uni_v2_nbufs;
static int uni_v2_next_buf;
static uint16_t *uni_v2_last_buf;
static SemaphoreHandle_t uni_v2_free_sem;

static bool IRAM_ATTR uni_v2_color_done_cb(esp_lcd_panel_io_handle_t io,
                                           esp_lcd_panel_io_event_data_t *edata,
                                           void *user_ctx)
{
    (void)io;
    (void)edata;
    (void)user_ctx;
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(uni_v2_free_sem, &woken);
    return woken == pdTRUE;
}

static uint16_t *uni_v2_take_buffer(void)
{
    xSemaphoreTake(uni_v2_free_sem, portMAX_DELAY);
    uni_v2_last_buf = uni_v2_bufs[uni_v2_next_buf];
    uni_v2_next_buf = (uni_v2_next_buf + 1) % uni_v2_nbufs;
    return uni_v2_last_buf;
}

static void uni_v2_panel_cmd(uint8_t cmd, const void *data, size_t len)
{
    uint32_t lcd_cmd = ((uint32_t)0x02 << 24) | ((uint32_t)cmd << 8);
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(uni_v2_io, lcd_cmd, data, len));
}

static const uint8_t uni_v2_init_c4[] = {0x80};
static const uint8_t uni_v2_init_35[] = {0x00};
static const uint8_t uni_v2_init_53[] = {0x20};
static const uint8_t uni_v2_init_63[] = {0xFF};
static const uint8_t uni_v2_init_51[] = {0x00};

static const sh8601_lcd_init_cmd_t uni_v2_init_cmds[] = {
    {0x11, NULL, 0, 120},
    {0xC4, uni_v2_init_c4, 1, 0},
    {0x35, uni_v2_init_35, 1, 0},
    {0x53, uni_v2_init_53, 1, 10},
    {0x63, uni_v2_init_63, 1, 10},
    {0x51, uni_v2_init_51, 1, 10},
};

/* ---------------- TE signal ---------------- */

static volatile DRAM_ATTR uint32_t uni_v2_te_rise;
static volatile DRAM_ATTR uint32_t uni_v2_te_period;
static volatile DRAM_ATTR uint32_t uni_v2_te_count;
static volatile DRAM_ATTR uint32_t uni_v2_te_blank = 600;
static volatile DRAM_ATTR TaskHandle_t uni_v2_te_waiter;
static portMUX_TYPE uni_v2_te_mux = portMUX_INITIALIZER_UNLOCKED;

static void IRAM_ATTR uni_v2_te_isr(void *arg)
{
    (void)arg;
    const uint32_t now = (uint32_t)esp_timer_get_time();
    if ((REG_READ(GPIO_IN_REG) >> UNI_V2_PIN_TE) & 1) {
        portENTER_CRITICAL_ISR(&uni_v2_te_mux);
        if (uni_v2_te_rise && now - uni_v2_te_rise < 25000) {
            uni_v2_te_period = now - uni_v2_te_rise;
        }
        uni_v2_te_rise = now;
        uni_v2_te_count = uni_v2_te_count + 1;
        portEXIT_CRITICAL_ISR(&uni_v2_te_mux);

        TaskHandle_t w = uni_v2_te_waiter;
        if (w) {
            BaseType_t woken = pdFALSE;
            vTaskNotifyGiveFromISR(w, &woken);
            if (woken) {
                portYIELD_FROM_ISR();
            }
        }
    } else {
        if (now - uni_v2_te_rise < 2000) {
            uni_v2_te_blank = now - uni_v2_te_rise;
        }
    }
}

/* ---------------- Public API ---------------- */

bool uni_display_v2_begin(uint32_t bus_hz, int buffers, uint8_t brightness)
{
    spi_bus_config_t bus_cfg = {};
    bus_cfg.mosi_io_num = UNI_V2_PIN_SD0;
    bus_cfg.miso_io_num = UNI_V2_PIN_SD1;
    bus_cfg.quadwp_io_num = UNI_V2_PIN_SD2;
    bus_cfg.quadhd_io_num = UNI_V2_PIN_SD3;
    bus_cfg.sclk_io_num = UNI_V2_PIN_SCLK;
    bus_cfg.max_transfer_sz = UNI_V2_BAND_BYTES;
    bus_cfg.flags = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_QUAD | SPICOMMON_BUSFLAG_GPIO_PINS;
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_spi_config_t io_cfg = SH8601_PANEL_IO_QSPI_CONFIG(UNI_V2_PIN_CS, NULL, NULL);
    io_cfg.pclk_hz = bus_hz;
    io_cfg.trans_queue_depth = 4;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &uni_v2_io));

    sh8601_vendor_config_t vendor_cfg = {
        .init_cmds = uni_v2_init_cmds,
        .init_cmds_size = sizeof(uni_v2_init_cmds) / sizeof(uni_v2_init_cmds[0]),
        .flags = {
            .use_qspi_interface = 1,
        },
    };
    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = UNI_V2_PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
        .vendor_config = &vendor_cfg,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_sh8601(uni_v2_io, &panel_cfg, &uni_v2_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(uni_v2_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(uni_v2_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_set_gap(uni_v2_panel, 22, 0));

    if (buffers < 2) {
        buffers = 2;
    }
    if (buffers > UNI_V2_MAX_BUFS) {
        buffers = UNI_V2_MAX_BUFS;
    }
    uni_v2_nbufs = 0;
    for (int want = buffers; want >= 2; want--) {
        int allocated = 0;
        for (; allocated < want; allocated++) {
            uni_v2_bufs[allocated] = (uint16_t *)heap_caps_aligned_alloc(
                16, UNI_V2_BAND_BYTES, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
            if (!uni_v2_bufs[allocated]) {
                break;
            }
            memset(uni_v2_bufs[allocated], 0, UNI_V2_BAND_BYTES);
        }
        if (allocated == want) {
            uni_v2_nbufs = want;
            break;
        }
        for (int i = 0; i < allocated; i++) {
            heap_caps_free(uni_v2_bufs[i]);
            uni_v2_bufs[i] = NULL;
        }
        if (want > 2) {
            ESP_LOGW(UNI_V2_TAG, "only %d DMA buffers fit, retrying with %d",
                     allocated, want - 1);
        }
    }
    if (uni_v2_nbufs == 0) {
        ESP_LOGE(UNI_V2_TAG, "no internal DMA memory for band buffers");
        return false;
    }
    uni_v2_next_buf = 0;
    uni_v2_last_buf = NULL;

    uni_v2_free_sem = xSemaphoreCreateCounting(uni_v2_nbufs, uni_v2_nbufs);
    if (!uni_v2_free_sem) {
        ESP_LOGE(UNI_V2_TAG, "no semaphore");
        return false;
    }

    const esp_lcd_panel_io_callbacks_t cbs = {
        .on_color_trans_done = uni_v2_color_done_cb,
    };
    ESP_ERROR_CHECK(esp_lcd_panel_io_register_event_callbacks(uni_v2_io, &cbs, NULL));

    /* Clear GRAM before the panel is made visible. */
    for (int y = 0; y < UNI_DISPLAY_V2_HEIGHT; y += UNI_DISPLAY_V2_BAND_ROWS) {
        const int rows = (UNI_DISPLAY_V2_HEIGHT - y) < UNI_DISPLAY_V2_BAND_ROWS
                             ? (UNI_DISPLAY_V2_HEIGHT - y)
                             : UNI_DISPLAY_V2_BAND_ROWS;
        uint16_t *buf = uni_v2_take_buffer();
        memset(buf, 0, (size_t)rows * UNI_DISPLAY_V2_WIDTH * 2);
        esp_err_t err = esp_lcd_panel_draw_bitmap(uni_v2_panel, 0, y, UNI_DISPLAY_V2_WIDTH, y + rows, buf);
        if (err != ESP_OK) {
            ESP_LOGE(UNI_V2_TAG, "black frame draw failed: %s", esp_err_to_name(err));
        }
    }
    uni_display_v2_wait_idle();

    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(uni_v2_panel, true));
    uni_display_v2_set_brightness(brightness);

    gpio_config_t te = {};
    te.pin_bit_mask = 1ull << UNI_V2_PIN_TE;
    te.mode = GPIO_MODE_INPUT;
    te.pull_up_en = GPIO_PULLUP_DISABLE;
    te.pull_down_en = GPIO_PULLDOWN_DISABLE;
    te.intr_type = GPIO_INTR_ANYEDGE;
    ESP_ERROR_CHECK(gpio_config(&te));
    esp_err_t isr_ret = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    if (isr_ret != ESP_OK && isr_ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(UNI_V2_TAG, "gpio isr service failed: %s", esp_err_to_name(isr_ret));
        return false;
    }
    ESP_ERROR_CHECK(gpio_isr_handler_add((gpio_num_t)UNI_V2_PIN_TE, uni_v2_te_isr, NULL));

    ESP_LOGI(UNI_V2_TAG, "SH8601 v2 ready: %dx%d, QSPI %lu MHz, %d buffers, band %d rows, TE GPIO%d",
             UNI_DISPLAY_V2_WIDTH, UNI_DISPLAY_V2_HEIGHT, (unsigned long)(bus_hz / 1000000), uni_v2_nbufs,
             UNI_DISPLAY_V2_BAND_ROWS, UNI_V2_PIN_TE);
    return true;
}

uint16_t *uni_display_v2_buffer(void)
{
    return uni_v2_take_buffer();
}

void uni_display_v2_send(int y, int rows)
{
    uni_display_v2_send_area(0, y, UNI_DISPLAY_V2_WIDTH, rows);
}

void uni_display_v2_send_area(int x, int y, int w, int rows)
{
    if (!uni_v2_last_buf || w <= 0 || rows <= 0) {
        return;
    }
    esp_err_t err = esp_lcd_panel_draw_bitmap(uni_v2_panel, x, y, x + w, y + rows,
                                              uni_v2_last_buf);
    if (err != ESP_OK) {
        ESP_LOGE(UNI_V2_TAG, "draw_bitmap(%d,%d,%d,%d) failed: %s", x, y, w, rows, esp_err_to_name(err));
    }
}

void uni_display_v2_wait_idle(void)
{
    for (int i = 0; i < uni_v2_nbufs; i++) {
        xSemaphoreTake(uni_v2_free_sem, portMAX_DELAY);
    }
    for (int i = 0; i < uni_v2_nbufs; i++) {
        xSemaphoreGive(uni_v2_free_sem);
    }
}

int uni_display_v2_band_rows(void)
{
    return UNI_DISPLAY_V2_BAND_ROWS;
}

int uni_display_v2_buffers(void)
{
    return uni_v2_nbufs;
}

int uni_display_v2_free_buffers(void)
{
    return uni_v2_free_sem ? (int)uxSemaphoreGetCount(uni_v2_free_sem) : 0;
}

bool uni_display_v2_wait_te(uint32_t count, uint32_t timeout_ms)
{
    uni_v2_te_waiter = xTaskGetCurrentTaskHandle();
    ulTaskNotifyTake(pdTRUE, 0);
    bool ok = true;
    while (ok && (int32_t)(uni_v2_te_count - count) < 0) {
        ok = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(timeout_ms)) > 0;
    }
    uni_v2_te_waiter = NULL;
    return ok;
}

void uni_display_v2_te_snapshot(uint32_t *count, uint32_t *rise)
{
    portENTER_CRITICAL(&uni_v2_te_mux);
    if (count) {
        *count = uni_v2_te_count;
    }
    if (rise) {
        *rise = uni_v2_te_rise;
    }
    portEXIT_CRITICAL(&uni_v2_te_mux);
}

uint32_t uni_display_v2_te_count(void)
{
    return uni_v2_te_count;
}

uint32_t uni_display_v2_te_period(void)
{
    return (uint32_t)esp_timer_get_time() - uni_v2_te_rise < 100000 ? uni_v2_te_period : 0;
}

uint32_t uni_display_v2_te_rise(void)
{
    return uni_v2_te_rise;
}

uint32_t uni_display_v2_te_blank(void)
{
    return uni_v2_te_blank;
}

void uni_display_v2_set_brightness(uint8_t level)
{
    uni_v2_panel_cmd(0x51, &level, 1);
}

void uni_display_v2_set_power(bool on)
{
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(uni_v2_panel, on));
}
