#include "uni_radio.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "uni_agent_log.h"
#include "uni_wifi.h"

namespace {

constexpr const char *TAG = "UNI_RADIO";

SemaphoreHandle_t s_mutex = nullptr;
int s_ble_refcount = 0;
bool s_force_active = false;
void (*s_release_cb)(void) = nullptr;

bool ensure_mutex()
{
    if (!s_mutex) {
        s_mutex = xSemaphoreCreateMutex();
    }
    return s_mutex != nullptr;
}

}  // namespace

bool uni_radio_acquire_ble(uint32_t timeout_ms, void (*release_cb)(void))
{
    if (!ensure_mutex()) {
        return false;
    }
    if (timeout_ms == 0) {
        timeout_ms = 3000;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (s_force_active) {
        xSemaphoreGive(s_mutex);
        return false;
    }
    if (s_ble_refcount > 0) {
        s_ble_refcount++;
        if (release_cb && !s_release_cb) {
            s_release_cb = release_cb;
        }
        xSemaphoreGive(s_mutex);
        return true;
    }

    /* Block all new Wi-Fi starts before suspending diagnostics. */
    uni_wifi_set_ble_lock(true);
    if (!uni_agent_log_suspend(timeout_ms)) {
        ESP_LOGW(TAG, "log suspend timeout before BLE");
        uni_wifi_set_ble_lock(false);
        xSemaphoreGive(s_mutex);
        return false;
    }
    const esp_err_t err = uni_wifi_stop_wait(timeout_ms);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "wifi stop failed before BLE: %s", esp_err_to_name(err));
        uni_wifi_set_ble_lock(false);
        xSemaphoreGive(s_mutex);
        return false;
    }
    s_ble_refcount = 1;
    s_release_cb = release_cb;
    uni_agent_log_begin_deferred_capture();
    ESP_LOGI(TAG, "BLE owns radio, Wi-Fi stopped");
    xSemaphoreGive(s_mutex);
    return true;
}

void uni_radio_release_ble(void)
{
    if (!ensure_mutex()) {
        return;
    }
    bool trigger_deferred = false;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (s_ble_refcount > 0 && --s_ble_refcount == 0) {
        s_release_cb = nullptr;
        uni_wifi_set_ble_lock(false);
        trigger_deferred = true;
        ESP_LOGI(TAG, "BLE released, Wi-Fi unblocked");
    }
    xSemaphoreGive(s_mutex);
    if (trigger_deferred) {
        uni_agent_log_after_ble_release();
    }
}

void uni_radio_force_release_ble(void)
{
    if (!ensure_mutex()) {
        return;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (s_ble_refcount == 0 && !s_release_cb && !s_force_active) {
        uni_wifi_set_ble_lock(false);
        xSemaphoreGive(s_mutex);
        return;
    }
    void (*cb)(void) = s_release_cb;
    s_release_cb = nullptr;
    s_ble_refcount = 0;
    s_force_active = true;
    xSemaphoreGive(s_mutex);
    if (cb) {
        cb();
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_force_active = false;
    uni_wifi_set_ble_lock(false);
    ESP_LOGW(TAG, "BLE force-released on app exit");
    xSemaphoreGive(s_mutex);
    uni_agent_log_after_ble_release();
}

bool uni_radio_ble_active(void)
{
    if (!ensure_mutex()) {
        return false;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const bool active = s_ble_refcount > 0 || s_force_active;
    xSemaphoreGive(s_mutex);
    return active;
}
