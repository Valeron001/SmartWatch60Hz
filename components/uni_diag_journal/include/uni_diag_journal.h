#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UNI_DIAG_TAG_MAX 12
#define UNI_DIAG_MSG_MAX 176

typedef struct {
    uint32_t seq;
    uint32_t boot_id;
    uint32_t uptime_ms;
    uint8_t level;
    uint8_t source;
    char tag[UNI_DIAG_TAG_MAX];
    char msg[UNI_DIAG_MSG_MAX + 1];
} uni_diag_entry_t;

/* Initialise the persistent diagnostic journal.
 * Uses the raw "diag" partition when present, otherwise a small NVS ring.
 * Safe to call more than once. */
esp_err_t uni_diag_journal_init(void);

bool uni_diag_journal_available(void);
bool uni_diag_journal_uses_partition(void);
const char *uni_diag_journal_mode(void);
uint32_t uni_diag_journal_boot_id(void);

/* Append one diagnostic record. Never logs secrets itself; callers must
 * pass already-sanitised text. */
esp_err_t uni_diag_journal_log(uint8_t level, const char *tag, const char *msg);
esp_err_t uni_diag_journal_logf(uint8_t level, const char *tag,
                                const char *fmt, ...);

/* Write the standard boot / partition / otadata / health snapshot.
 * role is "main" or "recovery". */
void uni_diag_journal_log_boot(const char *role);

/* Update the RTC_NOINIT breadcrumb (last reached boot stage). */
void uni_diag_journal_set_stage(const char *stage);

/* Upload helpers: return unsent records in chronological order and mark
 * records sent after a successful ingest request. */
int uni_diag_journal_read_unsent(uni_diag_entry_t *out, int max_count);
esp_err_t uni_diag_journal_mark_sent(uint32_t seq);
int uni_diag_journal_unsent_count(void);

/* Block NVS fallback writes while OTA owns the flash. Raw diag writes are
 * unaffected (they live in a separate partition). */
void uni_diag_journal_set_nvs_blocked(bool blocked);
bool uni_diag_journal_nvs_blocked(void);

/* Append a HEALTH heartbeat record (uptime, OTA slot state, health bad). */
void uni_diag_journal_log_heartbeat(void);
/* Start a background task logging a heartbeat every 5 minutes. */
void uni_diag_journal_start_heartbeat(void);

#ifdef __cplusplus
}
#endif
