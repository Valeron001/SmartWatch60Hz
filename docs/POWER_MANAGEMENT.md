# Energy saving in ESP32-S3 SMART TT Counter Referee

This document describes how power saving is implemented in the firmware for the Waveshare **ESP32-S3-Touch-AMOLED-2.06** board.

## Hardware basis

- **MCU:** ESP32-S3 (dual-core Xtensa LX7)
- **Display:** 410×502 AMOLED (SH8601, QSPI)
- **Touch:** FT5x06 (I2C, interrupt on GPIO38)
- **PMU:** AXP2101 / TG28 (I2C0, SCL=GPIO14, SDA=GPIO15)
- **Buttons:**
  - `BOOT` — GPIO0, active low (short to GND when pressed)
  - `POWER` — GPIO10, **inverted**: the PWR key drives AXP2101 `PWRON`; the state is reflected on `SYS_OUT`/`GPIO10` via MOSFET T1. HIGH = pressed, LOW = released.

## Files involved

| File | Responsibility |
|------|----------------|
| `main/system_sleep.h` | Constants: GPIOs, timeouts |
| `main/system_sleep.c` | Light/deep sleep logic, GPIO wakeups, polling task |
| `main/system_sleep_cpp.cpp` | Bridge to Brookesia Phone to detect active app |
| `main/port_axp2101.cpp` | PMU initialization, battery monitoring, charging/VBUS status |
| `main/main.cpp` | Initializes PMU, display, Brookesia Phone, draws deep-sleep wake splash and calls `system_sleep_init()` |
| `managed_components/waveshare__esp32_s3_touch_amoled_2_06/esp32_s3_touch_amoled_2_06.c` | Patched BSP: deferred AMOLED panel-on, `bsp_display_panel_on/off()` helpers |

## Sleep states

```text
Active (home screen / app)
    │
    │  45 s of LVGL inactivity on home screen
    ▼
Light sleep ──► display backlight off, GPIO/touch wakeups enabled
    │
    │  user presses BOOT/POWER or touches screen
    ▼
Active again
    │
    │  60 s in light sleep without wakeup (test value)
    ▼
Deep sleep ──► panel sleep (0x10), backlight off, wake only by BOOT (GPIO0)
    │
    │  BOOT press
    ▼
Reboot ──► splash screen rendered in dark, then panel on + backlight on
```

## State machine

### 1. Idle light sleep

A FreeRTOS timer checks `lv_display_get_inactive_time(NULL)` every second. If on the Brookesia home screen no input is detected for `SYSTEM_SLEEP_IDLE_TIMEOUT_MS` (45 s), the device:

- turns off the AMOLED backlight via `bsp_display_backlight_off()`
- configures GPIO10 (POWER) and GPIO0 (BOOT) as inputs with pull-up
- enables GPIO wakeup:
  - POWER — high level (active high)
  - BOOT — low level (active low)
- disables the normal FT5x06 negedge interrupt and enables **low-level** wakeup on GPIO38
- starts `esp_light_sleep_start()`

> The real sleep entry is performed in a dedicated FreeRTOS task `sys_sleep`, not in the timer callback, because `gpio_config()` and BSP calls must not run in timer context.

### 2. Wake from light sleep

On any enabled GPIO event the CPU resumes after `esp_light_sleep_start()`. The code:

- restores the FT5x06 interrupt to negedge mode
- if the wakeup was caused by a short key press, waits for release and returns to active mode
- if the key is held for `POWER_HOLD_MS_FOR_DEEP_SLEEP` (1.5 s), it enters deep sleep
- if the wakeup cause is `ESP_SLEEP_WAKEUP_TIMER` and `SYSTEM_SLEEP_LIGHT_TO_DEEP_DELAY_MS` (60 s test) is set, it automatically enters deep sleep

### 3. Deep sleep

Triggered by:

- long POWER hold (≥1.5 s) on the home screen
- short BOOT press on the home screen
- light-sleep timeout (`SYSTEM_SLEEP_LIGHT_TO_DEEP_DELAY_MS`)

Before entering deep sleep the code:

- turns off the backlight
- waits for both keys to be released
- configures `esp_sleep_enable_ext0_wakeup(GPIO_NUM_0, 0)` — only BOOT can wake the chip, because GPIO10 is **not an RTC GPIO**
- calls `esp_deep_sleep_start()`

### 3.1 Deep-sleep wake splash screen

To avoid a white/green flash caused by random AMOLED buffer contents, the firmware performs the following sequence when waking from deep sleep (`ESP_SLEEP_WAKEUP_EXT0`):

