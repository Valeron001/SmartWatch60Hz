#include "uni_wifi.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_sntp.h"
#include "esp_wifi.h"
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_crt_bundle.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "uni_diag_journal.h"

namespace {

constexpr const char *TAG = "UNI_WIFI";
constexpr const char *NVS_NAMESPACE = "settings";
constexpr int WIFI_SLOT_COUNT = 2;
constexpr const char *KEY_SSID = "wifi_ssid";
constexpr const char *KEY_PASSWORD = "wifi_pass";
constexpr const char *KEY_SSID_SLOTS[WIFI_SLOT_COUNT] = {
    "wifi_ssid_1", "wifi_ssid_2"};
constexpr const char *KEY_PASSWORD_SLOTS[WIFI_SLOT_COUNT] = {
    "wifi_pass_1", "wifi_pass_2"};
constexpr const char *KEY_OTA_SUCCESS = "ota_success";
constexpr const char *KEY_OTA_SERVER_VERSION = "ota_server_version";
constexpr const char *DEFAULT_OTA_URL =
    "https://otattcounter.ru/smartWatch_60hz.bin";
constexpr const char *DEFAULT_OTA_PATH = "/smartWatch_60hz.bin";
constexpr const char *CHANNEL_URL =
    "https://control.otattcounter.ru/api/v1/firmware/channel";
constexpr int WIFI_MAX_RETRY = 5;
constexpr int WIFI_SCAN_MAX_AP = 16;

constexpr EventBits_t WIFI_CONNECTED_BIT = BIT0;
constexpr EventBits_t WIFI_FAIL_BIT = BIT1;

SemaphoreHandle_t s_lock;
EventGroupHandle_t s_events;
esp_netif_t *s_netif;
esp_event_handler_instance_t s_wifi_handler;
esp_event_handler_instance_t s_ip_handler;
bool s_handlers_registered;
bool s_wifi_started;
bool s_initialized;
bool s_deiniting;
bool s_busy;
volatile bool s_ble_lock;
int s_keepalive;
int s_retry;
int s_selected_slot;
uni_wifi_state_t s_state = UNI_WIFI_IDLE;
uni_wifi_time_sync_stage_t s_time_sync_stage = UNI_WIFI_TIME_SYNC_IDLE;
uni_wifi_ota_track_t s_ota_track = UNI_WIFI_OTA_TRACK_CUSTOM;
char s_ssid[33];
char s_ip[16];
uni_wifi_ap_t s_scan[WIFI_SCAN_MAX_AP];
int s_scan_count;
uni_wifi_ota_progress_t s_ota_progress;
char s_ota_remote_version[32];
uni_wifi_version_state_t s_version_state = UNI_WIFI_VERSION_IDLE;
char s_version_server[32];
volatile bool s_sntp_sync_done;

void reset_version_info(void);
void begin_version_check(void);
void run_version_check(void);
void update_version_info_from_remote(const char *current,
                                     const char *remote);

void lock(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

void unlock(void)
{
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

const char *state_code_name(uni_wifi_state_t state)
{
    switch (state) {
    case UNI_WIFI_IDLE: return "IDLE";
    case UNI_WIFI_SCANNING: return "SCANNING";
    case UNI_WIFI_SCAN_DONE: return "SCAN_DONE";
    case UNI_WIFI_CONNECTING: return "CONNECTING";
    case UNI_WIFI_CONNECTED: return "CONNECTED";
    case UNI_WIFI_OTA_RUNNING: return "OTA_RUNNING";
    case UNI_WIFI_OTA_SUCCESS: return "OTA_SUCCESS";
    case UNI_WIFI_OTA_NO_UPDATE: return "OTA_NO_UPDATE";
    case UNI_WIFI_ERROR: return "ERROR";
    default: return "?";
    }
}

void set_state(uni_wifi_state_t state)
{
    uni_wifi_state_t prev;
    lock();
    prev = s_state;
    s_state = state;
    unlock();
    if (prev != state) {
        uni_diag_journal_logf('I', "BOOTLOG", "wifi %s->%s",
                              state_code_name(prev), state_code_name(state));
    }
}

/* Strip query/fragment and userinfo before logging an URL. */
void redact_url(const char *in, char *out, size_t len)
{
    if (!out || len == 0) {
        return;
    }
    if (!in) {
        out[0] = '\0';
        return;
    }
    const char *end = in + strlen(in);
    const char *q = strpbrk(in, "?#");
    if (q && q < end) {
        end = q;
    }
    const char *scheme = strstr(in, "://");
    const char *host_start = scheme ? scheme + 3 : in;
    const char *at = nullptr;
    for (const char *p = host_start; p < end && *p != '/'; p++) {
        if (*p == '@') {
            at = p;
        }
    }
    size_t n = 0;
    if (at) {
        const size_t prefix = (size_t)(host_start - in);
        if (prefix < len) {
            memcpy(out, in, prefix);
            n = prefix;
        }
        const char *p = at + 1;
        while (p < end && n + 1 < len) {
            out[n++] = *p++;
        }
    } else {
        while (in < end && n + 1 < len) {
            out[n++] = *in++;
        }
    }
    out[n] = '\0';
}

void set_time_sync_stage(uni_wifi_time_sync_stage_t stage)
{
    lock();
    s_time_sync_stage = stage;
    unlock();
}

void set_ota_progress(int read, int total)
{
    if (read < 0) read = 0;
    if (total < 0) total = 0;
    int percent = total > 0 ? (int)((int64_t)read * 100 / total) : 0;
    if (percent > 100) percent = 100;
    lock();
    s_ota_progress.percent = percent;
    s_ota_progress.bytes_read = read;
    s_ota_progress.bytes_total = total;
    unlock();
}

void reset_ota_progress(void)
{
    lock();
    s_ota_progress = {};
    s_ota_remote_version[0] = '\0';
    unlock();
}

void sntp_sync_notification(struct timeval *tv)
{
    (void)tv;
    s_sntp_sync_done = true;
}

esp_err_t sntp_sync_blocking(uint32_t timeout_ms)
{
    s_sntp_sync_done = false;
    esp_sntp_stop();
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "216.239.35.0");
    esp_sntp_setservername(1, "20.189.79.72");
    esp_sntp_setservername(2, "17.253.66.125");
    esp_sntp_set_time_sync_notification_cb(sntp_sync_notification);
    esp_sntp_set_sync_mode(SNTP_SYNC_MODE_IMMED);
    esp_sntp_init();

    const uint32_t step_ms = 100;
    uint32_t waited_ms = 0;
    while (!s_sntp_sync_done && waited_ms < timeout_ms) {
        vTaskDelay(pdMS_TO_TICKS(step_ms));
        waited_ms += step_ms;
    }

    const bool synced = s_sntp_sync_done;
    esp_sntp_stop();
    return synced ? ESP_OK : ESP_ERR_TIMEOUT;
}

void read_nvs_string(const char *key, char *out, size_t len)
{
    if (!out || len == 0) {
        return;
    }
    out[0] = '\0';
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        return;
    }
    size_t size = len;
    if (nvs_get_str(handle, key, out, &size) != ESP_OK) {
        out[0] = '\0';
    }
    nvs_close(handle);
}

bool load_credentials_slot(int slot, char *ssid, size_t ssid_len,
                           char *password, size_t password_len)
{
    if (slot < 0 || slot >= WIFI_SLOT_COUNT) {
        if (ssid && ssid_len) ssid[0] = '\0';
        if (password && password_len) password[0] = '\0';
        return false;
    }
    read_nvs_string(KEY_SSID_SLOTS[slot], ssid, ssid_len);
    read_nvs_string(KEY_PASSWORD_SLOTS[slot], password, password_len);
    return ssid && ssid[0] != '\0';
}

bool load_legacy_credentials(char *ssid, size_t ssid_len, char *password,
                             size_t password_len)
{
    read_nvs_string(KEY_SSID, ssid, ssid_len);
    read_nvs_string(KEY_PASSWORD, password, password_len);
    return ssid && ssid[0] != '\0';
}

void save_credentials_slot(int slot, const char *ssid, const char *password)
{
    if (slot < 0 || slot >= WIFI_SLOT_COUNT) {
        return;
    }
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        return;
    }
    nvs_set_str(handle, KEY_SSID_SLOTS[slot], ssid ? ssid : "");
    nvs_set_str(handle, KEY_PASSWORD_SLOTS[slot], password ? password : "");
    nvs_commit(handle);
    nvs_close(handle);
}

