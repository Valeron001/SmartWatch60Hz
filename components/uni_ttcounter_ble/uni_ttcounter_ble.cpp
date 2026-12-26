#include "uni_ttcounter_ble.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_heap_caps.h"
#include "esp_gap_ble_api.h"
#include "esp_gatts_api.h"
#include "esp_gatt_common_api.h"
#include "esp_log.h"
#include "uni_diag_journal.h"
#include "uni_ble_core.h"
#include "uni_radio.h"
#include "nvs_flash.h"

namespace {

constexpr const char *TAG = "TTC_BLE";

constexpr uint8_t ESP_APP_ID = 0x55;
constexpr uint8_t PROFILE_APP_IDX = 0;
constexpr uint8_t PROFILE_NUM = 1;
constexpr uint8_t SVC_INST_ID = 0;

constexpr uint16_t LONG_CHAR_VAL_LEN = 500;
constexpr uint16_t SHORT_CHAR_VAL_LEN = 10;
constexpr uint8_t CHAR_DECLARATION_SIZE = sizeof(uint8_t);

constexpr uint8_t ADV_CONFIG_FLAG = (1 << 0);
constexpr uint8_t SCAN_RSP_CONFIG_FLAG = (1 << 1);

uint8_t service_uuid[ESP_UUID_LEN_128] = {
    0x25, 0xcf, 0xa6, 0xcc, 0x9e, 0xeb, 0x21, 0x85,
    0xee, 0x11, 0x66, 0xf0, 0xff, 0x00, 0x00, 0x00
};

uint8_t service_uuid_gatt[ESP_UUID_LEN_128] = {
    0x25, 0xcf, 0xa6, 0xcc, 0x9e, 0xeb, 0x21, 0x85,
    0xee, 0x11, 0x66, 0xf0, 0xff, 0x00, 0x00, 0x00
};

uint8_t char_button1_uuid[ESP_UUID_LEN_128] = {
    0x25, 0xcf, 0xa6, 0xcc, 0x9e, 0xeb, 0x21, 0x85,
    0xee, 0x11, 0x66, 0xf0, 0x01, 0xff, 0x00, 0x00
};

uint8_t char_button2_uuid[ESP_UUID_LEN_128] = {
    0x25, 0xcf, 0xa6, 0xcc, 0x9e, 0xeb, 0x21, 0x85,
    0xee, 0x11, 0x66, 0xf0, 0x02, 0xff, 0x00, 0x00
};

uint8_t char_battery_uuid[ESP_UUID_LEN_128] = {
    0x25, 0xcf, 0xa6, 0xcc, 0x9e, 0xeb, 0x21, 0x85,
    0xee, 0x11, 0x66, 0xf0, 0x03, 0xff, 0x00, 0x00
};

uint8_t char_vibration_uuid[ESP_UUID_LEN_128] = {
    0x25, 0xcf, 0xa6, 0xcc, 0x9e, 0xeb, 0x21, 0x85,
    0xee, 0x11, 0x66, 0xf0, 0x04, 0xff, 0x00, 0x00
};

uint8_t char_mpu_uuid[ESP_UUID_LEN_128] = {
    0x25, 0xcf, 0xa6, 0xcc, 0x9e, 0xeb, 0x21, 0x85,
    0xee, 0x11, 0x66, 0xf0, 0x05, 0xff, 0x00, 0x00
};

uint8_t char_mpu_accel_uuid[ESP_UUID_LEN_128] = {
    0x25, 0xcf, 0xa6, 0xcc, 0x9e, 0xeb, 0x21, 0x85,
    0xee, 0x11, 0x66, 0xf0, 0x06, 0xff, 0x00, 0x00
};

uint8_t char_mpu_auto_uuid[ESP_UUID_LEN_128] = {
    0x25, 0xcf, 0xa6, 0xcc, 0x9e, 0xeb, 0x21, 0x85,
    0xee, 0x11, 0x66, 0xf0, 0x07, 0xff, 0x00, 0x00
};

uint8_t char_payment_uuid[ESP_UUID_LEN_128] = {
    0x25, 0xcf, 0xa6, 0xcc, 0x9e, 0xeb, 0x21, 0x85,
    0xee, 0x11, 0x66, 0xf0, 0x08, 0xff, 0x00, 0x00
};

uint8_t char_game_state_uuid[ESP_UUID_LEN_128] = {
    0x25, 0xcf, 0xa6, 0xcc, 0x9e, 0xeb, 0x21, 0x85,
    0xee, 0x11, 0x66, 0xf0, 0x0a, 0xff, 0x00, 0x00
};

uint8_t char_game_config_uuid[ESP_UUID_LEN_128] = {
    0x25, 0xcf, 0xa6, 0xcc, 0x9e, 0xeb, 0x21, 0x85,
    0xee, 0x11, 0x66, 0xf0, 0x0b, 0xff, 0x00, 0x00
};

uint8_t char_fob_state_uuid[ESP_UUID_LEN_128] = {
    0x25, 0xcf, 0xa6, 0xcc, 0x9e, 0xeb, 0x21, 0x85,
    0xee, 0x11, 0x66, 0xf0, 0x0c, 0xff, 0x00, 0x00
};

esp_ble_adv_data_t adv_data = {
    .set_scan_rsp = false,
    .include_name = false,
    .include_txpower = false,
    .min_interval = 0,
    .max_interval = 0,
    .appearance = 0x00,
    .service_uuid_len = sizeof(service_uuid),
    .p_service_uuid = service_uuid,
    .flag = (ESP_BLE_ADV_FLAG_GEN_DISC | ESP_BLE_ADV_FLAG_BREDR_NOT_SPT),
};

esp_ble_adv_data_t scan_rsp_data = {
    .set_scan_rsp = true,
    .include_name = true,
    .include_txpower = true,
    .min_interval = 0x20,
    .max_interval = 0x40,
    .appearance = 0x00,
    .service_uuid_len = 0,
    .p_service_uuid = nullptr,
    .flag = (ESP_BLE_ADV_FLAG_GEN_DISC | ESP_BLE_ADV_FLAG_BREDR_NOT_SPT),
};

esp_ble_adv_params_t adv_params = {
    .adv_int_min = 0x40,
    .adv_int_max = 0x40,
    .adv_type = ADV_TYPE_IND,
    .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
    .channel_map = ADV_CHNL_ALL,
    .adv_filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
};

const uint16_t primary_service_uuid = ESP_GATT_UUID_PRI_SERVICE;
const uint16_t character_declaration_uuid = ESP_GATT_UUID_CHAR_DECLARE;
const uint16_t character_client_config_uuid = ESP_GATT_UUID_CHAR_CLIENT_CONFIG;
const uint16_t character_user_description = ESP_GATT_UUID_CHAR_DESCRIPTION;

const uint8_t char_prop_rw_notify =
    ESP_GATT_CHAR_PROP_BIT_NOTIFY | ESP_GATT_CHAR_PROP_BIT_WRITE |
    ESP_GATT_CHAR_PROP_BIT_READ;
const uint8_t char_prop_read_notify =
    ESP_GATT_CHAR_PROP_BIT_READ | ESP_GATT_CHAR_PROP_BIT_NOTIFY;
const uint8_t char_prop_write_notify =
    ESP_GATT_CHAR_PROP_BIT_NOTIFY | ESP_GATT_CHAR_PROP_BIT_WRITE;
const uint8_t char_prop_write = ESP_GATT_CHAR_PROP_BIT_WRITE;

constexpr uint16_t GAME_STATE_VAL_LEN = 20;
constexpr uint16_t GAME_CONFIG_VAL_LEN = 8;
constexpr uint16_t FOB_STATE_VAL_LEN = 22;

const uint8_t char1_name[] = "Characteristic_button1";
const uint8_t char2_name[] = "Characteristic_button2";
const uint8_t char3_name[] = "Characteristic_battery";
const uint8_t char_ccc[2] = {0x00, 0x00};
const uint8_t char_value[4] = {0x11, 0x22, 0x33, 0x44};
const uint8_t button_notify[2] = {0x03, 0x04};
const uint8_t battery_notify[2] = {0x07, 0x08};
const uint8_t vibro_value[1] = {0x01};
const uint8_t char_value_mpu[1] = {0x00};
const uint8_t char_value_mpu_accel[5] = {0x11, 0x22, 0x33, 0x44, 0x55};
const uint8_t char_value_mpu_auto[2] = {0x01, 0x02};
const uint8_t payment_ticket[6] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
const uint8_t game_state_default[GAME_STATE_VAL_LEN] = {};
const uint8_t game_config_default[GAME_CONFIG_VAL_LEN] = {};
const uint8_t fob_state_default[FOB_STATE_VAL_LEN] = {};

enum {
    IDX_SVC,
    IDX_CHAR_A, IDX_CHAR_VAL_A, IDX_CHAR_CFG_A, IDX_CHAR_CFG_A_2,
    IDX_CHAR_B, IDX_CHAR_VAL_B, IDX_CHAR_CFG_B, IDX_CHAR_CFG_B_2,
    IDX_CHAR_C, IDX_CHAR_VAL_C, IDX_CHAR_CFG_C, IDX_CHAR_CFG_C_2,
    IDX_CHAR_D, IDX_CHAR_VAL_D,
    IDX_CHAR_E, IDX_CHAR_VAL_E, IDX_CHAR_CFG_E_2,
    IDX_CHAR_F, IDX_CHAR_VAL_F, IDX_CHAR_CFG_F_2,
    IDX_CHAR_J, IDX_CHAR_VAL_J,
    IDX_CHAR_I, IDX_CHAR_VAL_I, IDX_CHAR_CFG_I_2,
    IDX_CHAR_STATE, IDX_CHAR_VAL_STATE, IDX_CHAR_CFG_STATE,
    IDX_CHAR_CONFIG, IDX_CHAR_VAL_CONFIG,
    IDX_CHAR_FOB, IDX_CHAR_VAL_FOB, IDX_CHAR_CFG_FOB,
    HRS_IDX_NB,
};

struct GattsProfileInst {
    esp_gatts_cb_t gatts_cb;
    esp_gatt_if_t gatts_if;
};

GattsProfileInst profile_tab[PROFILE_NUM] = {};

uint16_t gatt_db_handle_table[HRS_IDX_NB] = {};
uint16_t conn_id = 0;
esp_bd_addr_t remote_bda = {};
bool adv_config_done = 0;
bool connected = false;
bool stack_on = false;
bool shutting_down = false;
int gap_handler_id = -1;

constexpr uint32_t ADV_RETRY_DELAY_MS = 150;
constexpr uint32_t ADV_RETRY_MAX_MS = 1000;
volatile bool adv_start_pending = false;
volatile bool adv_start_inflight = false;
volatile uint32_t adv_retry_at_ms = 0;
uint32_t adv_retry_delay_ms = ADV_RETRY_DELAY_MS;

SemaphoreHandle_t api_lock = nullptr;
SemaphoreHandle_t done_sem = nullptr;
TaskHandle_t task_handle = nullptr;
volatile bool stop_requested = false;
volatile bool exit_requested = false;
bool session_active = false;
int acquire_count = 0;
bool radio_held = false;

void ttc_ble_force_shutdown(void);

uint16_t seq_button1 = 1;
uint16_t seq_button2 = 1;

uni_ttc_ble_vibro_cb_t vibro_cb = nullptr;
uni_ttc_ble_battery_cb_t battery_cb = nullptr;
uni_ttc_ble_conn_cb_t conn_cb = nullptr;
uni_ttc_ble_mpu_auto_cb_t mpu_auto_cb = nullptr;
uni_ttc_ble_config_cb_t config_cb = nullptr;
volatile bool state_notify_enabled = false;
volatile bool fob_notify_enabled = false;

uint16_t char_index_for(uint8_t ch)
{
    switch (ch) {
    case 2: return IDX_CHAR_VAL_A;
    case 6: return IDX_CHAR_VAL_B;
    case 10: return IDX_CHAR_VAL_C;
    case 13: return IDX_CHAR_VAL_D;
    case 16: return IDX_CHAR_VAL_E;
    case 20: return IDX_CHAR_VAL_F;
    case 23: return IDX_CHAR_VAL_J;
    case 26: return IDX_CHAR_VAL_I;
    default: return 0;
    }
}

uint32_t ttc_ble_now_ms()
{
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

void adv_retry_backoff()
{
    if (adv_retry_delay_ms < ADV_RETRY_MAX_MS) {
        adv_retry_delay_ms *= 2;
        if (adv_retry_delay_ms > ADV_RETRY_MAX_MS) {
            adv_retry_delay_ms = ADV_RETRY_MAX_MS;
        }
    }
}

void adv_schedule_retry(uint32_t delay_ms)
{
    if (shutting_down) {
        return;
    }
    adv_start_pending = true;
    adv_retry_at_ms = ttc_ble_now_ms() + delay_ms;
}

void adv_start_now()
{
    if (shutting_down) {
        return;
    }
    adv_start_pending = false;
    adv_start_inflight = true;
    const esp_err_t err = esp_ble_gap_start_advertising(&adv_params);
    if (err != ESP_OK) {
        adv_start_inflight = false;
        adv_retry_backoff();
        ESP_LOGW(TAG, "advertising request failed: %s, retry in %lu ms",
                 esp_err_to_name(err), (unsigned long)adv_retry_delay_ms);
        adv_schedule_retry(adv_retry_delay_ms);
    }
}

void adv_retry_poll()
{
    if (!adv_start_pending || adv_start_inflight || shutting_down) {
        return;
    }
    if ((int32_t)(ttc_ble_now_ms() - adv_retry_at_ms) < 0) {
        return;
    }
    adv_start_now();
}

void gatts_profile_event_handler(esp_gatts_cb_event_t event,
                                 esp_gatt_if_t gatts_if,
                                 esp_ble_gatts_cb_param_t *param);

const esp_gatts_attr_db_t gatt_db[HRS_IDX_NB] = {
    [IDX_SVC] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&primary_service_uuid,
          ESP_GATT_PERM_READ, sizeof(uint16_t),
          sizeof(service_uuid_gatt), (uint8_t *)service_uuid_gatt}},

