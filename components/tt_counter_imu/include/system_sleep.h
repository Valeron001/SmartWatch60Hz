/*
 * SPDX-FileCopyrightText: 2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Opaque handle for the system UI instance used to query active app.
 *        Caller casts its C++ object to void* and passes it here.
 */
typedef void *system_phone_handle_t;

/**
 * @brief Initialize system-level idle sleep.
 *
 * Starts a periodic timer that monitors LVGL inactivity. When no touch/button
 * activity is detected for SYSTEM_SLEEP_IDLE_TIMEOUT_MS while Brookesia has
 * no active app (i.e. user is on the system home screen), the device turns the
 * display off and enters light sleep. Waking from POWER, BOOT or touch returns to Brookesia.
 */
/** @brief GPIO used for the POWER key.
 *
 * On the Waveshare ESP32-S3-Touch-AMOLED-2.06 the PWR button drives AXP2101 PWRON.
 * The AXP2101 PWRON state is reflected on GPIO10 (SYS_OUT) via an inverting MOSFET:
 * HIGH while pressed, LOW when released.
 */
#define SYSTEM_SLEEP_POWER_GPIO GPIO_NUM_10
/** @brief Active level for the POWER key (HIGH = pressed). */
#define SYSTEM_SLEEP_POWER_ACTIVE_LEVEL 1
/** @brief GPIO used for the BOOT key (active low). */
#define SYSTEM_SLEEP_BOOT_GPIO GPIO_NUM_0
/** @brief Active level for the BOOT key (LOW = pressed). */
#define SYSTEM_SLEEP_BOOT_ACTIVE_LEVEL 0
/** @brief Time in milliseconds POWER must be held to trigger PMU shutdown from the home screen. */
#define POWER_HOLD_MS_FOR_SHUTDOWN 1500

/** @brief Time in milliseconds of light sleep before automatically transitioning to PMU shutdown.
 *
 * If the device is left in light sleep (no GPIO/touch wakeups) for this duration,
 * the PMU is shut down to save power. The system can be turned back on by
 * pressing the POWER key. Set to 0 to disable the automatic transition.
 */
#define SYSTEM_SLEEP_LIGHT_TO_SHUTDOWN_DELAY_MS (120 * 1000)
void play_test_tone(uint32_t duration_ms);

/**
 * @brief Power off the system via AXP2101/TG28 PMU shutdown.
 */
extern void pmu_shutdown(void);

/**
 * @brief Disable peripheral PMU rails before entering deep sleep.
 * DCDC1 (3.3 V) and RTC_LDO stay on to preserve the S3 RTC domain and wakeups.
 */
extern void pmu_deep_sleep_rails_off(void);

/**
 * @brief Re-enable peripheral PMU rails after waking from deep sleep.
 */
extern void pmu_deep_sleep_rails_on(void);

void system_sleep_init(void);

/**
 * @brief Pause/resume the system idle sleep monitor.
 *
 * Must be called by the active Brookesia app when it starts (active=true)
 * and when it exits (active=false). This keeps system sleep disabled while any
 * app is running, because apps manage their own idle timeouts.
 */
void system_sleep_set_app_active(bool active);

/**
 * @brief Set the Phone/Speaker handle used to detect active apps.
 *
 * The caller owns the object and must guarantee it outlives system_sleep.
 */
void system_sleep_set_phone(system_phone_handle_t phone);

/**
 * @brief Enter PMU shutdown immediately when the user presses POWER on the home screen.
 *
 * This is intended for manual power-down from the Brookesia system launcher.
 * The AXP2101/TG28 PMU turns off all DCDC/LDO rails (VRTC stays on). The device
 * can be turned back on by pressing the POWER key (PMU PWRON). This function
 * does not return.
 */
void system_sleep_enter_shutdown(void);

/**
 * @brief Enter PMU shutdown from inside an active app (e.g. BOOT button long press).
 *
 * Waits for BOOT release before deep sleep, then turns off PMU and enters deep sleep.
 * This function does not return.
 */
void system_sleep_enter_shutdown_from_app(void);

#ifdef __cplusplus
}
#endif
