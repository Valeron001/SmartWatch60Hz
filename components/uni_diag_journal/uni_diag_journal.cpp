#include "uni_diag_journal.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_crc.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

namespace {

constexpr const char *TAG = "DIAG_JOURNAL";

/* Raw partition ring: 14 x 4 KiB sectors, 32 B sector header, 18 x 224 B
 * slots per sector (252 records). All multi-byte fields are little-endian. */
constexpr uint32_t SECTOR_MAGIC = 0x444A5331u;   /* "DJS1" */
constexpr uint32_t RECORD_MAGIC = 0x444A5231u;   /* "DJR1" */
constexpr uint16_t FORMAT_VERSION = 1;
constexpr uint32_t SECTOR_SIZE = 4096;
constexpr uint32_t SECTOR_HEADER_SIZE = 32;
constexpr uint32_t SLOT_SIZE = 224;
constexpr uint32_t SLOT_HEADER_SIZE = 48;
constexpr uint32_t SLOTS_PER_SECTOR =
    (SECTOR_SIZE - SECTOR_HEADER_SIZE) / SLOT_SIZE; /* 18 */
constexpr int MAX_SECTORS = 32;
constexpr uint32_t FLAG_SENT = 0x1u;
constexpr uint32_t MSG_CAP = SLOT_SIZE - SLOT_HEADER_SIZE; /* 176 */

constexpr uint8_t SOURCE_MAIN = 0;
constexpr uint8_t SOURCE_RECOVERY = 1;

/* NVS fallback when the diag partition is absent. */
constexpr const char *NVS_NS = "diag_jr";
constexpr const char *NVS_KEY = "ring";
constexpr uint32_t NVS_MAGIC = 0x444A4E32u; /* "DJN2" */
constexpr uint16_t NVS_VERSION = 1;
constexpr int NVS_CAP = 8;
constexpr uint32_t NVS_REC_SIZE =
    4 + 4 + 4 + 4 + 1 + 1 + UNI_DIAG_TAG_MAX + MSG_CAP; /* 206 */
constexpr uint32_t NVS_MAX_SIZE = 16 + NVS_CAP * NVS_REC_SIZE;

/* RTC_NOINIT breadcrumb: last boot stage reached before a reset. */
constexpr uint32_t RTC_MAGIC = 0x444A5243u; /* "DJRC" */
RTC_NOINIT_ATTR uint32_t s_rtc_magic;
RTC_NOINIT_ATTR uint32_t s_rtc_boot_id;
RTC_NOINIT_ATTR uint32_t s_rtc_seq;
RTC_NOINIT_ATTR char s_rtc_stage[24];

enum class Mode : uint8_t { None = 0, Raw, Nvs };

Mode s_mode = Mode::None;
bool s_initialized;
bool s_init_done;
esp_err_t s_init_err = ESP_ERR_INVALID_STATE;
SemaphoreHandle_t s_lock;
const esp_partition_t *s_part;
int s_sector_count;
int s_active_sector;
uint32_t s_active_gen;
int s_next_slot;
uint32_t s_next_seq = 1;
int s_unsent_count;
uint32_t s_boot_id = 1;
uint8_t s_source = SOURCE_MAIN;
volatile bool s_nvs_blocked;
bool s_nvs_ok;
bool s_heartbeat_started;

/* NVS fallback RAM mirror. */
struct NvsRecord {
    uint32_t seq;
    uint32_t boot_id;
    uint32_t uptime_ms;
    uint32_t flags;
    uint8_t level;
    uint8_t source;
    char tag[UNI_DIAG_TAG_MAX];
    char msg[MSG_CAP];
};
NvsRecord s_nvs_recs[NVS_CAP];
int s_nvs_count;
uint32_t s_nvs_next_seq = 1;
uint8_t s_nvs_buf[NVS_MAX_SIZE];

char s_prev_stage[24];
uint32_t s_prev_boot_id;
uint32_t s_prev_seq;
bool s_have_prev_stage;

/* ---------------- little-endian helpers ---------------- */

void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8);
}

uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

