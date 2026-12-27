#include "uni_agent_log.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__has_include)
#if __has_include("uni_agent_log_config.h")
#include "uni_agent_log_config.h"
#endif
#endif

#ifndef UNI_AGENT_LOG_ENABLED
#define UNI_AGENT_LOG_ENABLED 1
#endif

#ifndef UNI_AGENT_LOG_URL
#define UNI_AGENT_LOG_URL "https://control.otattcounter.ru/api/v1/agent-dev/logs/ingest"
#endif

#if !UNI_AGENT_LOG_ENABLED

void uni_agent_log_init(void) {}
bool uni_agent_log_available(void) { return false; }
esp_err_t uni_agent_log_arm_boot_capture(void) { return ESP_ERR_NOT_SUPPORTED; }
bool uni_agent_log_diag_active(void) { return false; }
bool uni_agent_log_suspend(uint32_t timeout_ms) { (void)timeout_ms; return true; }
void uni_agent_log_begin_deferred_capture(void) {}
void uni_agent_log_after_ble_release(void) {}
const char *uni_agent_log_deferred_status(void) { return ""; }
esp_err_t uni_agent_log_diag_start(void) { return ESP_ERR_NOT_SUPPORTED; }
void uni_agent_log_diag_stop(void) {}
uint32_t uni_agent_log_diag_remaining_ms(void) { return 0; }
const char *uni_agent_log_diag_status(void) { return "DISABLED"; }
const char *uni_agent_log_last_error(void) { return ""; }

#else

#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_crc.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "uni_diag_journal.h"
#include "uni_wifi.h"

