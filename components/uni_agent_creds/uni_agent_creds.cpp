#include "uni_agent_creds.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "mbedtls/aes.h"
#include "nvs.h"
#include "uni_wifi.h"

namespace {

constexpr const char *TAG = "AGENT_CREDS";
constexpr const char *NVS_NS = "settings";
constexpr const char *KEY_AGENT_ID = "agent_id";
constexpr const char *KEY_AGENT_TOKEN = "agent_tok";
constexpr const char *KEY_AGENT_URL = "agent_url";
constexpr const char *KEY_DASH_USER = "dash_user";
constexpr const char *KEY_DASH_PASS = "dash_pass";
constexpr const char *KEY_PANEL_URL = "panel_url";
constexpr const char *KEY_OTA_URL = "ota_url";

constexpr const char *DEFAULT_BASE_URL = "https://otattcounter.ru";
constexpr const char *AGENT_BIN_PATH = "/cr_agent.bin";
constexpr size_t HTTP_MAX_BYTES = 32768;
constexpr int HTTP_TIMEOUT_MS = 20000;

/* Same AES-128 key as Brookesia shared_crypto / gen_cr_agent.py.
 * Payload layout: [16 byte IV][AES-128-CBC ciphertext, PKCS#7 padded]. */
const uint8_t AGENT_AES_KEY[16] = {
    0xe7, 0x44, 0x42, 0xd9, 0x47, 0x6e, 0xc4, 0x0a,
    0x9c, 0x82, 0x4f, 0xbf, 0xd0, 0x6b, 0xab, 0xce,
};

void copy_str(char *dst, size_t dst_size, const char *src)
{
    if (!dst || dst_size == 0) {
        return;
    }
    if (!src) {
        src = "";
    }
    size_t n = 0;
    while (n + 1 < dst_size && src[n] != '\0') {
        dst[n] = src[n];
        n++;
    }
    dst[n] = '\0';
}

void set_error(char *err_buf, size_t err_len, const char *text)
{
    if (err_buf && err_len) {
        copy_str(err_buf, err_len, text ? text : "");
    }
}

bool nvs_read_str(const char *key, char *out, size_t len)
{
    if (!out || len == 0) {
        return false;
    }
    out[0] = '\0';
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    size_t size = len;
    const esp_err_t err = nvs_get_str(h, key, out, &size);
    nvs_close(h);
    if (err != ESP_OK) {
        out[0] = '\0';
        return false;
    }
    return true;
}

bool ota_flash_busy()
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

bool save_to_nvs(const uni_agent_creds_t *creds)
{
    if (ota_flash_busy()) {
        ESP_LOGW(TAG, "NVS save skipped: OTA owns flash");
        return false;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "NVS open failed: %s", esp_err_to_name(err));
        return false;
    }
    auto set_field = [&h, &err](const char *key, const char *value) {
        if (err != ESP_OK) {
            return;
        }
        err = nvs_set_str(h, key, value ? value : "");
    };
    set_field(KEY_AGENT_ID, creds->agent_id);
    set_field(KEY_AGENT_TOKEN, creds->token);
    set_field(KEY_AGENT_URL, creds->agent_url);
    set_field(KEY_DASH_USER, creds->dash_user);
    set_field(KEY_DASH_PASS, creds->dash_pass);
    set_field(KEY_PANEL_URL, creds->panel_url);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS save failed: %s", esp_err_to_name(err));
        return false;
    }
    return true;
}

struct DownloadBuf {
    uint8_t *data;
    size_t len;
    size_t cap;
    bool overflow;
};

esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    DownloadBuf *buf = static_cast<DownloadBuf *>(evt->user_data);
    if (!buf) {
        return ESP_OK;
    }
    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data_len > 0) {
        const size_t need = buf->len + (size_t)evt->data_len;
        if (need > buf->cap) {
            buf->overflow = true;
            return ESP_FAIL;
        }
        memcpy(buf->data + buf->len, evt->data, (size_t)evt->data_len);
        buf->len = need;
    }
    return ESP_OK;
}

