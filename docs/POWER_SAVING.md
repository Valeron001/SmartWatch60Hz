# Энергосбережение Uni SmartWatch

Политика энергосбережения реализована в `components/uni_ui/uni_ui.cpp` и приложениях `components/uni_ui/apps/`.

## Тайминги

| Экран / контекст | Бездействие | Далее |
|---|---:|---|
| Watch face: main digits | 10 с | DIM (яркость 60) |
| Watch face: digits + календарь | 10 с | DIM (яркость 60) |
| Watch face в DIM | ещё 10 мин | PMU shutdown |
| Launcher | 45 с | light sleep |
| Launcher в light sleep | 120 с без пробуждения | PMU shutdown |
| PayTicket lock screen | 45 с | light sleep |
| PayTicket в light sleep | 60 с без пробуждения | PMU shutdown |
| Wi-Fi / OTA | 45 с | закрытие приложения → launcher |
| Settings, IMU, Selector, Agent AI | 45 с | закрытие приложения → launcher |
| TT Counter: меню или модальное окно | 45 с | закрытие приложения → launcher |
| TT Counter: игра | 10 мин | возврат в меню |
| TT Counter: матч завершён | 10 с | возврат в меню |

Отсчёт начинается с последнего действия пользователя. Касания, кнопки, игровые события TT Counter (включая BLE и IMU) сбрасывают таймер.

## Watch face

- Через `UI_WATCH_DIM_MS` (10 с) включается `ui_aod = true` и яркость 60.
- Касание выключает DIM и восстанавливает обычную яркость.
- Через `UI_WATCH_OFF_MS` (600 с) в DIM вызывается `ui_power_off()`.
- Политика действует для обоих циферблатов.

## Launcher

`ui_launcher_light_sleep()`:

1. Выключает подсветку.
2. Настраивает BOOT/POWER как входы с pull-up.
3. Ждёт отпускания кнопок до 5 с; если во время входа было нажатие или касание — сон отменяется.
4. Отключает обычный touch-ISR и включает GPIO wakeup:
   - POWER — high;
   - BOOT — low;
   - touch INT GPIO38 — low.
5. Включает таймер на 120 с и вызывает `esp_light_sleep_start()`.

Выход:

- таймер → `ui_power_off()` (PMU shutdown);
- POWER/BOOT/touch → восстановление подсветки, ISR и таймера бездействия.

Событие, которое разбудило устройство, не интерпретируется как пользовательский ввод.

## Приложения

- По умолчанию приложение закрывается в launcher через 45 с бездействия.
- TT Counter задаёт свой таймаут через `ui_ttcounter_app_idle_timeout()`: 45 с для меню/модального окна и 600 с для игры. В игре по таймауту вызывается `game_exit_to_menu()`.
- Wi-Fi/OTA не закрывается автоматически, пока `uni_wifi_is_busy()` сообщает о работе scan/connect/OTA.

## PMU shutdown

`ui_power_off()`:

1. Сохраняет состояние UI в NVS.
2. Выключает подсветку и питание дисплея.
3. Устанавливает бит 0 регистра AXP2101 `0x10`.
4. Отключает все wakeup-источники и вызывает `esp_deep_sleep_start()` как страховку.

Устройство выключается; включение — кнопкой POWER (AXP2101 PWRON).

## Кнопки

| Контекст | BOOT | POWER |
|---|---|---|
| Watch face / launcher | удержание от 80 мс → PMU shutdown | глобального действия нет |
| Приложение | событие передаётся приложению | событие передаётся приложению |
| Launcher light sleep | пробуждение, нажатие не выключает устройство | пробуждение |
| PayTicket light sleep | пробуждение → PMU shutdown | пробуждение → lock screen |

## Примечания

- В light sleep панель остаётся включённой, гасится только подсветка.
- `CONFIG_ESP_SLEEP_FLASH_LEAKAGE_WORKAROUND` включён, flash в light sleep не отключается.
- Автоматический PM (`CONFIG_PM_ENABLE`) в проекте выключен; используются только явные light sleep и PMU shutdown.
