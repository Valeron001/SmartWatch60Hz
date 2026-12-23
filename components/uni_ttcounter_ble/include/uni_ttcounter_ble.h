#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*uni_ttc_ble_vibro_cb_t)(uint8_t value);
typedef uint16_t (*uni_ttc_ble_battery_cb_t)(void);
typedef void (*uni_ttc_ble_conn_cb_t)(bool connected);
typedef void (*uni_ttc_ble_mpu_auto_cb_t)(uint8_t param, uint8_t value);
typedef void (*uni_ttc_ble_config_cb_t)(uint8_t max_point, uint8_t max_serve,
                                        uint8_t max_wins, bool balance);

bool uni_ttc_ble_acquire(void);
/* Pre-create the BLE worker task without starting BLE (call before the shared
 * BT stack allocates its memory, otherwise the 8 KB task stack no longer fits
 * into the internal heap). */
bool uni_ttc_ble_prepare(void);
void uni_ttc_ble_release(void);
/* Stop the session and delete the worker task (call on app exit). */
void uni_ttc_ble_shutdown(void);
bool uni_ttc_ble_is_active(void);
bool uni_ttc_ble_is_connected(void);

bool uni_ttc_ble_notify_button(uint8_t player);
bool uni_ttc_ble_notify_both(void);
void uni_ttc_ble_notify_battery(void);

bool uni_ttc_ble_publish_game_state(const uint8_t *data, uint16_t len);
bool uni_ttc_ble_is_game_state_sync_enabled(void);
/* FF0C: состояние режима брелков (20 байт) для Android-приложения. */
bool uni_ttc_ble_publish_fob_state(const uint8_t *data, uint16_t len);

bool uni_ttc_ble_set_char_value(uint8_t ch, const uint8_t *data, uint16_t len);
bool uni_ttc_ble_send_notification(uint8_t ch, const uint8_t *data,
                                   uint16_t len);

void uni_ttc_ble_set_vibro_cb(uni_ttc_ble_vibro_cb_t cb);
void uni_ttc_ble_set_battery_cb(uni_ttc_ble_battery_cb_t cb);
void uni_ttc_ble_set_conn_cb(uni_ttc_ble_conn_cb_t cb);
void uni_ttc_ble_set_mpu_auto_cb(uni_ttc_ble_mpu_auto_cb_t cb);
void uni_ttc_ble_set_config_cb(uni_ttc_ble_config_cb_t cb);

#ifdef __cplusplus
}
#endif