uint32_t now_ms()
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void copy_bounded(char *dst, size_t dst_size, const char *src)
{
    if (!dst || dst_size == 0) {
        return;
    }
    size_t i = 0;
    if (src) {
        while (i + 1 < dst_size && src[i] != '\0') {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

void copy_field(char *dst, size_t dst_size, const uint8_t *src, size_t src_size)
{
    if (!dst || dst_size == 0) {
        return;
    }
    size_t n = 0;
    const size_t max = dst_size - 1;
    while (n < max && n < src_size && src[n] != '\0') {
        dst[n] = (char)src[n];
        n++;
    }
    dst[n] = '\0';
}

bool ensure_lock()
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    return s_lock != nullptr;
}

void journal_lock()
{
    if (s_lock) {
        xSemaphoreTake(s_lock, pdMS_TO_TICKS(200));
    }
}

void journal_unlock()
{
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

/* ---------------- NVS helpers ---------------- */

bool nvs_try_init()
{
    if (s_nvs_ok) {
        return true;
    }
    const esp_err_t err = nvs_flash_init();
    if (err == ESP_OK) {
        s_nvs_ok = true;
        return true;
    }
    if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
        err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        /* Never erase NVS from the journal: another component owns the
         * recovery path. Just report unavailable until it has been fixed. */
        ESP_LOGW(TAG, "NVS unavailable (%s)", esp_err_to_name(err));
    }
    return false;
}

bool nvs_read_u8(const char *ns, const char *key, uint8_t *out)
{
    if (!out || !nvs_try_init()) {
        return false;
    }
    nvs_handle_t h;
    if (nvs_open(ns, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    bool ok = nvs_get_u8(h, key, out) == ESP_OK;
    nvs_close(h);
    return ok;
}

int read_health_bad()
{
    uint8_t bad = 0;
    if (!nvs_read_u8("uni_health", "bad", &bad)) {
        return 0;
    }
    return bad;
}

/* ---------------- raw partition journal ---------------- */

bool sector_header_valid(int sector, uint32_t *generation)
{
    uint8_t hdr[SECTOR_HEADER_SIZE] = {};
    if (!s_part) {
        return false;
    }
    if (esp_partition_read(s_part, (size_t)sector * SECTOR_SIZE, hdr,
                           sizeof(hdr)) != ESP_OK) {
        return false;
    }
    if (get_u32(hdr + 0) != SECTOR_MAGIC ||
        get_u16(hdr + 4) != FORMAT_VERSION ||
        get_u16(hdr + 6) != SECTOR_HEADER_SIZE ||
        get_u32(hdr + 12) != SECTOR_SIZE ||
        get_u16(hdr + 16) != SLOT_SIZE ||
        get_u16(hdr + 18) != SLOTS_PER_SECTOR) {
        return false;
    }
    const uint32_t stored = get_u32(hdr + 24);
    const uint32_t calc = esp_crc32_le(0, hdr, 24);
    if (stored != calc) {
        return false;
    }
    if (generation) {
        *generation = get_u32(hdr + 8);
    }
    return true;
}

esp_err_t write_sector_header(int sector, uint32_t generation)
{
    uint8_t hdr[SECTOR_HEADER_SIZE] = {};
    put_u32(hdr + 0, SECTOR_MAGIC);
    put_u16(hdr + 4, FORMAT_VERSION);
    put_u16(hdr + 6, SECTOR_HEADER_SIZE);
    put_u32(hdr + 8, generation);
    put_u32(hdr + 12, SECTOR_SIZE);
    put_u16(hdr + 16, SLOT_SIZE);
    put_u16(hdr + 18, SLOTS_PER_SECTOR);
    put_u32(hdr + 20, 0);
    put_u32(hdr + 24, esp_crc32_le(0, hdr, 24));
    return esp_partition_write(s_part, (size_t)sector * SECTOR_SIZE, hdr,
                               sizeof(hdr));
}

size_t slot_offset(int sector, int slot)
{
    return (size_t)sector * SECTOR_SIZE + SECTOR_HEADER_SIZE +
           (size_t)slot * SLOT_SIZE;
}

bool slot_blank(const uint8_t *slot)
{
    for (uint32_t i = 0; i < SLOT_SIZE; i++) {
        if (slot[i] != 0xFF) {
            return false;
        }
    }
    return true;
}

bool decode_record(const uint8_t *slot, uni_diag_entry_t *out, bool *sent)
{
    if (get_u32(slot + 0) != RECORD_MAGIC ||
        get_u16(slot + 4) != FORMAT_VERSION ||
        get_u16(slot + 6) != SLOT_SIZE) {
        return false;
    }
    const uint16_t msg_len = get_u16(slot + 26);
    if (msg_len > MSG_CAP) {
        return false;
    }
    const uint32_t stored = get_u32(slot + 44);
    uint32_t crc = esp_crc32_le(0, slot, 20);
    crc = esp_crc32_le(crc, slot + 24, 20);
    crc = esp_crc32_le(crc, slot + SLOT_HEADER_SIZE,
                       SLOT_SIZE - SLOT_HEADER_SIZE);
    if (stored != crc) {
        return false;
    }
    const uint32_t flags = get_u32(slot + 20);
    if (out) {
        memset(out, 0, sizeof(*out));
        out->seq = get_u32(slot + 8);
        out->boot_id = get_u32(slot + 12);
        out->uptime_ms = get_u32(slot + 16);
        out->level = slot[24];
        out->source = slot[25];
        copy_field(out->tag, sizeof(out->tag), slot + 28, UNI_DIAG_TAG_MAX);
        copy_field(out->msg, sizeof(out->msg), slot + SLOT_HEADER_SIZE,
                   msg_len);
    }
    if (sent) {
        *sent = (flags & FLAG_SENT) == 0;
    }
    return true;
}

void encode_record(uint8_t *slot, uint32_t seq, uint8_t level,
                   const char *tag, const char *msg)
{
    memset(slot, 0, SLOT_SIZE);
    const size_t msg_len = msg ? strlen(msg) : 0;
    const size_t capped = msg_len > MSG_CAP ? MSG_CAP : msg_len;
    put_u32(slot + 0, RECORD_MAGIC);
    put_u16(slot + 4, FORMAT_VERSION);
    put_u16(slot + 6, SLOT_SIZE);
    put_u32(slot + 8, seq);
    put_u32(slot + 12, s_boot_id);
    put_u32(slot + 16, now_ms());
    put_u32(slot + 20, 0xFFFFFFFFu); /* flags: bit0=1 unsent */
    slot[24] = level;
    slot[25] = s_source;
    put_u16(slot + 26, (uint16_t)capped);
    copy_bounded((char *)(slot + 28), UNI_DIAG_TAG_MAX, tag);
    put_u32(slot + 40, 0);
    if (capped) {
        memcpy(slot + SLOT_HEADER_SIZE, msg, capped);
    }
    uint32_t crc = esp_crc32_le(0, slot, 20);
    crc = esp_crc32_le(crc, slot + 24, 20);
    crc = esp_crc32_le(crc, slot + SLOT_HEADER_SIZE,
                       SLOT_SIZE - SLOT_HEADER_SIZE);
    put_u32(slot + 44, crc);
}

void recount_unsent_locked()
{
    s_unsent_count = 0;
    uint8_t slot[SLOT_SIZE];
    for (int sector = 0; sector < s_sector_count; sector++) {
        if (!sector_header_valid(sector, nullptr)) {
            continue;
        }
        for (int i = 0; i < (int)SLOTS_PER_SECTOR; i++) {
            if (esp_partition_read(s_part, slot_offset(sector, i), slot,
                                   sizeof(slot)) != ESP_OK) {
                continue;
            }
            bool sent = false;
            if (decode_record(slot, nullptr, &sent) && !sent) {
                s_unsent_count++;
            }
        }
    }
}

esp_err_t raw_init_requested()
{
    s_part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "diag");
    if (!s_part) {
        return ESP_ERR_NOT_FOUND;
    }
    s_sector_count = (int)(s_part->size / SECTOR_SIZE);
    if (s_sector_count > MAX_SECTORS) {
        s_sector_count = MAX_SECTORS;
    }
    if (s_sector_count < 2) {
        s_part = nullptr;
        return ESP_ERR_INVALID_SIZE;
    }

    bool any = false;
    int active = -1;
    uint32_t max_gen = 0;
    for (int i = 0; i < s_sector_count; i++) {
        uint32_t gen = 0;
        if (sector_header_valid(i, &gen)) {
            any = true;
            if (active < 0 || gen > max_gen) {
                active = i;
                max_gen = gen;
            }
        }
    }
    if (!any) {
        /* Owned partition; format once on first use. */
        esp_err_t err = esp_partition_erase_range(s_part, 0, s_part->size);
        if (err != ESP_OK) {
            return err;
        }
        err = write_sector_header(0, 1);
        if (err != ESP_OK) {
            return err;
        }
        active = 0;
        max_gen = 1;
    }
    s_active_sector = active;
    s_active_gen = max_gen;

    /* Find the append position in the active sector. A partially written
     * slot is skipped by abandoning the rest of that sector. */
    s_next_slot = (int)SLOTS_PER_SECTOR;
    uint8_t slot[SLOT_SIZE];
    for (int i = 0; i < (int)SLOTS_PER_SECTOR; i++) {
        if (esp_partition_read(s_part, slot_offset(active, i), slot,
                               sizeof(slot)) != ESP_OK) {
            s_next_slot = (int)SLOTS_PER_SECTOR;
            break;
        }
        bool sent = false;
        if (decode_record(slot, nullptr, &sent)) {
            continue;
        }
        if (slot_blank(slot)) {
            s_next_slot = i;
            break;
        }
        s_next_slot = (int)SLOTS_PER_SECTOR;
        break;
    }

    /* Recover next seq and unsent count from all valid records. */
    s_next_seq = 1;
    s_unsent_count = 0;
    for (int sector = 0; sector < s_sector_count; sector++) {
        if (!sector_header_valid(sector, nullptr)) {
            continue;
        }
        for (int i = 0; i < (int)SLOTS_PER_SECTOR; i++) {
            if (esp_partition_read(s_part, slot_offset(sector, i), slot,
                                   sizeof(slot)) != ESP_OK) {
                continue;
            }
            uni_diag_entry_t e;
            bool sent = false;
            if (!decode_record(slot, &e, &sent)) {
                continue;
            }
            if (e.seq >= s_next_seq) {
                s_next_seq = e.seq + 1;
            }
            if (!sent) {
                s_unsent_count++;
            }
        }
    }
    ESP_LOGI(TAG, "diag journal ready: sectors=%d active=%d gen=%lu unsent=%d next_seq=%lu",
             s_sector_count, s_active_sector,
             (unsigned long)s_active_gen, s_unsent_count,
             (unsigned long)s_next_seq);
    return ESP_OK;
}

esp_err_t raw_append_locked(uint8_t level, const char *tag, const char *msg)
{
    if (!s_part || s_sector_count <= 0) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_next_slot >= (int)SLOTS_PER_SECTOR) {
        const int next = (s_active_sector + 1) % s_sector_count;
        const uint32_t new_gen = s_active_gen + 1;
        esp_err_t err = esp_partition_erase_range(
            s_part, (size_t)next * SECTOR_SIZE, SECTOR_SIZE);
        if (err != ESP_OK) {
            return err;
        }
        err = write_sector_header(next, new_gen);
        if (err != ESP_OK) {
            return err;
        }
        s_active_sector = next;
        s_active_gen = new_gen;
        s_next_slot = 0;
        recount_unsent_locked();
    }
    uint8_t slot[SLOT_SIZE];
    encode_record(slot, s_next_seq, level, tag, msg);
    const esp_err_t err = esp_partition_write(
        s_part, slot_offset(s_active_sector, s_next_slot), slot, sizeof(slot));
    if (err != ESP_OK) {
        /* Skip the possibly torn slot. */
        s_next_slot = (int)SLOTS_PER_SECTOR;
        return err;
    }
    s_next_slot++;
    s_next_seq++;
    s_unsent_count++;
    return ESP_OK;
}

int raw_read_unsent_locked(uni_diag_entry_t *out, int max_count)
{
    if (!out || max_count <= 0 || !s_part) {
        return 0;
    }
    struct SectorRef {
        int index;
        uint32_t gen;
    };
    SectorRef refs[MAX_SECTORS];
    int nrefs = 0;
    for (int i = 0; i < s_sector_count; i++) {
        uint32_t gen = 0;
        if (!sector_header_valid(i, &gen)) {
            continue;
        }
        int pos = nrefs;
        while (pos > 0 && refs[pos - 1].gen > gen) {
            refs[pos] = refs[pos - 1];
            pos--;
        }
        refs[pos].index = i;
        refs[pos].gen = gen;
        nrefs++;
    }

    int found = 0;
    uint8_t slot[SLOT_SIZE];
    for (int r = 0; r < nrefs && found < max_count; r++) {
        const int sector = refs[r].index;
        for (int i = 0; i < (int)SLOTS_PER_SECTOR && found < max_count; i++) {
            if (esp_partition_read(s_part, slot_offset(sector, i), slot,
                                   sizeof(slot)) != ESP_OK) {
                continue;
            }
            uni_diag_entry_t e;
            bool sent = false;
            if (!decode_record(slot, &e, &sent) || sent) {
                continue;
            }
            out[found++] = e;
        }
    }
    return found;
}

esp_err_t raw_mark_sent_locked(uint32_t seq)
{
    if (!s_part) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t slot[SLOT_SIZE];
    for (int sector = 0; sector < s_sector_count; sector++) {
        if (!sector_header_valid(sector, nullptr)) {
            continue;
        }
        for (int i = 0; i < (int)SLOTS_PER_SECTOR; i++) {
            const size_t off = slot_offset(sector, i);
            if (esp_partition_read(s_part, off, slot, sizeof(slot)) != ESP_OK) {
                continue;
            }
            bool sent = false;
            uni_diag_entry_t e;
            if (!decode_record(slot, &e, &sent) || e.seq != seq) {
                continue;
            }
            if (sent) {
                return ESP_OK;
            }
            const uint32_t flags = get_u32(slot + 20) & ~FLAG_SENT;
            uint8_t fbuf[4];
            put_u32(fbuf, flags);
            const esp_err_t err =
                esp_partition_write(s_part, off + 20, fbuf, sizeof(fbuf));
            if (err == ESP_OK && s_unsent_count > 0) {
                s_unsent_count--;
            }
            return err;
        }
    }
    return ESP_ERR_NOT_FOUND;
}

/* ---------------- NVS fallback journal ---------------- */

void nvs_encode_record(uint8_t *p, const NvsRecord &r)
{
    put_u32(p + 0, r.seq);
    put_u32(p + 4, r.boot_id);
    put_u32(p + 8, r.uptime_ms);
    put_u32(p + 12, r.flags);
    p[16] = r.level;
    p[17] = r.source;
    memcpy(p + 18, r.tag, UNI_DIAG_TAG_MAX);
    memcpy(p + 18 + UNI_DIAG_TAG_MAX, r.msg, MSG_CAP);
}

void nvs_decode_record(const uint8_t *p, NvsRecord *r)
{
    memset(r, 0, sizeof(*r));
    r->seq = get_u32(p + 0);
    r->boot_id = get_u32(p + 4);
    r->uptime_ms = get_u32(p + 8);
    r->flags = get_u32(p + 12);
    r->level = p[16];
    r->source = p[17];
    memcpy(r->tag, p + 18, UNI_DIAG_TAG_MAX);
    memcpy(r->msg, p + 18 + UNI_DIAG_TAG_MAX, MSG_CAP);
}

esp_err_t nvs_save_locked()
{
    if (s_nvs_blocked) {
        return ESP_ERR_INVALID_STATE;
    }
    const uint32_t total = 16 + (uint32_t)s_nvs_count * NVS_REC_SIZE;
    memset(s_nvs_buf, 0, total);
    put_u32(s_nvs_buf + 0, NVS_MAGIC);
    put_u16(s_nvs_buf + 4, NVS_VERSION);
    put_u16(s_nvs_buf + 6, (uint16_t)s_nvs_count);
    put_u32(s_nvs_buf + 8, total);
    for (int i = 0; i < s_nvs_count; i++) {
        nvs_encode_record(s_nvs_buf + 16 + (size_t)i * NVS_REC_SIZE,
                          s_nvs_recs[i]);
    }
    uint32_t crc = esp_crc32_le(0, s_nvs_buf, 12);
    crc = esp_crc32_le(crc, s_nvs_buf + 16, total - 16);
    put_u32(s_nvs_buf + 12, crc);

    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_blob(h, NVS_KEY, s_nvs_buf, total);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

void nvs_load()
{
    s_nvs_count = 0;
    s_nvs_next_seq = 1;
    if (!nvs_try_init()) {
        return;
    }
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    size_t size = sizeof(s_nvs_buf);
    esp_err_t err = nvs_get_blob(h, NVS_KEY, s_nvs_buf, &size);
    nvs_close(h);
    if (err != ESP_OK || size < 16 || size > sizeof(s_nvs_buf)) {
        return;
    }
    if (get_u32(s_nvs_buf + 0) != NVS_MAGIC ||
        get_u16(s_nvs_buf + 4) != NVS_VERSION) {
        return;
    }
    const uint16_t count = get_u16(s_nvs_buf + 6);
    const uint32_t declared = get_u32(s_nvs_buf + 8);
    if (count > NVS_CAP || declared != size ||
        size != 16 + (size_t)count * NVS_REC_SIZE) {
        return;
    }
    const uint32_t stored = get_u32(s_nvs_buf + 12);
    uint32_t crc = esp_crc32_le(0, s_nvs_buf, 12);
    crc = esp_crc32_le(crc, s_nvs_buf + 16, size - 16);
    if (stored != crc) {
        return;
    }
    s_nvs_count = count;
    for (int i = 0; i < s_nvs_count; i++) {
        nvs_decode_record(s_nvs_buf + 16 + (size_t)i * NVS_REC_SIZE,
                          &s_nvs_recs[i]);
        if (s_nvs_recs[i].seq >= s_nvs_next_seq) {
            s_nvs_next_seq = s_nvs_recs[i].seq + 1;
        }
    }
}

int nvs_unsent_count_locked()
{
    int count = 0;
    for (int i = 0; i < s_nvs_count; i++) {
        if ((s_nvs_recs[i].flags & FLAG_SENT) != 0) {
            count++;
        }
    }
    return count;
}

esp_err_t nvs_append_locked(uint8_t level, const char *tag, const char *msg)
{
    if (s_nvs_blocked) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_nvs_count >= NVS_CAP) {
        memmove(&s_nvs_recs[0], &s_nvs_recs[1],
                sizeof(s_nvs_recs[0]) * (NVS_CAP - 1));
        s_nvs_count = NVS_CAP - 1;
    }
    NvsRecord &r = s_nvs_recs[s_nvs_count++];
    memset(&r, 0, sizeof(r));
    r.seq = s_nvs_next_seq++;
    r.boot_id = s_boot_id;
    r.uptime_ms = now_ms();
    r.flags = 0xFFFFFFFFu;
    r.level = level;
    r.source = s_source;
    copy_bounded(r.tag, sizeof(r.tag), tag);
    copy_bounded(r.msg, sizeof(r.msg), msg);
    return nvs_save_locked();
}

int nvs_read_unsent_locked(uni_diag_entry_t *out, int max_count)
{
    int found = 0;
    for (int i = 0; i < s_nvs_count && found < max_count; i++) {
        const NvsRecord &r = s_nvs_recs[i];
        if ((r.flags & FLAG_SENT) == 0) {
            continue;
        }
        uni_diag_entry_t &e = out[found++];
        memset(&e, 0, sizeof(e));
        e.seq = r.seq;
        e.boot_id = r.boot_id;
        e.uptime_ms = r.uptime_ms;
        e.level = r.level;
        e.source = r.source;
        copy_field(e.tag, sizeof(e.tag), (const uint8_t *)r.tag,
                   UNI_DIAG_TAG_MAX);
        copy_field(e.msg, sizeof(e.msg), (const uint8_t *)r.msg, MSG_CAP);
    }
    return found;
}

esp_err_t nvs_mark_sent_locked(uint32_t seq)
{
    for (int i = 0; i < s_nvs_count; i++) {
        if (s_nvs_recs[i].seq != seq) {
            continue;
        }
        if ((s_nvs_recs[i].flags & FLAG_SENT) == 0) {
            return ESP_OK;
        }
        s_nvs_recs[i].flags &= ~FLAG_SENT;
        return nvs_save_locked();
    }
    return ESP_ERR_NOT_FOUND;
}

/* ---------------- snapshot formatting ---------------- */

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

void part_version(const esp_partition_t *part, char *out, size_t len)
{
    copy_bounded(out, len, "?");
    if (!part) {
        return;
    }
    esp_app_desc_t desc = {};
    if (esp_ota_get_partition_description(part, &desc) == ESP_OK &&
        desc.version[0] != '\0') {
        copy_bounded(out, len, desc.version);
    }
}

void format_part(const esp_partition_t *part, char *out, size_t len)
{
    if (!part) {
        copy_bounded(out, len, "none");
        return;
    }
    snprintf(out, len, "%s@0x%lx", part->label,
             (unsigned long)part->address);
}

void hex_encode(const uint8_t *src, size_t len, char *dst)
{
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        dst[i * 2] = hex[(src[i] >> 4) & 0x0F];
        dst[i * 2 + 1] = hex[src[i] & 0x0F];
    }
    dst[len * 2] = '\0';
}

void log_raw_otadata()
{
    const esp_partition_t *ota = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, nullptr);
    if (!ota || ota->size < 0x1000 + 32) {
        return;
    }
    uint8_t a[32] = {};
    uint8_t b[32] = {};
    char ha[65] = {};
    char hb[65] = {};
    if (esp_partition_read(ota, 0, a, sizeof(a)) != ESP_OK ||
        esp_partition_read(ota, 0x1000, b, sizeof(b)) != ESP_OK) {
        return;
    }
    hex_encode(a, sizeof(a), ha);
    hex_encode(b, sizeof(b), hb);
    char msg[UNI_DIAG_MSG_MAX + 1];
    snprintf(msg, sizeof(msg), "otadata a=%s b=%s", ha, hb);
    uni_diag_journal_log('I', "BOOTLOG", msg);
}