1. Before `bsp_display_start_with_config()`, the BSP is told that this is a deep-sleep wake via `bsp_display_set_wake_from_deep_sleep(true)`.
2. The BSP initializes the SH8601 panel but keeps it in sleep/out-of-display mode (no `0x29` Display On and no 100% brightness command).
3. LVGL renders the dark-green `wallpaper_ttcounter` splash image while the panel is still dark.
4. `bsp_display_panel_on()` sends `0x29` (Display On) and sets brightness to 100%.
5. `bsp_display_backlight_on()` turns on the backlight.

For normal cold boot the same sequence is used, only without drawing the splash screen.

### 3.2 Putting the panel to sleep before deep sleep

`system_sleep_enter_deep()` now also calls `bsp_display_panel_off()` after turning off the backlight. This sends `0x28` (Display Off) and `0x10` (Sleep In) so the AMOLED does not keep showing the last frame while the SoC is off. Without this the panel would retain garbage or the previous image, which could reappear as a bright flash on the next wake.

After wake-up the device reboots from scratch and returns to the Brookesia home screen.

## Power key specifics

The POWER key is **inverted** by the board schematic:

| State | GPIO10 level |
|-------|--------------|
| Released | LOW |
| Pressed | HIGH |

Therefore:
- light sleep GPIO wakeup on POWER uses `GPIO_INTR_HIGH_LEVEL`
- polling task detects `gpio_get_level(GPIO10) == 1`
- deep-sleep wait loop waits until GPIO10 goes LOW

## Battery and PMU

`port_axp2101.cpp` initializes the AXP2101/TG28 PMU and provides:

- `pmu_get_battery_percent()` — fuel gauge or ADC fallback
- `pmu_get_battery_voltage()` — battery voltage in mV
- `pmu_is_charging()` — charger active flag
- `pmu_is_vbus_good()` — USB VBUS present

The status bar in Brookesia Phone refreshes the battery icon every second.

## Configuration constants

All timeouts are defined in `main/system_sleep.h`:

```c
#define SYSTEM_SLEEP_IDLE_TIMEOUT_MS        45000   // home screen -> light sleep
#define SYSTEM_SLEEP_LIGHT_TO_DEEP_DELAY_MS 60000   // light sleep -> deep sleep (test value)
#define POWER_HOLD_MS_FOR_DEEP_SLEEP        1500    // long POWER/BOOT hold -> deep sleep
#define SYSTEM_SLEEP_POWER_GPIO             GPIO_NUM_10
#define SYSTEM_SLEEP_BOOT_GPIO                GPIO_NUM_0
```

## App interaction

Active Brookesia apps call `system_sleep_set_app_active(true)` on `run()` and `system_sleep_set_app_active(false)` on `pause()`/`back()`. While an app is active:

- the idle light-sleep timer is stopped
- the POWER/BOOT polling task ignores key presses (no accidental deep sleep during a game)

## Notes and limitations

1. **USB Serial/JTAG conflict.** GPIO0 is shared with the BOOT/strapping function and USB Serial/JTAG. When the device is connected to a USB host for logging, GPIO0 can read as LOW continuously. This only affects bench testing; on battery power GPIO0 works correctly.
2. **GPIO10 is not RTC-capable.** Therefore it cannot wake from deep sleep. Deep sleep wake-up is always tied to GPIO0 (BOOT).
3. **No Wi-Fi/BT in sleep.** In light and deep sleep the wireless peripherals are clock-gated or powered off. This project does not maintain a connection, so no special handling is required.
4. **Flash is not powered down in light sleep** (IDF default). The current consumption in light sleep is higher than the theoretical minimum, but flash corruption is avoided.
5. **AMOLED init behavior.** The SH8601 driver was patched so that `0x11` (Sleep Out) is still sent during initialization (otherwise the panel never wakes), but `0x29` (Display On) and the final `0x51` brightness command are deferred. Sending them too early caused the panel to show random RAM contents before LVGL could render the first frame.

## QSPI raw command format

The SH8601 panel is connected via QSPI. Commands such as `0x10` (Sleep In) must be packed as:

```c
cmd_qspi = ((uint32_t)cmd << 8) | (0x02ULL << 24);
```

before calling `esp_lcd_panel_io_tx_param()`. This is what `bsp_display_panel_off()` does for `0x10`. The other commands (`0x29`, `0x51`, etc.) go through the SH8601 panel driver, which handles the QSPI format internally.

## Possible future improvements

- Make `SYSTEM_SLEEP_LIGHT_TO_DEEP_DELAY_MS` configurable via Kconfig or NVS.
- Add a low-battery auto-shutdown threshold.
- Use `esp_sleep_pd_config()` to selectively power down unused RTC peripherals.
- Isolate floating GPIOs in deep sleep to reduce leakage current.
- Move the deep-sleep wake splash logic into a dedicated component so `main.cpp` stays smaller.
