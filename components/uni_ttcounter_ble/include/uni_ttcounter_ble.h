#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*uni_ttc_ble_vibro_cb_t)(uint8_t value);
typedef uint16_t (*uni_ttc_ble_battery_cb_t)(void);

bool uni_ttc_ble_acquire(void);
void uni_ttc_ble_release(void);
bool uni_ttc_ble_is_active(void);
bool uni_ttc_ble_is_connected(void);

bool uni_ttc_ble_notify_button(uint8_t player);
bool uni_ttc_ble_notify_both(void);
void uni_ttc_ble_notify_battery(void);

void uni_ttc_ble_set_vibro_cb(uni_ttc_ble_vibro_cb_t cb);
void uni_ttc_ble_set_battery_cb(uni_ttc_ble_battery_cb_t cb);

#ifdef __cplusplus
}
#endif
