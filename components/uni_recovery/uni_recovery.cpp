#include "uni_recovery.h"

#include <stdint.h>

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "uni_diag_journal.h"
#include "uni_wifi.h"

namespace {

constexpr const char *TAG = "UNI_RECOVERY";
constexpr const char *NVS_NAMESPACE = "uni_health";
constexpr const char *NVS_KEY_BAD = "bad";
constexpr uint8_t BAD_BOOT_THRESHOLD = 2;
constexpr uint32_t HEALTHY_DELAY_MS = 60000;

const esp_partition_t *find_recovery_partition(void)
{
    return esp_partition_find_first(ESP_PARTITION_TYPE_APP,
                                    ESP_PARTITION_SUBTYPE_APP_FACTORY, nullptr);
}

bool ensure_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
        err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS init failed (%s), erasing", esp_err_to_name(err));
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    return err == ESP_OK;
}

uint8_t read_bad_boots(void)
{
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        return 0;
    }
    uint8_t bad = 0;
    if (nvs_get_u8(handle, NVS_KEY_BAD, &bad) != ESP_OK) {
        bad = 0;
    }
    nvs_close(handle);
    return bad;
}

bool write_bad_boots(uint8_t bad)
{
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        return false;
    }
    bool ok = false;
    if (nvs_set_u8(handle, NVS_KEY_BAD, bad) == ESP_OK) {
        ok = nvs_commit(handle) == ESP_OK;
    }
    nvs_close(handle);
    return ok;
}

bool is_abnormal_reset(esp_reset_reason_t reason)
{
    switch (reason) {
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
        return true;
    default:
        return false;
    }
}

const char *reset_reason_name(esp_reset_reason_t reason)
{
    switch (reason) {
    case ESP_RST_POWERON: return "POWERON";
    case ESP_RST_SW: return "SW";
    case ESP_RST_PANIC: return "PANIC";
    case ESP_RST_INT_WDT: return "INT_WDT";
    case ESP_RST_TASK_WDT: return "TASK_WDT";
    case ESP_RST_WDT: return "WDT";
    case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";
    case ESP_RST_BROWNOUT: return "BROWNOUT";
    case ESP_RST_SDIO: return "SDIO";
    case ESP_RST_EXT: return "EXT";
    default: return "UNKNOWN";
    }
}

void health_clear_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(HEALTHY_DELAY_MS));
    while (uni_wifi_is_busy() ||
           uni_wifi_get_state() == UNI_WIFI_OTA_RUNNING) {
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    if (read_bad_boots() != 0) {
        const uint8_t old = read_bad_boots();
        const bool ok = write_bad_boots(0);
        ESP_LOGI(TAG, "health counter cleared after stable boot");
        uni_diag_journal_logf(ok ? 'I' : 'W', "HEALTH",
                              "clear after 60s bad %u->0 ok=%d",
                              (unsigned)old, ok ? 1 : 0);
    }
    vTaskDelete(nullptr);
}

}  // namespace

bool uni_recovery_available(void)
{
    const esp_partition_t *part = find_recovery_partition();
    if (!part) {
        return false;
    }
    esp_app_desc_t desc = {};
    return esp_ota_get_partition_description(part, &desc) == ESP_OK;
}

esp_err_t uni_recovery_reboot(void)
{
    const esp_partition_t *part = find_recovery_partition();
    if (!part) {
        ESP_LOGE(TAG, "recovery partition not found");
        return ESP_ERR_NOT_FOUND;
    }
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (running && running->address == part->address) {
        return ESP_ERR_INVALID_STATE;
    }
    uni_diag_journal_logf('W', "HEALTH", "recovery reboot request from=%s",
                          running ? running->label : "?");
    esp_err_t err = esp_ota_set_boot_partition(part);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "set recovery boot failed: %s", esp_err_to_name(err));
        uni_diag_journal_logf('E', "HEALTH",
                              "set recovery boot failed: %s",
                              esp_err_to_name(err));
        return err;
    }
    ESP_LOGW(TAG, "rebooting into factory recovery");
    uni_diag_journal_log_boot("pre-recovery");
    uni_diag_journal_log('W', "HEALTH", "reboot into factory recovery");
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
    return ESP_OK;
}

void uni_recovery_health_init(void)
{
    if (!ensure_nvs()) {
        ESP_LOGW(TAG, "health NVS unavailable");
        uni_diag_journal_log('W', "HEALTH", "health NVS unavailable");
        return;
    }
    const esp_reset_reason_t reason = esp_reset_reason();
    const uint8_t bad_before = read_bad_boots();
    ESP_LOGI(TAG, "reset reason=%s bad=%u", reset_reason_name(reason),
             (unsigned)bad_before);
    uni_diag_journal_logf('I', "HEALTH",
                          "init reset=%s bad=%u abnormal=%d",
                          reset_reason_name(reason), (unsigned)bad_before,
                          is_abnormal_reset(reason) ? 1 : 0);

    if (is_abnormal_reset(reason)) {
        uint8_t bad = bad_before;
        if (bad < UINT8_MAX) {
            bad++;
        }
        if (bad >= BAD_BOOT_THRESHOLD && uni_recovery_available()) {
            ESP_LOGW(TAG, "abnormal boot count=%u, entering factory recovery",
                     (unsigned)bad);
            uni_diag_journal_logf('W', "HEALTH",
                                  "threshold bad=%u/%u entering recovery",
                                  (unsigned)bad,
                                  (unsigned)BAD_BOOT_THRESHOLD);
            const bool cleared = write_bad_boots(0);
            uni_diag_journal_logf(cleared ? 'I' : 'W', "HEALTH",
                                  "threshold reset bad->0 ok=%d",
                                  cleared ? 1 : 0);
            if (uni_recovery_reboot() == ESP_OK) {
                return;
            }
            ESP_LOGE(TAG, "failed to enter recovery");
            uni_diag_journal_log('E', "HEALTH",
                                 "failed to enter recovery");
        } else {
            const bool ok = write_bad_boots(bad);
            uni_diag_journal_logf(ok ? 'I' : 'W', "HEALTH",
                                  "abnormal increment bad %u->%u stored=%d",
                                  (unsigned)bad_before, (unsigned)bad,
                                  ok ? 1 : 0);
        }
    }

    if (xTaskCreate(health_clear_task, "uni_health", 2048, nullptr, 1,
                    nullptr) != pdPASS) {
        uni_diag_journal_log('W', "HEALTH",
                             "health clear task create failed");
    }
}