namespace {

constexpr const char *TAG = "AGENT_LOG";
constexpr int RING_CAP = 192;
constexpr int MSG_MAX = 160;
constexpr int TAG_MAX = 16;
constexpr int PERSIST_CAP = 24;
constexpr int PERSIST_WRITE_CAP = 8;
constexpr int PERSIST_MSG_MAX = 80;
constexpr int PERSIST_TAG_MAX = 12;
constexpr uint16_t PERSIST_V2_VERSION = 2;
constexpr size_t PERSIST_HEADER_SIZE = 16;
constexpr size_t PERSIST_LINE_SIZE =
    4 + 1 + PERSIST_TAG_MAX + PERSIST_MSG_MAX; /* 97 */
constexpr size_t PERSIST_V2_MAX_SIZE =
    PERSIST_HEADER_SIZE + (size_t)PERSIST_CAP * PERSIST_LINE_SIZE;
constexpr size_t PERSIST_V2_WRITE_SIZE =
    PERSIST_HEADER_SIZE + (size_t)PERSIST_WRITE_CAP * PERSIST_LINE_SIZE;
/* Legacy in-memory structs as written by older firmware (xtensa ABI):
 * factory: 24 lines, 80-byte msg, 12-byte tag -> 100-byte stride;
 * custom:  12 lines, 64-byte msg, 12-byte tag -> 84-byte stride. */
constexpr size_t PERSIST_LEGACY_FACTORY_SIZE = 8 + 24 * 100;
constexpr size_t PERSIST_LEGACY_CUSTOM_SIZE = 8 + 12 * 84;
constexpr int JOURNAL_BATCH_MAX = 32;
constexpr int BATCH_MAX = 60;
constexpr uint32_t DIAG_SESSION_MS = 10 * 60 * 1000;
constexpr uint32_t DEFERRED_SESSION_MS = 30 * 1000;
constexpr uint32_t BOOT_CAPTURE_MS = 60 * 1000;
constexpr uint8_t BOOT_CAPTURE_MAX_TRIES = 5;
constexpr uint32_t NVS_FLUSH_INTERVAL_MS = 10000;
constexpr uint32_t BOOT_NVS_FLUSH_INTERVAL_MS = 500;
constexpr uint32_t ACTIVE_TASK_INTERVAL_MS = 100;
constexpr uint32_t IDLE_TASK_INTERVAL_MS = 1000;
constexpr uint32_t LOG_DEBOUNCE_MS = 50;
constexpr uint32_t HEARTBEAT_MS = 10000;
constexpr const char *NVS_NS = "crashlog";
constexpr const char *NVS_KEY = "tail";
constexpr const char *NVS_KEY_BOOT = "boot_diag";
constexpr const char *NVS_KEY_BOOT_TRIES = "boot_tries";

/* True while OTA owns flash (including the short start_task window before
 * ota_task sets UNI_WIFI_OTA_RUNNING). */
bool wifi_ota_flash_busy()
{
    const uni_wifi_state_t st = uni_wifi_get_state();
    if (st == UNI_WIFI_OTA_RUNNING) {
        return true;
    }
    if (!uni_wifi_is_busy()) {
        return false;
    }
    return st != UNI_WIFI_CONNECTING && st != UNI_WIFI_SCANNING;
}

struct LogLine {
    uint32_t seq;
    uint32_t t_ms;
    uint8_t level;
    char tag[TAG_MAX];
    char msg[MSG_MAX];
};

struct PrevLine {
    uint32_t t_ms;
    uint8_t level;
    char tag[TAG_MAX];
    char msg[MSG_MAX];
};

QueueHandle_t s_mutex;
LogLine *s_ring;
int s_head;
int s_count;
uint32_t s_next_seq = 1;
volatile int s_suspend;
TaskHandle_t volatile s_suspend_owner;
TaskHandle_t s_log_task;
volatile uint32_t s_batch_due_ms;
esp_http_client_handle_t s_http;
bool s_available;
bool s_initialized;
vprintf_like_t s_orig_vprintf;
bool s_dirty;
uint32_t s_last_flush_ms;
PrevLine *s_prev;
int s_prev_count;
bool s_prev_sent;
uint32_t s_sent_seq;
uint32_t s_dropped;
volatile bool s_diag_active;
volatile bool s_diag_stop;
volatile bool s_boot_capture;
bool s_boot_uploaded;
volatile bool s_deferred_pending;
volatile bool s_deferred_session;
uint8_t s_boot_tries;
uint32_t s_diag_deadline_ms;
uint32_t s_boot_deadline_ms;
char s_diag_status[96] = "IDLE";
char s_last_error[160] = "";
bool s_keepalive_held;
uint32_t s_batch_seq = 1;
uint32_t s_last_send_ms;
bool s_persist_locked; /* unknown blob format: never overwrite it */
bool s_persist_compact; /* old larger tail loaded; rewrite compact v2 */

uint32_t now_ms()
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void suspend_begin()
{
    if (s_suspend == 0) {
        s_suspend_owner = xTaskGetCurrentTaskHandle();
    }
    s_suspend = s_suspend + 1;
}

void suspend_end()
{
    if (s_suspend > 0) {
        s_suspend = s_suspend - 1;
    }
    if (s_suspend == 0) {
        s_suspend_owner = nullptr;
    }
}

bool capture_suppressed()
{
    return s_suspend > 0 &&
           xTaskGetCurrentTaskHandle() == s_suspend_owner;
}

void wake_log_task()
{
    if (s_log_task) {
        xTaskNotifyGive(s_log_task);
    }
}


void copy_str(char *dst, size_t dst_size, const char *src)
{
    if (!dst || dst_size == 0) {
        return;
    }
    if (!src) {
        src = "";
    }
    const size_t max = dst_size - 1;
    size_t n = 0;
    while (n < max && src[n] != '\0') {
        n++;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

const char *reset_reason_text(esp_reset_reason_t reason)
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

void set_status(const char *text)
{
    if (!text) {
        text = "";
    }
    if (s_deferred_session && strcmp(text, "IDLE") != 0) {
        snprintf(s_diag_status, sizeof(s_diag_status), "ОТПРАВКА ПОСЛЕ BLE");
    } else if (s_boot_capture && strcmp(text, "IDLE") != 0) {
        snprintf(s_diag_status, sizeof(s_diag_status), "BOOT %s", text);
    } else {
        snprintf(s_diag_status, sizeof(s_diag_status), "%s", text);
    }
}

void set_error(const char *text)
{
    snprintf(s_last_error, sizeof(s_last_error), "%s", text);
}

void ensure_nvs()
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
}

esp_err_t write_boot_state(bool armed, uint8_t tries)
{
    /* Never touch NVS while the OTA task is writing/verifying flash. */
    if (wifi_ota_flash_busy()) {
        return ESP_ERR_INVALID_STATE;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u8(h, NVS_KEY_BOOT, armed ? 1 : 0);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, NVS_KEY_BOOT_TRIES, tries);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

void read_boot_state(bool *armed, uint8_t *tries)
{
    *armed = false;
    *tries = 0;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    uint8_t value = 0;
    if (nvs_get_u8(h, NVS_KEY_BOOT, &value) == ESP_OK) {
        *armed = value != 0;
    }
    if (nvs_get_u8(h, NVS_KEY_BOOT_TRIES, &value) == ESP_OK) {
        *tries = value;
    }
    nvs_close(h);
}

void put_u16le(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

void put_u32le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

uint16_t get_u16le(const uint8_t *p)
{
    return (uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8);
}

uint32_t get_u32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void copy_field_str(char *dst, size_t dst_size, const uint8_t *src,
                    size_t src_len)
{
    if (!dst || dst_size == 0) {
        return;
    }
    size_t n = 0;
    const size_t max = dst_size - 1;
    while (n < max && n < src_len && src[n] != '\0') {
        dst[n] = (char)src[n];
        n++;
    }
    dst[n] = '\0';
}

bool load_prev_tail_v2(const uint8_t *buf, size_t size)
{
    if (size < PERSIST_HEADER_SIZE || !s_prev) {
        return false;
    }
    if (get_u32le(buf + 0) != 0x41474C47 ||
        get_u16le(buf + 4) != PERSIST_V2_VERSION) {
        return false;
    }
    const uint16_t count = get_u16le(buf + 6);
    const uint32_t declared = get_u32le(buf + 8);
    if (count > PERSIST_CAP || declared != size ||
        size != PERSIST_HEADER_SIZE + (size_t)count * PERSIST_LINE_SIZE) {
        return false;
    }
    uint32_t crc = esp_crc32_le(0, buf, 12);
    crc = esp_crc32_le(crc, buf + PERSIST_HEADER_SIZE,
                       (uint32_t)(size - PERSIST_HEADER_SIZE));
    if (get_u32le(buf + 12) != crc) {
        return false;
    }
    s_prev_count = count;
    for (int i = 0; i < count; i++) {
        const uint8_t *line =
            buf + PERSIST_HEADER_SIZE + (size_t)i * PERSIST_LINE_SIZE;
        s_prev[i].t_ms = get_u32le(line + 0);
        s_prev[i].level = line[4];
        copy_field_str(s_prev[i].tag, sizeof(s_prev[i].tag), line + 5,
                       PERSIST_TAG_MAX);
        copy_field_str(s_prev[i].msg, sizeof(s_prev[i].msg),
                       line + 5 + PERSIST_TAG_MAX, PERSIST_MSG_MAX);
    }
    return true;
}

bool load_prev_tail_legacy(const uint8_t *buf, size_t size, int cap,
                           size_t stride, size_t msg_len)
{
    if (!s_prev || get_u32le(buf + 0) != 0x41474C47) {
        return false;
    }
    const uint16_t count = get_u16le(buf + 4);
    if (count > cap || size != 8 + (size_t)cap * stride) {
        return false;
    }
    s_prev_count = count;
    for (int i = 0; i < count; i++) {
        const uint8_t *line = buf + 8 + (size_t)i * stride;
        s_prev[i].t_ms = get_u32le(line + 0);
        s_prev[i].level = line[4];
        copy_field_str(s_prev[i].tag, sizeof(s_prev[i].tag), line + 5,
                       PERSIST_TAG_MAX);
        copy_field_str(s_prev[i].msg, sizeof(s_prev[i].msg),
                       line + 5 + PERSIST_TAG_MAX, msg_len);
    }
    return true;
}

void load_prev_tail()
{
    if (!s_prev) {
        s_prev = (PrevLine *)heap_caps_calloc(
            sizeof(PrevLine) * (PERSIST_CAP + 1), 1, MALLOC_CAP_SPIRAM);
    }
    s_persist_locked = false;
    if (s_prev) {
        uint8_t *buf = (uint8_t *)heap_caps_malloc(
            PERSIST_LEGACY_FACTORY_SIZE, MALLOC_CAP_SPIRAM);
        if (buf) {
            nvs_handle_t h;
            if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
                size_t size = PERSIST_LEGACY_FACTORY_SIZE;
                const esp_err_t err = nvs_get_blob(h, NVS_KEY, buf, &size);
                if (err == ESP_OK && size > 0) {
                    bool loaded = load_prev_tail_v2(buf, size);
                    if (!loaded && size == PERSIST_LEGACY_FACTORY_SIZE) {
                        loaded = load_prev_tail_legacy(buf, size, 24, 100, 80);
                    }
                    if (!loaded && size == PERSIST_LEGACY_CUSTOM_SIZE) {
                        loaded = load_prev_tail_legacy(buf, size, 12, 84, 64);
                    }
                    if (!loaded) {
                        /* Unknown/corrupt tail: read-only for us, never erase
                         * or overwrite it. */
                        s_persist_locked = true;
                        ESP_LOGW(TAG, "unknown persist tail format size=%u, keeping untouched",
                                 (unsigned)size);
                    } else {
                        ESP_LOGI(TAG, "persist tail loaded size=%u count=%d",
                                 (unsigned)size, s_prev_count);
                        if (size > PERSIST_V2_WRITE_SIZE) {
                            s_persist_compact = true;
                        }
                    }
                } else if (err != ESP_ERR_NVS_NOT_FOUND &&
                           err != ESP_ERR_NVS_INVALID_LENGTH &&
                           err != ESP_OK) {
                    s_persist_locked = true;
                    ESP_LOGW(TAG, "persist tail read error: %s",
                             esp_err_to_name(err));
                } else if (err == ESP_ERR_NVS_INVALID_LENGTH) {
                    s_persist_locked = true;
                    ESP_LOGW(TAG, "persist tail too large (%u), keeping untouched",
                             (unsigned)size);
                }
                nvs_close(h);
            }
            heap_caps_free(buf);
        }
    }
    if (s_prev) {
        const char *reason = reset_reason_text(esp_reset_reason());
        if (s_prev_count < PERSIST_CAP) {
            PrevLine &line = s_prev[s_prev_count];
            line.t_ms = 0;
            line.level = 'I';
            copy_str(line.tag, sizeof(line.tag), "RESET");
            snprintf(line.msg, sizeof(line.msg), "reason: %.60s", reason);
            s_prev_count++;
        }
    }
}

void flush_nvs_if_due(bool force)
{
    if (uni_wifi_is_busy() ||
        uni_wifi_get_state() == UNI_WIFI_OTA_RUNNING) {
        return;
    }
    if ((!s_dirty && !s_persist_compact) || s_persist_locked) {
        return;
    }
    const uint32_t now = now_ms();
    const uint32_t interval = s_boot_capture ? BOOT_NVS_FLUSH_INTERVAL_MS
                                             : NVS_FLUSH_INTERVAL_MS;
    if (!force && !s_persist_compact &&
        now - s_last_flush_ms < interval) {
        return;
    }
    uint8_t *out = (uint8_t *)heap_caps_calloc(1, PERSIST_V2_WRITE_SIZE,
                                                MALLOC_CAP_SPIRAM);
    if (!out) {
        return;
    }
    size_t total = 0;
    suspend_begin();
    if (s_mutex && xSemaphoreTake(s_mutex, pdMS_TO_TICKS(200)) == pdTRUE) {
        /* Keep the NVS blob small: it must fit in one page, otherwise the
         * 24 KB NVS partition fills up and Wi-Fi/agent settings can no longer
         * be stored. Legacy tails (up to 24 lines) remain readable on load. */
        const int take =
            s_count < PERSIST_WRITE_CAP ? s_count : PERSIST_WRITE_CAP;
        if (take == 0) {
            /* Do not overwrite a loaded previous tail with an empty blob. */
            xSemaphoreGive(s_mutex);
            heap_caps_free(out);
            suspend_end();
            return;
        }
        total = PERSIST_HEADER_SIZE + (size_t)take * PERSIST_LINE_SIZE;
        put_u32le(out + 0, 0x41474C47);
        put_u16le(out + 4, PERSIST_V2_VERSION);
        put_u16le(out + 6, (uint16_t)take);
        put_u32le(out + 8, (uint32_t)total);
        for (int i = 0; i < take; i++) {
            const int idx = (s_head - take + i + RING_CAP) % RING_CAP;
            const LogLine &src = s_ring[idx];
            uint8_t *dst =
                out + PERSIST_HEADER_SIZE + (size_t)i * PERSIST_LINE_SIZE;
            put_u32le(dst + 0, src.t_ms);
            dst[4] = src.level;
            copy_str((char *)(dst + 5), PERSIST_TAG_MAX, src.tag);
            copy_str((char *)(dst + 5 + PERSIST_TAG_MAX),
                     PERSIST_MSG_MAX, src.msg);
        }
        uint32_t crc = esp_crc32_le(0, out, 12);
        crc = esp_crc32_le(crc, out + PERSIST_HEADER_SIZE,
                           (uint32_t)(total - PERSIST_HEADER_SIZE));
        put_u32le(out + 12, crc);
        xSemaphoreGive(s_mutex);
        if (uni_wifi_is_busy() ||
            uni_wifi_get_state() == UNI_WIFI_OTA_RUNNING) {
            heap_caps_free(out);
            suspend_end();
            return;
        }
        nvs_handle_t h;
        if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
            esp_err_t err = nvs_set_blob(h, NVS_KEY, out, total);
            if (err == ESP_ERR_NVS_NOT_ENOUGH_SPACE) {
                /* Free the old large blob first, then write the compact one. */
                (void)nvs_erase_key(h, NVS_KEY);
                (void)nvs_commit(h);
                err = nvs_set_blob(h, NVS_KEY, out, total);
            }
            if (err == ESP_OK) {
                err = nvs_commit(h);
                if (err == ESP_OK) {
                    s_dirty = false;
                    s_persist_compact = false;
                    s_last_flush_ms = now;
                }
            } else {
                ESP_LOGW(TAG, "persist tail write failed: %s (size=%u)",
                         esp_err_to_name(err), (unsigned)total);
            }
            nvs_close(h);
        }
    }
    suspend_end();
    heap_caps_free(out);
}

void capture_line(uint8_t level, const char *tag, const char *msg)
{
    if (!s_available || capture_suppressed() || !s_mutex) {
        return;
    }
    if (xSemaphoreTake(s_mutex, 0) != pdTRUE) {
        return;
    }
    const int idx = (s_head + s_count) % RING_CAP;
    if (s_count >= RING_CAP) {
        s_head = (s_head + 1) % RING_CAP;
        s_count = RING_CAP - 1;
        s_dropped++;
    }
    LogLine &line = s_ring[idx];
    line.seq = s_next_seq++;
    line.t_ms = now_ms();
    line.level = level;
    copy_str(line.tag, sizeof(line.tag), tag);
    copy_str(line.msg, sizeof(line.msg), msg);
    s_count++;
    s_dirty = true;
    bool wake = false;
    if (s_diag_active && s_log_task && s_batch_due_ms == 0) {
        s_batch_due_ms = now_ms() + LOG_DEBOUNCE_MS;
        wake = true;
    }
    xSemaphoreGive(s_mutex);
    if (wake) {
        xTaskNotifyGive(s_log_task);
    }
}

void parse_and_capture(char *buf)
{
    if (!buf || !buf[0]) {
        return;
    }
    size_t len = strlen(buf);
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) {
        buf[--len] = '\0';
    }
    if (len == 0) {
        return;
    }
    uint8_t level = 'I';
    if ((buf[0] == 'E' || buf[0] == 'W' || buf[0] == 'I' ||
         buf[0] == 'D' || buf[0] == 'V') && buf[1] == ' ') {
        level = (uint8_t)buf[0];
    }
    const char *tag = "";
    char *msg = buf;
    char *open = strchr(buf, '(');
    char *close = open ? strchr(open, ')') : nullptr;
    if (open && close && close[1] == ' ') {
        msg = close + 2;
        char *colon = strchr(msg, ':');
        if (colon) {
            *colon = '\0';
            tag = msg;
            while (*tag == ' ') {
                tag++;
            }
            msg = colon + 1;
            while (*msg == ' ') {
                msg++;
            }
        }
    }
    capture_line(level, tag, msg);
}

int agent_log_vprintf(const char *fmt, va_list args)
{
    char buf[256];
    va_list copy;
    va_copy(copy, args);
    const int len = vsnprintf(buf, sizeof(buf), fmt, copy);
    va_end(copy);
    const int ret = s_orig_vprintf ? s_orig_vprintf(fmt, args)
                                   : vprintf(fmt, args);
    if (len > 0) {
        parse_and_capture(buf);
    }
    return ret;
}

int get_mac_str(char *out, size_t len)
{
    uint8_t mac[6] = {};
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
        snprintf(out, len, "00:00:00:00:00:00");
        return -1;
    }
    return snprintf(out, len, "%02x:%02x:%02x:%02x:%02x:%02x",
                    mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void http_client_reset()
{
    if (s_http) {
        esp_http_client_cleanup(s_http);
        s_http = nullptr;
    }
}

esp_http_client_handle_t http_client_ensure()
{
    if (s_http) {
        return s_http;
    }
    esp_http_client_config_t cfg = {};
    cfg.url = UNI_AGENT_LOG_URL;
    cfg.method = HTTP_METHOD_POST;
    cfg.timeout_ms = 10000;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.buffer_size = 2048;
    cfg.keep_alive_enable = true;
    cfg.keep_alive_idle = 5;
    cfg.keep_alive_interval = 5;
    cfg.keep_alive_count = 3;
    s_http = esp_http_client_init(&cfg);
    if (s_http) {
        esp_http_client_set_header(s_http, "Content-Type", "application/json");
    }
    return s_http;
}

int send_batch(const LogLine *lines, int count, bool prev, const PrevLine *prev_lines,
               int prev_count, bool heartbeat)
{
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return -1;
    }
    char mac[20];
    get_mac_str(mac, sizeof(mac));
    const esp_app_desc_t *app = esp_app_get_description();
    cJSON_AddStringToObject(root, "mac", mac);
    cJSON_AddStringToObject(root, "fw", app && app->version[0] ? app->version : "0.0.0");
    cJSON_AddNumberToObject(root, "seq", s_batch_seq++);
    cJSON_AddNumberToObject(root, "dropped", s_dropped);
    cJSON *arr = cJSON_AddArrayToObject(root, "lines");
    int added = 0;
    if (prev && prev_lines && prev_count > 0) {
        for (int i = 0; i < prev_count; i++) {
            cJSON *item = cJSON_CreateObject();
            cJSON_AddNumberToObject(item, "t", prev_lines[i].t_ms);
            char lvl[2] = {(char)prev_lines[i].level, 0};
            cJSON_AddStringToObject(item, "lvl", lvl);
            cJSON_AddStringToObject(item, "tag", prev_lines[i].tag);
            cJSON_AddStringToObject(item, "msg", prev_lines[i].msg);
            cJSON_AddBoolToObject(item, "prev", 1);
            cJSON_AddItemToArray(arr, item);
            added++;
        }
    }
    if (lines && count > 0) {
        for (int i = 0; i < count; i++) {
            cJSON *item = cJSON_CreateObject();
            cJSON_AddNumberToObject(item, "t", lines[i].t_ms);
            char lvl[2] = {(char)lines[i].level, 0};
            cJSON_AddStringToObject(item, "lvl", lvl);
            cJSON_AddStringToObject(item, "tag", lines[i].tag);
            cJSON_AddStringToObject(item, "msg", lines[i].msg);
            cJSON_AddBoolToObject(item, "prev", 0);
            cJSON_AddItemToArray(arr, item);
            added++;
        }
    }
    if (added == 0 && heartbeat) {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddNumberToObject(item, "t", now_ms());
        cJSON_AddStringToObject(item, "lvl", "I");
        cJSON_AddStringToObject(item, "tag", "DIAG");
        cJSON_AddStringToObject(item, "msg", "session alive");
        cJSON_AddBoolToObject(item, "prev", 0);
        cJSON_AddItemToArray(arr, item);
        added++;
    }
    char *body = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!body) {
        return -1;
    }
    const size_t body_len = strlen(body);
    if (body_len > 60000) {
        free(body);
        return -2;
    }

