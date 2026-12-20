#include "esp_log.h"
#include "esp_ota_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "uni_agent_log.h"
#include "uni_recovery.h"
#include "uni_ui.h"

static const char *MAIN_TAG = "MAIN";

static void ota_validate_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(10000));
    const esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
    if (err == ESP_OK) {
        ESP_LOGI(MAIN_TAG, "OTA image confirmed");
    } else {
        ESP_LOGW(MAIN_TAG, "OTA confirm failed: %s", esp_err_to_name(err));
    }
    vTaskDelete(nullptr);
}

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
    uni_recovery_health_init();
    uni_agent_log_init();

    if (!uni_ui_begin()) {
        ESP_LOGE(MAIN_TAG, "uni_ui_begin failed");
        if (uni_recovery_available() &&
            uni_recovery_reboot() == ESP_OK) {
            return;
        }
        esp_ota_mark_app_invalid_rollback_and_reboot();
        return;
    }
    xTaskCreate(ota_validate_task, "ota_valid", 3072, nullptr, 3, nullptr);
}
