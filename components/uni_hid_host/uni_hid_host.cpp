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
#include "esp_private/esp_hidh_private.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#include "uni_ble_core.h"
#include "uni_radio.h"

namespace {

constexpr const char *TAG = "UNI_HID";
constexpr const char *FOB_NAME = "S01";
constexpr int SCAN_ON_MS = 3000;
constexpr int SCAN_OFF_MS = 6000;
constexpr int SCAN_STOP_WAIT_MS = 400;
constexpr int POLL_MS = 20;
constexpr int BT_TASK_STACK = 6144;
constexpr uint32_t DEV_FRESH_MS = 8000;
constexpr uint32_t FAIL_BACKOFF_MS = 2500;
constexpr int MAX_BACKOFF = 4;
constexpr uint8_t BATTERY_UNKNOWN = 0xFF;
constexpr uint32_t BATTERY_READ_RETRY_MS = 5000;

struct DevSlot {
    bool used;
    uint8_t bda[6];
    uint8_t addr_type;
    char name[32];
    int8_t rssi;
    uint32_t seen_ms;
};

struct LinkSlot {
    bool used;
    bool closing;
    esp_hidh_dev_t *dev;
    uint8_t bda[6];
    uint8_t addr_type;
    char name[32];
    int8_t rssi;
    bool encrypted;
    uint8_t battery;
    bool battery_read_sent;
    uint32_t battery_read_next_ms;
    uint32_t report_count;
    uint32_t press_count;
    uint16_t report_id;
    uint16_t report_len;
    uint8_t report_data[UNI_HID_MAX_REPORT];
    char usage[16];
    uint8_t close_reason;
};

struct Backoff {
    bool used;
    uint8_t bda[6];
    uint32_t until_ms;
};

struct Targets {
    uni_hid_target_t fixed[UNI_HID_MAX_LINKS];
    int fixed_count;
    int wildcard_count;
};

struct State {
    bool fatal;
    char fatal_status[64];
    DevSlot devs[UNI_HID_MAX_DEVICES];
    LinkSlot links[UNI_HID_MAX_LINKS];
    bool connecting;
    uint8_t connecting_bda[6];
    uint8_t connecting_type;
    Backoff backoff[MAX_BACKOFF];
};

State s;
Targets s_targets;
bool s_targets_dirty = false;
bool s_locks_ready = false;
SemaphoreHandle_t s_lock = nullptr;

TaskHandle_t s_task = nullptr;
int s_acq = 0;

volatile bool s_stop = false;
volatile bool s_scan_params_ready = false;
volatile bool s_scanning = false;
bool s_radio_held = false;

uni_hid_notify_cb_t s_notify = nullptr;
int s_gap_handler = -1;

uint32_t s_next_scan_ms = 0;
uint32_t s_scan_started_ms = 0;
esp_gatt_if_t s_gattc_if = ESP_GATT_IF_NONE;

struct BatteryReadPending {
    bool used;
    uint16_t conn_id;
    uint16_t handle;
    uint8_t bda[6];
};
BatteryReadPending s_batt_reads[UNI_HID_MAX_LINKS];

void battery_store(const uint8_t *bda, uint8_t level, esp_hidh_dev_t *dev,
                   const char *name);
void battery_read_failed(const uint8_t *bda);

uint32_t now_ms(void)
{
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

bool ensure_locks(void)
{
    if (s_locks_ready) {
        return true;
    }
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) {
        return false;
    }
    memset(&s_targets, 0, sizeof(s_targets));
    s_targets.wildcard_count = 1;
    s_locks_ready = true;
    return true;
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

bool is_fob_name(const char *name)
{
    return name && strncmp(name, FOB_NAME, 3) == 0;
}

bool bda_is_zero(const uint8_t *bda)
{
    for (int i = 0; i < 6; i++) {
        if (bda[i] != 0) {
            return false;
        }
    }
    return true;
}

int find_link_by_bda_locked(const uint8_t *bda)
{
    for (int i = 0; i < UNI_HID_MAX_LINKS; i++) {
        if (s.links[i].used && memcmp(s.links[i].bda, bda, 6) == 0) {
            return i;
        }
    }
    return -1;
}

int find_link_by_dev_locked(esp_hidh_dev_t *dev)
{
    if (!dev) {
        return -1;
    }
    for (int i = 0; i < UNI_HID_MAX_LINKS; i++) {
        if (s.links[i].used && s.links[i].dev == dev) {
            return i;
        }
    }
    return -1;
}

int find_free_link_locked()
{
    for (int i = 0; i < UNI_HID_MAX_LINKS; i++) {
        if (!s.links[i].used) {
            return i;
        }
    }
    return -1;
}

bool has_closing_locked()
{
    for (int i = 0; i < UNI_HID_MAX_LINKS; i++) {
        if (s.links[i].used && s.links[i].closing) {
            return true;
        }
    }
    return false;
}

bool target_is_fixed_locked(const uint8_t *bda, uint8_t *addr_type)
{
    for (int i = 0; i < s_targets.fixed_count; i++) {
        if (memcmp(s_targets.fixed[i].bda, bda, 6) == 0) {
            if (addr_type) {
                *addr_type = s_targets.fixed[i].addr_type;
            }
            return true;
        }
    }
    return false;
}

bool target_is_fixed_any_locked(const uint8_t *bda)
{
    return target_is_fixed_locked(bda, nullptr);
}

bool backoff_active_locked(const uint8_t *bda, uint32_t now)
{
    for (int i = 0; i < MAX_BACKOFF; i++) {
        if (!s.backoff[i].used) {
            continue;
        }
        if ((int32_t)(now - s.backoff[i].until_ms) >= 0) {
            s.backoff[i].used = false;
            continue;
        }
        if (memcmp(s.backoff[i].bda, bda, 6) == 0) {
            return true;
        }
    }
    return false;
}

void set_backoff_locked(const uint8_t *bda, uint32_t until_ms)
{
    int slot = -1;
    uint32_t oldest = 0xFFFFFFFFu;
    for (int i = 0; i < MAX_BACKOFF; i++) {
        if (s.backoff[i].used && memcmp(s.backoff[i].bda, bda, 6) == 0) {
            slot = i;
            break;
        }
        if (!s.backoff[i].used) {
            slot = i;
            break;
        }
        if ((int32_t)(s.backoff[i].until_ms - oldest) < 0) {
            oldest = s.backoff[i].until_ms;
            slot = i;
        }
    }
    if (slot < 0) {
        slot = 0;
    }
    s.backoff[slot].used = true;
    memcpy(s.backoff[slot].bda, bda, 6);
    s.backoff[slot].until_ms = until_ms;
}

void clear_backoff_locked()
{
    memset(s.backoff, 0, sizeof(s.backoff));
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

    const uint32_t now = now_ms();
    bool changed = false;
    lock_state();
    int found = -1;
    int count = 0;
    int replace = -1;
    uint32_t oldest_seen = 0;
    for (int i = 0; i < UNI_HID_MAX_DEVICES; i++) {
        if (!s.devs[i].used) {
            continue;
        }
        count++;
        if (memcmp(s.devs[i].bda, r->bda, 6) == 0) {
            found = i;
        }
        if (replace < 0 || (int32_t)(s.devs[i].seen_ms - oldest_seen) < 0) {
            oldest_seen = s.devs[i].seen_ms;
            replace = i;
        }
    }
    if (found >= 0) {
        DevSlot &d = s.devs[found];
        if (d.rssi != r->rssi || strcmp(d.name, nm) != 0) {
            changed = true;
        }
        d.rssi = r->rssi;
        d.addr_type = (uint8_t)r->ble_addr_type;
        snprintf(d.name, sizeof(d.name), "%s", nm);
        d.seen_ms = now;
    } else {
        int slot = -1;
        if (count < UNI_HID_MAX_DEVICES) {
            for (int i = 0; i < UNI_HID_MAX_DEVICES; i++) {
                if (!s.devs[i].used) {
                    slot = i;
                    break;
                }
            }
        } else {
            slot = replace;
        }
        if (slot >= 0) {
            DevSlot &d = s.devs[slot];
            d.used = true;
            memcpy(d.bda, r->bda, 6);
            d.addr_type = (uint8_t)r->ble_addr_type;
            d.rssi = r->rssi;
            snprintf(d.name, sizeof(d.name), "%s", nm);
            d.seen_ms = now;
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
            const int idx = find_link_by_bda_locked(
                param->ble_security.auth_cmpl.bd_addr);
            if (idx >= 0) {
                s.links[idx].encrypted = true;
            }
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
    if (gattc_if != ESP_GATT_IF_NONE) {
        s_gattc_if = gattc_if;
    }
    if (event == ESP_GATTC_READ_CHAR_EVT) {
        bool matched = false;
        bool ok = false;
        uint8_t level = 0;
        uint8_t bda[6] = {};
        lock_state();
        for (int i = 0; i < UNI_HID_MAX_LINKS; i++) {
            BatteryReadPending &p = s_batt_reads[i];
            if (!p.used || p.conn_id != param->read.conn_id ||
                p.handle != param->read.handle) {
                continue;
            }
            p.used = false;
            memcpy(bda, p.bda, 6);
            ok = (param->read.status == ESP_GATT_OK && param->read.value &&
                  param->read.value_len >= 1);
            if (ok) {
                level = param->read.value[0];
            }
            matched = true;
            break;
        }
        unlock_state();
        if (matched) {
            if (ok) {
                battery_store(bda, level, nullptr, nullptr);
            } else {
                battery_read_failed(bda);
            }
            return; // handled locally, don't pass to esp_hidh
        }
    }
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

int ensure_link_locked(const uint8_t *bda, uint8_t addr_type,
                       esp_hidh_dev_t *dev, const char *name)
{
    int idx = find_link_by_bda_locked(bda);
    if (idx < 0) {
        idx = find_free_link_locked();
        if (idx < 0) {
            return -1;
        }
        LinkSlot &l = s.links[idx];
        memset(&l, 0, sizeof(l));
        l.used = true;
        memcpy(l.bda, bda, 6);
        l.addr_type = addr_type;
        l.dev = dev;
        l.closing = false;
        l.battery = BATTERY_UNKNOWN;
        l.battery_read_sent = false;
        l.battery_read_next_ms = 0;
        snprintf(l.name, sizeof(l.name), "%s", is_fob_name(name) ? name : FOB_NAME);
        return idx;
    }
    LinkSlot &l = s.links[idx];
    if (dev) {
        l.dev = dev;
    }
    l.closing = false;
    if (name && name[0] != '\0') {
        snprintf(l.name, sizeof(l.name), "%s", name);
    } else if (l.name[0] == '\0') {
        snprintf(l.name, sizeof(l.name), "%s", FOB_NAME);
    }
    return idx;
}

void battery_pending_clear_locked(const uint8_t *bda)
{
    for (int i = 0; i < UNI_HID_MAX_LINKS; i++) {
        BatteryReadPending &p = s_batt_reads[i];
        if (p.used && memcmp(p.bda, bda, 6) == 0) {
            p.used = false;
        }
    }
}

void battery_store(const uint8_t *bda, uint8_t level, esp_hidh_dev_t *dev,
                   const char *name)
{
    if (!bda) {
        return;
    }
    if (level > 100) {
        level = 100;
    }
    bool changed = false;
    lock_state();
    int idx = find_link_by_bda_locked(bda);
    if (idx < 0 && dev) {
        idx = ensure_link_locked(bda, 0, dev, name);
    }
    if (idx >= 0) {
        LinkSlot &l = s.links[idx];
        if (l.battery != level) {
            l.battery = level;
            changed = true;
        }
        l.battery_read_sent = true;
    }
    unlock_state();
    if (changed) {
        ESP_LOGI(TAG, "battery %u%% %02x:%02x:%02x:%02x:%02x:%02x",
                 (unsigned)level, bda[0], bda[1], bda[2], bda[3], bda[4],
                 bda[5]);
        notify_ui();
    }
}

void battery_read_failed(const uint8_t *bda)
{
    if (!bda) {
        return;
    }
    lock_state();
    int idx = find_link_by_bda_locked(bda);
    if (idx >= 0) {
        LinkSlot &l = s.links[idx];
        l.battery_read_sent = false;
        l.battery_read_next_ms = now_ms() + BATTERY_READ_RETRY_MS;
    }
    unlock_state();
}

void request_battery_reads(uint32_t now)
{
    if (s_gattc_if == ESP_GATT_IF_NONE) {
        return;
    }
    for (int pass = 0; pass < UNI_HID_MAX_LINKS; pass++) {
        bool found = false;
        uint8_t bda[6] = {};
        uint16_t conn_id = 0;
        uint16_t handle = 0;
        lock_state();
        for (int i = 0; i < UNI_HID_MAX_LINKS; i++) {
            LinkSlot &l = s.links[i];
            if (!l.used || l.closing || !l.dev) {
                continue;
            }
            if (l.battery != BATTERY_UNKNOWN || l.battery_read_sent) {
                continue;
            }
            if ((int32_t)(now - l.battery_read_next_ms) < 0) {
                continue;
            }
            bool pending = false;
            for (int p = 0; p < UNI_HID_MAX_LINKS; p++) {
                if (s_batt_reads[p].used &&
                    memcmp(s_batt_reads[p].bda, l.bda, 6) == 0) {
                    pending = true;
                    break;
                }
            }
            if (pending) {
                continue;
            }
            const int dev_conn = l.dev->ble.conn_id;
            const uint16_t battery_handle = l.dev->ble.battery_handle;
            if (dev_conn < 0 || battery_handle == 0) {
                // Battery Service/characteristic not available.
                l.battery_read_sent = true;
                continue;
            }
            int free_slot = -1;
            for (int p = 0; p < UNI_HID_MAX_LINKS; p++) {
                if (!s_batt_reads[p].used) {
                    free_slot = p;
                    break;
                }
            }
            if (free_slot < 0) {
                continue;
            }
            BatteryReadPending &pr = s_batt_reads[free_slot];
            pr.used = true;
            pr.conn_id = (uint16_t)dev_conn;
            pr.handle = battery_handle;
            memcpy(pr.bda, l.bda, 6);
            l.battery_read_sent = true;
            memcpy(bda, l.bda, 6);
            conn_id = (uint16_t)dev_conn;
            handle = battery_handle;
            found = true;
            break;
        }
        unlock_state();
        if (!found) {
            break;
        }
        const esp_err_t err = esp_ble_gattc_read_char(
            s_gattc_if, conn_id, handle, ESP_GATT_AUTH_REQ_NO_MITM);
        if (err != ESP_OK) {
            lock_state();
            battery_pending_clear_locked(bda);
            unlock_state();
            battery_read_failed(bda);
        }
    }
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
        const uint8_t *bda = esp_hidh_dev_bda_get(param->open.dev);
        const char *name = esp_hidh_dev_name_get(param->open.dev);
        if (!bda) {
            break;
        }
        lock_state();
        const int idx = ensure_link_locked(bda, 0, param->open.dev, name);
        if (idx >= 0) {
            LinkSlot &l = s.links[idx];
            memset(l.report_data, 0, sizeof(l.report_data));
            l.report_count = 0;
            l.press_count = 0;
            l.report_id = 0;
            l.report_len = 0;
            l.usage[0] = '\0';
            l.encrypted = false;
            l.close_reason = 0;
            if (s.connecting && memcmp(s.connecting_bda, bda, 6) == 0) {
                l.addr_type = s.connecting_type;
            }
        }
        unlock_state();
        ESP_LOGI(TAG, "HID OPEN: %s (int free=%u largest=%u)",
                 name ? name : "S01",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL |
                                                   MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_largest_free_block(
                     MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        notify_ui();
        break;
    }
    case ESP_HIDH_INPUT_EVENT: {
        esp_hidh_dev_t *dev = param->input.dev;
        const uint8_t *bda = esp_hidh_dev_bda_get(dev);
        lock_state();
        int idx = find_link_by_dev_locked(dev);
        if (idx < 0 && bda) {
            idx = find_link_by_bda_locked(bda);
        }
        if (idx < 0 && bda) {
            idx = ensure_link_locked(bda, 0, dev, esp_hidh_dev_name_get(dev));
        }
        if (idx >= 0) {
            LinkSlot &l = s.links[idx];
            l.dev = dev;
            l.report_count++;
            l.report_id = param->input.report_id;
            l.report_len = param->input.length;
            const int n = param->input.length > UNI_HID_MAX_REPORT
                              ? UNI_HID_MAX_REPORT
                              : param->input.length;
            memset(l.report_data, 0, sizeof(l.report_data));
            bool any = false;
            if (param->input.data && n > 0) {
                memcpy(l.report_data, param->input.data, n);
                for (int i = 0; i < n; i++) {
                    if (param->input.data[i] != 0) {
                        any = true;
                    }
                }
            }
            if (any) {
                l.press_count++;
            }
            snprintf(l.usage, sizeof(l.usage), "%s",
                     esp_hid_usage_str(param->input.usage));
        }
        unlock_state();
        ESP_LOGI(TAG, "INPUT %s id=%u len=%u",
                 esp_hid_usage_str(param->input.usage),
                 (unsigned)param->input.report_id,
                 (unsigned)param->input.length);
        ESP_LOG_BUFFER_HEX(TAG, param->input.data, param->input.length);
        notify_ui();
        break;
    }
    case ESP_HIDH_CLOSE_EVENT: {
        esp_hidh_dev_t *dev = param->close.dev;
        const uint8_t *bda = esp_hidh_dev_bda_get(dev);
        bool removed = false;
        uint8_t rbda[6] = {};
        lock_state();
        int idx = find_link_by_dev_locked(dev);
        if (idx < 0 && bda) {
            idx = find_link_by_bda_locked(bda);
        }
        if (idx >= 0) {
            memcpy(rbda, s.links[idx].bda, 6);
            battery_pending_clear_locked(rbda);
            s.links[idx].close_reason = (uint8_t)param->close.reason;
            s.links[idx].used = false;
            s.links[idx].closing = false;
            s.links[idx].dev = nullptr;
            removed = true;
        }
        unlock_state();
        esp_hidh_dev_free(dev);
        ESP_LOGI(TAG, "HID CLOSE reason=0x%x", param->close.reason);
        if (removed) {
            ESP_LOGI(TAG, "link %02x:%02x:%02x:%02x:%02x:%02x closed",
                     rbda[0], rbda[1], rbda[2], rbda[3], rbda[4], rbda[5]);
            s_next_scan_ms = now_ms() + 300;
        }
        notify_ui();
        break;
    }
    case ESP_HIDH_BATTERY_EVENT:
        battery_store(esp_hidh_dev_bda_get(param->battery.dev),
                      param->battery.level, param->battery.dev,
                      esp_hidh_dev_name_get(param->battery.dev));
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

void close_dev_and_reap(esp_hidh_dev_t *dev)
{
    if (!dev) {
        return;
    }
    esp_hidh_dev_close(dev);
    if (!esp_hidh_dev_exists(dev)) {
        lock_state();
        const int idx = find_link_by_dev_locked(dev);
        if (idx >= 0) {
            s.links[idx].used = false;
            s.links[idx].closing = false;
            s.links[idx].dev = nullptr;
        }
        unlock_state();
    }
}

void stack_deinit(void)
{
    esp_hidh_dev_t *devs[UNI_HID_MAX_LINKS] = {};
    int n = 0;
    lock_state();
    for (int i = 0; i < UNI_HID_MAX_LINKS; i++) {
        if (s.links[i].used && s.links[i].dev) {
            s.links[i].closing = true;
            devs[n++] = s.links[i].dev;
        }
    }
    s.connecting = false;
    unlock_state();
    for (int i = 0; i < n; i++) {
        esp_hidh_dev_close(devs[i]);
    }
    for (int i = 0; i < 100; i++) {
        lock_state();
        bool any = false;
        for (int j = 0; j < UNI_HID_MAX_LINKS; j++) {
            if (s.links[j].used) {
                any = true;
            }
        }
        unlock_state();
        if (!any) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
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
    lock_state();
    memset(s.links, 0, sizeof(s.links));
    memset(s.devs, 0, sizeof(s.devs));
    memset(s_batt_reads, 0, sizeof(s_batt_reads));
    s.connecting = false;
    unlock_state();
    s_scanning = false;
    s_scan_params_ready = false;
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

void stop_scan_wait()
{
    if (!s_scanning) {
        return;
    }
    esp_ble_gap_stop_scanning();
    const uint32_t t0 = now_ms();
    while (s_scanning && (uint32_t)(now_ms() - t0) < SCAN_STOP_WAIT_MS) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    s_scanning = false;
}

// Reconcile active links with s_targets. Returns bitmask of work:
// bit 0 - a link was asked to close; bit 1 - targets dirty was cleared.
struct CloseList {
    esp_hidh_dev_t *devs[UNI_HID_MAX_LINKS];
    int count;
};

void reconcile_targets(CloseList *out)
{
    out->count = 0;
    lock_state();
    if (!s_targets_dirty) {
        unlock_state();
        return;
    }
    s_targets_dirty = false;
    int nonfixed_kept = 0;
    for (int i = 0; i < UNI_HID_MAX_LINKS; i++) {
        LinkSlot &l = s.links[i];
        if (!l.used || l.closing) {
            continue;
        }
        const bool is_fixed = target_is_fixed_any_locked(l.bda);
        bool keep = is_fixed;
        if (!is_fixed) {
            if (nonfixed_kept < s_targets.wildcard_count) {
                keep = true;
                nonfixed_kept++;
            }
        }
        if (!keep) {
            l.closing = true;
            if (l.dev && out->count < UNI_HID_MAX_LINKS) {
                out->devs[out->count++] = l.dev;
            } else if (!l.dev) {
                l.used = false;
            }
        }
    }
    unlock_state();
}

// Count missing fixed/wildcard links and open state. Must hold lock.
void count_targets_locked(uint32_t now, int *fixed_missing, int *wild_missing,
                          bool *fixed_seen, int *active_nonfixed)
{
    bool seen[UNI_HID_MAX_LINKS] = {};
    int nonfixed = 0;
    for (int i = 0; i < UNI_HID_MAX_LINKS; i++) {
        const LinkSlot &l = s.links[i];
        if (!l.used || l.closing) {
            continue;
        }
        bool matched = false;
        for (int t = 0; t < s_targets.fixed_count; t++) {
            if (memcmp(s_targets.fixed[t].bda, l.bda, 6) == 0) {
                seen[t] = true;
                matched = true;
                break;
            }
        }
        if (!matched) {
            nonfixed++;
        }
    }
    if (s.connecting) {
        for (int t = 0; t < s_targets.fixed_count; t++) {
            if (memcmp(s_targets.fixed[t].bda, s.connecting_bda, 6) == 0) {
                seen[t] = true;
            }
        }
    }
    int fm = 0;
    if (fixed_seen) {
        for (int t = 0; t < UNI_HID_MAX_LINKS; t++) {
            fixed_seen[t] = t < s_targets.fixed_count ? seen[t] : true;
        }
    }
    for (int t = 0; t < s_targets.fixed_count; t++) {
        if (!seen[t]) {
            fm++;
        }
    }
    int pending_wild = 0;
    if (s.connecting && !target_is_fixed_any_locked(s.connecting_bda)) {
        pending_wild = 1;
    }
    int wm = s_targets.wildcard_count - (nonfixed + pending_wild);
    if (wm < 0) {
        wm = 0;
    }
    *fixed_missing = fm;
    *wild_missing = wm;
    if (active_nonfixed) {
        *active_nonfixed = nonfixed;
    }
    (void)now;
}

bool link_exists_or_closing_locked(const uint8_t *bda)
{
    const int idx = find_link_by_bda_locked(bda);
    return idx >= 0 && s.links[idx].used &&
           (!s.links[idx].closing || s.links[idx].closing);
}

bool pick_connect_candidate(uint32_t now, uint8_t out_bda[6],
                            uint8_t *out_type, char out_name[32])
{
    bool found = false;
    lock_state();
    if (s_targets_dirty || has_closing_locked() || s.connecting) {
        unlock_state();
        return false;
    }
    int fm = 0;
    int wm = 0;
    bool fixed_seen[UNI_HID_MAX_LINKS] = {};
    count_targets_locked(now, &fm, &wm, fixed_seen, nullptr);

    // Fixed targets first.
    for (int t = 0; t < s_targets.fixed_count && !found; t++) {
        if (fixed_seen[t]) {
            continue;
        }
        const uint8_t *bda = s_targets.fixed[t].bda;
        if (backoff_active_locked(bda, now) || link_exists_or_closing_locked(bda)) {
            continue;
        }
        for (int i = 0; i < UNI_HID_MAX_DEVICES; i++) {
            const DevSlot &d = s.devs[i];
            if (!d.used || memcmp(d.bda, bda, 6) != 0) {
                continue;
            }
            if ((uint32_t)(now - d.seen_ms) > DEV_FRESH_MS) {
                continue;
            }
            memcpy(out_bda, d.bda, 6);
            *out_type = d.addr_type ? d.addr_type : s_targets.fixed[t].addr_type;
            snprintf(out_name, 32, "%s", d.name);
            found = true;
            break;
        }
    }

    // Wildcard S01 slots.
    if (!found && wm > 0) {
        int best = -1;
        for (int i = 0; i < UNI_HID_MAX_DEVICES; i++) {
            const DevSlot &d = s.devs[i];
            if (!d.used || !is_fob_name(d.name)) {
                continue;
            }
            if ((uint32_t)(now - d.seen_ms) > DEV_FRESH_MS) {
                continue;
            }
            if (link_exists_or_closing_locked(d.bda) ||
                target_is_fixed_any_locked(d.bda) ||
                backoff_active_locked(d.bda, now)) {
                continue;
            }
            if (best < 0 || d.rssi > s.devs[best].rssi) {
                best = i;
            }
        }
        if (best >= 0) {
            const DevSlot &d = s.devs[best];
            memcpy(out_bda, d.bda, 6);
            *out_type = d.addr_type;
            snprintf(out_name, 32, "%s", d.name);
            found = true;
        }
    }
    unlock_state();
    return found;
}

void bt_task(void *arg)
{
    (void)arg;
    if (!uni_radio_acquire_ble(3000, hid_force_shutdown)) {
        ESP_LOGW(TAG, "radio acquire failed: Wi-Fi busy");
        lock_state();
        s.fatal = true;
        snprintf(s.fatal_status, sizeof(s.fatal_status), "RADIO BUSY");
        s_task = nullptr;
        unlock_state();
        notify_ui();
        vTaskDelete(nullptr);
        return;
    }
    s_radio_held = true;

    const bool ok = stack_init();
    lock_state();
    if (!ok) {
        s.fatal = true;
        snprintf(s.fatal_status, sizeof(s.fatal_status), "BT INIT FAILED");
    } else {
        s.fatal = false;
        s.fatal_status[0] = '\0';
    }
    unlock_state();
    notify_ui();

    while (ok && !s_stop) {
        const uint32_t now = now_ms();

        CloseList close_list;
        reconcile_targets(&close_list);
        for (int i = 0; i < close_list.count; i++) {
            ESP_LOGI(TAG, "target change: closing extra HID link");
            close_dev_and_reap(close_list.devs[i]);
        }

        lock_state();
        const bool closing = has_closing_locked();
        const bool connecting = s.connecting;
        int fm = 0;
        int wm = 0;
        count_targets_locked(now, &fm, &wm, nullptr, nullptr);
        const int desired = s_targets.fixed_count + s_targets.wildcard_count;
        unlock_state();

        if (closing || connecting) {
            vTaskDelay(pdMS_TO_TICKS(POLL_MS));
            continue;
        }

        request_battery_reads(now);

        const bool need_more = (desired > 0) && (fm > 0 || wm > 0);
        if (!need_more) {
            if (s_scanning) {
                stop_scan_wait();
            }
        } else {
            // Scan window on/off.
            if (s_scanning &&
                (uint32_t)(now - s_scan_started_ms) >= SCAN_ON_MS) {
                stop_scan_wait();
                s_next_scan_ms = now + SCAN_OFF_MS;
            }
            if (!s_scanning && s_scan_params_ready &&
                (int32_t)(now - s_next_scan_ms) >= 0) {
                if (esp_ble_gap_start_scanning(0) != ESP_OK) {
                    s_next_scan_ms = now + 1000;
                } else {
                    s_scan_started_ms = now;
                    s_scanning = true;
                }
            }

            uint8_t bda[6] = {};
            uint8_t type = 0;
            char name[32] = {};
            if (pick_connect_candidate(now, bda, &type, name)) {
                stop_scan_wait();
                lock_state();
                s.connecting = true;
                memcpy(s.connecting_bda, bda, 6);
                s.connecting_type = type;
                unlock_state();
                notify_ui();

                ESP_LOGI(TAG,
                         "opening %02x:%02x:%02x:%02x:%02x:%02x '%s' (type %d, fixed=%d wild=%d)",
                         bda[0], bda[1], bda[2], bda[3], bda[4], bda[5], name,
                         type, fm, wm);
                esp_hidh_dev_t *dev = esp_hidh_dev_open(
                    bda, ESP_HID_TRANSPORT_BLE, type);
                lock_state();
                s.connecting = false;
                if (dev) {
                    const int idx = ensure_link_locked(
                        bda, type, dev, esp_hidh_dev_name_get(dev));
                    if (idx >= 0) {
                        if (s.links[idx].name[0] == '\0') {
                            snprintf(s.links[idx].name, sizeof(s.links[idx].name),
                                     "%s", name[0] ? name : FOB_NAME);
                        }
                    }
                    s_targets_dirty = true;  // re-check wildcard capacity
                    ESP_LOGI(TAG, "dev opened");
                } else {
                    ESP_LOGE(TAG, "dev open failed");
                    set_backoff_locked(bda, now_ms() + FAIL_BACKOFF_MS);
                    s_next_scan_ms = now_ms() + 600;
                }
                unlock_state();
                notify_ui();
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

bool uni_hid_host_set_targets(const uni_hid_target_t *fixed, int fixed_count,
                              int wildcard_count)
{
    if (!ensure_locks()) {
        return false;
    }
    if (fixed_count < 0 || wildcard_count < 0 ||
        fixed_count + wildcard_count > UNI_HID_MAX_LINKS) {
        return false;
    }
    if (fixed_count > 0 && fixed == nullptr) {
        return false;
    }
    for (int i = 0; i < fixed_count; i++) {
        if (bda_is_zero(fixed[i].bda)) {
            return false;
        }
    }
    lock_state();
    memset(&s_targets, 0, sizeof(s_targets));
    s_targets.fixed_count = fixed_count;
    s_targets.wildcard_count = wildcard_count;
    for (int i = 0; i < fixed_count; i++) {
        s_targets.fixed[i] = fixed[i];
    }
    clear_backoff_locked();
    if (s_task != nullptr) {
        s_targets_dirty = true;
    }
    unlock_state();
    if (s_task != nullptr) {
        notify_ui();
    }
    return true;
}

bool start_task_locked(void)
{
    s_stop = false;
    s_scan_params_ready = false;
    s_scanning = false;
    s_next_scan_ms = 0;
    s_scan_started_ms = 0;
    s.fatal = false;
    s.fatal_status[0] = '\0';
    s.connecting = false;
    memset(s.links, 0, sizeof(s.links));
    memset(s.devs, 0, sizeof(s.devs));
    memset(s_batt_reads, 0, sizeof(s_batt_reads));
    clear_backoff_locked();
    s_targets_dirty = true;
    s_acq = 1;
    const BaseType_t ret = xTaskCreatePinnedToCore(
        bt_task, "uni_hid", BT_TASK_STACK, nullptr, 5, &s_task, 0);
    if (ret != pdPASS) {
        s_task = nullptr;
        s_acq = 0;
        s.fatal = true;
        snprintf(s.fatal_status, sizeof(s.fatal_status), "NO TASK");
        return false;
    }
    return true;
}

bool uni_hid_host_acquire(void)
{
    if (!ensure_locks()) {
        return false;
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
    if (!ensure_locks()) {
        return false;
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
    memset(s.devs, 0, sizeof(s.devs));
    clear_backoff_locked();
    s_next_scan_ms = now_ms() + 100;
    s_targets_dirty = true;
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
    out->scanning = s_scanning;
    out->connecting = s.connecting;
    memcpy(out->connecting_bda, s.connecting_bda, 6);

    int count = 0;
    for (int i = 0; i < UNI_HID_MAX_LINKS; i++) {
        const LinkSlot &l = s.links[i];
        if (!l.used || l.closing) {
            continue;
        }
        uni_hid_link_t &d = out->links[count++];
        d.used = true;
        memcpy(d.bda, l.bda, 6);
        d.addr_type = l.addr_type;
        snprintf(d.name, sizeof(d.name), "%s", l.name);
        d.rssi = l.rssi;
        d.encrypted = l.encrypted;
        d.battery = l.battery;
        d.report_count = l.report_count;
        d.press_count = l.press_count;
        d.report_id = l.report_id;
        d.report_len = l.report_len;
        memcpy(d.report_data, l.report_data, sizeof(d.report_data));
        snprintf(d.usage, sizeof(d.usage), "%s", l.usage);
        d.close_reason = l.close_reason;
    }
    out->link_count = count;

    int dc = 0;
    for (int i = 0; i < UNI_HID_MAX_DEVICES; i++) {
        const DevSlot &d = s.devs[i];
        if (!d.used) {
            continue;
        }
        uni_hid_device_t &o = out->devices[dc++];
        snprintf(o.name, sizeof(o.name), "%s", d.name);
        memcpy(o.bda, d.bda, 6);
        o.addr_type = d.addr_type;
        o.rssi = d.rssi;
    }
    out->device_count = dc;

    if (s.fatal) {
        out->state = UNI_HID_STATE_ERROR;
        snprintf(out->status, sizeof(out->status), "%s",
                 s.fatal_status[0] ? s.fatal_status : "ERROR");
    } else {
        int fm = 0;
        int wm = 0;
        count_targets_locked(now_ms(), &fm, &wm, nullptr, nullptr);
        const int desired = s_targets.fixed_count + s_targets.wildcard_count;
        if (desired == 0) {
            out->state = UNI_HID_STATE_IDLE;
            snprintf(out->status, sizeof(out->status), "IDLE");
        } else if (s.connecting) {
            out->state = UNI_HID_STATE_CONNECTING;
            snprintf(out->status, sizeof(out->status), "CONNECTING...");
        } else if (fm == 0 && wm == 0) {
            out->state = UNI_HID_STATE_CONNECTED;
            snprintf(out->status, sizeof(out->status), "CONNECTED");
        } else {
            out->state = UNI_HID_STATE_SCANNING;
            snprintf(out->status, sizeof(out->status), "SCANNING...");
        }
    }
    unlock_state();
}