    suspend_begin();
    int result = -1;
    esp_http_client_handle_t client = http_client_ensure();
    if (client) {
        const esp_err_t set_err =
            esp_http_client_set_post_field(client, body, (int)body_len);
        if (set_err == ESP_OK) {
            const esp_err_t err = esp_http_client_perform(client);
            if (err == ESP_OK) {
                result = esp_http_client_get_status_code(client);
            } else {
                http_client_reset();
            }
        } else {
            http_client_reset();
        }
    }
    free(body);
    suspend_end();
    return result;
}

int send_journal_batch()
{
    uni_diag_entry_t *entries = (uni_diag_entry_t *)heap_caps_calloc(
        JOURNAL_BATCH_MAX, sizeof(uni_diag_entry_t), MALLOC_CAP_SPIRAM);
    if (!entries) {
        return -1;
    }
    const int count =
        uni_diag_journal_read_unsent(entries, JOURNAL_BATCH_MAX);
    if (count <= 0) {
        heap_caps_free(entries);
        return 0;
    }

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        heap_caps_free(entries);
        return -1;
    }
    char mac[20];
    get_mac_str(mac, sizeof(mac));
    const esp_app_desc_t *app = esp_app_get_description();
    cJSON_AddStringToObject(root, "mac", mac);
    cJSON_AddStringToObject(root, "fw",
                            app && app->version[0] ? app->version : "0.0.0");
    cJSON_AddNumberToObject(root, "seq", s_batch_seq++);
    cJSON_AddNumberToObject(root, "dropped", s_dropped);
    cJSON *arr = cJSON_AddArrayToObject(root, "lines");
    for (int i = 0; i < count; i++) {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddNumberToObject(item, "t", entries[i].uptime_ms);
        char lvl[2] = {(char)entries[i].level, 0};
        cJSON_AddStringToObject(item, "lvl", lvl);
        cJSON_AddStringToObject(item, "tag", entries[i].tag);
        char upload_msg[UNI_DIAG_MSG_MAX + 40];
        snprintf(upload_msg, sizeof(upload_msg), "b=%08lx up=%lu %s",
                 (unsigned long)entries[i].boot_id,
                 (unsigned long)entries[i].uptime_ms, entries[i].msg);
        cJSON_AddStringToObject(item, "msg", upload_msg);
        cJSON_AddBoolToObject(item, "prev", 0);
        cJSON_AddItemToArray(arr, item);
    }
    char *body = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!body) {
        heap_caps_free(entries);
        return -1;
    }
    const size_t body_len = strlen(body);
    if (body_len > 60000) {
        free(body);
        heap_caps_free(entries);
        return -2;
    }

    suspend_begin();
    int result = -1;
    esp_http_client_handle_t client = http_client_ensure();
    if (client) {
        const esp_err_t set_err =
            esp_http_client_set_post_field(client, body, (int)body_len);
        if (set_err == ESP_OK) {
            const esp_err_t err = esp_http_client_perform(client);
            if (err == ESP_OK) {
                result = esp_http_client_get_status_code(client);
            } else {
                http_client_reset();
            }
        } else {
            http_client_reset();
        }
    }
    free(body);
    suspend_end();

    if (result >= 200 && result < 300) {
        for (int i = 0; i < count; i++) {
            const esp_err_t err =
                uni_diag_journal_mark_sent(entries[i].seq);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "journal mark_sent seq=%lu failed: %s",
                         (unsigned long)entries[i].seq,
                         esp_err_to_name(err));
            }
        }
    }
    heap_caps_free(entries);
    return result;
}

