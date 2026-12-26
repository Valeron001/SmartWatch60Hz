#include <stdio.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "recovery_ui.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "uni_diag_journal.h"

namespace {

constexpr const char *TAG = "RECOVERY";
constexpr const char *NVS_NAMESPACE = "settings";
constexpr const char *KEY_RECOVERY_URL = "recovery_url";
constexpr const char *DEFAULT_OTA_URL =
    "https://otattcounter.ru/smartWatch_60hz.bin";

constexpr int WIFI_SLOT_COUNT = 2;
constexpr const char *KEY_SSID = "wifi_ssid";
constexpr const char *KEY_PASSWORD = "wifi_pass";
constexpr const char *KEY_SSID_SLOTS[WIFI_SLOT_COUNT] = {
    "wifi_ssid_1", "wifi_ssid_2"};
constexpr const char *KEY_PASSWORD_SLOTS[WIFI_SLOT_COUNT] = {
    "wifi_pass_1", "wifi_pass_2"};

constexpr EventBits_t WIFI_CONNECTED_BIT = BIT0;
constexpr EventBits_t WIFI_FAIL_BIT = BIT1;
constexpr uint32_t CONNECT_TIMEOUT_MS = 20000;
constexpr uint32_t RETRY_DELAY_MS = 5000;

EventGroupHandle_t s_events;
esp_netif_t *s_netif;
bool s_wifi_started;
char s_ip[16];

struct Credentials {
    char ssid[33];
    char password[65];
};

/* Redact URL query/fragment and userinfo before writing it to the journal. */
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
        /* keep scheme, skip userinfo */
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

void ensure_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
        err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS init failed (%s), erasing", esp_err_to_name(err));
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS init failed: %s", esp_err_to_name(err));
    }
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

void copy_nvs_string(const char *key, char *out, size_t len)
{
    read_nvs_string(key, out, len);
}

bool load_credentials_slot(int slot, Credentials *out)
{
    if (!out || slot < 0 || slot >= WIFI_SLOT_COUNT) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    read_nvs_string(KEY_SSID_SLOTS[slot], out->ssid, sizeof(out->ssid));
    read_nvs_string(KEY_PASSWORD_SLOTS[slot], out->password,
                    sizeof(out->password));
    return out->ssid[0] != '\0';
}

int collect_credentials(Credentials *out, int max)
{
    int count = 0;
    for (int i = 0; i < WIFI_SLOT_COUNT && count < max; i++) {
        Credentials cred = {};
        if (!load_credentials_slot(i, &cred)) {
            continue;
        }
        bool duplicate = false;
        for (int j = 0; j < count; j++) {
            if (strcmp(out[j].ssid, cred.ssid) == 0) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) {
            out[count++] = cred;
        }
    }
    if (count < max) {
        Credentials legacy = {};
        read_nvs_string(KEY_SSID, legacy.ssid, sizeof(legacy.ssid));
        read_nvs_string(KEY_PASSWORD, legacy.password, sizeof(legacy.password));
        if (legacy.ssid[0] != '\0') {
            bool duplicate = false;
            for (int j = 0; j < count; j++) {
                if (strcmp(out[j].ssid, legacy.ssid) == 0) {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate) {
                out[count++] = legacy;
            }
        }
    }
    return count;
}

void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id,
                        void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_events) {
            xEventGroupSetBits(s_events, WIFI_FAIL_BIT);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event =
            static_cast<const ip_event_got_ip_t *>(data);
        if (event && s_events) {
            snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&event->ip_info.ip));
            xEventGroupSetBits(s_events, WIFI_CONNECTED_BIT);
            ESP_LOGI(TAG, "got IP: " IPSTR, IP2STR(&event->ip_info.ip));
        }
    }
}

esp_err_t wifi_init(void)
{
    if (s_wifi_started) {
        return ESP_OK;
    }
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    if (!s_events) {
        s_events = xEventGroupCreate();
        if (!s_events) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (!s_netif) {
        s_netif = esp_netif_create_default_wifi_sta();
        if (!s_netif) {
            return ESP_ERR_NO_MEM;
        }
    }

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    init_cfg.static_rx_buf_num = 2;
    init_cfg.dynamic_rx_buf_num = 8;
    init_cfg.dynamic_tx_buf_num = 8;
    init_cfg.rx_mgmt_buf_num = 2;
    init_cfg.mgmt_sbuf_num = 6;
    err = esp_wifi_init(&init_cfg);
    if (err != ESP_OK) {
        return err;
    }
    s_wifi_started = true;

    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err == ESP_OK) {
        err = esp_event_handler_instance_register(
            WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, nullptr, nullptr);
    }
    if (err == ESP_OK) {
        err = esp_event_handler_instance_register(
            IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, nullptr,
            nullptr);
    }
    if (err == ESP_OK) {
        err = esp_wifi_set_mode(WIFI_MODE_STA);
    }
    if (err == ESP_OK) {
        err = esp_wifi_start();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi init failed: %s", esp_err_to_name(err));
        uni_diag_journal_logf('E', "RECOVERY", "wifi init failed: %s",
                              esp_err_to_name(err));
        esp_wifi_deinit();
        s_wifi_started = false;
    }
    return err;
}