    [IDX_CHAR_A] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_declaration_uuid,
          ESP_GATT_PERM_READ, CHAR_DECLARATION_SIZE, CHAR_DECLARATION_SIZE,
          (uint8_t *)&char_prop_rw_notify}},

    [IDX_CHAR_VAL_A] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_128, (uint8_t *)char_button1_uuid, ESP_GATT_PERM_READ,
          SHORT_CHAR_VAL_LEN, sizeof(char_value), (uint8_t *)char_value}},

    [IDX_CHAR_CFG_A] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_user_description,
          ESP_GATT_PERM_READ, sizeof(char1_name), sizeof(char1_name),
          (uint8_t *)char1_name}},

    [IDX_CHAR_CFG_A_2] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_client_config_uuid,
          ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE, sizeof(uint16_t),
          sizeof(char_ccc), (uint8_t *)char_ccc}},

    [IDX_CHAR_B] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_declaration_uuid,
          ESP_GATT_PERM_READ, CHAR_DECLARATION_SIZE, CHAR_DECLARATION_SIZE,
          (uint8_t *)&char_prop_rw_notify}},

    [IDX_CHAR_VAL_B] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_128, (uint8_t *)char_button2_uuid, ESP_GATT_PERM_READ,
          SHORT_CHAR_VAL_LEN, sizeof(button_notify), (uint8_t *)button_notify}},

    [IDX_CHAR_CFG_B] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_user_description,
          ESP_GATT_PERM_READ, sizeof(char2_name), sizeof(char2_name),
          (uint8_t *)char2_name}},

    [IDX_CHAR_CFG_B_2] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_client_config_uuid,
          ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE, sizeof(uint16_t),
          sizeof(char_ccc), (uint8_t *)char_ccc}},

    [IDX_CHAR_C] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_declaration_uuid,
          ESP_GATT_PERM_READ, CHAR_DECLARATION_SIZE, CHAR_DECLARATION_SIZE,
          (uint8_t *)&char_prop_read_notify}},

    [IDX_CHAR_VAL_C] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_128, (uint8_t *)char_battery_uuid,
          ESP_GATT_PERM_READ_ENCRYPTED, LONG_CHAR_VAL_LEN,
          sizeof(battery_notify), (uint8_t *)battery_notify}},

    [IDX_CHAR_CFG_C] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_user_description,
          ESP_GATT_PERM_READ, sizeof(char3_name), sizeof(char3_name),
          (uint8_t *)char3_name}},

    [IDX_CHAR_CFG_C_2] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_client_config_uuid,
          ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE, sizeof(uint16_t),
          sizeof(char_ccc), (uint8_t *)char_ccc}},

    [IDX_CHAR_D] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_declaration_uuid,
          ESP_GATT_PERM_WRITE, CHAR_DECLARATION_SIZE, CHAR_DECLARATION_SIZE,
          (uint8_t *)&char_prop_write_notify}},

    [IDX_CHAR_VAL_D] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_128, (uint8_t *)char_vibration_uuid,
          ESP_GATT_PERM_WRITE, SHORT_CHAR_VAL_LEN, sizeof(vibro_value),
          (uint8_t *)vibro_value}},

    [IDX_CHAR_E] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_declaration_uuid,
          ESP_GATT_PERM_READ, CHAR_DECLARATION_SIZE, CHAR_DECLARATION_SIZE,
          (uint8_t *)&char_prop_read_notify}},

    [IDX_CHAR_VAL_E] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_128, (uint8_t *)char_mpu_uuid, ESP_GATT_PERM_READ,
          LONG_CHAR_VAL_LEN, sizeof(char_value_mpu),
          (uint8_t *)char_value_mpu}},

    [IDX_CHAR_CFG_E_2] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_client_config_uuid,
          ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE, sizeof(uint16_t),
          sizeof(char_ccc), (uint8_t *)char_ccc}},

    [IDX_CHAR_F] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_declaration_uuid,
          ESP_GATT_PERM_READ, CHAR_DECLARATION_SIZE, CHAR_DECLARATION_SIZE,
          (uint8_t *)&char_prop_read_notify}},

    [IDX_CHAR_VAL_F] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_128, (uint8_t *)char_mpu_accel_uuid,
          ESP_GATT_PERM_READ, LONG_CHAR_VAL_LEN,
          sizeof(char_value_mpu_accel), (uint8_t *)char_value_mpu_accel}},

    [IDX_CHAR_CFG_F_2] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_client_config_uuid,
          ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE, sizeof(uint16_t),
          sizeof(char_ccc), (uint8_t *)char_ccc}},

    [IDX_CHAR_J] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_declaration_uuid,
          ESP_GATT_PERM_WRITE, CHAR_DECLARATION_SIZE, CHAR_DECLARATION_SIZE,
          (uint8_t *)&char_prop_write_notify}},

    [IDX_CHAR_VAL_J] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_128, (uint8_t *)char_mpu_auto_uuid,
          ESP_GATT_PERM_WRITE, SHORT_CHAR_VAL_LEN,
          sizeof(char_value_mpu_auto), (uint8_t *)char_value_mpu_auto}},

    [IDX_CHAR_I] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_declaration_uuid,
          ESP_GATT_PERM_WRITE, CHAR_DECLARATION_SIZE, CHAR_DECLARATION_SIZE,
          (uint8_t *)&char_prop_rw_notify}},

    [IDX_CHAR_VAL_I] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_128, (uint8_t *)char_payment_uuid,
          ESP_GATT_PERM_WRITE | ESP_GATT_PERM_READ, LONG_CHAR_VAL_LEN,
          sizeof(payment_ticket), (uint8_t *)payment_ticket}},

    [IDX_CHAR_CFG_I_2] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_client_config_uuid,
          ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE, sizeof(uint16_t),
          sizeof(char_ccc), (uint8_t *)char_ccc}},

    [IDX_CHAR_STATE] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_declaration_uuid,
          ESP_GATT_PERM_READ, CHAR_DECLARATION_SIZE, CHAR_DECLARATION_SIZE,
          (uint8_t *)&char_prop_read_notify}},

    [IDX_CHAR_VAL_STATE] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_128, (uint8_t *)char_game_state_uuid,
          ESP_GATT_PERM_READ, GAME_STATE_VAL_LEN,
          sizeof(game_state_default), (uint8_t *)game_state_default}},

    [IDX_CHAR_CFG_STATE] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_client_config_uuid,
          ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE, sizeof(uint16_t),
          sizeof(char_ccc), (uint8_t *)char_ccc}},

    [IDX_CHAR_CONFIG] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_declaration_uuid,
          ESP_GATT_PERM_READ, CHAR_DECLARATION_SIZE, CHAR_DECLARATION_SIZE,
          (uint8_t *)&char_prop_write}},

    [IDX_CHAR_VAL_CONFIG] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_128, (uint8_t *)char_game_config_uuid,
          ESP_GATT_PERM_WRITE, GAME_CONFIG_VAL_LEN,
          sizeof(game_config_default), (uint8_t *)game_config_default}},

    [IDX_CHAR_FOB] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_declaration_uuid,
          ESP_GATT_PERM_READ, CHAR_DECLARATION_SIZE, CHAR_DECLARATION_SIZE,
          (uint8_t *)&char_prop_read_notify}},

    [IDX_CHAR_VAL_FOB] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_128, (uint8_t *)char_fob_state_uuid,
          ESP_GATT_PERM_READ, FOB_STATE_VAL_LEN,
          sizeof(fob_state_default), (uint8_t *)fob_state_default}},

    [IDX_CHAR_CFG_FOB] =
        {{ESP_GATT_AUTO_RSP},
         {ESP_UUID_LEN_16, (uint8_t *)&character_client_config_uuid,
          ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE, sizeof(uint16_t),
          sizeof(char_ccc), (uint8_t *)char_ccc}},
};