void migrate_legacy_credentials(void)
{
    char ssid[33] = {};
    char password[65] = {};
    if (!load_legacy_credentials(ssid, sizeof(ssid), password,
                                 sizeof(password))) {
        return;
    }
    char slot_ssid[33] = {};
    char slot_password[65] = {};
    if (!load_credentials_slot(0, slot_ssid, sizeof(slot_ssid), slot_password,
                               sizeof(slot_password))) {
        save_credentials_slot(0, ssid, password);
    }
}

int find_saved_slot(const char *ssid)
{
    if (!ssid || !ssid[0]) {
        return -1;
    }
    for (int i = 0; i < WIFI_SLOT_COUNT; i++) {
        char slot_ssid[33] = {};
        char slot_password[65] = {};
        if (load_credentials_slot(i, slot_ssid, sizeof(slot_ssid),
                                  slot_password, sizeof(slot_password)) &&
            strcmp(slot_ssid, ssid) == 0) {
            return i;
        }
    }
    return -1;
}

int choose_save_slot(const char *ssid)
{
    const int existing = find_saved_slot(ssid);
    if (existing >= 0) {
        return existing;
    }
    lock();
    const int selected = s_selected_slot;
    unlock();
    if (selected >= 0 && selected < WIFI_SLOT_COUNT) {
        char slot_ssid[33] = {};
        char slot_password[65] = {};
        if (!load_credentials_slot(selected, slot_ssid, sizeof(slot_ssid),
                                   slot_password, sizeof(slot_password))) {
            return selected;
        }
    }
    for (int i = 0; i < WIFI_SLOT_COUNT; i++) {
        char slot_ssid[33] = {};
        char slot_password[65] = {};
        if (!load_credentials_slot(i, slot_ssid, sizeof(slot_ssid),
                                   slot_password, sizeof(slot_password))) {
            return i;
        }
    }
    return selected >= 0 && selected < WIFI_SLOT_COUNT ? selected : 0;
}

void clear_ota_success(void)
{
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        return;
    }
    nvs_erase_key(handle, KEY_OTA_SUCCESS);
    nvs_erase_key(handle, KEY_OTA_SERVER_VERSION);
    nvs_commit(handle);
    nvs_close(handle);
}

void save_ota_success(void)
{
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        return;
    }
    nvs_set_u8(handle, KEY_OTA_SUCCESS, 1);
    lock();
    const char *server_version = s_ota_remote_version;
    unlock();
    nvs_set_str(handle, KEY_OTA_SERVER_VERSION, server_version);
    nvs_commit(handle);
    nvs_close(handle);
}

bool read_ota_success(bool erase)
{
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, erase ? NVS_READWRITE : NVS_READONLY,
                 &handle) != ESP_OK) {
        return false;
    }
    uint8_t value = 0;
    const bool found = nvs_get_u8(handle, KEY_OTA_SUCCESS, &value) == ESP_OK &&
                       value != 0;
    if (found && erase) {
        nvs_erase_key(handle, KEY_OTA_SUCCESS);
        nvs_commit(handle);
    }
    nvs_close(handle);
    return found;
}

void normalize_ota_url(char *out, size_t len)
{
    if (out[0] == '\0') {
        return;
    }
    const char *scheme = strstr(out, "://");
    if (scheme && strchr(scheme + 3, '/') == nullptr) {
        const size_t used = strlen(out);
        if (used + strlen(DEFAULT_OTA_PATH) + 1 < len) {
            strlcat(out, DEFAULT_OTA_PATH, len);
        }
    }
}

struct JsonResponse {
    char *buf;
    size_t len;
    size_t cap;
};

esp_err_t json_http_event_handler(esp_http_client_event_t *evt)
{
    if (evt->event_id != HTTP_EVENT_ON_DATA || !evt->data ||
        evt->data_len <= 0) {
        return ESP_OK;
    }
    JsonResponse *resp = static_cast<JsonResponse *>(evt->user_data);
    if (!resp || !resp->buf || resp->cap == 0) {
        return ESP_OK;
    }
    const size_t avail = resp->cap - 1 - resp->len;
    const size_t copy = (size_t)evt->data_len < avail
                            ? (size_t)evt->data_len
                            : avail;
    if (copy > 0) {
        memcpy(resp->buf + resp->len, evt->data, copy);
        resp->len += copy;
        resp->buf[resp->len] = '\0';
    }
    return ESP_OK;
}