esp_err_t http_download(const char *url, uint8_t *out, size_t cap, size_t *out_len)
{
    *out_len = 0;
    DownloadBuf buf = {out, 0, cap, false};
    esp_http_client_config_t cfg = {};
    cfg.url = url;
    cfg.method = HTTP_METHOD_GET;
    cfg.event_handler = http_event_handler;
    cfg.user_data = &buf;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.timeout_ms = HTTP_TIMEOUT_MS;
    cfg.buffer_size = 2048;
    cfg.buffer_size_tx = 1024;
    cfg.keep_alive_enable = false;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        return ESP_ERR_NO_MEM;
    }
    esp_http_client_set_header(client, "Accept", "application/octet-stream");
    const esp_err_t err = esp_http_client_perform(client);
    const int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    if (err != ESP_OK) {
        return err;
    }
    if (status != 200) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (buf.overflow) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (buf.len == 0) {
        return ESP_ERR_INVALID_SIZE;
    }
    *out_len = buf.len;
    return ESP_OK;
}

bool decrypt_payload(const uint8_t *input, size_t input_len,
                     uint8_t *output, size_t *output_len)
{
    if (!input || !output || !output_len) {
        return false;
    }
    if (input_len <= 16 || ((input_len - 16) % 16) != 0) {
        return false;
    }
    const size_t cipher_len = input_len - 16;
    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    bool ok = false;
    if (mbedtls_aes_setkey_dec(&ctx, AGENT_AES_KEY, 128) == 0) {
        uint8_t iv[16];
        memcpy(iv, input, sizeof(iv));
        if (mbedtls_aes_crypt_cbc(&ctx, MBEDTLS_AES_DECRYPT, cipher_len, iv,
                                  input + 16, output) == 0) {
            uint8_t pad = output[cipher_len - 1];
            if (pad >= 1 && pad <= 16 && pad <= cipher_len) {
                bool pad_ok = true;
                for (size_t i = 0; i < pad; i++) {
                    if (output[cipher_len - 1 - i] != pad) {
                        pad_ok = false;
                        break;
                    }
                }
                if (pad_ok) {
                    *output_len = cipher_len - pad;
                    output[*output_len] = '\0';
                    ok = true;
                }
            }
        }
    }
    mbedtls_aes_free(&ctx);
    return ok;
}

void mac_string(char *out, size_t len)
{
    uint8_t mac[6] = {};
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
        copy_str(out, len, "");
        return;
    }
    snprintf(out, len, "%02x:%02x:%02x:%02x:%02x:%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

const cJSON *find_device_entry(const cJSON *agents, const char *mac)
{
    const cJSON *device = cJSON_GetObjectItemCaseSensitive(agents, mac);
    if (device && cJSON_IsObject(device)) {
        return device;
    }
    /* Be tolerant to uppercase keys if the backend mapping was edited by hand. */
    const cJSON *item = nullptr;
    cJSON_ArrayForEach(item, agents) {
        if (item->string && strcasecmp(item->string, mac) == 0 &&
            cJSON_IsObject(item)) {
            return item;
        }
    }
    return nullptr;
}

bool extract_query_param(const char *url, const char *key,
                         char *out, size_t out_len)
{
    if (!url || !key || !out || out_len == 0) {
        return false;
    }
    out[0] = '\0';
    const size_t key_len = strlen(key);
    const char *p = strchr(url, '?');
    while (p) {
        p++;
        if (strncmp(p, key, key_len) == 0 && p[key_len] == '=') {
            p += key_len + 1;
            const char *end = strchr(p, '&');
            size_t n = end ? (size_t)(end - p) : strlen(p);
            if (n == 0 || n >= out_len) {
                return false;
            }
            memcpy(out, p, n);
            out[n] = '\0';
            return true;
        }
        p = strchr(p, '&');
    }
    return false;
}

}  // namespace

extern "C" void uni_agent_creds_clear_struct(uni_agent_creds_t *creds)
{
    if (creds) {
        memset(creds, 0, sizeof(*creds));
    }
}

extern "C" bool uni_agent_creds_load(uni_agent_creds_t *out)
{
    if (!out) {
        return false;
    }
    uni_agent_creds_clear_struct(out);
    nvs_read_str(KEY_AGENT_ID, out->agent_id, sizeof(out->agent_id));
    nvs_read_str(KEY_AGENT_TOKEN, out->token, sizeof(out->token));
    nvs_read_str(KEY_AGENT_URL, out->agent_url, sizeof(out->agent_url));
    nvs_read_str(KEY_DASH_USER, out->dash_user, sizeof(out->dash_user));
    nvs_read_str(KEY_DASH_PASS, out->dash_pass, sizeof(out->dash_pass));
    nvs_read_str(KEY_PANEL_URL, out->panel_url, sizeof(out->panel_url));
    return uni_agent_creds_has(out);
}