void send_battery_value(bool indicate)
{
    if (!connected || !stack_on || gatt_db_handle_table[IDX_CHAR_VAL_C] == 0) {
        return;
    }
    uint16_t mv = battery_cb ? battery_cb() : 3700;
    if (mv == 0) {
        mv = 3700;
    }
    const uint8_t value[3] = {
        (uint8_t)(mv / 1000),
        (uint8_t)((mv % 1000) / 100),
        (uint8_t)((mv % 100) / 10),
    };
    const esp_err_t err = esp_ble_gatts_send_indicate(
        profile_tab[PROFILE_APP_IDX].gatts_if, conn_id,
        gatt_db_handle_table[IDX_CHAR_VAL_C], sizeof(value),
        (uint8_t *)value, indicate);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "battery notify failed: %s", esp_err_to_name(err));
    }
}

void send_game_state_value()
{
    if (!connected || !stack_on || !state_notify_enabled ||
        gatt_db_handle_table[IDX_CHAR_VAL_STATE] == 0) {
        return;
    }
    const uint8_t *value = nullptr;
    uint16_t length = 0;
    if (esp_ble_gatts_get_attr_value(gatt_db_handle_table[IDX_CHAR_VAL_STATE],
                                     &length, &value) != ESP_OK ||
        value == nullptr || length == 0) {
        return;
    }
    const esp_err_t err = esp_ble_gatts_send_indicate(
        profile_tab[PROFILE_APP_IDX].gatts_if, conn_id,
        gatt_db_handle_table[IDX_CHAR_VAL_STATE], length, (uint8_t *)value,
        false);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "game state notify failed: %s", esp_err_to_name(err));
    }
}

