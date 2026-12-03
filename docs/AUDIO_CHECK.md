# Проверка звука и микрофона

Этот документ описывает, как проверить работу аудио кодека **ES8311** (DAC/выход на динамик) и микрофонного АЦП **ES7210** (ADC/вход с микрофонов), после того как их тестовый код был удалён из `main.cpp`.

## Что было удалено из `main.cpp`

### 1. Тестовый beep на ES8311

Из функции `init_es8311_slave()` был удалён следующий блок:

```c
const size_t beep_samples = ES8311_I2S_SAMPLE_RATE / 2;  // 0.5 s @ 16 kHz
const float beep_freq = 1000.0f;
static int16_t beep_buf[8000];  // 0.5 s mono 16-bit
for (size_t i = 0; i < beep_samples; ++i) {
    float t = (float)i / (float)ES8311_I2S_SAMPLE_RATE;
    float sample = sinf(2.0f * M_PI * beep_freq * t);
    // Apply a short fade-in/fade-out to avoid click/pop
    float env = 1.0f;
    if (i < 800) env = (float)i / 800.0f;
    else if (i > beep_samples - 800) env = (float)(beep_samples - i) / 800.0f;
    beep_buf[i] = (int16_t)(sample * env * 16000.0f);
}
esp_codec_dev_write(es8311_codec_dev, beep_buf, beep_samples * sizeof(int16_t));
vTaskDelay(pdMS_TO_TICKS(600));
```

Этот код генерировал синус 1 кГц длительностью 0.5 с и сразу после инициализации воспроизводил его через динамик. Он был удалён, потому что:

- блокирует `app_main()` на 600 мс,
- мешает быстрой загрузке TT Counter,
- может вызвать щелчок/треск на старте.

### 2. Тестовое чтение микрофона на ES7210

Из функции `init_es7210_adc()` был удалён следующий блок:

```c
/* STEP 6: read a short microphone sample to verify data flow (one-shot) */
const size_t mic_sample_count = ES7210_I2S_SAMPLE_RATE / 5;  // 0.2 s stereo @ 16 kHz
const size_t mic_buf_bytes = mic_sample_count * 2 * sizeof(int16_t);  // stereo
static int16_t mic_buf[6400];  // 0.2 s stereo 16-bit
int read_ret = esp_codec_dev_read(es7210_codec_dev, mic_buf, mic_buf_bytes);
if (read_ret != ESP_CODEC_DEV_OK) {
    ESP_LOGW("Main", "ES7210 read failed: %d", read_ret);
    return ESP_FAIL;
}

int64_t sum_l = 0, sum_r = 0;
for (size_t i = 0; i < mic_sample_count * 2; i += 2) {
    sum_l += std::abs(mic_buf[i]);
    sum_r += std::abs(mic_buf[i + 1]);
}
int avg_l = (int)(sum_l / (int64_t)mic_sample_count);
int avg_r = (int)(sum_r / (int64_t)mic_sample_count);
ESP_LOGI("Main", "ES7210 microphone sample OK, avg abs level L=%d R=%d", avg_l, avg_r);
```

Этот код читал 0.2 секунды стерео с микрофонов и выводил средний уровень сигнала. Удалён, потому что:

- `esp_codec_dev_read` блокирует `app_main()` минимум на 200 мс,
- при проблемах с I2S/DMA может приводить к зависанию на старте,
- мешает параллельной инициализации QSPI дисплея и TT Counter.

## Как проверить звук

### Вариант 1: Временно вернуть тестовый beep

Вставьте удалённый блок обратно в конец `init_es8311_slave()`, после `esp_codec_dev_open()` и настройки громкости:

```cpp
    /* Temporary startup beep for verification */
    const size_t beep_samples = ES8311_I2S_SAMPLE_RATE / 2;  // 0.5 s @ 16 kHz
    const float beep_freq = 1000.0f;
    static int16_t beep_buf[8000];  // 0.5 s mono 16-bit
    for (size_t i = 0; i < beep_samples; ++i) {
        float t = (float)i / (float)ES8311_I2S_SAMPLE_RATE;
        float sample = sinf(2.0f * M_PI * beep_freq * t);
        float env = 1.0f;
        if (i < 800) env = (float)i / 800.0f;
        else if (i > beep_samples - 800) env = (float)(beep_samples - i) / 800.0f;
        beep_buf[i] = (int16_t)(sample * env * 16000.0f);
    }

    /* Enable PA amplifier before playback */
    gpio_set_level(ES8311_PA_CTRL_GPIO, 1);
    esp_codec_dev_write(es8311_codec_dev, beep_buf, beep_samples * sizeof(int16_t));
    vTaskDelay(pdMS_TO_TICKS(600));
    gpio_set_level(ES8311_PA_CTRL_GPIO, 0);
```

Не забудьте включить усилитель `ES8311_PA_CTRL_GPIO` (GPIO46) перед воспроизведением и выключить после.

### Вариант 2: Проверка через TT Counter

Если в приложении TT Counter есть звуковые события (например, сигнал окончания сета, вибрация/звук), убедитесь, что:

1. Глобальный handle `es8311_codec_dev` доступен в коде TT Counter.
2. Перед воспроизведением включается PA:
   ```c
   gpio_set_level(ES8311_PA_CTRL_GPIO, 1);
   ```
3. После воспроизведения PA можно выключить:
   ```c
   gpio_set_level(ES8311_PA_CTRL_GPIO, 0);
   ```
4. Громкость задана разумно:
   ```c
   esp_codec_dev_set_out_vol(es8311_codec_dev, 50);
   ```

### Вариант 3: Проверка через monitor + ручной write

Запустите `idf.py monitor`, зайдите в TT Counter, и если есть CLI/команда для звука — используйте её. Или добавьте временную кнопку в UI, которая вызывает:

```cpp
extern esp_codec_dev_handle_t es8311_codec_dev;
#define ES8311_PA_CTRL_GPIO GPIO_NUM_46

void play_test_beep(void)
{
    if (!es8311_codec_dev) {
        ESP_LOGW("Audio", "ES8311 not initialized");
        return;
    }

    gpio_set_level(ES8311_PA_CTRL_GPIO, 1);

    const size_t beep_samples = 16000 / 2;
    static int16_t beep_buf[8000];
    for (size_t i = 0; i < beep_samples; ++i) {
        float t = (float)i / 16000.0f;
        float sample = sinf(2.0f * M_PI * 1000.0f * t);
        float env = 1.0f;
        if (i < 800) env = (float)i / 800.0f;
        else if (i > beep_samples - 800) env = (float)(beep_samples - i) / 800.0f;
        beep_buf[i] = (int16_t)(sample * env * 16000.0f);
    }

    esp_codec_dev_write(es8311_codec_dev, beep_buf, beep_samples * sizeof(int16_t));
    vTaskDelay(pdMS_TO_TICKS(600));
    gpio_set_level(ES8311_PA_CTRL_GPIO, 0);
}
```

## Как проверить микрофон

### Вариант 1: Временно вернуть тестовое чтение

Вставьте удалённый блок в конец `init_es7210_adc()` после `esp_codec_dev_open()`:

```cpp
    /* Temporary microphone sample for verification */
    const size_t mic_sample_count = ES7210_I2S_SAMPLE_RATE / 5;  // 0.2 s stereo @ 16 kHz
    const size_t mic_buf_bytes = mic_sample_count * 2 * sizeof(int16_t);
    static int16_t mic_buf[6400];
    int read_ret = esp_codec_dev_read(es7210_codec_dev, mic_buf, mic_buf_bytes);
    if (read_ret != ESP_CODEC_DEV_OK) {
        ESP_LOGW("Main", "ES7210 read failed: %d", read_ret);
    } else {
        int64_t sum_l = 0, sum_r = 0;
        for (size_t i = 0; i < mic_sample_count * 2; i += 2) {
            sum_l += std::abs(mic_buf[i]);
            sum_r += std::abs(mic_buf[i + 1]);
        }
        int avg_l = (int)(sum_l / (int64_t)mic_sample_count);
        int avg_r = (int)(sum_r / (int64_t)mic_sample_count);
        ESP_LOGI("Main", "ES7210 microphone sample OK, avg abs level L=%d R=%d", avg_l, avg_r);
    }
```