/* ---------------- public API ---------------- */

}  // namespace

extern "C" esp_err_t uni_diag_journal_init(void)
{
    if (s_initialized) {
        return s_init_err;
    }
    if (!ensure_lock()) {
        s_init_err = ESP_ERR_NO_MEM;
        s_initialized = true;
        return s_init_err;
    }

    uint32_t id = esp_random();
    if (id == 0) {
        id = 0xA5A50001u;
    }
    s_boot_id = id;

    nvs_try_init();

    esp_err_t raw_err = ESP_ERR_NOT_FOUND;
    if (s_part == nullptr) {
        raw_err = raw_init_requested();
    }
    if (raw_err == ESP_OK) {
        s_mode = Mode::Raw;
        s_init_err = ESP_OK;
    } else {
        if (raw_err != ESP_ERR_NOT_FOUND) {
            ESP_LOGW(TAG, "diag partition init failed (%s), using NVS",
                     esp_err_to_name(raw_err));
        }
        s_mode = Mode::Nvs;
        nvs_load();
        s_init_err = s_nvs_ok ? ESP_OK : ESP_ERR_INVALID_STATE;
        ESP_LOGI(TAG, "diag journal using NVS fallback (%d records)",
                 s_nvs_count);
    }

    /* Capture previous boot stage before overwriting the RTC breadcrumb. */
    if (s_rtc_magic == RTC_MAGIC && s_rtc_stage[0] != '\0') {
        copy_bounded(s_prev_stage, sizeof(s_prev_stage), s_rtc_stage);
        s_prev_boot_id = s_rtc_boot_id;
        s_prev_seq = s_rtc_seq;
        s_have_prev_stage = true;
    }
    s_rtc_magic = RTC_MAGIC;
    s_rtc_boot_id = s_boot_id;
    s_rtc_seq = 1;
    copy_bounded(s_rtc_stage, sizeof(s_rtc_stage), "init");

    s_initialized = true;
    s_init_done = true;
    ESP_LOGI(TAG, "journal init mode=%s boot_id=%08lx",
             uni_diag_journal_mode(), (unsigned long)s_boot_id);
    return s_init_err;
}

