#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UNI_AGENT_ID_MAX 32
#define UNI_AGENT_TOKEN_MAX 48
#define UNI_AGENT_URL_MAX 256
#define UNI_AGENT_USER_MAX 32
#define UNI_AGENT_PASS_MAX 32
#define UNI_AGENT_PANEL_URL_MAX 256

typedef struct {
    char agent_id[UNI_AGENT_ID_MAX];
    char token[UNI_AGENT_TOKEN_MAX];
    char agent_url[UNI_AGENT_URL_MAX];
    char dash_user[UNI_AGENT_USER_MAX];
    char dash_pass[UNI_AGENT_PASS_MAX];
    char panel_url[UNI_AGENT_PANEL_URL_MAX];
} uni_agent_creds_t;

/* Clear all fields of the in-memory structure. */
void uni_agent_creds_clear_struct(uni_agent_creds_t *creds);

/* Load agent credentials from NVS. Returns true when agent_id and token exist. */
bool uni_agent_creds_load(uni_agent_creds_t *out);
bool uni_agent_creds_has(const uni_agent_creds_t *creds);

/* Erase only agent credential keys from NVS (Wi-Fi settings are untouched). */
esp_err_t uni_agent_creds_clear(void);

/* Base URL for cr_agent.bin: NVS settings/ota_url when set, otherwise
 * https://otattcounter.ru. Trailing slashes are stripped. */
void uni_agent_creds_base_url(char *out, size_t len);

/* Download <base_url>/cr_agent.bin, decrypt AES-128-CBC, find the entry for
 * this device MAC and save it to NVS. Never logs secrets.
 * On failure writes a short human-readable reason into err_buf. */
esp_err_t uni_agent_creds_download(const char *base_url,
                                   uni_agent_creds_t *out,
                                   char *err_buf, size_t err_len);

#ifdef __cplusplus
}
#endif