extern "C" bool uni_agent_creds_has(const uni_agent_creds_t *creds)
{
    return creds && creds->agent_id[0] != '\0' && creds->token[0] != '\0';
}

extern "C" esp_err_t uni_agent_creds_clear(void)
{
    if (ota_flash_busy()) {
        return ESP_ERR_INVALID_STATE;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    const char *keys[] = {
        KEY_AGENT_ID, KEY_AGENT_TOKEN, KEY_AGENT_URL,
        KEY_DASH_USER, KEY_DASH_PASS, KEY_PANEL_URL,
    };
    for (const char *key : keys) {
        const esp_err_t e = nvs_erase_key(h, key);
        if (e != ESP_OK && e != ESP_ERR_NVS_NOT_FOUND && err == ESP_OK) {
            err = e;
        }
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

extern "C" void uni_agent_creds_base_url(char *out, size_t len)
{
    if (!out || len == 0) {
        return;
    }
    out[0] = '\0';
    nvs_read_str(KEY_OTA_URL, out, len);
    if (out[0] == '\0') {
        copy_str(out, len, DEFAULT_BASE_URL);
    }
    size_t n = strlen(out);
    while (n > 0 && out[n - 1] == '/') {
        out[--n] = '\0';
    }
    if (out[0] == '\0') {
        copy_str(out, len, DEFAULT_BASE_URL);
    }
}

extern "C" esp_err_t uni_agent_creds_download(const char *base_url,
                                              uni_agent_creds_t *out,
                                              char *err_buf, size_t err_len)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    uni_agent_creds_clear_struct(out);
    if (err_buf && err_len) {
        err_buf[0] = '\0';
    }

    char base[UNI_AGENT_URL_MAX] = {};
    if (base_url && base_url[0]) {
        copy_str(base, sizeof(base), base_url);
    } else {
        uni_agent_creds_base_url(base, sizeof(base));
    }
    size_t base_len = strlen(base);
    while (base_len > 0 && base[base_len - 1] == '/') {
        base[--base_len] = '\0';
    }
    if (base_len == 0) {
        set_error(err_buf, err_len, "Не задан URL сервера");
        return ESP_ERR_INVALID_ARG;
    }

    char url[UNI_AGENT_URL_MAX + 32];
    snprintf(url, sizeof(url), "%s%s", base, AGENT_BIN_PATH);

    uint8_t *enc = static_cast<uint8_t *>(
        heap_caps_malloc(HTTP_MAX_BYTES, MALLOC_CAP_SPIRAM));
    if (!enc) {
        set_error(err_buf, err_len, "Недостаточно памяти");
        return ESP_ERR_NO_MEM;
    }
    size_t enc_len = 0;
    const esp_err_t http_err = http_download(url, enc, HTTP_MAX_BYTES, &enc_len);
    if (http_err != ESP_OK) {
        ESP_LOGW(TAG, "cr_agent.bin download failed: %s", esp_err_to_name(http_err));
        heap_caps_free(enc);
        if (http_err == ESP_ERR_INVALID_RESPONSE) {
            set_error(err_buf, err_len, "Сервер вернул ошибку");
        } else if (http_err == ESP_ERR_INVALID_SIZE) {
            set_error(err_buf, err_len, "Файл повреждён или слишком большой");
        } else {
            set_error(err_buf, err_len, "Ошибка загрузки данных");
        }
        return http_err;
    }

    uint8_t *plain = static_cast<uint8_t *>(
        heap_caps_malloc(enc_len + 1, MALLOC_CAP_SPIRAM));
    if (!plain) {
        heap_caps_free(enc);
        set_error(err_buf, err_len, "Недостаточно памяти");
        return ESP_ERR_NO_MEM;
    }
    size_t plain_len = 0;
    const bool decrypted = decrypt_payload(enc, enc_len, plain, &plain_len);
    /* Wipe encrypted/decrypted buffers as soon as possible. */
    memset(enc, 0, enc_len);
    heap_caps_free(enc);
    if (!decrypted || plain_len == 0) {
        memset(plain, 0, enc_len + 1);
        heap_caps_free(plain);
        ESP_LOGW(TAG, "cr_agent decrypt failed (enc_len=%u)",
                 (unsigned)enc_len);
        set_error(err_buf, err_len, "Ошибка расшифровки");
        return ESP_ERR_INVALID_STATE;
    }

    cJSON *root = cJSON_Parse(reinterpret_cast<const char *>(plain));
    memset(plain, 0, enc_len + 1);
    heap_caps_free(plain);
    if (!root) {
        ESP_LOGW(TAG, "cr_agent JSON parse failed (plain_len=%u)",
                 (unsigned)plain_len);
        set_error(err_buf, err_len, "Ошибка формата данных");
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t result = ESP_FAIL;
    cJSON *agents = cJSON_GetObjectItemCaseSensitive(root, "agents");
    char mac[24] = {};
    mac_string(mac, sizeof(mac));
    const cJSON *device = nullptr;
    if (cJSON_IsObject(agents) && mac[0]) {
        device = find_device_entry(agents, mac);
    }
    if (!cJSON_IsObject(device)) {
        ESP_LOGW(TAG, "cr_agent entry not found for MAC %s", mac);
        set_error(err_buf, err_len, "Нет данных для MAC часов");
        cJSON_Delete(root);
        return ESP_ERR_NOT_FOUND;
    }

    const cJSON *j_agent_id = cJSON_GetObjectItemCaseSensitive(device, "agent_id");
    const cJSON *j_dashboard = cJSON_GetObjectItemCaseSensitive(device, "dashboard");
    const cJSON *j_panel = cJSON_GetObjectItemCaseSensitive(device, "panel");
    if (!cJSON_IsString(j_agent_id) || !j_agent_id->valuestring ||
        !cJSON_IsObject(j_dashboard) || !cJSON_IsObject(j_panel)) {
        ESP_LOGW(TAG, "cr_agent entry structure invalid for MAC %s", mac);
        set_error(err_buf, err_len, "Неполные данные агента");
        cJSON_Delete(root);
        return ESP_ERR_INVALID_STATE;
    }
    const cJSON *j_dash_url = cJSON_GetObjectItemCaseSensitive(j_dashboard, "url");
    const cJSON *j_dash_user = cJSON_GetObjectItemCaseSensitive(j_dashboard, "username");
    const cJSON *j_dash_pass = cJSON_GetObjectItemCaseSensitive(j_dashboard, "password");
    const cJSON *j_panel_url = cJSON_GetObjectItemCaseSensitive(j_panel, "url");
    if (!cJSON_IsString(j_dash_url) || !j_dash_url->valuestring ||
        !cJSON_IsString(j_dash_user) || !j_dash_user->valuestring ||
        !cJSON_IsString(j_panel_url) || !j_panel_url->valuestring) {
        ESP_LOGW(TAG, "cr_agent dashboard/panel fields invalid");
        set_error(err_buf, err_len, "Неполные данные агента");
        cJSON_Delete(root);
        return ESP_ERR_INVALID_STATE;
    }

    uni_agent_creds_t creds;
    uni_agent_creds_clear_struct(&creds);
    copy_str(creds.agent_id, sizeof(creds.agent_id), j_agent_id->valuestring);
    copy_str(creds.agent_url, sizeof(creds.agent_url), j_dash_url->valuestring);
    copy_str(creds.dash_user, sizeof(creds.dash_user), j_dash_user->valuestring);
    if (cJSON_IsString(j_dash_pass) && j_dash_pass->valuestring) {
        copy_str(creds.dash_pass, sizeof(creds.dash_pass), j_dash_pass->valuestring);
    }
    copy_str(creds.panel_url, sizeof(creds.panel_url), j_panel_url->valuestring);
    if (!extract_query_param(j_dash_url->valuestring, "token",
                             creds.token, sizeof(creds.token))) {
        ESP_LOGW(TAG, "cr_agent token missing or too long");
        set_error(err_buf, err_len, "В данных нет токена агента");
        uni_agent_creds_clear_struct(&creds);
        cJSON_Delete(root);
        return ESP_ERR_INVALID_STATE;
    }
    cJSON_Delete(root);

    if (!save_to_nvs(&creds)) {
        uni_agent_creds_clear_struct(&creds);
        set_error(err_buf, err_len, "Не удалось сохранить данные");
        return ESP_ERR_INVALID_STATE;
    }
    *out = creds;
    /* Do not keep secrets around in temporary structures. */
    uni_agent_creds_clear_struct(&creds);
    result = ESP_OK;
    ESP_LOGI(TAG, "agent credentials saved for agent_id");
    return result;
}