extern "C" bool uni_diag_journal_available(void)
{
    return s_initialized && s_init_err == ESP_OK && s_mode != Mode::None;
}

extern "C" bool uni_diag_journal_uses_partition(void)
{
    return s_mode == Mode::Raw;
}

extern "C" const char *uni_diag_journal_mode(void)
{
    switch (s_mode) {
    case Mode::Raw: return "raw";
    case Mode::Nvs: return "nvs";
    default: return "none";
    }
}

extern "C" uint32_t uni_diag_journal_boot_id(void)
{
    return s_boot_id;
}

extern "C" esp_err_t uni_diag_journal_log(uint8_t level, const char *tag,
                                           const char *msg)
{
    if (!uni_diag_journal_available()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!tag) {
        tag = "DIAG";
    }
    if (!msg) {
        msg = "";
    }
    journal_lock();
    esp_err_t err;
    if (s_mode == Mode::Raw) {
        err = raw_append_locked(level, tag, msg);
    } else {
        err = nvs_append_locked(level, tag, msg);
    }
    journal_unlock();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "append failed: %s", esp_err_to_name(err));
    }
    return err;
}

extern "C" esp_err_t uni_diag_journal_logf(uint8_t level, const char *tag,
                                            const char *fmt, ...)
{
    char msg[UNI_DIAG_MSG_MAX + 1];
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt ? fmt : "", args);
    va_end(args);
    return uni_diag_journal_log(level, tag, msg);
}

