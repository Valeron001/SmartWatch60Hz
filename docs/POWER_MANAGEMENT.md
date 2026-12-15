# Power management (Uni SmartWatch)

This document describes the power-saving policy implemented in `components/uni_ui`.

## Hardware

- **MCU:** ESP32-S3, 240 MHz (`CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240=y`).
- **Automatic PM:** disabled (`# CONFIG_PM_ENABLE is not set`); the firmware uses explicit light sleep and PMU shutdown only.
- **Display:** 410×502 AMOLED SH8601, QSPI.
- **Touch:** FT5x06, INT on GPIO38 (active low).
- **PMU:** AXP2101 at 0x34.
- **Keys:**
  - `BOOT` — GPIO0, active low.
  - `POWER` — GPIO10, active high (inverted by the board's MOSFET).
- **BT modem sleep:** disabled (`# CONFIG_BT_CTRL_MODEM_SLEEP is not set`).

## Idle policy

| Context | Idle action | Next step |
|---|---|---|
| Watch face (main digits, digits + calendar) | after **10 s** → DIM (brightness 60) | after **10 min** in DIM → **PMU shutdown** |
| Launcher | after **45 s** → light sleep | after **120 s** in light sleep → **PMU shutdown** |
| PayTicket lock screen | after **45 s** → light sleep | after **60 s** in light sleep → **PMU shutdown** |
| Wi-Fi / OTA app | after **45 s** of inactivity → close to launcher | not closed while Wi-Fi scan/connect/OTA is busy |
| Settings and other apps | after **45 s** of inactivity → close to launcher | — |
| TT Counter — menu or modal | after **45 s** of inactivity → close to launcher | — |
| TT Counter — game | after **10 min** of inactivity → back to menu | menu then follows the 45 s rule |
| TT Counter — match over | after **10 s** → new match (sets 0:0, points 0:0, serve unselected) | exit to menu only by back-swipe; `GAME_RESULT_MS` in `app_ttcounter.cpp` |

The countdown starts from the last user activity: touch events on the UI, BOOT/POWER events handled by an app, and TT Counter game activity from the phone (BLE) or IMU all reset it.

Wi-Fi auto-close is suppressed while `uni_wifi_is_busy()` is true so an OTA is not interrupted.

## Watch face DIM and shutdown

- `ui_watch_idle_check()` runs in the frame task.
- After `UI_WATCH_DIM_MS` (10 s) on `UI_SCREEN_WATCH`, it sets `ui_aod = true`, records `ui_aod_since_ms`, and sets brightness to 60.
- Any touch clears `ui_aod` and restores the configured brightness.
- After `UI_WATCH_OFF_MS` (600 s) in DIM, it calls `ui_power_off()`.
- This applies to both watch faces (`UI_WATCH_FACE_CLASSIC` and `UI_WATCH_FACE_DIGITS`); the digits face includes the calendar.

## Launcher light sleep

`ui_launcher_idle_check()` waits for `UI_LAUNCHER_SLEEP_MS` (45 s) without touch/scroll activity on the launcher, then `ui_launcher_light_sleep()`:

1. Turns the backlight off.
2. Reconfigures BOOT/POWER as inputs with pull-ups.
3. Waits up to 5 s for both keys to be released. If a key is still held, sleep is aborted and the timer is reset.
4. Disables the normal touch interrupt and enables GPIO wakeup:
   - POWER — high level;
   - BOOT — low level;
   - touch INT — low level;
5. Enables `esp_sleep_enable_gpio_wakeup()` and a 120 s timer.
6. Calls `esp_light_sleep_start()`.

After wake:

- timer expiry → `ui_power_off()` (PMU shutdown);
- a key or touch wake → backlight and configured brightness are restored, the touch interrupt is restored to negedge, the UI inactivity timer is reset, and the 45 s timer restarts.

The event that woke the device is ignored as an input (BOOT is marked already reported, the wake touch is ignored until release).

## PMU shutdown

`ui_power_off()`:

1. Saves the UI state to NVS.
2. Sets display brightness to 0 and turns display power off.
3. Writes bit 0 of AXP2101 register 0x10 (PMU shutdown).
4. Disables all ESP wakeup sources and calls `esp_deep_sleep_start()` as a fallback.

The device is powered off; pressing POWER (AXP2101 PWRON) boots it again from scratch.

## PayTicket

Implemented in `components/uni_ui/apps/app_payticket.cpp`:

- 45 s without interaction on the lock screen → light sleep;
- light sleep enables POWER/BOOT/touch wakeup and a 60 s timer;
- timer expiry or BOOT wake → PMU shutdown;
- POWER wake → back to the lock screen.

## Button behaviour (current firmware)

| Context | BOOT | POWER |
|---|---|---|
| Watch face / launcher | press ≥80 ms → PMU shutdown | no global action |
| App | long press / click is passed to the app (TT Counter uses it for score/undo/exit) | passed to the app (TT Counter uses it for score/exit) |
| Launcher light sleep | wakes the device; the waking press does not power it off | wakes the device |
| PayTicket light sleep | wakes and then triggers PMU shutdown | wakes back to the lock screen |

## Notes

- Light sleep keeps the panel powered; only the backlight is set to 0, matching the existing PayTicket implementation.
- `CONFIG_ESP_SLEEP_FLASH_LEAKAGE_WORKAROUND` is enabled; flash is not powered down during light sleep.
- No current measurements are available in the repository; the policy above defines timings and wake sources only.
