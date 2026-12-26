#include "uni_ble_core.h"

#include <string.h>

#include "sdkconfig.h"

#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gatt_common_api.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "uni_diag_journal.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

namespace {

constexpr const char *TAG = "UNI_BLE_CORE";
constexpr int MAX_GAP_HANDLERS = 4;
constexpr const char *LOCAL_DEVICE_NAME = "TT Counter8";
constexpr uint16_t LOCAL_MTU = 512;
constexpr uint32_t STATIC_PASSKEY = 123456;
constexpr size_t BT_MIN_INTERNAL_FREE = 64 * 1024;
constexpr size_t BT_MIN_INTERNAL_LARGEST = 12 * 1024;

struct GapSlot {
    bool used;
    uni_ble_gap_handler_t cb;
};

SemaphoreHandle_t s_ops = nullptr;   // serializes acquire/release + stack up/down
SemaphoreHandle_t s_cb_lock = nullptr;  // protects handler slots only
int s_refcount = 0;
bool s_up = false;

GapSlot s_gap[MAX_GAP_HANDLERS] = {};
uni_ble_gatts_handler_t s_gatts_cb = nullptr;
uni_ble_gattc_handler_t s_gattc_cb = nullptr;

bool ensure_locks(void)
{
    if (!s_ops) {
        s_ops = xSemaphoreCreateMutex();
    }
    if (!s_cb_lock) {
        s_cb_lock = xSemaphoreCreateMutex();
    }
    return s_ops != nullptr && s_cb_lock != nullptr;
}

void clear_handlers(void)
{
    xSemaphoreTake(s_cb_lock, portMAX_DELAY);
    memset(s_gap, 0, sizeof(s_gap));
    s_gatts_cb = nullptr;
    s_gattc_cb = nullptr;
    xSemaphoreGive(s_cb_lock);
}

// ---------------------------------------------------------------------------
// Callback dispatchers
// ---------------------------------------------------------------------------

void core_gap_cb(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param)
{
    // Security request / numeric comparison are answered once here; consumers
    // must not call esp_ble_gap_security_rsp()/esp_ble_confirm_reply() again.
    if (event == ESP_GAP_BLE_SEC_REQ_EVT) {
        esp_ble_gap_security_rsp(param->ble_security.ble_req.bd_addr, true);
    } else if (event == ESP_GAP_BLE_NC_REQ_EVT) {
        esp_ble_confirm_reply(param->ble_security.key_notif.bd_addr, true);
    }

    uni_ble_gap_handler_t cbs[MAX_GAP_HANDLERS];
    int n = 0;
    xSemaphoreTake(s_cb_lock, portMAX_DELAY);
    for (int i = 0; i < MAX_GAP_HANDLERS; i++) {
        if (s_gap[i].used && s_gap[i].cb) {
            cbs[n++] = s_gap[i].cb;
        }
    }
    xSemaphoreGive(s_cb_lock);

    for (int i = 0; i < n; i++) {
        cbs[i](event, param);
    }
}

void core_gatts_cb(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if,
                   esp_ble_gatts_cb_param_t *param)
{
    xSemaphoreTake(s_cb_lock, portMAX_DELAY);
    uni_ble_gatts_handler_t cb = s_gatts_cb;
    xSemaphoreGive(s_cb_lock);
    if (cb) {
        cb(event, gatts_if, param);
    }
}

void core_gattc_cb(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                   esp_ble_gattc_cb_param_t *param)
{
    xSemaphoreTake(s_cb_lock, portMAX_DELAY);
    uni_ble_gattc_handler_t cb = s_gattc_cb;
    xSemaphoreGive(s_cb_lock);
    if (cb) {
        cb(event, gattc_if, param);
    }
}

// ---------------------------------------------------------------------------
// Stack lifecycle (called with s_ops held)
// ---------------------------------------------------------------------------

bool stack_up(void)
{
    ESP_LOGI(TAG, "heap before BT: int free=%u largest=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL |
                                               MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(
                 MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));

    esp_err_t err = esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "classic BT mem release: %s", esp_err_to_name(err));
    }

    const size_t int_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL |
                                                    MALLOC_CAP_8BIT);
    const size_t int_largest = heap_caps_get_largest_free_block(
        MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (int_free < BT_MIN_INTERNAL_FREE ||
        int_largest < BT_MIN_INTERNAL_LARGEST) {
        ESP_LOGE(TAG,
                 "BT init aborted: int free=%u largest=%u (need free>=%u "
                 "largest>=%u)",
                 (unsigned)int_free, (unsigned)int_largest,
                 (unsigned)BT_MIN_INTERNAL_FREE,
                 (unsigned)BT_MIN_INTERNAL_LARGEST);
        return false;
    }

    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    err = esp_bt_controller_init(&bt_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "controller init failed: %s", esp_err_to_name(err));
        return false;
    }
    err = esp_bt_controller_enable(ESP_BT_MODE_BLE);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "controller enable failed: %s", esp_err_to_name(err));
        esp_bt_controller_deinit();
        return false;
    }

    esp_bluedroid_config_t bluedroid_cfg = BT_BLUEDROID_INIT_CONFIG_DEFAULT();
    err = esp_bluedroid_init_with_cfg(&bluedroid_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "bluedroid init failed: %s", esp_err_to_name(err));
        esp_bt_controller_disable();
        esp_bt_controller_deinit();
        return false;
    }
    err = esp_bluedroid_enable();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "bluedroid enable failed: %s", esp_err_to_name(err));
        esp_bluedroid_deinit();
        esp_bt_controller_disable();
        esp_bt_controller_deinit();
        return false;
    }

    if (esp_ble_gap_register_callback(core_gap_cb) != ESP_OK ||
        esp_ble_gatts_register_callback(core_gatts_cb) != ESP_OK ||
        esp_ble_gattc_register_callback(core_gattc_cb) != ESP_OK) {
        ESP_LOGE(TAG, "callback register failed");
        esp_bluedroid_disable();
        esp_bluedroid_deinit();
        esp_bt_controller_disable();
        esp_bt_controller_deinit();
        return false;
    }

    // Stack-global security parameters: SC bonding, Just Works (IOCAP_NONE),
    // static passkey kept for parity with the previous TTC configuration.
    esp_ble_auth_req_t auth_req = ESP_LE_AUTH_REQ_SC_BOND;
    esp_ble_io_cap_t iocap = ESP_IO_CAP_NONE;
    uint8_t key_size = 16;
    uint8_t init_key = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;
    uint8_t rsp_key = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;
    uint32_t passkey = STATIC_PASSKEY;
    esp_ble_gap_set_security_param(ESP_BLE_SM_SET_STATIC_PASSKEY, &passkey,
                                   sizeof(uint32_t));
    esp_ble_gap_set_security_param(ESP_BLE_SM_AUTHEN_REQ_MODE, &auth_req, 1);
    esp_ble_gap_set_security_param(ESP_BLE_SM_IOCAP_MODE, &iocap, 1);
    esp_ble_gap_set_security_param(ESP_BLE_SM_SET_INIT_KEY, &init_key, 1);
    esp_ble_gap_set_security_param(ESP_BLE_SM_SET_RSP_KEY, &rsp_key, 1);
    esp_ble_gap_set_security_param(ESP_BLE_SM_MAX_KEY_SIZE, &key_size, 1);

    esp_ble_gap_set_device_name(LOCAL_DEVICE_NAME);
    esp_ble_gatt_set_local_mtu(LOCAL_MTU);

    ESP_LOGI(TAG, "BLE stack up (max_act=%d, acl_conn=%d), int free=%u largest=%u",
             CONFIG_BT_CTRL_BLE_MAX_ACT, CONFIG_BT_ACL_CONNECTIONS,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    uni_diag_journal_logf('I', "BOOTLOG", "ble stack up act=%d acl=%d",
                          CONFIG_BT_CTRL_BLE_MAX_ACT,
                          CONFIG_BT_ACL_CONNECTIONS);
    return true;
}