void send_fob_state_value()
{
    if (!connected || !stack_on || !fob_notify_enabled ||
        gatt_db_handle_table[IDX_CHAR_VAL_FOB] == 0) {
        return;
    }
    const uint8_t *value = nullptr;
    uint16_t length = 0;
    if (esp_ble_gatts_get_attr_value(gatt_db_handle_table[IDX_CHAR_VAL_FOB],
                                     &length, &value) != ESP_OK ||
        value == nullptr || length == 0) {
        return;
    }
    const esp_err_t err = esp_ble_gatts_send_indicate(
        profile_tab[PROFILE_APP_IDX].gatts_if, conn_id,
        gatt_db_handle_table[IDX_CHAR_VAL_FOB], length, (uint8_t *)value,
        false);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "fob state notify failed: %s", esp_err_to_name(err));
    }
}

void handle_write(esp_gatt_if_t gatts_if, esp_ble_gatts_cb_param_t *param)
{
    const uint16_t handle = param->write.handle;
    ESP_LOGI(TAG, "write h=%04x len=%u", handle, param->write.len);

    if (handle == gatt_db_handle_table[IDX_CHAR_CFG_C_2] &&
        param->write.len == 2) {
        const uint16_t descr_value =
            (uint16_t)(param->write.value[1] << 8 | param->write.value[0]);
        if (descr_value == 0x0001) {
            send_battery_value(false);
            ESP_LOGI(TAG, "battery notify enabled");
        } else if (descr_value == 0x0002) {
            send_battery_value(true);
            ESP_LOGI(TAG, "battery indicate enabled");
        } else if (descr_value == 0x0000) {
            ESP_LOGI(TAG, "battery notify disabled");
        }
    }

    if (handle == gatt_db_handle_table[IDX_CHAR_CFG_STATE] &&
        param->write.len == 2) {
        const uint16_t descr_value =
            (uint16_t)(param->write.value[1] << 8 | param->write.value[0]);
        if (descr_value == 0x0001) {
            state_notify_enabled = true;
            send_game_state_value();
            ESP_LOGI(TAG, "game state notify enabled");
        } else if (descr_value == 0x0000) {
            state_notify_enabled = false;
            ESP_LOGI(TAG, "game state notify disabled");
        }
    }

    if (handle == gatt_db_handle_table[IDX_CHAR_CFG_FOB] &&
        param->write.len == 2) {
        const uint16_t descr_value =
            (uint16_t)(param->write.value[1] << 8 | param->write.value[0]);
        if (descr_value == 0x0001) {
            fob_notify_enabled = true;
            send_fob_state_value();
            ESP_LOGI(TAG, "fob state notify enabled");
        } else if (descr_value == 0x0000) {
            fob_notify_enabled = false;
            ESP_LOGI(TAG, "fob state notify disabled");
        }
    }

    if (handle == gatt_db_handle_table[IDX_CHAR_VAL_CONFIG] && connected &&
        param->write.len >= 5) {
        const uint8_t *value = param->write.value;
        if (value[0] == 1 && config_cb) {
            ESP_LOGI(TAG, "game config write: point=%u serve=%u wins=%u bal=%u",
                     value[2], value[3], value[4], value[1] & 0x01);
            config_cb(value[2], value[3], value[4], (value[1] & 0x01) != 0);
        }
    }

    if (handle == gatt_db_handle_table[IDX_CHAR_VAL_D] && connected &&
        param->write.len == 4) {
        const uint8_t *value = nullptr;
        uint16_t length = 0;
        if (esp_ble_gatts_get_attr_value(handle, &length, &value) == ESP_OK &&
            value != nullptr && length > 0) {
            const uint8_t vibro = value[0];
            ESP_LOGI(TAG, "vibro write: %u", vibro);
            if (vibro_cb) {
                vibro_cb(vibro);
            }
        }
    }

    if (handle == gatt_db_handle_table[IDX_CHAR_VAL_J] && connected &&
        param->write.len == 8) {
        const uint8_t *value = nullptr;
        uint16_t length = 0;
        if (esp_ble_gatts_get_attr_value(handle, &length, &value) == ESP_OK &&
            value != nullptr && length >= 5) {
            ESP_LOGI(TAG, "mpu auto write: param=%u value=%u", value[0],
                     value[4]);
            if (mpu_auto_cb) {
                mpu_auto_cb(value[0], value[4]);
            }
        }
    }

    if (param->write.need_rsp) {
        esp_ble_gatts_send_response(gatts_if, param->write.conn_id,
                                    param->write.trans_id, ESP_GATT_OK, nullptr);
    }
}

