/**
 * @file ble_api.h
 * @brief Public BLE API — clean interface for all modules.
 *
 * All other modules must use ONLY these functions to interact with BLE.
 * No direct calls to esp_ble_gatts_*, no access to gatt_db_handle_table.
 */

#ifndef BLE_API_H
#define BLE_API_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================
 *  Characteristic identifiers (public names, mapped to IDX_*)
 * ============================================================ */
typedef enum {
    BLE_CHAR_BUTTON1   = 2,   /* IDX_CHAR_VAL_A */
    BLE_CHAR_BUTTON2   = 6,   /* IDX_CHAR_VAL_B */
    BLE_CHAR_BATTERY   = 10,  /* IDX_CHAR_VAL_C */
    BLE_CHAR_VIBRO     = 13,  /* IDX_CHAR_VAL_D */
    BLE_CHAR_MPU       = 16,  /* IDX_CHAR_VAL_E */
    BLE_CHAR_MPU_ACCEL = 20,  /* IDX_CHAR_VAL_F */
    BLE_CHAR_MPU_AUTO  = 23,  /* IDX_CHAR_VAL_J */
    BLE_CHAR_PAYMENT   = 26,  /* IDX_CHAR_VAL_I */
    BLE_CHAR_OTA       = 30,  /* IDX_CHAR_VAL_K */
    BLE_CHAR_COUNT
} ble_char_t;

/* ============================================================
 *  Callbacks
 * ============================================================ */
/**
 * @brief Write callback signature.
 * @param data Received data buffer
 * @param len  Length in bytes
 */
typedef void (*ble_api_write_cb_t)(const uint8_t *data, uint16_t len);

/**
 * @brief Shutdown complete callback.
 * Called after BLE is fully deinited and controller stopped.
 */
typedef void (*ble_api_shutdown_cb_t)(void);

/* ============================================================
 *  Lifecycle
 * ============================================================ */

/**
 * @brief Initialize BLE stack, register callbacks, start advertising.
 *
 * Replaces: esp_bt_controller_init/enable, esp_bluedroid_init/enable,
 *           esp_ble_gatts_register_callback, esp_ble_gap_register_callback,
 *           esp_ble_gatts_app_register, advertising start.
 */
void ble_api_init(void);

/**
 * @brief Start BLE advertising (called automatically by init, but
 *        exposed for manual restart after disconnect).
 */
void ble_api_start_advertising(void);

/**
 * @brief Stop advertising (keep stack alive).
 */
void ble_api_stop_advertising(void);

/**
 * @brief Gracefully shutdown BLE for OTA / deep sleep.
 *
 * Disconnects active client, stops advertising,
 * deinits Bluedroid + controller.
 *
 * @param cb Optional callback when shutdown complete. Can be NULL.
 */
void ble_api_shutdown(ble_api_shutdown_cb_t cb);

/* ============================================================
 *  State queries
 * ============================================================ */

/**
 * @brief Check if BLE client is connected.
 */
bool ble_api_is_connected(void);

/**
 * @brief Get current connection ID (for legacy compatibility).
 * @return conn_id or 0xFFFF if not connected.
 */
uint16_t ble_api_get_conn_id(void);

/* ============================================================
 *  Data operations
 * ============================================================ */

/**
 * @brief Set characteristic local value (does NOT notify).
 *
 * @param ch   Characteristic identifier
 * @param data Data buffer
 * @param len  Length (max 200 bytes for ATT)
 * @return true on success
 */
bool ble_api_set_char_value(ble_char_t ch, const uint8_t *data, uint16_t len);

/**
 * @brief Send notification/indication to connected client.
 *
 * @param ch   Characteristic identifier
 * @param data Data buffer
 * @param len  Length
 * @return true if sent (false if not connected)
 */
bool ble_api_send_notification(ble_char_t ch, const uint8_t *data, uint16_t len);

/**
 * @brief Convenience: set value AND notify in one call.
 */
static inline bool ble_api_set_and_notify(ble_char_t ch, const uint8_t *data, uint16_t len) {
    return ble_api_set_char_value(ch, data, len) && ble_api_send_notification(ch, data, len);
}

/**
 * @brief Get local characteristic value.
 *
 * @param ch      Characteristic identifier
 * @param out     Output buffer
 * @param out_len Buffer size
 * @return Number of bytes copied, 0 if error
 */
uint16_t ble_api_get_char_value(ble_char_t ch, uint8_t *out, uint16_t out_len);

/* ============================================================
 *  Callback registration
 * ============================================================ */

/**
 * @brief Register write callback for a characteristic.
 *
 * Called when client writes to the characteristic.
 * Only ONE callback per characteristic (last wins).
 *
 * @param ch Characteristic identifier
 * @param cb Callback function (NULL to unregister)
 */
void ble_api_on_write(ble_char_t ch, ble_api_write_cb_t cb);

/* ============================================================
 *  OTA helpers (backward compatible)
 * ============================================================ */

/**
 * @brief Set OTA service_info attribute and notify.
 *
 * Legacy helper used by nvs_manager.c, mpu_manager.c.
 * Internally maps to BLE_CHAR_OTA.
 */
void ble_api_ota_set_info(const char *info, int len);

#ifdef __cplusplus
}
#endif

#endif /* BLE_API_H */
