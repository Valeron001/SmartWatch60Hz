#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Global radio arbitration rule: before any BLE stack/controller init, Wi-Fi
 * must be completely stopped and diagnostics/log upload suspended.
 * release_ble only unblocks Wi-Fi; it does not start or stop Wi-Fi itself.
 */
bool uni_radio_acquire_ble(uint32_t timeout_ms, void (*release_cb)(void));
void uni_radio_release_ble(void);
void uni_radio_force_release_ble(void);
bool uni_radio_ble_active(void);

#ifdef __cplusplus
}
#endif