extern "C" void uni_diag_journal_set_stage(const char *stage)
{
    if (!stage) {
        return;
    }
    copy_bounded(s_rtc_stage, sizeof(s_rtc_stage), stage);
    s_rtc_magic = RTC_MAGIC;
    s_rtc_boot_id = s_boot_id;
    s_rtc_seq++;
}

extern "C" void uni_diag_journal_log_boot(const char *role)
{
    if (!uni_diag_journal_available()) {
        return;
    }
    if (role && strcmp(role, "recovery") == 0) {
        s_source = SOURCE_RECOVERY;
    } else {
        s_source = SOURCE_MAIN;
    }
    const char *role_txt = role ? role : "main";
    const esp_app_desc_t *app = esp_app_get_description();
    const char *fw = (app && app->version[0]) ? app->version : "?";

    char msg[UNI_DIAG_MSG_MAX + 1];
    snprintf(msg, sizeof(msg), "boot role=%s fw=%s reset=%s", role_txt, fw,
             reset_reason_name(esp_reset_reason()));
    uni_diag_journal_log('I', "BOOTLOG", msg);

    if (s_have_prev_stage) {
        snprintf(msg, sizeof(msg), "prev boot=%08lx stage=%s seq=%lu",
                 (unsigned long)s_prev_boot_id, s_prev_stage,
                 (unsigned long)s_prev_seq);
        uni_diag_journal_log('I', "BOOTLOG", msg);
    }

    const esp_partition_t *run = esp_ota_get_running_partition();
    const esp_partition_t *boot = esp_ota_get_boot_partition();
    const esp_partition_t *next = esp_ota_get_next_update_partition(nullptr);
    const esp_partition_t *inv = esp_ota_get_last_invalid_partition();
    char prun[32], pboot[32], pnext[32], pinv[32];
    format_part(run, prun, sizeof(prun));
    format_part(boot, pboot, sizeof(pboot));
    format_part(next, pnext, sizeof(pnext));
    format_part(inv, pinv, sizeof(pinv));
    snprintf(msg, sizeof(msg), "part run=%s boot=%s next=%s inv=%s", prun,
             pboot, pnext, pinv);
    uni_diag_journal_log('I', "BOOTLOG", msg);

    const esp_partition_t *ota0 = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, nullptr);
    const esp_partition_t *ota1 = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, nullptr);
    const esp_partition_t *fac = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, nullptr);
    snprintf(msg, sizeof(msg), "slots ota0=%s ota1=%s fac=%s",
             ota_state_name(ota0), ota_state_name(ota1),
             ota_state_name(fac));
    uni_diag_journal_log('I', "BOOTLOG", msg);

    char vrun[24], v0[24], v1[24], vf[24];
    part_version(run, vrun, sizeof(vrun));
    part_version(ota0, v0, sizeof(v0));
    part_version(ota1, v1, sizeof(v1));
    part_version(fac, vf, sizeof(vf));
    snprintf(msg, sizeof(msg), "vers run=%s ota0=%s ota1=%s fac=%s", vrun, v0,
             v1, vf);
    uni_diag_journal_log('I', "BOOTLOG", msg);

    log_raw_otadata();

    const int bad = read_health_bad();
    uint8_t boot_diag = 0;
    uint8_t boot_tries = 0;
    const bool have_diag = nvs_read_u8("crashlog", "boot_diag", &boot_diag);
    const bool have_tries = nvs_read_u8("crashlog", "boot_tries", &boot_tries);
    snprintf(msg, sizeof(msg), "health bad=%d boot_diag=%s tries=%u", bad,
             have_diag ? (boot_diag ? "1" : "0") : "?",
             have_tries ? (unsigned)boot_tries : 0u);
    uni_diag_journal_log('I', "HEALTH", msg);
}