bool fetch_channel_ota_url(char *out, size_t len)
{
    uint8_t mac[6] = {};
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
        ESP_LOGW(TAG, "OTA channel: MAC read failed");
        return false;
    }
    char url[192];
    snprintf(url, sizeof(url), "%s?mac=%02x:%02x:%02x:%02x:%02x:%02x",
             CHANNEL_URL, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    char body[1024] = {};
    JsonResponse response = {body, 0, sizeof(body)};

    esp_http_client_config_t http = {};
    http.url = url;
    http.timeout_ms = 15000;
    http.crt_bundle_attach = esp_crt_bundle_attach;
    http.event_handler = json_http_event_handler;
    http.user_data = &response;

    esp_http_client_handle_t client = esp_http_client_init(&http);
    if (!client) {
        return false;
    }
    const esp_err_t err = esp_http_client_perform(client);
    const int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    if (err != ESP_OK || status != 200) {
        ESP_LOGW(TAG, "OTA channel request failed: err=%s status=%d",
                 esp_err_to_name(err), status);
        return false;
    }

    cJSON *root = cJSON_Parse(response.buf);
    if (!root) {
        ESP_LOGW(TAG, "OTA channel JSON parse failed");
        return false;
    }
    const cJSON *custom = cJSON_GetObjectItemCaseSensitive(root, "custom");
    const cJSON *ota_url = nullptr;
    if (custom != nullptr) {
        if (!cJSON_IsObject(custom)) {
            cJSON_Delete(root);
            ESP_LOGW(TAG, "OTA custom channel is not assigned");
            return false;
        }
        ota_url = cJSON_GetObjectItemCaseSensitive(custom, "ota_url");
    } else {
        ota_url = cJSON_GetObjectItemCaseSensitive(root, "ota_url");
    }
    bool ok = false;
    if (cJSON_IsString(ota_url) && ota_url->valuestring &&
        ota_url->valuestring[0] != '\0') {
        const char *value = ota_url->valuestring;
        if (strncmp(value, "https://", 8) == 0 ||
            strncmp(value, "http://", 7) == 0) {
            snprintf(out, len, "%s", value);
            normalize_ota_url(out, len);
            ESP_LOGI(TAG, "OTA channel resolved for %02x:%02x:%02x:%02x:%02x:%02x",
                     mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
            ok = true;
        }
    }
    cJSON_Delete(root);
    return ok;
}

bool resolve_ota_url(uni_wifi_ota_track_t track, char *out, size_t len)
{
    if (track == UNI_WIFI_OTA_TRACK_FACTORY) {
        snprintf(out, len, "%s", DEFAULT_OTA_URL);
        return true;
    }
    return fetch_channel_ota_url(out, len);
}

void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id,
                        void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        lock();
        s_ip[0] = '\0';
        if (s_deiniting) {
            unlock();
            return;
        }
        const bool retry = s_retry < WIFI_MAX_RETRY;
        if (retry) {
            s_retry++;
        }
        unlock();
        if (retry) {
            esp_wifi_connect();
        } else if (s_events) {
            xEventGroupSetBits(s_events, WIFI_FAIL_BIT);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = (const ip_event_got_ip_t *)data;
        char ip[16];
        snprintf(ip, sizeof(ip), IPSTR, IP2STR(&event->ip_info.ip));
        lock();
        s_retry = 0;
        snprintf(s_ip, sizeof(s_ip), "%s", ip);
        unlock();
        if (s_events) {
            xEventGroupSetBits(s_events, WIFI_CONNECTED_BIT);
        }
        ESP_LOGI(TAG, "got IP: %s", ip);
    }
}

void wifi_deinit_impl(void)
{
    if (s_handlers_registered) {
        esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                               s_wifi_handler);
        esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                               s_ip_handler);
        s_handlers_registered = false;
    }
    if (s_wifi_started) {
        esp_wifi_disconnect();
        esp_wifi_stop();
        esp_wifi_deinit();
        s_wifi_started = false;
    }
    if (s_netif) {
        esp_netif_destroy_default_wifi(s_netif);
        s_netif = nullptr;
    }
    lock();
    s_ip[0] = '\0';
    s_retry = 0;
    s_deiniting = false;
    unlock();
}

esp_err_t wifi_ensure_started(void)
{
    if (s_ble_lock) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_wifi_started) {
        return ESP_OK;
    }

    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    if (!s_events) {
        s_events = xEventGroupCreate();
        if (!s_events) {
            return ESP_ERR_NO_MEM;
        }
    }
    err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    s_netif = esp_netif_create_default_wifi_sta();
    if (!s_netif) {
        return ESP_ERR_NO_MEM;
    }

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    init_cfg.static_rx_buf_num = 2;
    init_cfg.dynamic_rx_buf_num = 8;
    init_cfg.dynamic_tx_buf_num = 8;
    init_cfg.rx_mgmt_buf_num = 2;
    init_cfg.mgmt_sbuf_num = 6;
    err = esp_wifi_init(&init_cfg);
    if (err != ESP_OK) {
        wifi_deinit_impl();
        return err;
    }
    s_wifi_started = true;

    err = esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, nullptr,
        &s_wifi_handler);
    if (err == ESP_OK) {
        err = esp_event_handler_instance_register(
            IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, nullptr,
            &s_ip_handler);
    }
    if (err != ESP_OK) {
        wifi_deinit_impl();
        return err;
    }
    s_handlers_registered = true;

    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err == ESP_OK) {
        err = esp_wifi_start();
    }
    if (err != ESP_OK) {
        wifi_deinit_impl();
        return err;
    }
    return ESP_OK;
}

esp_err_t wifi_connect_impl(const char *ssid, const char *password)
{
    esp_err_t err = wifi_ensure_started();
    if (err != ESP_OK) {
        return err;
    }

    xEventGroupClearBits(s_events, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT);
    lock();
    s_retry = 0;
    s_ip[0] = '\0';
    unlock();

    wifi_config_t cfg = {};
    snprintf((char *)cfg.sta.ssid, sizeof(cfg.sta.ssid), "%s", ssid);
    snprintf((char *)cfg.sta.password, sizeof(cfg.sta.password), "%s",
             password);
    cfg.sta.threshold.authmode = WIFI_AUTH_OPEN;

    err = esp_wifi_disconnect();
    if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_INIT &&
        err != ESP_ERR_WIFI_CONN && err != ESP_ERR_WIFI_NOT_CONNECT) {
        return err;
    }
    err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    if (err == ESP_OK) {
        err = esp_wifi_connect();
    }
    if (err != ESP_OK) {
        return err;
    }

    ESP_LOGI(TAG, "connecting to %s", ssid);
    const EventBits_t bits = xEventGroupWaitBits(
        s_events, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT, pdTRUE, pdFALSE,
        pdMS_TO_TICKS(20000));
    if (bits & WIFI_CONNECTED_BIT) {
        lock();
        snprintf(s_ssid, sizeof(s_ssid), "%s", ssid);
        unlock();
        return ESP_OK;
    }
    esp_wifi_disconnect();
    return (bits & WIFI_FAIL_BIT) ? ESP_FAIL : ESP_ERR_TIMEOUT;
}

esp_err_t wifi_connect_saved(void)
{
    lock();
    int slot = s_selected_slot;
    unlock();

    char ssid[33] = {};
    char password[65] = {};
    bool found = load_credentials_slot(slot, ssid, sizeof(ssid), password,
                                       sizeof(password));
    if (!found) {
        for (int i = 0; i < WIFI_SLOT_COUNT; i++) {
            if (load_credentials_slot(i, ssid, sizeof(ssid), password,
                                      sizeof(password))) {
                slot = i;
                found = true;
                break;
            }
        }
    }
    if (!found) {
        return ESP_ERR_NOT_FOUND;
    }

    const esp_err_t err = wifi_connect_impl(ssid, password);
    if (err == ESP_OK) {
        lock();
        s_selected_slot = slot;
        snprintf(s_ssid, sizeof(s_ssid), "%s", ssid);
        unlock();
    }
    return err;
}

