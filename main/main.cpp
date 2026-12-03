#include "esp_log.h"

#include "uni_ui.h"

static const char *MAIN_TAG = "MAIN";

extern "C" void app_main(void)
{
    esp_log_level_set("*", ESP_LOG_INFO);

    if (!uni_ui_begin()) {
        ESP_LOGE(MAIN_TAG, "uni_ui_begin failed");
    }
}
