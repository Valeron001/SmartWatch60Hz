#include "uni_hid_host.h"

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "esp_bt.h"
#include "esp_bt_defs.h"
#include "esp_bt_main.h"
#include "esp_gap_ble_api.h"
#include "esp_gattc_api.h"
#include "esp_hid_common.h"
#include "esp_hidh.h"
#include "esp_hidh_gattc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#include "uni_ble_core.h"
#include "uni_radio.h"

namespace {

constexpr const char *TAG = "UNI_HID";
constexpr int SCAN_ON_MS = 3000;
constexpr int SCAN_OFF_MS = 6000;
constexpr int SCAN_STOP_WAIT_MS = 400;
constexpr int POLL_MS = 20;
constexpr int BT_TASK_STACK = 6144;

struct DevSlot {
    bool used;
    uint8_t bda[6];
    uint8_t addr_type;
    char name[32];
    int8_t rssi;
};

struct State {
    int state;
    char status[64];
    char device_name[32];
    DevSlot devs[UNI_HID_MAX_DEVICES];
    uint32_t report_count;
    uint32_t press_count;
    uint16_t report_id;
    uint16_t report_len;
    uint8_t report_data[UNI_HID_MAX_REPORT];
    char usage[16];
    bool encrypted;
    uni_hid_report_t hist[UNI_HID_HISTORY];
    uint8_t close_reason;
};

State s;
SemaphoreHandle_t s_lock = nullptr;

TaskHandle_t s_task = nullptr;
int s_acq = 0;

volatile bool s_stop = false;
volatile bool s_rescan_req = false;
volatile bool s_connect_req = false;
volatile bool s_disconnect_req = false;
volatile uint8_t s_connect_bda[6];
volatile uint8_t s_connect_type = 0;
volatile bool s_scan_params_ready = false;
volatile bool s_scanning = false;
bool s_radio_held = false;

esp_hidh_dev_t *s_dev = nullptr;
uni_hid_notify_cb_t s_notify = nullptr;
int s_gap_handler = -1;

uint32_t s_next_scan_ms = 0;
uint32_t s_scan_started_ms = 0;

uint32_t now_ms(void)
{
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

void lock_state(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

void unlock_state(void)
{
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

void notify_ui(void)
{
    uni_hid_notify_cb_t cb = s_notify;
    if (cb) {
        cb();
    }
}

void set_state(int state, const char *status)
{
    lock_state();
    s.state = state;
    snprintf(s.status, sizeof(s.status), "%s", status ? status : "");
    unlock_state();
    notify_ui();
}

int get_state(void)
{
    lock_state();
    const int st = s.state;
    unlock_state();
    return st;
}

// ---------------------------------------------------------------------------
// GAP
// ---------------------------------------------------------------------------

void handle_scan_result(esp_ble_gap_cb_param_t *param)
{
    auto *r = &param->scan_rst;
    const uint16_t total = (uint16_t)(r->adv_data_len + r->scan_rsp_len);
    uint8_t len = 0;
    uint8_t *name = esp_ble_resolve_adv_data_by_type(
        r->ble_adv, total, ESP_BLE_AD_TYPE_NAME_CMPL, &len);
    if (!name) {
        name = esp_ble_resolve_adv_data_by_type(
            r->ble_adv, total, ESP_BLE_AD_TYPE_NAME_SHORT, &len);
    }
    if (!name || len == 0) {
        return;
    }
    char nm[32] = {};
    int n = len > 31 ? 31 : len;
    for (int i = 0; i < n; i++) {
        const uint8_t c = name[i];
        nm[i] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
    }
    nm[n] = '\0';

    bool changed = false;
    lock_state();
    int found = -1;
    int count = 0;
    int weakest = -1;
    for (int i = 0; i < UNI_HID_MAX_DEVICES; i++) {
        if (!s.devs[i].used) {
            continue;
        }
        count++;
        if (memcmp(s.devs[i].bda, r->bda, 6) == 0) {
            found = i;
        }
        if (weakest < 0 || s.devs[i].rssi < s.devs[weakest].rssi) {
            weakest = i;
        }
    }
    if (found >= 0) {
        if (s.devs[found].rssi != r->rssi ||
            strcmp(s.devs[found].name, nm) != 0) {
            s.devs[found].rssi = r->rssi;
            snprintf(s.devs[found].name, sizeof(s.devs[found].name), "%s", nm);
            changed = true;
        }
    } else {
        int slot = -1;
        if (count < UNI_HID_MAX_DEVICES) {
            for (int i = 0; i < UNI_HID_MAX_DEVICES; i++) {
                if (!s.devs[i].used) {
                    slot = i;
                    break;
                }
            }
        } else if (weakest >= 0 && r->rssi > s.devs[weakest].rssi) {
            slot = weakest;
        }
        if (slot >= 0) {
            DevSlot &d = s.devs[slot];
            d.used = true;
            memcpy(d.bda, r->bda, 6);
            d.addr_type = (uint8_t)r->ble_addr_type;
            d.rssi = r->rssi;
            snprintf(d.name, sizeof(d.name), "%s", nm);
            changed = true;
        }
    }
    unlock_state();
    if (changed) {
        ESP_LOGD(TAG, "adv %02x:%02x:%02x:%02x:%02x:%02x '%s' rssi %d type %d",
                 r->bda[0], r->bda[1], r->bda[2], r->bda[3], r->bda[4],
                 r->bda[5], nm, r->rssi, (int)r->ble_addr_type);
        notify_ui();
    }
}

void gap_cb(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param)
{
    switch (event) {
    case ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT:
        if (param->scan_param_cmpl.status == ESP_BT_STATUS_SUCCESS) {
            s_scan_params_ready = true;
        } else {
            ESP_LOGE(TAG, "scan params failed: %d",
                     param->scan_param_cmpl.status);
        }
        break;
    case ESP_GAP_BLE_SCAN_START_COMPLETE_EVT:
        if (param->scan_start_cmpl.status == ESP_BT_STATUS_SUCCESS) {
            s_scanning = true;
            ESP_LOGD(TAG, "scan started");
        } else {
            s_scanning = false;
            ESP_LOGE(TAG, "scan start failed: %d",
                     param->scan_start_cmpl.status);
        }
        break;
    case ESP_GAP_BLE_SCAN_STOP_COMPLETE_EVT:
        s_scanning = false;
        ESP_LOGD(TAG, "scan stopped");
        break;
    case ESP_GAP_BLE_SCAN_RESULT_EVT:
        if (param->scan_rst.search_evt == ESP_GAP_SEARCH_INQ_RES_EVT) {
            handle_scan_result(param);
        }
        break;
    case ESP_GAP_BLE_AUTH_CMPL_EVT:
        if (param->ble_security.auth_cmpl.success) {
            ESP_LOGI(TAG, "auth ok");
            lock_state();
            s.encrypted = true;
            unlock_state();
        } else {
            ESP_LOGE(TAG, "auth failed: 0x%x",
                     param->ble_security.auth_cmpl.fail_reason);
        }
        notify_ui();
        break;
    default:
        break;
    }
}

// ---------------------------------------------------------------------------
// GATTC wrapper: request encryption as soon as the link is up, then forward
// every event to the esp_hid GATT client.
// ---------------------------------------------------------------------------

void gattc_cb(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
              esp_ble_gattc_cb_param_t *param)
{
    if (event == ESP_GATTC_CONNECT_EVT) {
        ESP_LOGI(TAG, "gattc connect, request encryption");
        const esp_err_t err = esp_ble_set_encryption(
            param->connect.remote_bda, ESP_BLE_SEC_ENCRYPT);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "set_encryption: %s", esp_err_to_name(err));
        }
    }
    esp_hidh_gattc_event_handler(event, gattc_if, param);
}

// ---------------------------------------------------------------------------
// esp_hid events (run in esp_hidh event task)
// ---------------------------------------------------------------------------

void hidh_cb(void *arg, esp_event_base_t base, int32_t id, void *event_data)
{
    (void)arg;
    (void)base;
    esp_hidh_event_data_t *param = (esp_hidh_event_data_t *)event_data;
    switch ((esp_hidh_event_t)id) {
    case ESP_HIDH_OPEN_EVENT: {
        const char *name = esp_hidh_dev_name_get(param->open.dev);
        ESP_LOGI(TAG, "HID OPEN: %s (int free=%u largest=%u)",
                 name ? name : "?", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        lock_state();
        s.state = UNI_HID_STATE_CONNECTED;
        snprintf(s.device_name, sizeof(s.device_name), "%s",
                 name ? name : "HID");
        snprintf(s.status, sizeof(s.status), "CONNECTED");
        memset(s.hist, 0, sizeof(s.hist));
        s.report_count = 0;
        s.press_count = 0;
        s.close_reason = 0;
        unlock_state();
        esp_hidh_dev_dump(param->open.dev, stdout);
        notify_ui();
        break;
    }
    case ESP_HIDH_INPUT_EVENT: {
        lock_state();
        s.report_count++;
        s.report_id = param->input.report_id;
        s.report_len = param->input.length;
        const int n = param->input.length > UNI_HID_MAX_REPORT
                          ? UNI_HID_MAX_REPORT
                          : param->input.length;
        memset(s.report_data, 0, sizeof(s.report_data));
        if (param->input.data && n > 0) {
            memcpy(s.report_data, param->input.data, n);
        }
        snprintf(s.usage, sizeof(s.usage), "%s",
                 esp_hid_usage_str(param->input.usage));
        for (int i = UNI_HID_HISTORY - 1; i > 0; i--) {
            s.hist[i] = s.hist[i - 1];
        }
        memset(&s.hist[0], 0, sizeof(s.hist[0]));
        s.hist[0].report_id = param->input.report_id;
        s.hist[0].report_len = param->input.length;
        snprintf(s.hist[0].usage, sizeof(s.hist[0].usage), "%s",
                 esp_hid_usage_str(param->input.usage));
        if (param->input.data && n > 0) {
            memcpy(s.hist[0].data, param->input.data, n);
        }
        bool any = false;
        for (int i = 0; i < n; i++) {
            if (param->input.data[i] != 0) {
                any = true;
            }
        }
        if (any) {
            s.press_count++;
        }
        unlock_state();
        ESP_LOGI(TAG, "INPUT %s id=%u len=%u", esp_hid_usage_str(param->input.usage),
                 (unsigned)param->input.report_id, (unsigned)param->input.length);
        ESP_LOG_BUFFER_HEX(TAG, param->input.data, param->input.length);
        notify_ui();
        break;
    }
    case ESP_HIDH_CLOSE_EVENT: {
        ESP_LOGI(TAG, "HID CLOSE reason=0x%x", param->close.reason);
        if (s_dev == param->close.dev) {
            s_dev = nullptr;
        }
        esp_hidh_dev_free(param->close.dev);
        lock_state();
        s.device_name[0] = '\0';
        s.encrypted = false;
        s.close_reason = (uint8_t)param->close.reason;
        s.state = UNI_HID_STATE_SCANNING;
        snprintf(s.status, sizeof(s.status), "DISC 0x%02X",
                 (unsigned)(param->close.reason & 0xFF));
        unlock_state();
        s_next_scan_ms = now_ms() + 300;
        notify_ui();
        break;
    }
    case ESP_HIDH_BATTERY_EVENT:
        ESP_LOGI(TAG, "battery %u%%", (unsigned)param->battery.level);
        break;
    default:
        break;
    }
}

// ---------------------------------------------------------------------------
// Shared BLE stack (owned by uni_ble_core; refcounted with uni_ttcounter_ble)
// ---------------------------------------------------------------------------

void stack_release_core(void)
{
    uni_ble_core_set_gattc_handler(nullptr);
    if (s_gap_handler >= 0) {
        uni_ble_core_remove_gap_handler(s_gap_handler);
        s_gap_handler = -1;
    }
    uni_ble_core_release();
}

bool stack_init(void)
{
    if (!uni_ble_core_acquire()) {
        ESP_LOGE(TAG, "BLE core acquire failed");
        return false;
    }
    s_gap_handler = uni_ble_core_add_gap_handler(gap_cb);
    uni_ble_core_set_gattc_handler(gattc_cb);

    esp_hidh_config_t hid_cfg = {};
    hid_cfg.callback = hidh_cb;
    hid_cfg.event_stack_size = 4096;
    hid_cfg.callback_arg = nullptr;
    if (esp_hidh_init(&hid_cfg) != ESP_OK) {
        ESP_LOGE(TAG, "esp_hidh_init failed");
        stack_release_core();
        return false;
    }

    esp_ble_scan_params_t scan_params = {};
    scan_params.scan_type = BLE_SCAN_TYPE_ACTIVE;
    scan_params.own_addr_type = BLE_ADDR_TYPE_PUBLIC;
    scan_params.scan_filter_policy = BLE_SCAN_FILTER_ALLOW_ALL;
    /* Low duty cycle: 15 ms window / 60 ms interval (25 %) so the BLE core
     * task does not starve touch sampling on core0 while the menu is open. */
    scan_params.scan_interval = 0x60;
    scan_params.scan_window = 0x18;
    scan_params.scan_duplicate = BLE_SCAN_DUPLICATE_ENABLE;
    if (esp_ble_gap_set_scan_params(&scan_params) != ESP_OK) {
        ESP_LOGE(TAG, "set scan params failed");
    }
    return true;
}

void stack_deinit(void)
{
    if (s_dev) {
        esp_hidh_dev_close(s_dev);
        for (int i = 0; i < 100 && s_dev; i++) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    if (s_scanning) {
        esp_ble_gap_stop_scanning();
        for (int i = 0; i < 100 && s_scanning; i++) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    const esp_err_t err = esp_hidh_deinit();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_hidh_deinit: %s", esp_err_to_name(err));
    }
    stack_release_core();
    s_dev = nullptr;
    s_scanning = false;
    s_scan_params_ready = false;
}

void clear_devices(void)
{
    lock_state();
    memset(s.devs, 0, sizeof(s.devs));
    unlock_state();
}

void hid_force_shutdown(void)
{
    s_stop = true;
    /* Bounded short wait: app exit must not freeze for seconds if the HID
     * task is stuck in esp_hidh_dev_open() (up to ~30 s timeout). */
    for (int i = 0; i < 50 && s_task != nullptr; i++) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void bt_task(void *arg)
{
    (void)arg;
    if (!uni_radio_acquire_ble(3000, hid_force_shutdown)) {
        ESP_LOGW(TAG, "radio acquire failed: Wi-Fi busy");
        lock_state();
        s.state = UNI_HID_STATE_ERROR;
        snprintf(s.status, sizeof(s.status), "RADIO BUSY");
        s_task = nullptr;
        unlock_state();
        notify_ui();
        vTaskDelete(nullptr);
        return;
    }
    s_radio_held = true;

    bool ok = stack_init();
    if (ok) {
        set_state(UNI_HID_STATE_SCANNING, "SCANNING...");
    } else {
        set_state(UNI_HID_STATE_ERROR, "BT INIT FAILED");
    }

    while (ok && !s_stop) {
        if (s_rescan_req) {
            s_rescan_req = false;
            if (s_scanning) {
                esp_ble_gap_stop_scanning();
                for (int i = 0; i < 100 && s_scanning; i++) {
                    vTaskDelay(pdMS_TO_TICKS(POLL_MS));
                }
            }
            clear_devices();
            s_next_scan_ms = now_ms() + 200;
            set_state(UNI_HID_STATE_SCANNING, "SCANNING...");
        }

        if (s_disconnect_req) {
            s_disconnect_req = false;
            if (s_dev) {
                set_state(UNI_HID_STATE_CONNECTING, "DISCONNECTING...");
                esp_hidh_dev_close(s_dev);
            }
        }

        if (s_connect_req) {
            s_connect_req = false;
            uint8_t bda[6];
            memcpy(bda, (const void *)s_connect_bda, 6);
            const uint8_t type = s_connect_type;
            if (s_scanning) {
                esp_ble_gap_stop_scanning();
                for (int i = 0; i < 100 && s_scanning; i++) {
                    vTaskDelay(pdMS_TO_TICKS(POLL_MS));
                }
            }
            ESP_LOGI(TAG, "opening %02x:%02x:%02x:%02x:%02x:%02x (type %d)",
                     bda[0], bda[1], bda[2], bda[3], bda[4], bda[5], type);
            esp_hidh_dev_t *dev = esp_hidh_dev_open(bda, ESP_HID_TRANSPORT_BLE, type);
            if (dev) {
                s_dev = dev;
                ESP_LOGI(TAG, "dev opened");
            } else {
                ESP_LOGE(TAG, "dev open failed");
                if (s_dev == nullptr) {
                    s_next_scan_ms = now_ms() + 1500;
                    set_state(UNI_HID_STATE_SCANNING, "OPEN FAILED");
                }
            }
            continue;
        }

        if (ok && get_state() == UNI_HID_STATE_SCANNING && s_scanning &&
            (uint32_t)(now_ms() - s_scan_started_ms) >= SCAN_ON_MS) {
            /* Stop scan ourselves instead of relying on the scan-duration
             * STOP event (it was not delivered and s_scanning stayed stuck). */
            esp_ble_gap_stop_scanning();
            const uint32_t stop_t0 = now_ms();
            while (s_scanning && (uint32_t)(now_ms() - stop_t0) < SCAN_STOP_WAIT_MS) {
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            s_scanning = false;
            s_next_scan_ms = now_ms() + SCAN_OFF_MS;
        }

        if (ok && get_state() == UNI_HID_STATE_SCANNING && !s_scanning &&
            s_scan_params_ready &&
            (int32_t)(now_ms() - s_next_scan_ms) >= 0) {
            if (esp_ble_gap_start_scanning(0) != ESP_OK) {
                s_next_scan_ms = now_ms() + 1000;
            } else {
                s_scan_started_ms = now_ms();
                s_scanning = true;
            }
        }

        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }

    if (ok) {
        stack_deinit();
    }

    lock_state();
    s_task = nullptr;
    unlock_state();
    if (s_radio_held) {
        s_radio_held = false;
        uni_radio_release_ble();
    }
    notify_ui();
    vTaskDelete(nullptr);
}

}  // namespace

void uni_hid_host_set_notify_cb(uni_hid_notify_cb_t cb)
{
    s_notify = cb;
}

bool uni_hid_host_is_active(void)
{
    return s_task != nullptr;
}

bool start_task_locked(void)
{
    s_stop = false;
    s_rescan_req = false;
    s_connect_req = false;
    s_disconnect_req = false;
    s_scan_params_ready = false;
    s_scanning = false;
    s_dev = nullptr;
    s_next_scan_ms = 0;
    s_scan_started_ms = 0;
    memset(s.devs, 0, sizeof(s.devs));
    s.device_name[0] = '\0';
    s.usage[0] = '\0';
    s.report_len = 0;
    s.report_id = 0;
    s.report_count = 0;
    s.press_count = 0;
    s.encrypted = false;
    memset(s.report_data, 0, sizeof(s.report_data));
    memset(s.hist, 0, sizeof(s.hist));
    s.close_reason = 0;
    s.state = UNI_HID_STATE_IDLE;
    snprintf(s.status, sizeof(s.status), "STARTING...");
    s_acq = 1;
    const BaseType_t ret = xTaskCreatePinnedToCore(
        bt_task, "uni_hid", BT_TASK_STACK, nullptr, 5, &s_task, 0);
    if (ret != pdPASS) {
        s_task = nullptr;
        s_acq = 0;
        s.state = UNI_HID_STATE_ERROR;
        snprintf(s.status, sizeof(s.status), "NO TASK");
        return false;
    }
    return true;
}

bool uni_hid_host_acquire(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) {
            return false;
        }
    }
    lock_state();
    if (s_task != nullptr) {
        if (!s_stop) {
            s_acq++;
            unlock_state();
            return true;
        }
        unlock_state();
        for (int i = 0; i < 250 && s_task != nullptr; i++) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        lock_state();
        if (s_task != nullptr) {
            unlock_state();
            return false;
        }
    }
    const bool ok = start_task_locked();
    unlock_state();
    if (ok) {
        notify_ui();
    }
    return ok;
}

bool uni_hid_host_try_acquire(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) {
            return false;
        }
    }
    lock_state();
    if (s_task != nullptr) {
        if (!s_stop) {
            s_acq++;
            unlock_state();
            return true;
        }
        unlock_state();
        return false;  // old task is still winding down
    }
    const bool ok = start_task_locked();
    unlock_state();
    if (ok) {
        notify_ui();
    }
    return ok;
}

void uni_hid_host_release(void)
{
    if (!s_lock) {
        return;
    }
    lock_state();
    if (s_acq > 0) {
        s_acq--;
    }
    const bool stop_now = (s_acq == 0 && s_task != nullptr);
    if (stop_now) {
        s_stop = true;
    }
    unlock_state();

    if (stop_now) {
        for (int i = 0; i < 200 && s_task != nullptr; i++) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
}

void uni_hid_host_release_async(void)
{
    if (!s_lock) {
        return;
    }
    lock_state();
    if (s_acq > 0) {
        s_acq--;
    }
    if (s_acq == 0 && s_task != nullptr) {
        s_stop = true;
    }
    unlock_state();
}

void uni_hid_host_scan_restart(void)
{
    if (!s_lock) {
        return;
    }
    lock_state();
    s_rescan_req = true;
    unlock_state();
    notify_ui();
}

bool uni_hid_host_connect(int index)
{
    if (!s_lock) {
        return false;
    }
    lock_state();
    if (s.state != UNI_HID_STATE_SCANNING || index < 0 ||
        index >= UNI_HID_MAX_DEVICES || !s.devs[index].used) {
        unlock_state();
        return false;
    }
    memcpy((void *)s_connect_bda, s.devs[index].bda, 6);
    s_connect_type = s.devs[index].addr_type;
    s.state = UNI_HID_STATE_CONNECTING;
    snprintf(s.status, sizeof(s.status), "CONNECTING...");
    s.encrypted = false;
    s_connect_req = true;
    unlock_state();
    notify_ui();
    return true;
}

void uni_hid_host_disconnect(void)
{
    if (!s_lock) {
        return;
    }
    lock_state();
    s_disconnect_req = true;
    unlock_state();
    notify_ui();
}

void uni_hid_host_get(uni_hid_snapshot_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if (!s_lock) {
        out->state = UNI_HID_STATE_IDLE;
        snprintf(out->status, sizeof(out->status), "IDLE");
        return;
    }
    lock_state();
    out->state = s.state;
    out->scanning = s_scanning;
    snprintf(out->status, sizeof(out->status), "%s", s.status);
    snprintf(out->device_name, sizeof(out->device_name), "%s", s.device_name);
    int c = 0;
    for (int i = 0; i < UNI_HID_MAX_DEVICES; i++) {
        if (!s.devs[i].used) {
            continue;
        }
        uni_hid_device_t &d = out->devices[c++];
        snprintf(d.name, sizeof(d.name), "%s", s.devs[i].name);
        memcpy(d.bda, s.devs[i].bda, 6);
        d.addr_type = s.devs[i].addr_type;
        d.rssi = s.devs[i].rssi;
    }
    out->device_count = c;
    out->report_count = s.report_count;
    out->press_count = s.press_count;
    out->report_id = s.report_id;
    out->report_len = s.report_len;
    memcpy(out->report_data, s.report_data, sizeof(out->report_data));
    snprintf(out->usage, sizeof(out->usage), "%s", s.usage);
    out->encrypted = s.encrypted;
    memcpy(out->history, s.hist, sizeof(out->history));
    out->close_reason = s.close_reason;
    unlock_state();
}