esp_err_t wifi_scan_impl(void)
{
    esp_err_t err = wifi_ensure_started();
    if (err != ESP_OK) {
        return err;
    }
    xEventGroupClearBits(s_events, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT);
    esp_wifi_disconnect();

    wifi_scan_config_t scan_cfg = {};
    scan_cfg.show_hidden = true;
    scan_cfg.scan_type = WIFI_SCAN_TYPE_ACTIVE;
    scan_cfg.scan_time.active.min = 100;
    scan_cfg.scan_time.active.max = 300;
    err = esp_wifi_scan_start(&scan_cfg, true);
    if (err != ESP_OK) {
        return err;
    }

    uint16_t count = WIFI_SCAN_MAX_AP;
    wifi_ap_record_t records[WIFI_SCAN_MAX_AP] = {};
    err = esp_wifi_scan_get_ap_records(&count, records);
    if (err != ESP_OK) {
        return err;
    }
    if (count > WIFI_SCAN_MAX_AP) {
        count = WIFI_SCAN_MAX_AP;
    }

    lock();
    s_scan_count = 0;
    for (int i = 0; i < count; i++) {
        const char *ssid = (const char *)records[i].ssid;
        if (!ssid[0]) {
            continue;
        }
        bool duplicate = false;
        for (int j = 0; j < s_scan_count; j++) {
            if (strcmp(s_scan[j].ssid, ssid) == 0) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            continue;
        }
        snprintf(s_scan[s_scan_count].ssid,
                 sizeof(s_scan[s_scan_count].ssid), "%s", ssid);
        s_scan[s_scan_count].rssi = records[i].rssi;
        s_scan_count++;
    }
    const int n = s_scan_count;
    for (int i = 0; i < n - 1; i++) {
        for (int j = i + 1; j < n; j++) {
            if (s_scan[j].rssi > s_scan[i].rssi) {
                const uni_wifi_ap_t tmp = s_scan[i];
                s_scan[i] = s_scan[j];
                s_scan[j] = tmp;
            }
        }
    }
    unlock();
    return ESP_OK;
}

struct ConnectRequest {
    int slot;
    bool check_version;
};

void connect_task(void *arg)
{
    ConnectRequest *req = static_cast<ConnectRequest *>(arg);
    if (!req) {
        lock();
        s_busy = false;
        unlock();
        vTaskDelete(nullptr);
        return;
    }
    const int slot = req->slot;
    const bool check_version = req->check_version;
    free(req);
    char ssid[33] = {};
    char password[65] = {};
    if (!load_credentials_slot(slot, ssid, sizeof(ssid), password,
                               sizeof(password))) {
        set_state(UNI_WIFI_ERROR);
        lock();
        s_busy = false;
        unlock();
        vTaskDelete(nullptr);
        return;
    }

    set_state(UNI_WIFI_CONNECTING);
    const esp_err_t err = wifi_connect_impl(ssid, password);
    if (err == ESP_OK) {
        if (check_version) {
            /* Сначала показываем «подключено», затем в этой же задаче
             * (s_busy остаётся true) проверяем версию на сервере. */
            begin_version_check();
            set_state(UNI_WIFI_CONNECTED);
            run_version_check();
        } else {
            /* Фоновое подключение (отправка логов) не проверяет OTA-версию. */
            set_state(UNI_WIFI_CONNECTED);
        }
    } else {
        reset_version_info();
        set_state(UNI_WIFI_ERROR);
    }
    lock();
    s_busy = false;
    unlock();
    vTaskDelete(nullptr);
}

void scan_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "scan start, free heap=%u internal=%u largest_int=%u largest_dma=%u",
             (unsigned)esp_get_free_heap_size(),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA));
    set_state(UNI_WIFI_SCANNING);
    const esp_err_t err = wifi_scan_impl();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "scan failed: %s", esp_err_to_name(err));
    }
    set_state(err == ESP_OK ? UNI_WIFI_SCAN_DONE : UNI_WIFI_ERROR);
    lock();
    s_busy = false;
    unlock();
    vTaskDelete(nullptr);
}

struct ConnectJob {
    char ssid[33];
    char password[65];
};

void connect_ap_task(void *arg)
{
    ConnectJob *job = static_cast<ConnectJob *>(arg);
    if (!job) {
        vTaskDelete(nullptr);
        return;
    }
    set_state(UNI_WIFI_CONNECTING);
    const esp_err_t err = wifi_connect_impl(job->ssid, job->password);
    if (err == ESP_OK) {
        const int slot = choose_save_slot(job->ssid);
        save_credentials_slot(slot, job->ssid, job->password);
        lock();
        s_selected_slot = slot;
        unlock();
        begin_version_check();
        set_state(UNI_WIFI_CONNECTED);
        run_version_check();
    } else {
        reset_version_info();
        set_state(UNI_WIFI_ERROR);
    }
    lock();
    s_busy = false;
    unlock();
    free(job);
    vTaskDelete(nullptr);
}

enum class OtaOutcome { Success, NoUpdate, Failed };

struct VersionParts {
    unsigned major;
    unsigned minor;
    unsigned patch;
};

bool parse_version(const char *text, VersionParts *out)
{
    if (!text || !out) {
        return false;
    }
    out->major = 0;
    out->minor = 0;
    out->patch = 0;
    unsigned *parts[] = {&out->major, &out->minor, &out->patch};
    const char *p = text;
    for (int i = 0; i < 3; i++) {
        while (*p && (*p < '0' || *p > '9') && *p != '.') {
            p++;
        }
        if (*p < '0' || *p > '9') {
            break;
        }
        unsigned value = 0;
        while (*p >= '0' && *p <= '9') {
            value = value * 10u + (unsigned)(*p - '0');
            p++;
        }
        *parts[i] = value;
        if (*p != '.') {
            break;
        }
        p++;
    }
    return out->major != 0 || out->minor != 0 || out->patch != 0;
}

int compare_versions(const char *a, const char *b)
{
    VersionParts va = {};
    VersionParts vb = {};
    const bool valid_a = parse_version(a, &va);
    const bool valid_b = parse_version(b, &vb);
    if (!valid_a || !valid_b) {
        return 0;
    }
    if (va.major != vb.major) {
        return va.major < vb.major ? -1 : 1;
    }
    if (va.minor != vb.minor) {
        return va.minor < vb.minor ? -1 : 1;
    }
    if (va.patch != vb.patch) {
        return va.patch < vb.patch ? -1 : 1;
    }
    return 0;
}

bool version_is_custom(const char *version)
{
    VersionParts parts = {};
    if (!parse_version(version, &parts)) {
        return false;
    }
    return parts.patch > 0;
}

void reset_version_info(void)
{
    lock();
    s_version_state = UNI_WIFI_VERSION_IDLE;
    s_version_server[0] = '\0';
    unlock();
}

void begin_version_check(void)
{
    lock();
    s_version_state = UNI_WIFI_VERSION_CHECKING;
    s_version_server[0] = '\0';
    unlock();
}

uni_wifi_version_state_t classify_versions(const char *current,
                                           const char *remote)
{
    if (!remote || remote[0] == '\0') {
        return UNI_WIFI_VERSION_ERROR;
    }
    const bool current_custom = version_is_custom(current ? current : "");
    const bool remote_custom = version_is_custom(remote);
    if (current_custom != remote_custom) {
        return UNI_WIFI_VERSION_OTHER_TRACK;
    }
    if (compare_versions(remote, current ? current : "") > 0) {
        return UNI_WIFI_VERSION_UPDATE;
    }
    return UNI_WIFI_VERSION_ACTUAL;
}

