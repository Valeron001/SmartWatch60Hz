#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char ssid[33];
    int8_t rssi;
} uni_wifi_ap_t;

typedef enum {
    UNI_WIFI_IDLE = 0,
    UNI_WIFI_SCANNING,
    UNI_WIFI_SCAN_DONE,
    UNI_WIFI_CONNECTING,
    UNI_WIFI_CONNECTED,
    UNI_WIFI_OTA_RUNNING,
    UNI_WIFI_OTA_SUCCESS,
    UNI_WIFI_OTA_NO_UPDATE,
    UNI_WIFI_ERROR,
} uni_wifi_state_t;

typedef struct {
    int percent;
    int bytes_read;
    int bytes_total;
} uni_wifi_ota_progress_t;

typedef enum {
    UNI_WIFI_TIME_SYNC_IDLE = 0,
    UNI_WIFI_TIME_SYNC_CONNECTING,
    UNI_WIFI_TIME_SYNC_SNTP,
    UNI_WIFI_TIME_SYNC_SUCCESS,
    UNI_WIFI_TIME_SYNC_ERROR,
} uni_wifi_time_sync_stage_t;

typedef enum {
    UNI_WIFI_OTA_TRACK_FACTORY = 0,
    UNI_WIFI_OTA_TRACK_CUSTOM = 1,
} uni_wifi_ota_track_t;

typedef enum {
    UNI_WIFI_VERSION_IDLE = 0,
    UNI_WIFI_VERSION_CHECKING,
    UNI_WIFI_VERSION_ACTUAL,
    UNI_WIFI_VERSION_UPDATE,
    UNI_WIFI_VERSION_OTHER_TRACK,
    UNI_WIFI_VERSION_ERROR,
} uni_wifi_version_state_t;

esp_err_t uni_wifi_init(void);

bool uni_wifi_has_credentials(void);
bool uni_wifi_get_saved_ssid(int slot, char *out, size_t len);
int uni_wifi_get_selected_slot(void);
void uni_wifi_select_slot(int slot);
void uni_wifi_get_ssid(char *out, size_t len);
void uni_wifi_get_status(uni_wifi_state_t *state, char *ssid, size_t ssid_len,
                         char *ip, size_t ip_len);
uni_wifi_state_t uni_wifi_get_state(void);
const char *uni_wifi_state_text(uni_wifi_state_t state);

esp_err_t uni_wifi_connect(void);
esp_err_t uni_wifi_connect_background(void);
esp_err_t uni_wifi_disconnect(void);
esp_err_t uni_wifi_connect_ap(const char *ssid, const char *password);
esp_err_t uni_wifi_scan_start(void);
int uni_wifi_scan_copy(uni_wifi_ap_t *out, int max);
esp_err_t uni_wifi_start_ota(uni_wifi_ota_track_t track);
uni_wifi_ota_track_t uni_wifi_get_ota_track(void);
uni_wifi_ota_track_t uni_wifi_get_current_track(void);
esp_err_t uni_wifi_sync_time(uint32_t timeout_ms);
uni_wifi_time_sync_stage_t uni_wifi_get_time_sync_stage(void);
void uni_wifi_get_ota_progress(uni_wifi_ota_progress_t *out);
void uni_wifi_get_ota_versions(char *current, size_t current_len,
                               char *remote, size_t remote_len);
/* Версия прошивки на заводском сервере: проверяется в фоне после подключения
 * Wi-Fi (читается только заголовок OTA-образа, без скачивания). */
uni_wifi_version_state_t uni_wifi_get_version_state(void);
void uni_wifi_get_version_info(char *current, size_t current_len,
                               char *server, size_t server_len);
bool uni_wifi_has_ota_success(void);
bool uni_wifi_consume_ota_success(void);
void uni_wifi_stop(void);
esp_err_t uni_wifi_stop_wait(uint32_t timeout_ms);
bool uni_wifi_is_active(void);
bool uni_wifi_is_busy(void);
void uni_wifi_set_ble_lock(bool locked);
bool uni_wifi_is_ble_locked(void);
void uni_wifi_keepalive_acquire(void);
void uni_wifi_keepalive_release(void);
int uni_wifi_keepalive_count(void);
bool uni_wifi_is_connected(void);

#ifdef __cplusplus
}
#endif