void diag_cleanup()
{
    if (s_keepalive_held) {
        s_keepalive_held = false;
        uni_wifi_keepalive_release();
        uint32_t waited = 0;
        while (uni_wifi_is_busy() && waited < 5000) {
            vTaskDelay(pdMS_TO_TICKS(100));
            waited += 100;
        }
        uni_wifi_stop();
    }
    const bool was_deferred = s_deferred_session;
    s_diag_active = false;
    s_diag_stop = false;
    s_boot_capture = false;
    s_boot_uploaded = false;
    s_deferred_session = false;
    if (was_deferred) {
        s_deferred_pending = false;
    }
    s_batch_due_ms = 0;
    http_client_reset();
    set_status("IDLE");
}

bool has_unsent_logs()
{
    bool unsent = false;
    if (!s_mutex) {
        return false;
    }
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        if (s_prev_count > 0 && !s_prev_sent) {
            unsent = true;
        }
        if (!unsent && s_count > 0) {
            const int idx = (s_head + s_count - 1) % RING_CAP;
            if (s_ring[idx].seq > s_sent_seq) {
                unsent = true;
            }
        }
        xSemaphoreGive(s_mutex);
    }
    if (uni_diag_journal_unsent_count() > 0) {
        unsent = true;
    }
    return unsent;
}