void stack_down(void)
{
    clear_handlers();
    esp_bluedroid_disable();
    esp_bluedroid_deinit();
    esp_bt_controller_disable();
    esp_bt_controller_deinit();
    ESP_LOGI(TAG, "BLE stack down");
    uni_diag_journal_log('I', "BOOTLOG", "ble stack down");
}

}  // namespace

bool uni_ble_core_acquire(void)
{
    if (!ensure_locks()) {
        return false;
    }
    xSemaphoreTake(s_ops, portMAX_DELAY);
    if (s_refcount > 0) {
        s_refcount++;
        xSemaphoreGive(s_ops);
        return true;
    }
    if (!stack_up()) {
        xSemaphoreGive(s_ops);
        return false;
    }
    s_refcount = 1;
    s_up = true;
    xSemaphoreGive(s_ops);
    return true;
}

void uni_ble_core_release(void)
{
    if (!ensure_locks()) {
        return;
    }
    xSemaphoreTake(s_ops, portMAX_DELAY);
    if (s_refcount > 0) {
        s_refcount--;
    }
    if (s_refcount == 0 && s_up) {
        s_up = false;
        stack_down();
    }
    xSemaphoreGive(s_ops);
}

bool uni_ble_core_is_up(void)
{
    return s_up;
}

int uni_ble_core_add_gap_handler(uni_ble_gap_handler_t cb)
{
    if (!cb || !ensure_locks()) {
        return -1;
    }
    int id = -1;
    xSemaphoreTake(s_cb_lock, portMAX_DELAY);
    for (int i = 0; i < MAX_GAP_HANDLERS; i++) {
        if (!s_gap[i].used) {
            s_gap[i].used = true;
            s_gap[i].cb = cb;
            id = i;
            break;
        }
    }
    xSemaphoreGive(s_cb_lock);
    if (id < 0) {
        ESP_LOGE(TAG, "no free GAP handler slot");
    }
    return id;
}

void uni_ble_core_remove_gap_handler(int id)
{
    if (!s_cb_lock || id < 0 || id >= MAX_GAP_HANDLERS) {
        return;
    }
    xSemaphoreTake(s_cb_lock, portMAX_DELAY);
    s_gap[id].used = false;
    s_gap[id].cb = nullptr;
    xSemaphoreGive(s_cb_lock);
}

void uni_ble_core_set_gatts_handler(uni_ble_gatts_handler_t cb)
{
    if (!ensure_locks()) {
        return;
    }
    xSemaphoreTake(s_cb_lock, portMAX_DELAY);
    s_gatts_cb = cb;
    xSemaphoreGive(s_cb_lock);
}

void uni_ble_core_set_gattc_handler(uni_ble_gattc_handler_t cb)
{
    if (!ensure_locks()) {
        return;
    }
    xSemaphoreTake(s_cb_lock, portMAX_DELAY);
    s_gattc_cb = cb;
    xSemaphoreGive(s_cb_lock);
}