void gatts_profile_event_handler(esp_gatts_cb_event_t event,
                                 esp_gatt_if_t gatts_if,
                                 esp_ble_gatts_cb_param_t *param)
{
    switch (event) {
    case ESP_GATTS_REG_EVT: {
        adv_config_done = 0;
        if (esp_ble_gap_config_adv_data(&adv_data) == ESP_OK) {
            adv_config_done |= ADV_CONFIG_FLAG;
        } else {
            ESP_LOGE(TAG, "config adv data failed");
        }
        if (esp_ble_gap_config_adv_data(&scan_rsp_data) == ESP_OK) {
            adv_config_done |= SCAN_RSP_CONFIG_FLAG;
        } else {
            ESP_LOGE(TAG, "config scan response failed");
        }
        if (esp_ble_gatts_create_attr_tab(gatt_db, gatts_if, HRS_IDX_NB,
                                          SVC_INST_ID) != ESP_OK) {
            ESP_LOGE(TAG, "create attr table failed");
        }
        break;
    }
    case ESP_GATTS_CREAT_ATTR_TAB_EVT:
        if (param->add_attr_tab.status != ESP_GATT_OK ||
            param->add_attr_tab.num_handle != HRS_IDX_NB) {
            ESP_LOGE(TAG, "create attr table abnormal, status=%d handles=%d",
                     param->add_attr_tab.status,
                     param->add_attr_tab.num_handle);
            break;
        }
        memcpy(gatt_db_handle_table, param->add_attr_tab.handles,
               sizeof(gatt_db_handle_table));
        esp_ble_gatts_start_service(gatt_db_handle_table[IDX_SVC]);
        ESP_LOGI(TAG, "attribute table created, handles=%d", HRS_IDX_NB);
        ESP_LOGI(TAG,
                 "h svc=%04x state=%04x statecfg=%04x config=%04x cfgval=%04x "
                 "a=%04x aval=%04x acfg=%04x b=%04x bval=%04x bcfg=%04x "
                 "c=%04x cval=%04x ccfg=%04x d=%04x dval=%04x "
                 "e=%04x eval=%04x ecfg=%04x f=%04x fval=%04x fcfg=%04x "
                 "j=%04x jval=%04x i=%04x ival=%04x icfg=%04x",
                 gatt_db_handle_table[IDX_SVC],
                 gatt_db_handle_table[IDX_CHAR_STATE],
                 gatt_db_handle_table[IDX_CHAR_CFG_STATE],
                 gatt_db_handle_table[IDX_CHAR_CONFIG],
                 gatt_db_handle_table[IDX_CHAR_VAL_CONFIG],
                 gatt_db_handle_table[IDX_CHAR_A],
                 gatt_db_handle_table[IDX_CHAR_VAL_A],
                 gatt_db_handle_table[IDX_CHAR_CFG_A_2],
                 gatt_db_handle_table[IDX_CHAR_B],
                 gatt_db_handle_table[IDX_CHAR_VAL_B],
                 gatt_db_handle_table[IDX_CHAR_CFG_B_2],
                 gatt_db_handle_table[IDX_CHAR_C],
                 gatt_db_handle_table[IDX_CHAR_VAL_C],
                 gatt_db_handle_table[IDX_CHAR_CFG_C_2],
                 gatt_db_handle_table[IDX_CHAR_D],
                 gatt_db_handle_table[IDX_CHAR_VAL_D],
                 gatt_db_handle_table[IDX_CHAR_E],
                 gatt_db_handle_table[IDX_CHAR_VAL_E],
                 gatt_db_handle_table[IDX_CHAR_CFG_E_2],
                 gatt_db_handle_table[IDX_CHAR_F],
                 gatt_db_handle_table[IDX_CHAR_VAL_F],
                 gatt_db_handle_table[IDX_CHAR_CFG_F_2],
                 gatt_db_handle_table[IDX_CHAR_J],
                 gatt_db_handle_table[IDX_CHAR_VAL_J],
                 gatt_db_handle_table[IDX_CHAR_I],
                 gatt_db_handle_table[IDX_CHAR_VAL_I],
                 gatt_db_handle_table[IDX_CHAR_CFG_I_2]);
        break;
    case ESP_GATTS_CONNECT_EVT:
        /* Bluedroid also reports outgoing GATTC (central) links to GATTS
         * profiles with link_role=master. Those are S01 fobs, not a phone
         * connected to the TTC GATT server; ignoring them is required both
         * for correct conn_id and for advertising. */
        if (param->connect.link_role != 0x01) {
            ESP_LOGI(TAG, "ignore master link in GATTS connect, conn_id=%u",
                     (unsigned)param->connect.conn_id);
            break;
        }
        conn_id = param->connect.conn_id;
        memcpy(remote_bda, param->connect.remote_bda, sizeof(remote_bda));
        connected = true;
        adv_start_pending = false;
        adv_retry_delay_ms = ADV_RETRY_DELAY_MS;
        ESP_LOGI(TAG, "connected, conn_id=%u", conn_id);
        uni_diag_journal_logf('I', "BOOTLOG", "ble ttc connect conn_id=%u",
                              (unsigned)conn_id);
        if (conn_cb) {
            conn_cb(true);
        }
        break;
    case ESP_GATTS_DISCONNECT_EVT:
        if (!connected ||
            memcmp(param->disconnect.remote_bda, remote_bda,
                   sizeof(remote_bda)) != 0) {
            ESP_LOGI(TAG, "ignore non-TTC GATTS disconnect");
            break;
        }
        connected = false;
        conn_id = 0;
        state_notify_enabled = false;
        fob_notify_enabled = false;
        ESP_LOGI(TAG, "disconnected, restart advertising");
        uni_diag_journal_log('I', "BOOTLOG",
                             "ble ttc disconnect restart adv");
        if (conn_cb) {
            conn_cb(false);
        }
        if (!shutting_down) {
            adv_retry_delay_ms = ADV_RETRY_DELAY_MS;
            adv_schedule_retry(ADV_RETRY_DELAY_MS);
        }
        break;
    case ESP_GATTS_WRITE_EVT:
        if (!param->write.is_prep) {
            handle_write(gatts_if, param);
        }
        break;
    case ESP_GATTS_MTU_EVT:
        ESP_LOGI(TAG, "MTU=%u", param->mtu.mtu);
        break;
    case ESP_GATTS_CONF_EVT:
        break;
    default:
        break;
    }
}