bool wifi_connect(const Credentials &cred)
{
    if (wifi_init() != ESP_OK) {
        return false;
    }
    uni_diag_journal_logf('I', "RECOVERY", "wifi try ssid=%s", cred.ssid);

    wifi_config_t cfg = {};
    strlcpy((char *)cfg.sta.ssid, cred.ssid, sizeof(cfg.sta.ssid));
    strlcpy((char *)cfg.sta.password, cred.password,
            sizeof(cfg.sta.password));
    cfg.sta.threshold.authmode = WIFI_AUTH_OPEN;

    esp_err_t err = esp_wifi_disconnect();
    if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_INIT &&
        err != ESP_ERR_WIFI_NOT_CONNECT) {
        ESP_LOGW(TAG, "wifi_disconnect: %s", esp_err_to_name(err));
    }
    xEventGroupClearBits(s_events, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT);
    err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    if (err == ESP_OK) {
        err = esp_wifi_connect();
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "connect to %s failed: %s", cred.ssid,
                 esp_err_to_name(err));
        uni_diag_journal_logf('W', "RECOVERY", "wifi connect start fail ssid=%s: %s",
                              cred.ssid, esp_err_to_name(err));
        return false;
    }
    ESP_LOGI(TAG, "connecting to %s", cred.ssid);
    const EventBits_t bits = xEventGroupWaitBits(
        s_events, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT, pdTRUE, pdFALSE,
        pdMS_TO_TICKS(CONNECT_TIMEOUT_MS));
    if (bits & WIFI_CONNECTED_BIT) {
        uni_diag_journal_logf('I', "RECOVERY", "wifi ok ssid=%s ip=%s",
                              cred.ssid, s_ip);
        return true;
    }
    ESP_LOGW(TAG, "connect to %s timeout/fail", cred.ssid);
    uni_diag_journal_logf('W', "RECOVERY", "wifi fail ssid=%s", cred.ssid);
    esp_wifi_disconnect();
    return false;
}

bool connect_any_saved(void)
{
    Credentials list[WIFI_SLOT_COUNT + 1] = {};
    const int count = collect_credentials(list, WIFI_SLOT_COUNT + 1);
    if (count == 0) {
        ESP_LOGE(TAG, "no saved Wi-Fi credentials");
        uni_diag_journal_log('E', "RECOVERY", "no saved wifi credentials");
        return false;
    }
    for (int i = 0; i < count; i++) {
        if (wifi_connect(list[i])) {
            return true;
        }
    }
    return false;
}

void load_ota_url(char *out, size_t len)
{
    out[0] = '\0';
    copy_nvs_string(KEY_RECOVERY_URL, out, len);
    if (out[0] == '\0') {
        snprintf(out, len, "%s", DEFAULT_OTA_URL);
    }
}

