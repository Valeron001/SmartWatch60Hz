#include "esp_log.h"
#include "esp_ota_ops.h"

#include <string.h>
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "uni_agent_log.h"
#include "uni_diag_journal.h"
#include "uni_recovery.h"
#include "uni_ui.h"

static const char *MAIN_TAG = "MAIN";

namespace {

const char *ota_state_name(const esp_partition_t *part)
{
    if (!part) {
        return "none";
    }
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    if (esp_ota_get_state_partition(part, &state) != ESP_OK) {
        return "n/a";
    }
    switch (state) {
    case ESP_OTA_IMG_NEW: return "NEW";
    case ESP_OTA_IMG_PENDING_VERIFY: return "PENDING";
    case ESP_OTA_IMG_VALID: return "VALID";
    case ESP_OTA_IMG_INVALID: return "INVALID";
    case ESP_OTA_IMG_ABORTED: return "ABORTED";
    case ESP_OTA_IMG_UNDEFINED:
    default:
        return "UNDEF";
    }
}

bool ota_image_is_valid(const esp_partition_t *part)
{
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    return part &&
           esp_ota_get_state_partition(part, &state) == ESP_OK &&
           state == ESP_OTA_IMG_VALID;
}

bool confirm_ota_image(const char *phase, int max_attempts)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    const char *run_label = running ? running->label : "?";
    for (int attempt = 1; attempt <= max_attempts; attempt++) {
        if (ota_image_is_valid(running)) {
            ESP_LOGI(MAIN_TAG, "OTA image valid (%s)", run_label);
            uni_diag_journal_logf('I', "BOOTLOG",
                                  "confirm ok %s run=%s state=VALID attempt=%d",
                                  phase, run_label, attempt);
            uni_diag_journal_set_stage("main.confirmed");
            return true;
        }
        const char *before = ota_state_name(running);
        const esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
        const char *after = ota_state_name(running);
        if (err == ESP_OK) {
            const bool state_known = strcmp(after, "n/a") != 0;
            if (!state_known || strcmp(after, "VALID") == 0) {
                ESP_LOGI(MAIN_TAG, "OTA image confirmed (%s) state=%s",
                         run_label, after);
                uni_diag_journal_logf('I', "BOOTLOG",
                                      "confirm ok %s run=%s before=%s after=%s attempt=%d",
                                      phase, run_label, before, after, attempt);
                uni_diag_journal_set_stage("main.confirmed");
                return true;
            }
            /* The write succeeded but state did not become VALID; try again
             * rather than trusting a single call. */
            ESP_LOGW(MAIN_TAG, "OTA confirm state still %s (attempt %d)",
                     after, attempt);
            uni_diag_journal_logf('W', "BOOTLOG",
                                  "confirm write ok but state=%s %s run=%s attempt=%d",
                                  after, phase, run_label, attempt);
        } else {
            ESP_LOGW(MAIN_TAG, "OTA confirm failed (attempt %d): %s",
                     attempt, esp_err_to_name(err));
            uni_diag_journal_logf('W', "BOOTLOG",
                                  "confirm err %s run=%s err=%s before=%s after=%s attempt=%d",
                                  phase, run_label, esp_err_to_name(err),
                                  before, after, attempt);
        }
        if (attempt < max_attempts) {
            vTaskDelay(pdMS_TO_TICKS(2000));
        }
    }
    const char *final_state = ota_state_name(running);
    ESP_LOGE(MAIN_TAG, "OTA confirm failed permanently (%s) state=%s",
             run_label, final_state);
    uni_diag_journal_logf('E', "BOOTLOG",
                          "confirm FAILED %s run=%s state=%s",
                          phase, run_label, final_state);
    return false;
}

void ota_validate_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(10000));
    confirm_ota_image("delayed", 5);
    vTaskDelete(nullptr);
}

}  // namespace

extern "C" void app_main(void)
{
    esp_log_level_set("*", ESP_LOG_INFO);
    esp_log_level_set("gpio", ESP_LOG_WARN);
    esp_log_level_set("sdmmc_sd", ESP_LOG_NONE);
    esp_log_level_set("sdmmc_common", ESP_LOG_NONE);
    esp_log_level_set("sdmmc_init", ESP_LOG_NONE);
    esp_log_level_set("sdmmc_cmd", ESP_LOG_NONE);
    esp_log_level_set("sdspi_host", ESP_LOG_NONE);
    esp_log_level_set("sdspi_transaction", ESP_LOG_NONE);
    esp_log_level_set("vfs_fat_sdmmc", ESP_LOG_NONE);

    (void)uni_diag_journal_init();
    uni_diag_journal_set_stage("main.bootlog");
    uni_diag_journal_log_boot("main");

    uni_recovery_health_init();
    uni_diag_journal_set_stage("main.health");

    uni_agent_log_init();
    uni_diag_journal_start_heartbeat();
    uni_diag_journal_set_stage("main.ui_begin");

    if (!uni_ui_begin()) {
        ESP_LOGE(MAIN_TAG, "uni_ui_begin failed");
        uni_diag_journal_log('E', "BOOTLOG", "ui_begin failed");
        if (uni_recovery_available() &&
            uni_recovery_reboot() == ESP_OK) {
            return;
        }
        uni_diag_journal_log('E', "BOOTLOG",
                             "ui_begin failed, rollback invalid image");
        vTaskDelay(pdMS_TO_TICKS(100));
        esp_ota_mark_app_invalid_rollback_and_reboot();
        return;
    }
    uni_diag_journal_set_stage("main.ui_ready");

    bool task_created = false;
    for (int attempt = 1; attempt <= 3 && !task_created; attempt++) {
        if (xTaskCreate(ota_validate_task, "ota_valid", 3072, nullptr, 3,
                        nullptr) == pdPASS) {
            task_created = true;
        } else {
            ESP_LOGW(MAIN_TAG, "ota_valid task create failed attempt=%d",
                     attempt);
            uni_diag_journal_logf('W', "BOOTLOG",
                                  "confirm task create failed attempt=%d",
                                  attempt);
            vTaskDelay(pdMS_TO_TICKS(500));
        }
    }
    if (!task_created) {
        /* Last resort: confirm from app_main itself after the usual delay. */
        vTaskDelay(pdMS_TO_TICKS(10000));
        confirm_ota_image("inline", 5);
    }
}