void gap_event_handler(esp_gap_ble_cb_event_t event,
                       esp_ble_gap_cb_param_t *param)
{
    switch (event) {
    case ESP_GAP_BLE_ADV_DATA_SET_COMPLETE_EVT:
        adv_config_done &= ~ADV_CONFIG_FLAG;
        if (adv_config_done == 0) {
            adv_start_now();
        }
        break;
    case ESP_GAP_BLE_SCAN_RSP_DATA_SET_COMPLETE_EVT:
        adv_config_done &= ~SCAN_RSP_CONFIG_FLAG;
        if (adv_config_done == 0) {
            adv_start_now();
        }
        break;
    case ESP_GAP_BLE_ADV_START_COMPLETE_EVT:
        adv_start_inflight = false;
        if (param->adv_start_cmpl.status != ESP_BT_STATUS_SUCCESS) {
            ESP_LOGE(TAG, "advertising start failed (status=%u)",
                     (unsigned)param->adv_start_cmpl.status);
            uni_diag_journal_logf('W', "BOOTLOG",
                                  "ble adv start fail status=%u",
                                  (unsigned)param->adv_start_cmpl.status);
            if (!connected && !shutting_down) {
                adv_retry_backoff();
                adv_schedule_retry(adv_retry_delay_ms);
            }
        } else {
            adv_retry_delay_ms = ADV_RETRY_DELAY_MS;
            esp_ble_gatt_set_local_mtu(256);
            ESP_LOGI(TAG, "advertising started");
            uni_diag_journal_log('I', "BOOTLOG", "ble adv started");
        }
        break;
    case ESP_GAP_BLE_ADV_STOP_COMPLETE_EVT:
        ESP_LOGI(TAG, "advertising stopped");
        break;
    case ESP_GAP_BLE_AUTH_CMPL_EVT:
        if (connected &&
            memcmp(param->ble_security.auth_cmpl.bd_addr, remote_bda,
                   sizeof(remote_bda)) == 0) {
            ESP_LOGI(TAG, "pair status = %s",
                     param->ble_security.auth_cmpl.success ? "success"
                                                           : "fail");
        }
        break;
    default:
        break;
    }
}

void gatts_event_handler(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if,
                         esp_ble_gatts_cb_param_t *param)
{
    if (event == ESP_GATTS_REG_EVT) {
        if (param->reg.status == ESP_GATT_OK) {
            profile_tab[PROFILE_APP_IDX].gatts_if = gatts_if;
        } else {
            ESP_LOGE(TAG, "gatts app register failed, status=%d",
                     param->reg.status);
            return;
        }
    }
    for (int i = 0; i < PROFILE_NUM; i++) {
        if (gatts_if == ESP_GATT_IF_NONE ||
            gatts_if == profile_tab[i].gatts_if) {
            if (profile_tab[i].gatts_cb) {
                profile_tab[i].gatts_cb(event, gatts_if, param);
            }
        }
    }
}