void finish_boot_capture(bool success)
{
    if (!s_boot_capture) {
        return;
    }
    const uint8_t try_no = s_boot_tries;
    const bool uploaded = s_boot_uploaded;
    s_boot_capture = false;
    s_boot_uploaded = false;
    if (success) {
        if (wifi_ota_flash_busy()) {
            ESP_LOGI(TAG, "boot capture ok try=%u, disarm deferred during OTA",
                     (unsigned)try_no);
            uni_diag_journal_logf('I', "BOOTLOG",
                                  "boot capture ok try=%u deferred during ota",
                                  (unsigned)try_no);
        } else {
            const esp_err_t err = write_boot_state(false, 0);
            s_boot_tries = 0;
            if (err == ESP_OK) {
                ESP_LOGI(TAG, "boot capture ok try=%u uploaded=%d",
                         (unsigned)try_no, uploaded ? 1 : 0);
                uni_diag_journal_logf('I', "BOOTLOG",
                                      "boot capture ok try=%u uploaded=%d",
                                      (unsigned)try_no, uploaded ? 1 : 0);
            } else {
                ESP_LOGW(TAG, "boot capture ok, disarm failed: %s",
                         esp_err_to_name(err));
                uni_diag_journal_logf('W', "BOOTLOG",
                                      "boot capture disarm failed: %s",
                                      esp_err_to_name(err));
            }
        }
    } else {
        ESP_LOGW(TAG, "boot capture incomplete try=%u/%u uploaded=%d",
                 (unsigned)try_no, (unsigned)BOOT_CAPTURE_MAX_TRIES,
                 uploaded ? 1 : 0);
        uni_diag_journal_logf('W', "BOOTLOG",
                              "boot capture incomplete try=%u/%u uploaded=%d",
                              (unsigned)try_no,
                              (unsigned)BOOT_CAPTURE_MAX_TRIES,
                              uploaded ? 1 : 0);
    }
}