bool download_and_apply_main(void)
{
    char url[256] = {};
    load_ota_url(url, sizeof(url));
    char safe_url[160] = {};
    redact_url(url, safe_url, sizeof(safe_url));
    ESP_LOGI(TAG, "downloading main firmware: %s", url);
    uni_diag_journal_logf('I', "RECOVERY", "ota start url=%s", safe_url);
    uni_diag_journal_set_stage("rec.ota_begin");
    recovery_ui_render("ВОССТАНОВЛЕНИЕ", "ЗАГРУЗКА ПРОШИВКИ",
                       "ПОДГОТОВКА", 0);

    esp_http_client_config_t http = {};
    http.url = url;
    http.timeout_ms = 30000;
    http.crt_bundle_attach = esp_crt_bundle_attach;
    http.keep_alive_enable = false;

    esp_https_ota_config_t cfg = {};
    cfg.http_config = &http;

    esp_https_ota_handle_t handle = nullptr;
    esp_err_t err = esp_https_ota_begin(&cfg, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA begin failed: %s", esp_err_to_name(err));
        uni_diag_journal_logf('E', "RECOVERY", "ota begin fail: %s",
                              esp_err_to_name(err));
        recovery_ui_render("ВОССТАНОВЛЕНИЕ", "ОШИБКА", "ПОВТОР", -1);
        return false;
    }

    esp_app_desc_t remote = {};
    char version_detail[64] = "ЗАГРУЗКА";
    err = esp_https_ota_get_img_desc(handle, &remote);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "remote version: %s", remote.version);
        uni_diag_journal_logf('I', "RECOVERY", "ota remote fw=%s",
                              remote.version);
        snprintf(version_detail, sizeof(version_detail), "ВЕРСИЯ %s",
                 remote.version);
    } else {
        ESP_LOGW(TAG, "remote image description unavailable: %s",
                 esp_err_to_name(err));
        uni_diag_journal_logf('W', "RECOVERY", "ota remote desc fail: %s",
                              esp_err_to_name(err));
    }
    recovery_ui_render("ВОССТАНОВЛЕНИЕ", "ЗАГРУЗКА ПРОШИВКИ",
                       version_detail, 0);

    int last_percent = -1;
    int ui_percent = -1;
    int64_t last_ui_us = 0;
    while (true) {
        err = esp_https_ota_perform(handle);
        const int read = esp_https_ota_get_image_len_read(handle);
        const int total = esp_https_ota_get_image_size(handle);
        if (total > 0) {
            const int percent = (int)((int64_t)read * 100 / total);
            if (percent >= last_percent + 10) {
                last_percent = percent;
                ESP_LOGI(TAG, "OTA progress: %d%% (%d/%d)", percent, read,
                         total);
            }
            const int64_t now_us = esp_timer_get_time();
            if (percent != ui_percent &&
                (percent >= 100 || last_ui_us == 0 ||
                 now_us - last_ui_us >= 500000)) {
                ui_percent = percent;
                last_ui_us = now_us;
                recovery_ui_render("ВОССТАНОВЛЕНИЕ", "ЗАГРУЗКА ПРОШИВКИ",
                                   version_detail, percent);
            }
        }
        if (err != ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
            break;
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA download failed: %s", esp_err_to_name(err));
        uni_diag_journal_logf('E', "RECOVERY", "ota download fail: %s",
                              esp_err_to_name(err));
        esp_https_ota_abort(handle);
        recovery_ui_render("ВОССТАНОВЛЕНИЕ", "ОШИБКА ЗАГРУЗКИ",
                           "ПОВТОР", -1);
        return false;
    }

    recovery_ui_render("ВОССТАНОВЛЕНИЕ", "УСТАНОВКА", version_detail, 100);
    err = esp_https_ota_finish(handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA finish failed: %s", esp_err_to_name(err));
        uni_diag_journal_logf('E', "RECOVERY", "ota finish fail: %s",
                              esp_err_to_name(err));
        recovery_ui_render("ВОССТАНОВЛЕНИЕ", "ОШИБКА УСТАНОВКИ",
                           "ПОВТОР", -1);
        return false;
    }
    ESP_LOGI(TAG, "main firmware installed, rebooting");
    uni_diag_journal_logf('I', "RECOVERY", "ota finish ok remote=%s reboot",
                          remote.version);
    uni_diag_journal_set_stage("rec.ota_done");
    uni_diag_journal_log_boot("recovery");
    recovery_ui_render("ВОССТАНОВЛЕНИЕ", "ГОТОВО", "ПЕРЕЗАГРУЗКА", 100);
    vTaskDelay(pdMS_TO_TICKS(900));
    esp_restart();
    return true;
}

}  // namespace

extern "C" void app_main(void)
{
    esp_log_level_set("*", ESP_LOG_INFO);
    ensure_nvs();
    (void)uni_diag_journal_init();
    uni_diag_journal_set_stage("rec.boot");
    uni_diag_journal_log_boot("recovery");
    ESP_LOGW(TAG, "recovery firmware started, fw=%s",
             esp_app_get_description()->version);
    recovery_ui_init();
    recovery_ui_render("ВОССТАНОВЛЕНИЕ", "ПОДГОТОВКА", "ЗАПУСК", -1);

    uint32_t attempt = 0;
    while (true) {
        attempt++;
        ESP_LOGI(TAG, "recovery attempt %lu", (unsigned long)attempt);
        uni_diag_journal_logf('I', "RECOVERY", "attempt %lu",
                              (unsigned long)attempt);
        recovery_ui_render("ВОССТАНОВЛЕНИЕ", "ПОДКЛЮЧЕНИЕ WI-FI", "",
                           -1);
        if (connect_any_saved()) {
            recovery_ui_render("ВОССТАНОВЛЕНИЕ", "WI-FI ПОДКЛЮЧЕН", s_ip,
                               -1);
            if (download_and_apply_main()) {
                continue;
            }
            uni_diag_journal_log('W', "RECOVERY", "ota failed, retry in 5s");
        } else {
            uni_diag_journal_log('W', "RECOVERY", "no wifi, retry in 5s");
            recovery_ui_render("ВОССТАНОВЛЕНИЕ", "НЕТ WI-FI",
                               "ПОВТОР ЧЕРЕЗ 5 С", -1);
        }
        vTaskDelay(pdMS_TO_TICKS(RETRY_DELAY_MS));
    }
}