bool stack_init()
{
    if (!uni_ble_core_acquire()) {
        ESP_LOGE(TAG, "BLE core acquire failed");
        return false;
    }
    shutting_down = false;
    state_notify_enabled = false;
    fob_notify_enabled = false;
    adv_start_pending = false;
    adv_start_inflight = false;
    adv_retry_delay_ms = ADV_RETRY_DELAY_MS;
    gap_handler_id = uni_ble_core_add_gap_handler(gap_event_handler);
    uni_ble_core_set_gatts_handler(gatts_event_handler);

    profile_tab[PROFILE_APP_IDX].gatts_cb = gatts_profile_event_handler;
    profile_tab[PROFILE_APP_IDX].gatts_if = ESP_GATT_IF_NONE;
    adv_config_done = 0;

    if (esp_ble_gatts_app_register(ESP_APP_ID) != ESP_OK) {
        ESP_LOGE(TAG, "gatts app register failed");
        uni_ble_core_set_gatts_handler(nullptr);
        if (gap_handler_id >= 0) {
            uni_ble_core_remove_gap_handler(gap_handler_id);
            gap_handler_id = -1;
        }
        uni_ble_core_release();
        return false;
    }

    ESP_LOGI(TAG, "gatts app registering on shared BLE stack");
    uni_diag_journal_log('I', "BOOTLOG", "ble ttc server registering");
    return true;
}

void stack_deinit()
{
    stack_on = false;
    state_notify_enabled = false;
    fob_notify_enabled = false;
    shutting_down = true;
    adv_start_pending = false;
    adv_start_inflight = false;
    if (connected) {
        esp_ble_gap_disconnect(remote_bda);
        vTaskDelay(pdMS_TO_TICKS(100));
        connected = false;
    }
    esp_ble_gap_stop_advertising();
    if (profile_tab[PROFILE_APP_IDX].gatts_if != ESP_GATT_IF_NONE) {
        esp_ble_gatts_app_unregister(profile_tab[PROFILE_APP_IDX].gatts_if);
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    uni_ble_core_set_gatts_handler(nullptr);
    if (gap_handler_id >= 0) {
        uni_ble_core_remove_gap_handler(gap_handler_id);
        gap_handler_id = -1;
    }
    memset(gatt_db_handle_table, 0, sizeof(gatt_db_handle_table));
    memset(&profile_tab, 0, sizeof(profile_tab));
    conn_id = 0;
    uni_ble_core_release();
}

void ttc_ble_force_shutdown(void)
{
    if (!api_lock) {
        return;
    }
    TaskHandle_t task = nullptr;
    xSemaphoreTake(api_lock, portMAX_DELAY);
    acquire_count = 0;
    radio_held = false;
    if (session_active && task_handle != nullptr) {
        task = task_handle;
        stop_requested = true;
    }
    xSemaphoreGive(api_lock);
    if (task) {
        xTaskNotifyGive(task);
        if (done_sem) {
            xSemaphoreTake(done_sem, pdMS_TO_TICKS(5000));
        }
    }
}

// Persistent worker: created once (uni_ttc_ble_prepare / first acquire), runs
// one BLE session per acquire()..release() pair, idles in between, deleted by
// uni_ttc_ble_shutdown() on app exit.
void ble_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (exit_requested) {
            break;
        }
        if (!session_active) {
            continue;
        }
        if (uni_radio_acquire_ble(3000, ttc_ble_force_shutdown)) {
            if (api_lock) {
                xSemaphoreTake(api_lock, portMAX_DELAY);
                radio_held = true;
                xSemaphoreGive(api_lock);
            }

            bool stop_before_init = false;
            if (api_lock) {
                xSemaphoreTake(api_lock, portMAX_DELAY);
                stop_before_init = stop_requested;
                xSemaphoreGive(api_lock);
            }
            const bool ok = !stop_before_init && stack_init();
            if (ok) {
                stack_on = true;
                while (!stop_requested) {
                    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(50));
                    adv_retry_poll();
                }
                stack_deinit();
            }
            stack_on = false;
        } else {
            ESP_LOGW(TAG, "radio acquire failed: Wi-Fi busy");
        }

        bool release_radio = false;
        if (api_lock) {
            xSemaphoreTake(api_lock, portMAX_DELAY);
            release_radio = radio_held;
            radio_held = false;
            session_active = false;
            xSemaphoreGive(api_lock);
        }
        if (release_radio) {
            uni_radio_release_ble();
        }
        if (done_sem) {
            xSemaphoreGive(done_sem);
        }
        if (exit_requested) {
            break;
        }
    }

    if (api_lock) {
        xSemaphoreTake(api_lock, portMAX_DELAY);
        task_handle = nullptr;
        session_active = false;
        xSemaphoreGive(api_lock);
    }
    if (done_sem) {
        xSemaphoreGive(done_sem);
    }
    vTaskDelete(nullptr);
}

}  // namespace

