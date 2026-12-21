#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_gap_ble_api.h"
#include "esp_gattc_api.h"
#include "esp_gatts_api.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Shared owner of the Bluedroid controller stack.
 *
 * Several consumers (TTC peripheral GATTS + advertising, HID host GATTC +
 * scanning) may run at the same time on ESP32-S3 LE dual role.  Only one
 * module may init/enable and disable/deinit the controller, so it lives here:
 * refcounted acquire/release, one GAP/GATTS/GATTC callback and one set of
 * stack-global parameters (security, device name, MTU).
 */

typedef void (*uni_ble_gap_handler_t)(esp_gap_ble_cb_event_t event,
                                      esp_ble_gap_cb_param_t *param);
typedef void (*uni_ble_gatts_handler_t)(esp_gatts_cb_event_t event,
                                        esp_gatt_if_t gatts_if,
                                        esp_ble_gatts_cb_param_t *param);
typedef void (*uni_ble_gattc_handler_t)(esp_gattc_cb_event_t event,
                                        esp_gatt_if_t gattc_if,
                                        esp_ble_gattc_cb_param_t *param);

/* Refcounted; first acquire brings the stack up, last release tears it down. */
bool uni_ble_core_acquire(void);
void uni_ble_core_release(void);
bool uni_ble_core_is_up(void);

/* GAP events fan out to every registered handler; returns id or -1. */
int uni_ble_core_add_gap_handler(uni_ble_gap_handler_t cb);
void uni_ble_core_remove_gap_handler(int id);

/* GATTS and GATTC have one consumer each. */
void uni_ble_core_set_gatts_handler(uni_ble_gatts_handler_t cb);
void uni_ble_core_set_gattc_handler(uni_ble_gattc_handler_t cb);

#ifdef __cplusplus
}
#endif
