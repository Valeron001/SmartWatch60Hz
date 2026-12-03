# Устранение ошибок SPI при выходе из приложения TT Counter

## Симптомы

При выходе из приложения **TT Counter** (HOME-свайп или нажатие BACK) в логе возникала ошибка:

```
E (xxxxx) lcd_panel.io.spi: panel_io_spi_tx_color(395): spi transmit (queue) color failed
```

Иногда сопровождалась:

- зависанием экрана на анимации перехода;
- `Task WDT` на задаче `taskLVGL` в функции `wait_for_flushing()` (`lv_refr.c:1228`);
- невозможностью повторно войти в TT Counter без перезагрузки.

## Причина

В момент выхода из приложения LVGL перерисовывает экран и генерирует серию `flush` callback'ов. QSPI-драйвер панели **SH8601** (Waveshare ESP32-S3-Touch-AMOLED-2.06) имеет очередь SPI-транзакций. Если в этот момент одновременно работают:

- анимация перехода Brookesia UI,
- BLE disconnect/выключение,
- IMU-задачи,
- touch polling,

очередь SPI может кратковременно переполниться. Ошибка сама по себе некритична — панель восстанавливается, — но при попытках синхронно дождаться завершения flush возникал deadlock и WDT.

## Решение

### 1. Увеличение глубины очереди SPI

Файл:

```
managed_components/waveshare__esp32_s3_touch_amoled_2_06/esp32_s3_touch_amoled_2_06.c
```

В функции `bsp_display_new()` изменено:

```c
io_config.trans_queue_depth = 100; /* было 50 */
```

Большее число слотов снижает вероятность переполнения в пиковые моменты (выход из приложения, анимации, совместный доступ BLE/IMU/touch).

### 2. Подавление лишних логов SPI

Файл:

```
main/main.cpp
```

В начале `app_main()` добавлено:

```c
esp_log_level_set("lcd_panel.io.spi", ESP_LOG_NONE);
```

Ошибка панели самовосстанавливается, а постоянный спам мешает отладке других проблем.

### 3. Отключение анимаций gesture / navigation bar

Файлы:

```
main/dark/gesture_data.hpp
main/dark/navigation_bar_data.hpp
```

Анимации переведены в режим `STEP` с `duration_ms = 0`:

```cpp
.animation = {
    .scale_back_path_type = gui::StyleAnimation::ANIM_PATH_TYPE_STEP,
    .scale_back_time_ms = 0,
}
```

Это уменьшает количество flush-кадров в момент выхода из приложения и снижает нагрузку на SPI.

### 4. Чистый жизненный цикл TT Counter

Файлы:

```
components/tt_counter_app/tt_counter_app.cpp
components/tt_counter_app/core/mpu_manager.c
```

Сделано:

- Убраны экспериментальные задержки в `back()`/`pause()`.
- Удалён дублирующий флаг `tt_counter_was_back` — оставлен единственный `tt_counter_was_active`.
- `ble_api_shutdown()` остаётся в `close()`, как и требуется, чтобы избежать `NVS cache fault`.
- MPU-задачи при выходе сначала **приостанавливаются** (`vTaskSuspend`), затем **удаляются** (`vTaskDelete`) последовательно с `vTaskDelay(1)` между удалениями.

Это исключает race condition при остановке IMU/MPU задач во время выхода.

### 5. Отказ от семафорного throttle в `esp_lvgl_port`

Была попытка добавить throttle-логику в `managed_components/espressif__esp_lvgl_port/src/lvgl9/esp_lvgl_port_disp.c`:

- семафор `trans_sem`,
- callback `on_color_trans_done`,
- ожидание семафора в `lvgl_port_flush_callback()`.

Это привело к обратному эффекту: экран зависал, а в логе появлялся спам:

```
W (xxxxx) LVGL: Flush ready timeout (partial)
```

Из-за race condition между `xSemaphoreTake(..., 0)` и сигналом ISR семафор терялся, flush callback выходил по timeout, а LVGL задыхался. Экспериментальные изменения были **откачены**.

## Результат

- HOME-свайп из TT Counter возвращает на Brookesia home.
- Многократный вход/выход работает стабильно.
- BLE отключается корректно.
- IMU/MPU задачи останавливаются без крашей.
- SPI-ошибки не отображаются в мониторе; панель восстанавливается автоматически.

## Сборка

```powershell
& "C:\esp\v5.4.4\esp-idf\export.ps1"
idf.py build
```

Финальный бинарник:

```
smart_ttcounterreferree.bin binary size 0x42dd30 bytes. Smallest app partition is 0x5c0000 bytes. 0x1922d0 bytes (27%) free.
```

## Связанные файлы

| Файл | Роль |
|------|------|
| `managed_components/waveshare__esp32_s3_touch_amoled_2_06/esp32_s3_touch_amoled_2_06.c` | увеличение `trans_queue_depth` до 100 |
| `main/main.cpp` | подавление лога `lcd_panel.io.spi` |
| `components/tt_counter_app/tt_counter_app.cpp` | чистый lifecycle без задержек |
| `components/tt_counter_app/core/mpu_manager.c` | suspend-then-delete MPU задач |
| `main/dark/gesture_data.hpp` | отключение анимации gesture indicator |
| `main/dark/navigation_bar_data.hpp` | отключение анимации navigation bar |

## См. также

- `docs/SPI_QUEUE_OVERFLOW_FIX.md` — общее описание проблемы переполнения SPI-очереди.
- `docs/AUDIO_CHECK.md` — проверка звука и микрофона после восстановления audio/SD.