void update_version_info_from_remote(const char *current, const char *remote)
{
    if (!remote || remote[0] == '\0') {
        return;
    }
    const uni_wifi_version_state_t result =
        classify_versions(current, remote);
    lock();
    snprintf(s_version_server, sizeof(s_version_server), "%s", remote);
    s_version_state = result;
    unlock();
}

bool fetch_remote_app_desc(const char *url, esp_app_desc_t *out)
{
    if (!url || !out) {
        return false;
    }
    esp_http_client_config_t http = {};
    http.url = url;
    http.timeout_ms = 15000;
    http.crt_bundle_attach = esp_crt_bundle_attach;

    esp_http_client_handle_t client = esp_http_client_init(&http);
    if (!client) {
        return false;
    }
    /* Only the image header + app descriptor are needed; this is NOT OTA. */
    esp_http_client_set_header(client, "Range", "bytes=0-511");
    esp_err_t err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "version check connect failed: %s", esp_err_to_name(err));
        esp_http_client_cleanup(client);
        return false;
    }
    const int64_t content_length = esp_http_client_fetch_headers(client);
    const int status = esp_http_client_get_status_code(client);
    if (content_length < 0 || (status != 200 && status != 206)) {
        ESP_LOGW(TAG, "version check HTTP failed: status=%d len=%lld", status,
                 (long long)content_length);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return false;
    }
    constexpr size_t IMAGE_PREFIX_LEN =
        sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) +
        sizeof(esp_app_desc_t);
    uint8_t buf[IMAGE_PREFIX_LEN] = {};
    size_t got = 0;
    while (got < IMAGE_PREFIX_LEN) {
        const int n = esp_http_client_read_response(
            client, (char *)buf + got, (int)(IMAGE_PREFIX_LEN - got));
        if (n <= 0) {
            break;
        }
        got += (size_t)n;
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (got < IMAGE_PREFIX_LEN) {
        ESP_LOGW(TAG, "version check short header: %u/%u", (unsigned)got,
                 (unsigned)IMAGE_PREFIX_LEN);
        return false;
    }
    esp_image_header_t image = {};
    esp_image_segment_header_t segment = {};
    esp_app_desc_t desc = {};
    memcpy(&image, buf, sizeof(image));
    memcpy(&segment, buf + sizeof(image), sizeof(segment));
    memcpy(&desc, buf + sizeof(image) + sizeof(segment), sizeof(desc));
    (void)segment;
    if (image.magic != ESP_IMAGE_HEADER_MAGIC ||
        desc.magic_word != ESP_APP_DESC_MAGIC_WORD) {
        ESP_LOGW(TAG, "version check invalid image descriptor");
        return false;
    }
    *out = desc;
    return true;
}

/* Читает только заголовок заводской прошивки (без скачивания тела) и
 * сравнивает версию сервера с текущей. Вызывается из задач подключения,
 * пока s_busy == true. */
void run_version_check(void)
{
    begin_version_check();
    const esp_app_desc_t *app = esp_app_get_description();
    const char *current = app ? app->version : "";

    esp_app_desc_t remote = {};
    if (!fetch_remote_app_desc(DEFAULT_OTA_URL, &remote) ||
        remote.version[0] == '\0') {
        ESP_LOGW(TAG, "version check image desc failed");
        uni_diag_journal_logf('W', "BOOTLOG", "ver cur=%s check fail",
                              current);
        lock();
        s_version_state = UNI_WIFI_VERSION_ERROR;
        unlock();
        return;
    }
    update_version_info_from_remote(current, remote.version);
    lock();
    const uni_wifi_version_state_t result = s_version_state;
    unlock();
    ESP_LOGI(TAG, "version check: current=%s server=%s state=%d",
             current, remote.version, (int)result);
    uni_diag_journal_logf('I', "BOOTLOG", "ver cur=%s srv=%s state=%d",
                          current, remote.version, (int)result);
}