void agent_log_task(void *arg)
{
    (void)arg;
    bool first_loop = true;
    bool immediate_next = false;
    while (true) {
        if (!first_loop && !immediate_next) {
            const uint32_t wait_ms = s_diag_active ? ACTIVE_TASK_INTERVAL_MS
                                                   : IDLE_TASK_INTERVAL_MS;
            const uint32_t notified =
                ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait_ms));
            if (s_diag_active && notified) {
                const uint32_t due = s_batch_due_ms;
                if (due != 0) {
                    const int32_t rem = (int32_t)(due - now_ms());
                    if (rem > 0) {
                        vTaskDelay(pdMS_TO_TICKS((uint32_t)rem));
                    }
                }
            }
        }
        first_loop = false;
        immediate_next = false;
        flush_nvs_if_due(false);

        if (!s_diag_active) {
            if (s_keepalive_held) {
                diag_cleanup();
            }
            continue;
        }
        if (s_diag_stop) {
            if (s_boot_capture) {
                ESP_LOGW(TAG, "boot capture stopped");
            }
            diag_cleanup();
            continue;
        }
        if (uni_wifi_is_ble_locked()) {
            set_error("wifi locked for ble");
            set_status("BLE ACTIVE");
            diag_cleanup();
            continue;
        }
        const uint32_t now = now_ms();
        const bool boot_expired = s_boot_capture && now >= s_boot_deadline_ms;
        if (!s_boot_capture && now >= s_diag_deadline_ms) {
            diag_cleanup();
            continue;
        }
        if (s_deferred_session && !has_unsent_logs()) {
            s_deferred_pending = false;
            s_deferred_session = false;
            diag_cleanup();
            continue;
        }
        if (!s_keepalive_held) {
            const esp_err_t wifi_err = uni_wifi_init();
            if (wifi_err != ESP_OK) {
                set_error("wifi init failed");
                set_status("WIFI ERROR");
                if (s_boot_capture) {
                    finish_boot_capture(false);
                }
                diag_cleanup();
                continue;
            }
            uni_wifi_keepalive_acquire();
            s_keepalive_held = true;
        }
        if (!uni_wifi_is_connected()) {
            if (boot_expired) {
                finish_boot_capture(false);
                diag_cleanup();
                continue;
            }
            if (!uni_wifi_has_credentials()) {
                set_error("no wifi credentials");
                set_status("NO WI-FI");
                if (s_boot_capture) {
                    finish_boot_capture(false);
                }
                diag_cleanup();
                continue;
            }
            set_status("CONNECTING");
            uni_wifi_connect_background();
            for (int i = 0; i < 200 && s_diag_active && !s_diag_stop; i++) {
                vTaskDelay(pdMS_TO_TICKS(100));
                flush_nvs_if_due(false);
                if (uni_wifi_is_connected()) {
                    break;
                }
                if (s_boot_capture && now_ms() >= s_boot_deadline_ms) {
                    break;
                }
                if (!uni_wifi_is_busy() && !uni_wifi_is_connected()) {
                    break;
                }
            }
            if (!uni_wifi_is_connected()) {
                set_error("wifi connect failed");
                set_status("WIFI ERROR");
                if (s_boot_capture) {
                    finish_boot_capture(false);
                }
                diag_cleanup();
                continue;
            }
            s_last_send_ms = now_ms();
        }

        set_status("SENDING");
        bool sent_any = false;
        if (!s_prev_sent && s_prev && s_prev_count > 0) {
            int rc = send_batch(nullptr, 0, true, s_prev, s_prev_count, false);
            if (rc >= 200 && rc < 300) {
                s_prev_sent = true;
                sent_any = true;
                s_last_error[0] = '\0';
                if (s_boot_capture) {
                    s_boot_uploaded = true;
                }
                s_last_send_ms = now_ms();
            } else {
                snprintf(s_last_error, sizeof(s_last_error), "ingest prev HTTP %d", rc);
                if (rc == 403) {
                    set_status("MAC NOT BOUND");
                } else {
                    set_status("RETRY");
                }
                if (s_boot_capture && now_ms() >= s_boot_deadline_ms) {
                    finish_boot_capture(false);
                    diag_cleanup();
                } else {
                    vTaskDelay(pdMS_TO_TICKS(3000));
                }
                continue;
            }
        }

        if (uni_diag_journal_unsent_count() > 0) {
            const int rc = send_journal_batch();
            if (rc >= 200 && rc < 300) {
                sent_any = true;
                if (s_boot_capture) {
                    s_boot_uploaded = true;
                }
                s_last_error[0] = '\0';
                s_last_send_ms = now_ms();
            } else {
                snprintf(s_last_error, sizeof(s_last_error),
                         "journal ingest HTTP %d", rc);
                set_status(rc == 403 ? "MAC NOT BOUND" : "RETRY");
                if (s_boot_capture && now_ms() >= s_boot_deadline_ms) {
                    finish_boot_capture(false);
                    diag_cleanup();
                } else {
                    vTaskDelay(pdMS_TO_TICKS(3000));
                }
                continue;
            }
        }

        LogLine *batch = (LogLine *)heap_caps_calloc(sizeof(LogLine) * BATCH_MAX,
                                                     1, MALLOC_CAP_SPIRAM);
        if (!batch) {
            set_error("no memory");
            set_status("ERROR");
            if (s_boot_capture && now_ms() >= s_boot_deadline_ms) {
                finish_boot_capture(false);
                diag_cleanup();
            } else {
                vTaskDelay(pdMS_TO_TICKS(2000));
            }
            continue;
        }
        if (s_mutex && xSemaphoreTake(s_mutex, pdMS_TO_TICKS(200)) == pdTRUE) {
            s_batch_due_ms = 0;
            int count = 0;
            int start = 0;
            for (int i = 0; i < s_count; i++) {
                const int idx = (s_head + i) % RING_CAP;
                if (s_ring[idx].seq > s_sent_seq) {
                    start = i;
                    break;
                }
                start = s_count;
            }
            for (int i = start; i < s_count && count < BATCH_MAX; i++) {
                const int idx = (s_head + i) % RING_CAP;
                if (s_ring[idx].seq > s_sent_seq) {
                    batch[count++] = s_ring[idx];
                }
            }
            if (count > 0 && batch[0].seq > s_sent_seq + 1) {
                s_dropped += batch[0].seq - s_sent_seq - 1;
            }
            xSemaphoreGive(s_mutex);
            if (count > 0) {
                int rc = send_batch(batch, count, false, nullptr, 0, false);
                if (rc >= 200 && rc < 300) {
                    s_sent_seq = batch[count - 1].seq;
                    sent_any = true;
                    if (s_boot_capture) {
                        s_boot_uploaded = true;
                    }
                    s_last_send_ms = now_ms();
                    s_last_error[0] = '\0';
                } else {
                    snprintf(s_last_error, sizeof(s_last_error), "ingest HTTP %d", rc);
                    set_status(rc == 403 ? "MAC NOT BOUND" : "RETRY");
                }
            } else if (now_ms() - s_last_send_ms >= HEARTBEAT_MS) {
                int rc = send_batch(nullptr, 0, false, nullptr, 0, true);
                if (rc >= 200 && rc < 300) {
                    s_last_send_ms = now_ms();
                    sent_any = true;
                }
            }
        }
        heap_caps_free(batch);
        if (sent_any) {
            set_status("ACTIVE");
        }
        if (s_deferred_session && sent_any && !has_unsent_logs()) {
            ESP_LOGI(TAG, "deferred upload complete");
            s_deferred_pending = false;
            s_deferred_session = false;
            diag_cleanup();
            continue;
        }
        if (sent_any && has_unsent_logs()) {
            immediate_next = true;
        }
        if (s_boot_capture && now_ms() >= s_boot_deadline_ms) {
            const bool success = s_boot_uploaded &&
                                 (s_prev_count == 0 || s_prev_sent) &&
                                 s_last_error[0] == '\0';
            finish_boot_capture(success);
            diag_cleanup();
        } else if (!s_diag_active) {
            diag_cleanup();
        }
    }
}

}  // namespace