### Вариант 2: Проверка из TT Counter / отдельной задачи

Создайте фоновую задачу, которая периодически читает микрофон и выводит уровень:

```cpp
extern esp_codec_dev_handle_t es7210_codec_dev;

static void mic_monitor_task(void *arg)
{
    const size_t samples = 1600;  // 0.05 s stereo @ 16 kHz
    static int16_t buf[3200];
    while (true) {
        int ret = esp_codec_dev_read(es7210_codec_dev, buf, samples * 2 * sizeof(int16_t));
        if (ret == ESP_CODEC_DEV_OK) {
            int64_t sum = 0;
            for (size_t i = 0; i < samples * 2; ++i) {
                sum += std::abs(buf[i]);
            }
            ESP_LOGI("MIC", "avg abs level = %d", (int)(sum / (samples * 2)));
        } else {
            ESP_LOGW("MIC", "read failed: %d", ret);
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
```

Создайте задачу после успешной инициализации:

```cpp
xTaskCreate(mic_monitor_task, "mic_monitor", 4096, NULL, 5, NULL);
```

## Важные моменты

### Включение усилителя

ES8311 выход подключён к усилителю мощности **NS4150B**, включение которого управляется GPIO46:

```c
#define ES8311_PA_CTRL_GPIO GPIO_NUM_46
```

Усилитель активен при HIGH:

```c
gpio_set_level(ES8311_PA_CTRL_GPIO, 1);  // включить
// ... воспроизведение ...
gpio_set_level(ES8311_PA_CTRL_GPIO, 0);  // выключить
```

В текущем `main.cpp` PA выключен по умолчанию, чтобы избежать щелчков на старте.

### I2S clock sharing

ES8311 работает как I2S **master** (`I2S_NUM_0`, GPIO16/40/41/45).  
ES7210 работает как I2S **slave** (`I2S_NUM_1`, GPIO41/42/45), MCLK подаётся с GPIO16 от ES8311.

Если возникают артефакты или чтение микрофона падает с ошибками — проверьте, что ES8311 успел запустить master clock до того, как ES7210 начинает читать.

### I2C адреса

| Устройство | Адрес (7-bit) | Назначение |
|------------|--------------|------------|
| PMU (AXP2101/TG28) | 0x34 | питание, батарея |
| Touch (FT5x06) | 0x38 | тачскрин |
| ES8311 | 0x18 | аудио DAC |
| ES7210 | 0x40 | микрофонный ADC |

Если какое-то устройство не отвечает, инициализация `esp_codec_dev_open()` может зависать. В этом случае проверьте шину осциллографом или логическим анализатором.

### Связанные файлы

- `main/main.cpp` — инициализация ES8311, ES7210, SD.
- `main/CMakeLists.txt` — подключение `esp_codec_dev` и драйверов.
- `main/port_axp2101.cpp` — PMU, питание усилителя/кодеков.
- `docs/SPI_QUEUE_OVERFLOW_FIX.md` — решение проблем со SPI-очередью.

## Быстрая проверка после прошивки

1. Прошейте устройство:
   ```powershell
   idf.py -p COM4 flash monitor
   ```
2. В логе должны быть строки:
   ```
   ES8311 chip_id=0xXX found on I2C 0x18
   ES8311 initialized in slave mode, 16000 Hz, mono, 16-bit
   ES7210 chip_id=0xXX found on I2C 0x40
   ES7210 initialized in slave mode, 16000 Hz, stereo, 16-bit, MIC1+MIC2
   ```
3. Зайдите в TT Counter — вход/выход должен работать стабильно.
4. Воспроизведите тестовый звук — должен быть слышен beep 1 кГц.
5. Проверьте микрофон — при шуме/постукивании уровень должен расти.

Если TT Counter зависает при включённом audio — пришлите полный лог загрузки.