OtaOutcome perform_ota(const char *url, uni_wifi_ota_track_t target_track)
{
    esp_http_client_config_t http = {};
    http.url = url;
    http.timeout_ms = 30000;
    http.crt_bundle_attach = esp_crt_bundle_attach;

    esp_https_ota_config_t cfg = {};
    cfg.http_config = &http;

    esp_https_ota_handle_t handle = nullptr;
    esp_err_t err = esp_https_ota_begin(&cfg, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA begin failed: %s", esp_err_to_name(err));
        uni_diag_journal_logf('E', "BOOTLOG", "ota begin fail: %s",
                              esp_err_to_name(err));
        return OtaOutcome::Failed;
    }

    esp_app_desc_t remote = {};
    err = esp_https_ota_get_img_desc(handle, &remote);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA image description failed: %s",
                 esp_err_to_name(err));
        uni_diag_journal_logf('E', "BOOTLOG", "ota image desc fail: %s",
                              esp_err_to_name(err));
        esp_https_ota_abort(handle);
        return OtaOutcome::Failed;
    }
    const esp_app_desc_t *current = esp_app_get_description();
    const char *current_version = current ? current->version : "";
    lock();
    snprintf(s_ota_remote_version, sizeof(s_ota_remote_version), "%s",
             remote.version);
    unlock();
    if (target_track == UNI_WIFI_OTA_TRACK_FACTORY) {
        update_version_info_from_remote(current_version, remote.version);
    }

    const bool target_custom = target_track == UNI_WIFI_OTA_TRACK_CUSTOM;
    const bool remote_custom = version_is_custom(remote.version);
    if (remote_custom != target_custom) {
        ESP_LOGE(TAG, "OTA track mismatch: target=%s remote=%s",
                 target_custom ? "custom" : "factory", remote.version);
        uni_diag_journal_logf('E', "BOOTLOG",
                              "ota track mismatch target=%s remote=%s",
                              target_custom ? "custom" : "factory",
                              remote.version);
        esp_https_ota_abort(handle);
        return OtaOutcome::Failed;
    }
    const bool current_custom = version_is_custom(current_version);
    const bool same_track = current_custom == target_custom;
    const int version_cmp = compare_versions(remote.version, current_version);
    ESP_LOGI(TAG, "OTA versions: target=%s current=%s(%s) remote=%s(%s) compare=%d same_track=%d",
             target_custom ? "custom" : "factory",
             current_version, current_custom ? "custom" : "factory",
             remote.version, remote_custom ? "custom" : "factory",
             version_cmp, same_track ? 1 : 0);
    uni_diag_journal_logf('I', "BOOTLOG",
                          "ota plan target=%s cur=%s srv=%s cmp=%d same=%d",
                          target_custom ? "custom" : "factory",
                          current_version, remote.version, version_cmp,
                          same_track ? 1 : 0);
    if (same_track && version_cmp <= 0) {
        ESP_LOGI(TAG, "OTA skipped: remote version is not newer");
        uni_diag_journal_logf('I', "BOOTLOG",
                              "ota no update cur=%s srv=%s",
                              current_version, remote.version);
        esp_https_ota_abort(handle);
        return OtaOutcome::NoUpdate;
    }
    if (!same_track) {
        ESP_LOGI(TAG, "OTA switching track: %s -> %s",
                 current_custom ? "custom" : "factory",
                 target_custom ? "custom" : "factory");
    }

    int total = esp_https_ota_get_image_size(handle);
    int read = esp_https_ota_get_image_len_read(handle);
    set_ota_progress(read, total);
    int last_logged = -1;

    while (true) {
        err = esp_https_ota_perform(handle);
        read = esp_https_ota_get_image_len_read(handle);
        const int now_total = esp_https_ota_get_image_size(handle);
        if (now_total > 0) {
            total = now_total;
        }
        set_ota_progress(read, total);
        lock();
        const uni_wifi_ota_progress_t progress = s_ota_progress;
        unlock();
        if (progress.percent / 10 != last_logged / 10) {
            last_logged = progress.percent;
            ESP_LOGI(TAG, "OTA progress: %d%% (%d/%d)", progress.percent,
                     progress.bytes_read, progress.bytes_total);
        }
        if (err != ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
            break;
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA perform failed: %s", esp_err_to_name(err));
        uni_diag_journal_logf('E', "BOOTLOG", "ota perform fail: %s",
                              esp_err_to_name(err));
        esp_https_ota_abort(handle);
        return OtaOutcome::Failed;
    }
    set_ota_progress(total > 0 ? total : read, total > 0 ? total : read);
    err = esp_https_ota_finish(handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA finish failed: %s", esp_err_to_name(err));
        uni_diag_journal_logf('E', "BOOTLOG", "ota finish fail: %s",
                              esp_err_to_name(err));
        if (err == ESP_ERR_OTA_VALIDATE_FAILED) {
            /* Flash reads can fail transiently if another task was still
             * writing NVS/otadata while esp_ota_set_boot_partition() mapped
             * and verified the image. Retry validation after a short pause. */
            const esp_partition_t *part =
                esp_ota_get_next_update_partition(nullptr);
            for (int attempt = 0; part && attempt < 3; attempt++) {
                vTaskDelay(pdMS_TO_TICKS(300));
                const esp_err_t boot_err =
                    esp_ota_set_boot_partition(part);
                if (boot_err == ESP_OK) {
                    ESP_LOGW(TAG, "OTA validation retry %d succeeded",
                             attempt + 1);
                    uni_diag_journal_logf('W', "BOOTLOG",
                                          "ota validate retry %d ok next=%s@0x%lx",
                                          attempt + 1, part->label,
                                          (unsigned long)part->address);
                    return OtaOutcome::Success;
                }
                ESP_LOGE(TAG, "OTA validation retry %d failed: %s",
                         attempt + 1, esp_err_to_name(boot_err));
                uni_diag_journal_logf('E', "BOOTLOG",
                                      "ota validate retry %d fail: %s",
                                      attempt + 1,
                                      esp_err_to_name(boot_err));
            }
        }
        return OtaOutcome::Failed;
    }
    const esp_partition_t *boot = esp_ota_get_boot_partition();
    uni_diag_journal_logf('I', "BOOTLOG",
                          "ota finish ok srv=%s boot=%s@0x%lx",
                          remote.version, boot ? boot->label : "?",
                          (unsigned long)(boot ? boot->address : 0));
    return OtaOutcome::Success;
}

void ota_task(void *arg)
{
    const uni_wifi_ota_track_t track =
        (uni_wifi_ota_track_t)(intptr_t)arg;
    lock();
    s_ota_track = track;
    unlock();
    char url[320] = {};
    const bool resolved = resolve_ota_url(track, url, sizeof(url));
    reset_ota_progress();
    reset_version_info();
    clear_ota_success();
    set_state(UNI_WIFI_OTA_RUNNING);
    if (!resolved) {
        ESP_LOGE(TAG, "OTA URL resolve failed for track %s",
                 track == UNI_WIFI_OTA_TRACK_FACTORY ? "factory" : "custom");
        uni_diag_journal_logf('E', "BOOTLOG", "ota url resolve fail track=%s",
                              track == UNI_WIFI_OTA_TRACK_FACTORY ? "factory"
                                                                  : "custom");
        set_state(UNI_WIFI_ERROR);
        wifi_deinit_impl();
        lock();
        s_busy = false;
        unlock();
        vTaskDelete(nullptr);
        return;
    }
    char safe_url[160] = {};
    redact_url(url, safe_url, sizeof(safe_url));
    ESP_LOGI(TAG, "OTA track=%s URL: %s",
             track == UNI_WIFI_OTA_TRACK_FACTORY ? "factory" : "custom",
             safe_url);
    uni_diag_journal_logf('I', "BOOTLOG", "ota start track=%s url=%s",
                          track == UNI_WIFI_OTA_TRACK_FACTORY ? "factory"
                                                              : "custom",
                          safe_url);
    uni_diag_journal_set_stage("main.ota");
    uni_diag_journal_set_nvs_blocked(true);
    const OtaOutcome outcome = perform_ota(url, track);
    uni_diag_journal_set_nvs_blocked(false);
    if (outcome == OtaOutcome::Success) {
        save_ota_success();
        set_state(UNI_WIFI_OTA_SUCCESS);
        lock();
        s_busy = false;
        unlock();
        ESP_LOGI(TAG, "OTA success, rebooting");
        uni_diag_journal_logf('I', "BOOTLOG", "ota success track=%s reboot",
                              track == UNI_WIFI_OTA_TRACK_FACTORY ? "factory"
                                                                  : "custom");
        uni_diag_journal_log_boot("pre-reboot");
        vTaskDelay(pdMS_TO_TICKS(2500));
        esp_restart();
    }
    if (outcome == OtaOutcome::NoUpdate) {
        set_state(UNI_WIFI_OTA_NO_UPDATE);
        lock();
        s_busy = false;
        unlock();
        ESP_LOGI(TAG, "OTA skipped, version is up to date");
        vTaskDelete(nullptr);
        return;
    }
    set_state(UNI_WIFI_ERROR);
    wifi_deinit_impl();
    lock();
    s_busy = false;
    unlock();
    ESP_LOGE(TAG, "OTA failed");
    uni_diag_journal_log('E', "BOOTLOG", "ota failed");
    vTaskDelete(nullptr);
}