void uni_agent_log_init(void)
{
    if (s_initialized) {
        return;
    }
    s_initialized = true;
    s_mutex = xSemaphoreCreateMutex();
    s_ring = (LogLine *)heap_caps_calloc(RING_CAP, sizeof(LogLine), MALLOC_CAP_SPIRAM);
    if (!s_mutex || !s_ring) {
        ESP_LOGW(TAG, "no memory for log ring (psram)");
        return;
    }
    s_available = true;
    (void)uni_diag_journal_init();
    ensure_nvs();
    load_prev_tail();
    s_orig_vprintf = esp_log_set_vprintf(agent_log_vprintf);
    s_last_flush_ms = now_ms();

    bool boot_armed = false;
    uint8_t boot_tries = 0;
    read_boot_state(&boot_armed, &boot_tries);
    bool boot_exhausted = false;
    if (boot_armed) {
        if (boot_tries >= BOOT_CAPTURE_MAX_TRIES) {
            boot_exhausted = true;
            write_boot_state(false, 0);
        } else {
            boot_tries++;
            s_boot_tries = boot_tries;
            write_boot_state(true, boot_tries);
            s_boot_capture = true;
            s_boot_uploaded = false;
            s_diag_stop = false;
            s_diag_active = true;
            s_boot_deadline_ms = now_ms() + BOOT_CAPTURE_MS;
            set_status("STARTING");
        }
    }
    if (s_boot_capture) {
        const esp_app_desc_t *app = esp_app_get_description();
        ESP_LOGI(TAG, "boot capture start fw=%s reset=%s try=%u/%u",
                 app && app->version[0] ? app->version : "?",
                 reset_reason_text(esp_reset_reason()),
                 (unsigned)s_boot_tries, (unsigned)BOOT_CAPTURE_MAX_TRIES);
    } else if (boot_exhausted) {
        ESP_LOGW(TAG, "boot capture attempts exhausted");
    }
    xTaskCreate(agent_log_task, "uni_agent_log", 6144, nullptr, 2,
                &s_log_task);
}