extern "C" int uni_diag_journal_read_unsent(uni_diag_entry_t *out,
                                             int max_count)
{
    if (!uni_diag_journal_available() || !out || max_count <= 0) {
        return 0;
    }
    journal_lock();
    int count;
    if (s_mode == Mode::Raw) {
        count = raw_read_unsent_locked(out, max_count);
    } else {
        count = nvs_read_unsent_locked(out, max_count);
    }
    journal_unlock();
    return count;
}

extern "C" esp_err_t uni_diag_journal_mark_sent(uint32_t seq)
{
    if (!uni_diag_journal_available()) {
        return ESP_ERR_INVALID_STATE;
    }
    journal_lock();
    esp_err_t err;
    if (s_mode == Mode::Raw) {
        err = raw_mark_sent_locked(seq);
    } else {
        err = nvs_mark_sent_locked(seq);
    }
    journal_unlock();
    return err;
}

extern "C" int uni_diag_journal_unsent_count(void)
{
    if (!uni_diag_journal_available()) {
        return 0;
    }
    journal_lock();
    int count;
    if (s_mode == Mode::Raw) {
        count = s_unsent_count;
    } else {
        count = nvs_unsent_count_locked();
    }
    journal_unlock();
    return count;
}

extern "C" void uni_diag_journal_set_nvs_blocked(bool blocked)
{
    s_nvs_blocked = blocked;
}