esp_err_t start_task_arg(TaskFunction_t task, const char *name, void *arg)
{
    if (!s_lock) {
        return ESP_ERR_INVALID_STATE;
    }
    lock();
    if (s_busy) {
        unlock();
        return ESP_ERR_INVALID_STATE;
    }
    s_busy = true;
    unlock();

    if (xTaskCreatePinnedToCore(task, name, 12288, arg, 3, nullptr, 1) !=
        pdPASS) {
        lock();
        s_busy = false;
        unlock();
        set_state(UNI_WIFI_ERROR);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t start_task(TaskFunction_t task, const char *name)
{
    return start_task_arg(task, name, nullptr);
}

}  // namespace

esp_err_t uni_wifi_init(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) {
            return ESP_ERR_NO_MEM;
        }
    }
    migrate_legacy_credentials();

    if (!s_initialized) {
        char ssid[33] = {};
        char password[65] = {};
        int default_slot = 0;
        if (!load_credentials_slot(0, ssid, sizeof(ssid), password,
                                   sizeof(password))) {
            char second_ssid[33] = {};
            char second_password[65] = {};
            if (load_credentials_slot(1, second_ssid, sizeof(second_ssid),
                                      second_password,
                                      sizeof(second_password))) {
                snprintf(ssid, sizeof(ssid), "%s", second_ssid);
                default_slot = 1;
            }
        }
        lock();
        s_selected_slot = default_slot;
        snprintf(s_ssid, sizeof(s_ssid), "%s", ssid);
        unlock();
        s_initialized = true;
    }
    return ESP_OK;
}

bool uni_wifi_has_credentials(void)
{
    for (int i = 0; i < WIFI_SLOT_COUNT; i++) {
        char ssid[33] = {};
        char password[65] = {};
        if (load_credentials_slot(i, ssid, sizeof(ssid), password,
                                  sizeof(password))) {
            return true;
        }
    }
    return false;
}

bool uni_wifi_get_saved_ssid(int slot, char *out, size_t len)
{
    if (!out || len == 0) {
        return false;
    }
    char password[65] = {};
    return load_credentials_slot(slot, out, len, password, sizeof(password));
}

int uni_wifi_get_selected_slot(void)
{
    lock();
    const int slot = s_selected_slot;
    unlock();
    return slot;
}

void uni_wifi_select_slot(int slot)
{
    if (slot < 0 || slot >= WIFI_SLOT_COUNT) {
        return;
    }
    lock();
    s_selected_slot = slot;
    unlock();
}

void uni_wifi_get_ssid(char *out, size_t len)
{
    if (!out || len == 0) {
        return;
    }
    lock();
    snprintf(out, len, "%s", s_ssid);
    unlock();
}

void uni_wifi_get_status(uni_wifi_state_t *state, char *ssid, size_t ssid_len,
                         char *ip, size_t ip_len)
{
    lock();
    if (state) *state = s_state;
    if (ssid && ssid_len) snprintf(ssid, ssid_len, "%s", s_ssid);
    if (ip && ip_len) snprintf(ip, ip_len, "%s", s_ip);
    unlock();
}

uni_wifi_state_t uni_wifi_get_state(void)
{
    lock();
    const uni_wifi_state_t state = s_state;
    unlock();
    return state;
}

const char *uni_wifi_state_text(uni_wifi_state_t state)
{
    switch (state) {
    case UNI_WIFI_SCANNING: return "ПОИСК СЕТЕЙ";
    case UNI_WIFI_SCAN_DONE: return "ВЫБЕРИТЕ СЕТЬ";
    case UNI_WIFI_CONNECTING: return "ПОДКЛЮЧЕНИЕ";
    case UNI_WIFI_CONNECTED: return "ПОДКЛЮЧЕНО";
    case UNI_WIFI_OTA_RUNNING: return "ОБНОВЛЕНИЕ ПРОШИВКИ";
    case UNI_WIFI_OTA_SUCCESS: return "ОБНОВЛЕНИЕ УСПЕШНО";
    case UNI_WIFI_OTA_NO_UPDATE: return "ПОСЛЕДНЯЯ ВЕРСИЯ";
    case UNI_WIFI_ERROR: return "ОШИБКА ОБНОВЛЕНИЯ";
    case UNI_WIFI_IDLE:
    default: return "ОЖИДАНИЕ";
    }
}

esp_err_t start_connect_slot(bool check_version)
{
    if (s_ble_lock) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_lock) {
        const esp_err_t init_err = uni_wifi_init();
        if (init_err != ESP_OK) {
            return init_err;
        }
    }
    if (uni_wifi_get_state() == UNI_WIFI_CONNECTED) {
        return ESP_OK;
    }
    ConnectRequest *req =
        (ConnectRequest *)calloc(1, sizeof(ConnectRequest));
    if (!req) {
        return ESP_ERR_NO_MEM;
    }
    lock();
    req->slot = s_selected_slot;
    unlock();
    req->check_version = check_version;
    const esp_err_t err =
        start_task_arg(connect_task, "UNI_WIFI_CONN", req);
    if (err != ESP_OK) {
        free(req);
    }
    return err;
}

esp_err_t uni_wifi_connect(void)
{
    return start_connect_slot(true);
}

esp_err_t uni_wifi_connect_background(void)
{
    return start_connect_slot(false);
}

esp_err_t uni_wifi_disconnect(void)
{
    if (!s_lock) {
        return ESP_ERR_INVALID_STATE;
    }
    lock();
    const uni_wifi_state_t state = s_state;
    if (s_busy || s_keepalive > 0 ||
        (state != UNI_WIFI_CONNECTED && state != UNI_WIFI_OTA_NO_UPDATE)) {
        unlock();
        return ESP_ERR_INVALID_STATE;
    }
    s_busy = true;
    unlock();

    wifi_deinit_impl();
    set_state(UNI_WIFI_IDLE);
    reset_version_info();

    lock();
    s_busy = false;
    unlock();
    return ESP_OK;
}

esp_err_t uni_wifi_scan_start(void)
{
    if (s_ble_lock) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_lock) {
        const esp_err_t init_err = uni_wifi_init();
        if (init_err != ESP_OK) {
            return init_err;
        }
    }
    return start_task(scan_task, "UNI_WIFI_SCAN");
}

int uni_wifi_scan_copy(uni_wifi_ap_t *out, int max)
{
    if (!out || max <= 0) {
        return 0;
    }
    lock();
    int count = s_scan_count < max ? s_scan_count : max;
    for (int i = 0; i < count; i++) {
        out[i] = s_scan[i];
    }
    unlock();
    return count;
}

esp_err_t uni_wifi_connect_ap(const char *ssid, const char *password)
{
    if (!ssid || !ssid[0] || !password || !password[0]) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_ble_lock) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_lock) {
        const esp_err_t init_err = uni_wifi_init();
        if (init_err != ESP_OK) {
            return init_err;
        }
    }
    ConnectJob *job = static_cast<ConnectJob *>(malloc(sizeof(ConnectJob)));
    if (!job) {
        return ESP_ERR_NO_MEM;
    }
    memset(job, 0, sizeof(*job));
    snprintf(job->ssid, sizeof(job->ssid), "%s", ssid);
    snprintf(job->password, sizeof(job->password), "%s", password);
    const esp_err_t err = start_task_arg(connect_ap_task, "UNI_WIFI_AP", job);
    if (err != ESP_OK) {
        free(job);
    }
    return err;
}

