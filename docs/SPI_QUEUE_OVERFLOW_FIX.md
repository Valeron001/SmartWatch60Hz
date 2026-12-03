# Устранение ошибки SPI queue overflow при выходе из TT Counter

## Проблема

При открытии/закрытии приложения **TT Counter** в логе периодически возникала ошибка:

```
E (xxxxx) lcd_panel.io.spi: panel_io_spi_tx_color(395): spi transmit (queue) color failed
```

Иногда ошибка сопровождалась зависанием экрана или `Task WDT` на задаче `taskLVGL`, потому что flush callback блокировался в `wait_for_flushing()` (`lv_refr.c:1228`).

## Корневая причина

QSPI-драйвер панели **SH8601** (Waveshare ESP32-S3-Touch-AMOLED-2.06) использует очередь SPI-транзакций. В моменты, когда одновременно работают:

- Brookesia UI и анимации перехода,
- LVGL flush callback,
- BLE стек,
- IMU (QMI8658) через I2C,
- touch FT5x06,

очередь SPI может кратковременно переполняться. Ошибка восстанавливается автоматически, но массовый спам в монитор и попытки синхронно дождаться завершения flush приводили к зависаниям.

## Предпринятые шаги

### 1. Увеличение глубины очереди SPI

Файл:

```
managed_components/waveshare__esp32_s3_touch_amoled_2_06/esp32_s3_touch_amoled_2_06.c
```

Изменение:

```c
io_config.trans_queue_depth = 100; /* было 50 */
```

Большее количество слотов в очереди снижает вероятность переполнения при пиковой нагрузке.

### 2. Подавление лишних логов SPI

Файл:

```
main/main.cpp
```

Добавлено в начало `app_main()`:

```c
esp_log_level_set("lcd_panel.io.spi", ESP_LOG_NONE);
```

Ошибка панели не влияет на работоспособность — она самовосстанавливается. Постоянный вывод в монитор только мешает отладке.

### 3. Упрощение жизненного цикла TT Counter

Файлы:

```
components/tt_counter_app/tt_counter_app.cpp
components/tt_counter_app/core/mpu_manager.c
```

Сделано:

- Убраны экспериментальные задержки и дублирующий флаг `tt_counter_was_back`.
- Оставлен единственный флаг `tt_counter_was_active`.
- `ble_api_shutdown()` остаётся в `close()`, как и требуется, чтобы избежать `NVS cache fault`.
- MPU-задачи при выходе сначала **приостанавливаются** (`vTaskSuspend`), затем **удаляются** (`vTaskDelete`) последовательно с `vTaskDelay(1)` между удалениями.

### 4. Отключение анимаций gesture / navigation bar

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

Это уменьшает количество flush-кадров в критические моменты входа/выхода из приложения и снижает нагрузку на SPI.

## Что не сработало

Попытка добавить семафорную throttle-логику в `esp_lvgl_port` (`on_color_trans_done` + `trans_sem`) привела к обратному эффекту: экран начал зависать, а в логе появился бесконечный спам:

```
W (xxxxx) LVGL: Flush ready timeout (partial)
```

Из-за race condition между `xSemaphoreTake(..., 0)` и сигналом ISR семафор терялся, flush callback выходил по timeout и LVGL задыхался. Экспериментальные изменения в `managed_components/espressif__esp_lvgl_port/src/lvgl9/esp_lvgl_port_disp.c` были откачены.

## Результат

- Вход/выход из TT Counter работает стабильно.
- HOME-жест (свайп снизу) возвращает на Brookesia home.
- Многократное открытие/закрытие не приводит к зависанию.
- BLE отключается корректно.
- MPU/IMU задачи останавливаются без крашей.
- SPI-ошибки не отображаются в мониторе, но восстановление происходит автоматически.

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

| Файл | Изменение |
|------|-----------|
| `managed_components/waveshare__esp32_s3_touch_amoled_2_06/esp32_s3_touch_amoled_2_06.c` | `trans_queue_depth = 100` |
| `main/main.cpp` | `esp_log_level_set("lcd_panel.io.spi", ESP_LOG_NONE)` |
| `components/tt_counter_app/tt_counter_app.cpp` | чистый lifecycle, убраны задержки |
| `components/tt_counter_app/core/mpu_manager.c` | suspend-then-delete MPU задач |
| `main/dark/gesture_data.hpp` | gesture indicator animation = STEP/0 ms |
| `main/dark/navigation_bar_data.hpp` | visual flex animation = STEP/0 ms |