extern "C" bool uni_diag_journal_nvs_blocked(void)
{
    return s_nvs_blocked;
}

extern "C" void uni_diag_journal_log_heartbeat(void)
{
    if (!uni_diag_journal_available()) {
        return;
    }
    const esp_partition_t *run = esp_ota_get_running_partition();
    char prun[32];
    format_part(run, prun, sizeof(prun));
    char msg[UNI_DIAG_MSG_MAX + 1];
    snprintf(msg, sizeof(msg), "hb up=%lums ota=%s bad=%d run=%s",
             (unsigned long)now_ms(), ota_state_name(run), read_health_bad(),
             prun);
    uni_diag_journal_log('I', "HEALTH", msg);
}

namespace {

void heartbeat_task(void *arg)
{
    (void)arg;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(5 * 60 * 1000));
        uni_diag_journal_log_heartbeat();
    }
}

}  // namespace

extern "C" void uni_diag_journal_start_heartbeat(void)
{
    if (s_heartbeat_started) {
        return;
    }
    s_heartbeat_started = true;
    if (xTaskCreate(heartbeat_task, "diag_hb", 3072, nullptr, 1, nullptr) !=
        pdPASS) {
        ESP_LOGW(TAG, "heartbeat task create failed");
        s_heartbeat_started = false;
    }
}