bool uni_ttc_ble_prepare(void)
{
    if (!api_lock) {
        api_lock = xSemaphoreCreateMutex();
        if (!api_lock) {
            return false;
        }
        done_sem = xSemaphoreCreateBinary();
        if (!done_sem) {
            return false;
        }
    }

    xSemaphoreTake(api_lock, portMAX_DELAY);
    if (task_handle == nullptr) {
        if (done_sem) {
            xSemaphoreTake(done_sem, 0);
        }
        stop_requested = false;
        exit_requested = false;
        const BaseType_t ret =
            xTaskCreatePinnedToCore(ble_task, "ttc_ble", 5120, nullptr, 5,
                                    &task_handle, 0);
        if (ret != pdPASS) {
            task_handle = nullptr;
            xSemaphoreGive(api_lock);
            ESP_LOGE(TAG, "task create failed: int free=%u largest=%u",
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL |
                                                       MALLOC_CAP_8BIT),
                     (unsigned)heap_caps_get_largest_free_block(
                         MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
            return false;
        }
    }
    xSemaphoreGive(api_lock);
    return true;
}

bool uni_ttc_ble_acquire(void)
{
    if (!uni_ttc_ble_prepare()) {
        return false;
    }

    TaskHandle_t task = nullptr;
    xSemaphoreTake(api_lock, portMAX_DELAY);
    acquire_count++;
    stop_requested = false;
    if (!session_active && task_handle != nullptr) {
        session_active = true;
        task = task_handle;
    }
    xSemaphoreGive(api_lock);
    if (task) {
        xTaskNotifyGive(task);
    }
    return true;
}

void uni_ttc_ble_release(void)
{
    if (!api_lock) {
        return;
    }
    TaskHandle_t task = nullptr;
    xSemaphoreTake(api_lock, portMAX_DELAY);
    if (acquire_count > 0) {
        acquire_count--;
    }
    if (acquire_count == 0 && session_active && task_handle != nullptr) {
        task = task_handle;
        stop_requested = true;
    }
    xSemaphoreGive(api_lock);

    if (task) {
        xTaskNotifyGive(task);
        if (done_sem) {
            xSemaphoreTake(done_sem, pdMS_TO_TICKS(5000));
        }
    }
}

void uni_ttc_ble_shutdown(void)
{
    if (!api_lock) {
        return;
    }
    TaskHandle_t task = nullptr;
    xSemaphoreTake(api_lock, portMAX_DELAY);
    acquire_count = 0;
    exit_requested = true;
    if (task_handle != nullptr) {
        task = task_handle;
        stop_requested = true;
    }
    xSemaphoreGive(api_lock);

    if (task) {
        xTaskNotifyGive(task);
        if (done_sem) {
            xSemaphoreTake(done_sem, pdMS_TO_TICKS(5000));
        }
    }
}

bool uni_ttc_ble_is_active(void)
{
    return stack_on;
}

bool uni_ttc_ble_is_connected(void)
{
    return connected;
}

bool uni_ttc_ble_notify_button(uint8_t player)
{
    if (state_notify_enabled) {
        return false;
    }
    if (!stack_on || !connected || profile_tab[PROFILE_APP_IDX].gatts_if ==
                                      ESP_GATT_IF_NONE) {
        return false;
    }
    uint16_t handle = 0;
    uint16_t seq = 0;
    if (player == 1) {
        handle = gatt_db_handle_table[IDX_CHAR_VAL_A];
        seq = seq_button1++;
    } else if (player == 2) {
        handle = gatt_db_handle_table[IDX_CHAR_VAL_B];
        seq = seq_button2++;
    } else {
        return false;
    }
    if (handle == 0) {
        return false;
    }
    const uint8_t value[2] = {(uint8_t)(seq & 0xFF), 0};
    const esp_err_t err = esp_ble_gatts_send_indicate(
        profile_tab[PROFILE_APP_IDX].gatts_if, conn_id, handle,
        sizeof(value), (uint8_t *)value, false);
    return err == ESP_OK;
}

bool uni_ttc_ble_notify_both(void)
{
    const bool b1 = uni_ttc_ble_notify_button(1);
    const bool b2 = uni_ttc_ble_notify_button(2);
    return b1 && b2;
}

bool uni_ttc_ble_publish_game_state(const uint8_t *data, uint16_t len)
{
    if (!stack_on || data == nullptr || len == 0) {
        return false;
    }
    const uint16_t handle = gatt_db_handle_table[IDX_CHAR_VAL_STATE];
    if (handle == 0) {
        return false;
    }
    if (len > GAME_STATE_VAL_LEN) {
        len = GAME_STATE_VAL_LEN;
    }
    if (esp_ble_gatts_set_attr_value(handle, len, data) != ESP_OK) {
        return false;
    }
    send_game_state_value();
    return true;
}

bool uni_ttc_ble_is_game_state_sync_enabled(void)
{
    return state_notify_enabled;
}

bool uni_ttc_ble_publish_fob_state(const uint8_t *data, uint16_t len)
{
    if (!stack_on || data == nullptr || len == 0) {
        return false;
    }
    const uint16_t handle = gatt_db_handle_table[IDX_CHAR_VAL_FOB];
    if (handle == 0) {
        return false;
    }
    if (len > FOB_STATE_VAL_LEN) {
        len = FOB_STATE_VAL_LEN;
    }
    if (esp_ble_gatts_set_attr_value(handle, len, data) != ESP_OK) {
        return false;
    }
    send_fob_state_value();
    return true;
}

bool uni_ttc_ble_set_char_value(uint8_t ch, const uint8_t *data, uint16_t len)
{
    if (ch == 0 || data == nullptr || len == 0) {
        return false;
    }
    const uint16_t idx = char_index_for(ch);
    if (idx == 0 || gatt_db_handle_table[idx] == 0) {
        return false;
    }
    return esp_ble_gatts_set_attr_value(gatt_db_handle_table[idx], len, data) ==
           ESP_OK;
}

bool uni_ttc_ble_send_notification(uint8_t ch, const uint8_t *data,
                                   uint16_t len)
{
    if (!stack_on || !connected || data == nullptr || len == 0) {
        return false;
    }
    if (ch == 0) {
        return false;
    }
    const uint16_t idx = char_index_for(ch);
    if (idx == 0 || gatt_db_handle_table[idx] == 0) {
        return false;
    }
    return esp_ble_gatts_send_indicate(
               profile_tab[PROFILE_APP_IDX].gatts_if, conn_id,
               gatt_db_handle_table[idx], len, (uint8_t *)data, false) == ESP_OK;
}

void uni_ttc_ble_notify_battery(void)
{
    send_battery_value(false);
}

void uni_ttc_ble_set_vibro_cb(uni_ttc_ble_vibro_cb_t cb)
{
    vibro_cb = cb;
}

void uni_ttc_ble_set_battery_cb(uni_ttc_ble_battery_cb_t cb)
{
    battery_cb = cb;
}

void uni_ttc_ble_set_conn_cb(uni_ttc_ble_conn_cb_t cb)
{
    conn_cb = cb;
}

void uni_ttc_ble_set_mpu_auto_cb(uni_ttc_ble_mpu_auto_cb_t cb)
{
    mpu_auto_cb = cb;
}

void uni_ttc_ble_set_config_cb(uni_ttc_ble_config_cb_t cb)
{
    config_cb = cb;
}