bool uni_agent_log_available(void)
{
    return s_available;
}

esp_err_t uni_agent_log_arm_boot_capture(void)
{
    if (!s_initialized || !s_available) {
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t err = write_boot_state(true, 0);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "boot capture armed");
        uni_diag_journal_log('I', "BOOTLOG", "boot capture armed");
    } else {
        ESP_LOGW(TAG, "boot capture arm failed: %s", esp_err_to_name(err));
    }
    return err;
}

bool uni_agent_log_diag_active(void)
{
    return s_diag_active;
}

void uni_agent_log_begin_deferred_capture(void)
{
    if (!s_available) {
        return;
    }
    s_deferred_pending = true;
    ESP_LOGI(TAG, "BLE active: logs buffered");
}

void uni_agent_log_after_ble_release(void)
{
    if (!s_available || !s_deferred_pending) {
        return;
    }
    if (uni_wifi_is_ble_locked() || s_diag_active) {
        return;
    }
    s_boot_capture = false;
    s_boot_uploaded = false;
    s_batch_due_ms = 0;
    s_deferred_session = true;
    s_diag_stop = false;
    s_diag_deadline_ms = now_ms() + DEFERRED_SESSION_MS;
    s_diag_active = true;
    set_error("");
    set_status("ОТПРАВКА ПОСЛЕ BLE");
    ESP_LOGI(TAG, "deferred upload scheduled after BLE");
    wake_log_task();
}

const char *uni_agent_log_deferred_status(void)
{
    if (!s_available) {
        return "";
    }
    if (s_deferred_session) {
        return "ОТПРАВКА ПОСЛЕ BLE";
    }
    if (s_deferred_pending && uni_wifi_is_ble_locked()) {
        return "ЛОГИ В БУФЕРЕ (BLE)";
    }
    return "";
}

bool uni_agent_log_suspend(uint32_t timeout_ms)
{
    if (!s_initialized || !s_available) {
        return true;
    }
    if (!s_diag_active && !s_keepalive_held) {
        return true;
    }
    s_diag_stop = true;
    wake_log_task();
    uint32_t waited = 0;
    while ((s_diag_active || s_keepalive_held) && waited < timeout_ms) {
        vTaskDelay(pdMS_TO_TICKS(20));
        waited += 20;
    }
    const bool ok = !s_diag_active && !s_keepalive_held;
    if (!ok) {
        ESP_LOGW(TAG, "suspend timeout");
    }
    return ok;
}

esp_err_t uni_agent_log_diag_start(void)
{
    if (!s_available) {
        return ESP_ERR_INVALID_STATE;
    }
    if (uni_wifi_is_ble_locked()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_diag_active) {
        return ESP_OK;
    }
    s_boot_capture = false;
    s_boot_uploaded = false;
    s_batch_due_ms = 0;
    s_diag_stop = false;
    s_diag_deadline_ms = now_ms() + DIAG_SESSION_MS;
    s_diag_active = true;
    set_error("");
    set_status("STARTING");
    wake_log_task();
    return ESP_OK;
}

void uni_agent_log_diag_stop(void)
{
    if (s_diag_active) {
        s_diag_stop = true;
        set_status("STOPPING");
        wake_log_task();
    }
}

uint32_t uni_agent_log_diag_remaining_ms(void)
{
    if (!s_diag_active) {
        return 0;
    }
    const uint32_t now = now_ms();
    const uint32_t deadline = s_boot_capture ? s_boot_deadline_ms
                                             : s_diag_deadline_ms;
    return deadline > now ? deadline - now : 0;
}

const char *uni_agent_log_diag_status(void)
{
    return s_diag_status;
}

const char *uni_agent_log_last_error(void)
{
    return s_last_error;
}

#endif