esp_err_t uni_wifi_start_ota(uni_wifi_ota_track_t track)
{
    if (track != UNI_WIFI_OTA_TRACK_FACTORY &&
        track != UNI_WIFI_OTA_TRACK_CUSTOM) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_ble_lock) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_lock) {
        const esp_err_t init_err = uni_wifi_init();
        if (init_err != ESP_OK) {
            return init_err;
        }
    }
    const uni_wifi_state_t state = uni_wifi_get_state();
    if (state != UNI_WIFI_CONNECTED && state != UNI_WIFI_OTA_NO_UPDATE &&
        state != UNI_WIFI_OTA_SUCCESS) {
        set_state(UNI_WIFI_ERROR);
        return ESP_ERR_INVALID_STATE;
    }
    lock();
    s_ota_track = track;
    unlock();
    return start_task_arg(ota_task, "UNI_WIFI_OTA",
                          (void *)(intptr_t)track);
}

uni_wifi_ota_track_t uni_wifi_get_ota_track(void)
{
    lock();
    const uni_wifi_ota_track_t track = s_ota_track;
    unlock();
    return track;
}

uni_wifi_ota_track_t uni_wifi_get_current_track(void)
{
    const esp_app_desc_t *app = esp_app_get_description();
    if (app && version_is_custom(app->version)) {
        return UNI_WIFI_OTA_TRACK_CUSTOM;
    }
    return UNI_WIFI_OTA_TRACK_FACTORY;
}

esp_err_t uni_wifi_sync_time(uint32_t timeout_ms)
{
    if (s_ble_lock) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_lock) {
        const esp_err_t init_err = uni_wifi_init();
        if (init_err != ESP_OK) {
            return init_err;
        }
    }
    if (timeout_ms == 0) {
        timeout_ms = 15000;
    }

    lock();
    if (s_busy) {
        unlock();
        return ESP_ERR_INVALID_STATE;
    }
    s_busy = true;
    s_time_sync_stage = UNI_WIFI_TIME_SYNC_CONNECTING;
    const uni_wifi_state_t state = s_state;
    const bool has_ip = s_ip[0] != '\0';
    unlock();

    const bool connected =
        has_ip && (state == UNI_WIFI_CONNECTED ||
                   state == UNI_WIFI_OTA_NO_UPDATE ||
                   state == UNI_WIFI_OTA_SUCCESS);
    esp_err_t err = ESP_OK;
    if (!connected) {
        err = wifi_connect_saved();
        if (err == ESP_OK) {
            set_state(UNI_WIFI_CONNECTED);
        }
    }

    if (err == ESP_OK) {
        set_time_sync_stage(UNI_WIFI_TIME_SYNC_SNTP);
        ESP_LOGI(TAG, "SNTP sync start");
        err = sntp_sync_blocking(timeout_ms);
    }

    set_time_sync_stage(err == ESP_OK ? UNI_WIFI_TIME_SYNC_SUCCESS
                                      : UNI_WIFI_TIME_SYNC_ERROR);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "SNTP sync done");
    } else {
        ESP_LOGE(TAG, "SNTP sync failed: %s", esp_err_to_name(err));
    }

    lock();
    s_busy = false;
    unlock();
    return err;
}

uni_wifi_time_sync_stage_t uni_wifi_get_time_sync_stage(void)
{
    lock();
    const uni_wifi_time_sync_stage_t stage = s_time_sync_stage;
    unlock();
    return stage;
}

void uni_wifi_stop(void)
{
    if (!s_lock) {
        return;
    }
    lock();
    if (s_busy || s_keepalive > 0) {
        unlock();
        return;
    }
    unlock();
    wifi_deinit_impl();
    set_state(UNI_WIFI_IDLE);
    reset_version_info();
}

esp_err_t uni_wifi_stop_wait(uint32_t timeout_ms)
{
    if (!s_lock) {
        return ESP_OK;
    }
    uint32_t waited = 0;
    const uint32_t step = 50;
    while (true) {
        lock();
        const bool busy = s_busy || s_keepalive > 0;
        if (!busy) {
            s_busy = true;
            unlock();
            break;
        }
        unlock();
        if (waited >= timeout_ms) {
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(pdMS_TO_TICKS(step));
        waited += step;
    }
    wifi_deinit_impl();
    set_state(UNI_WIFI_IDLE);
    lock();
    s_busy = false;
    unlock();
    return ESP_OK;
}

bool uni_wifi_is_active(void)
{
    if (!s_lock) {
        return false;
    }
    lock();
    const bool active = s_wifi_started || s_netif != nullptr || s_busy;
    unlock();
    return active;
}

void uni_wifi_set_ble_lock(bool locked)
{
    if (s_lock) {
        lock();
        s_ble_lock = locked;
        unlock();
    } else {
        s_ble_lock = locked;
    }
}

bool uni_wifi_is_ble_locked(void)
{
    return s_ble_lock;
}

void uni_wifi_get_ota_progress(uni_wifi_ota_progress_t *out)
{
    if (!out) {
        return;
    }
    lock();
    *out = s_ota_progress;
    unlock();
}

bool uni_wifi_has_ota_success(void)
{
    return read_ota_success(false);
}

bool uni_wifi_consume_ota_success(void)
{
    return read_ota_success(true);
}

void uni_wifi_get_ota_versions(char *current, size_t current_len,
                               char *remote, size_t remote_len)
{
    const esp_app_desc_t *app = esp_app_get_description();
    char stored_remote[32] = {};
    lock();
    snprintf(stored_remote, sizeof(stored_remote), "%s", s_ota_remote_version);
    unlock();
    if (stored_remote[0] == '\0') {
        read_nvs_string(KEY_OTA_SERVER_VERSION, stored_remote,
                        sizeof(stored_remote));
    }
    if (current && current_len) {
        snprintf(current, current_len, "%s", app ? app->version : "");
    }
    if (remote && remote_len) {
        snprintf(remote, remote_len, "%s", stored_remote);
    }
}

uni_wifi_version_state_t uni_wifi_get_version_state(void)
{
    lock();
    const uni_wifi_version_state_t state = s_version_state;
    unlock();
    return state;
}

void uni_wifi_get_version_info(char *current, size_t current_len,
                               char *server, size_t server_len)
{
    const esp_app_desc_t *app = esp_app_get_description();
    char stored_server[32] = {};
    lock();
    snprintf(stored_server, sizeof(stored_server), "%s", s_version_server);
    unlock();
    if (current && current_len) {
        snprintf(current, current_len, "%s", app ? app->version : "");
    }
    if (server && server_len) {
        snprintf(server, server_len, "%s", stored_server);
    }
}

bool uni_wifi_is_busy(void)
{
    lock();
    const bool busy = s_busy;
    unlock();
    return busy;
}

void uni_wifi_keepalive_acquire(void)
{
    lock();
    s_keepalive++;
    unlock();
}

void uni_wifi_keepalive_release(void)
{
    lock();
    if (s_keepalive > 0) {
        s_keepalive--;
    }
    unlock();
}

int uni_wifi_keepalive_count(void)
{
    lock();
    const int count = s_keepalive;
    unlock();
    return count;
}

bool uni_wifi_is_connected(void)
{
    lock();
    const uni_wifi_state_t state = s_state;
    const bool has_ip = s_ip[0] != '\0';
    unlock();
    return has_ip && (state == UNI_WIFI_CONNECTED ||
                      state == UNI_WIFI_OTA_NO_UPDATE ||
                      state == UNI_WIFI_OTA_SUCCESS);
}
