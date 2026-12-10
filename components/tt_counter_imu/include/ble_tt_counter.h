/*
 * SPDX-FileCopyrightText: 2021-2023 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Unlicense OR CC0-1.0
 *
 * Adapted for ESP32-S3 + Brookesia (tt_counter_app component)
 */

#ifndef BLE_TT_COUNTER_H
#define BLE_TT_COUNTER_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <math.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/timers.h"
#include "freertos/semphr.h"

#include "esp_sleep.h"
#include "driver/rtc_io.h"
#include "esp_system.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_app_desc.h"
#include "esp_timer.h"

#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_ble_api.h"
#include "esp_gatts_api.h"
#include "esp_gatt_common_api.h"

#include "nvs_flash.h"
#include "nvs.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "system_sleep.h"

#include "sdkconfig.h"

/* ============================================================
 *  S3-Specific GPIO Defines
 * ============================================================ */
#define CONFIG_BUTTON_GPIO_1        GPIO_NUM_0   /* BOOT button */
#define CONFIG_BUTTON_GPIO_2        SYSTEM_SLEEP_POWER_GPIO   /* POWER button (GPIO10) */
#define CONFIG_GPIO_OUTPUT_vibro    GPIO_NUM_18  /* Vibro motor */
#define CONFIG_BLINK_GPIO           GPIO_NUM_NC  /* No status LED on S3 AMOLED */

#define GPIO_OUTPUT_PIN_VIB  (1ULL<<CONFIG_GPIO_OUTPUT_vibro)
#define GPIO_INPUT_PIN_SEL   ((1ULL<<CONFIG_BUTTON_GPIO_1) | (1ULL<<CONFIG_BUTTON_GPIO_2))
#define GPIO_INPUT_PIN_ONE   (1ULL<<CONFIG_BUTTON_GPIO_1)
#define ESP_INTR_FLAG_DEFAULT 0

/* ============================================================
 *  Virtual button event codes for touch zones and BOOT combo.
 *  Deliberately above real GPIO numbers to avoid conflicts.
 * ============================================================ */
#define TT_COUNTER_TOUCH_BUTTON_1   100   /* Blue side  -> Button 1 */
#define TT_COUNTER_TOUCH_BUTTON_2   101   /* Red side   -> Button 2 */
#define TT_COUNTER_BOOT_BUTTON        102   /* BOOT short press -> won rally (blue/touch1) */
#define TT_COUNTER_BOOT_LONG_PRESS      103   /* BOOT held >= 1.5 s -> undo last point */
#define TT_COUNTER_POWER_BUTTON         104   /* POWER short press -> lost rally (red/touch2) */
#define TT_COUNTER_POWER_LONG_PRESS     105   /* POWER held >= 1.5 s -> exit TT Counter */
#define TT_COUNTER_BOTH_BUTTONS_UNDO    106   /* BOOT + POWER pressed together in watch game -> undo */
#define TT_COUNTER_BOTH_BUTTONS_UNDO    106   /* BOOT + POWER pressed together in watch game -> undo */

/* Long-press duration for BOOT undo and POWER exit: 1500 ms */
#define TT_COUNTER_LONG_PRESS_MS        1500

/* Legacy compat for old code referencing CONFIG_GPIO_OUTPUT_0 etc. */
#define CONFIG_GPIO_OUTPUT_0        GPIO_NUM_NC
#define CONFIG_GPIO_OUTPUT_1        GPIO_NUM_NC
#define CONFIG_GPIO_OUTPUT_2        GPIO_NUM_NC

/* ============================================================
 *  Structures
 * ============================================================ */
typedef struct {
    uint8_t *prepare_buf;
    int      prepare_len;
} prepare_type_env_t;

typedef enum {
    VIBRO_IDLE = 0,
    VIBRO_SINGLE_SHORT,
    VIBRO_SINGLE_LONG,
    VIBRO_ON_OFF,
    VIBRO_PATTERN_4,
} vibro_pattern_t;

struct gatts_profile_inst {
    esp_gatts_cb_t gatts_cb;
    uint16_t gatts_if;
    uint16_t app_id;
    uint16_t conn_id;
    uint16_t service_handle;
    esp_gatt_srvc_id_t service_id;
    uint16_t char_handle;
    esp_bt_uuid_t char_uuid;
    esp_gatt_perm_t perm;
    esp_gatt_char_prop_t property;
    uint16_t descr_handle;
    esp_bt_uuid_t descr_uuid;
};

typedef struct __attribute__((packed)) {
    uint8_t  control_ota;
    char     wifi_ssid[33];
    char     wifi_pass[65];
    char     ota_server_url[65];
    char     service_info[200];
} ble_ota_config_t;

typedef struct {
    uint32_t totalPeriodCount;
    char name[32];
    uint8_t date[3];
    uint8_t period;
    uint8_t payment;
    uint16_t uniqCode4[11];
    uint32_t unique_code6[11];
    bool active;
    uint8_t upgrade_firmware;
} nvs_data_t;

/* ============================================================
 *  GATT Attribute Table Indices
 * ============================================================ */
enum {
    IDX_SVC,
    IDX_CHAR_A,      IDX_CHAR_VAL_A,      IDX_CHAR_CFG_A,   IDX_CHAR_CFG_A_2,
    IDX_CHAR_B,      IDX_CHAR_VAL_B,      IDX_CHAR_CFG_B,   IDX_CHAR_CFG_B_2,
    IDX_CHAR_C,      IDX_CHAR_VAL_C,      IDX_CHAR_CFG_C,   IDX_CHAR_CFG_C_2,
    IDX_CHAR_D,      IDX_CHAR_VAL_D,
    IDX_CHAR_E,      IDX_CHAR_VAL_E,      IDX_CHAR_CFG_E_2,
    IDX_CHAR_F,      IDX_CHAR_VAL_F,      IDX_CHAR_CFG_F_2,
    IDX_CHAR_J,      IDX_CHAR_VAL_J,
    IDX_CHAR_I,      IDX_CHAR_VAL_I,      IDX_CHAR_CFG_I_2,
    IDX_CHAR_K,      IDX_CHAR_VAL_K,      IDX_CHAR_CFG_K_2,
    HRS_IDX_NB,
};

/* ============================================================
 *  Application constants
 * ============================================================ */
#define APP_TAG "TTCounter"
#define PROFILE_NUM                 1
#define PROFILE_APP_IDX             0
#define ESP_APP_ID                  0x55
#define SAMPLE_DEVICE_NAME          "TT Counter8"
#define SVC_INST_ID                 0

#define GATTS_EXAMPLE_CHAR_VAL_LEN_MAX 500
#define LONG_CHAR_VAL_LEN           500
#define SHORT_CHAR_VAL_LEN          10
#define GATTS_NOTIFY_FIRST_PACKET_LEN_MAX 20
#define PREPARE_BUF_MAX_SIZE        1024
#define CHAR_DECLARATION_SIZE       (sizeof(uint8_t))
#define ADV_CONFIG_FLAG             (1 << 0)
#define SCAN_RSP_CONFIG_FLAG        (1 << 1)

#define DEBUG_ON  0
#if DEBUG_ON
#define EXAMPLE_DEBUG ESP_LOGI
#else
#define EXAMPLE_DEBUG( tag, format, ... )
#endif

/* ============================================================
 *  Event Group Bits
 * ============================================================ */
#define EV_CONN   (1 << 0)
#define EV_MPU    (1 << 1)
#define EV_VIBRO  (1 << 2)
#define EV_DISPON (1 << 3)
#define EV_DISPOFF (1 << 4)
#define CONN_FLAG  ( (xEventGroupGetBits(xEventGroup) & EV_CONN) )
#define MPUTAG     ( (xEventGroupGetBits(xEventGroup) & EV_MPU) )
#define VIBRO_FLAG ( (xEventGroupGetBits(xEventGroup) & EV_VIBRO) )

#define P90                 BIT0
#define P_90                BIT1
#define P_C                 BIT2
#define A_MAX               BIT5
#define A_LOW               BIT6
#define A_HIGH              BIT7
#define T_A                 BIT8
#define T_90                BIT9
#define T90                 BIT10
//#define T_C                 BIT11
#define RUN_LOST            BIT11  /* reused unused T_C slot */
#define TSETINPROGRESS      BIT12
#define PLAYERWON           BIT13
#define PLAYERLOST          BIT14
#define ANGLEINX            BIT15
#define ANGLEOUTX           BIT16
#define ANGLEOUTY           BIT17
#define ANGLEOUTZ           BIT18
#define STARTSET            BIT19
#define APAUSEON            BIT20
#define ASETOUT             BIT21
#define TA_LOW              BIT22
#define P_O                 BIT23
extern bool win_lost;

/* ============================================================
 *  MPU Config Parameter IDs
 * ============================================================ */
#define LOWER_CAPTURE_RANGE   1
#define UPPER_CAPTURE_RANGE   2
#define CAPTURE_TIME          3
#define LOWER_RANGE_SENSIVITY 4
#define UPPER_RANGE_SENSIVITY 5
#define LOWER_BASE_VALUE      6
#define LOWER_BASE_VALUE_PLUS 7
#define DELAY_PROGRESS        8
#define UPPER_BASE_VALUE      9

/* ============================================================
 *  NVS Constants
 * ============================================================ */
#define NVS_NAMESPACE "storage"

/* ============================================================
 *  Global Variables (extern)
 * ============================================================ */
extern StaticEventGroup_t xEventBuffer;
extern EventGroupHandle_t xEventGroup;
extern StaticEventGroup_t xEventBufferMpu;
extern EventGroupHandle_t xEventGroupMpu;

extern uint16_t i_inc1;
extern uint16_t i_inc2;

extern esp_ble_adv_params_t adv_params;
extern esp_ble_adv_data_t adv_data;
extern esp_ble_adv_data_t scan_rsp_data;
extern uint8_t service_uuid[ESP_UUID_LEN_128];

extern QueueHandle_t gpio_evt_queue;
extern TimerHandle_t button_timer1;
extern TimerHandle_t button_timer2;
extern TimerHandle_t button_timer3;
extern TimerHandle_t button_timer4;
extern TimerHandle_t button_timer5;
extern TimerHandle_t wake_down_timer;
extern TimerHandle_t wake_down_disconn_timer;
extern TimerHandle_t battery_timer;
extern TimerHandle_t vibro_timer;

extern uint8_t deepsleepDisconnect;
extern uint8_t deepSleep;

extern vibro_pattern_t vibro_pattern;
extern uint8_t vibro_step;
extern volatile uint8_t callBackVibro;

extern SemaphoreHandle_t xSemaphoreWLC;

extern char status_msg[256];
extern int len;
extern ble_ota_config_t ble_ota_config;

extern nvs_data_t payTicket;
extern uint8_t currentDate[3];
extern uint8_t sizeOfIntHost;
extern esp_timer_handle_t ns_timer;
extern uint32_t delayMinute;
extern uint16_t notifyPeriodic;
extern uint16_t maxPeriodMinute;
extern uint16_t notifyPeriodMinute;
extern uint8_t amountPeriods;

extern volatile bool turbo;
extern float ypr[3];
extern int16_t accelReal[3];
extern int16_t accelReal_;
extern int16_t mainAngleDown;
extern int16_t mainAngleUp;
extern uint16_t delayExitT90;
extern uint16_t angle_90offset;
extern uint16_t startAngleOffSet;
extern uint16_t delayStartSet;
extern uint16_t accelMax;
extern uint16_t accelGameOn;
extern uint16_t freqScan;
extern uint16_t markEndGameTick;
extern uint16_t markStartGameTick;

/* Game state — updated by mpu_manager.c / gpio_manager.c, read by UI */
extern uint8_t g_score_p1;
extern uint8_t g_score_p2;
extern uint8_t g_sets_p1;
extern uint8_t g_sets_p2;

extern TaskHandle_t xHandleTaskButton;
extern TaskHandle_t xHandleMPU;
extern TaskHandle_t xHandleDataPLAYERWON;
extern TaskHandle_t xHandleDataSetOverA;
extern TaskHandle_t xHandleDataSetOverB;
extern TaskHandle_t xHandleDataPitch;
extern TaskHandle_t xHandleDataAccel;
extern TaskHandle_t xHandleDataCancel;
extern TaskHandle_t xHandleDataStartSet;
extern TaskHandle_t xHandleDataLost;
extern TaskHandle_t xHandleDataSetInProgress;
extern TaskHandle_t xHandleDataSetOut;
extern TaskHandle_t xHandleDataVictory;
extern TaskHandle_t xHandleA_MAXfalse;
extern TaskHandle_t xHandleDataTlow;

/* ============================================================
 *  Forward Declarations
 * ============================================================ */
#ifdef __cplusplus
extern "C" {
#endif

/* IMU tasks (replaced mpu6050) */
void imu_sampling_task(void *pvParameters);
void imu_calibration_task(void *pvParameters);

/* ble_service */
void gatts_set_OTA_attr_value(char* info, int len);
void get_vibro_status_ble(esp_ble_gatts_cb_param_t *param);

/* power_manager (AXP2101) */
int read_battery_level(void);

/* nvs_manager */
esp_err_t write_to_NVS(void);
esp_err_t read_to_NVS(void);
void send_calib_message_to_phone(const char* mess);

/* gpio_manager */
void buttonTimerHandle1(TimerHandle_t timer);
void buttonTimerHandle2(TimerHandle_t timer);
void buttonTimerHandle3(TimerHandle_t timer);
void buttonTimerHandle4(TimerHandle_t timer);
void buttonTimerHandle5(TimerHandle_t timer);
void wakeTimerHandle(TimerHandle_t timer);
void reseivedBatteryHandle(TimerHandle_t timer);
void vibro_timer_callback(TimerHandle_t xTimer);
void gpio_isr_handler(void* arg);

/* ble gap/gatts handlers */
void gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param);
void gatts_event_handler(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if, esp_ble_gatts_cb_param_t *param);

/* Init GPIO and timers only (safe to call before UI is ready) */
void tt_counter_init_gpio_timers(void);

/* Init IMU only (for watch mode without BLE) */
void tt_counter_init_imu(void);

/* Init IMU asynchronously on Core 1 (does not block LVGL task) */
void tt_counter_init_imu_async(void);

/* Start local button task for watch mode (no BLE) */
void tt_counter_start_watch_buttons(void);

/* Stop local button task */
void tt_counter_stop_watch_buttons(void);

/* Start/stop the physical button poll task. This task runs in all modes
 * (watch and phone) so BOOT/POWER always work. */
void tt_counter_start_button_poll(void);
void tt_counter_stop_button_poll(void);

/* Short BOOT restarts the device only when TT Counter main menu is active. */
extern void tt_counter_restart_if_main_screen(void);

/* Short BOOT restarts the device when the match has not started yet (watch mode). */
extern void tt_counter_restart_if_game_not_started(void);

/* Force-close the TT Counter app from C code (calls TTRefereeApp::close() which ends in esp_restart()) */
extern void tt_counter_close_app(void);

/* Init all (called from TTRefereeApp::run) */
void tt_counter_init_all(void);

/* Re-init BLE + IMU after a previous ble_api_shutdown (called from TTRefereeApp::run) */
void tt_counter_reinit_after_shutdown(void);

/* Entry point: spawn backend init task, do NOT block LVGL task */
void tt_counter_init_entry(void);

/* Callback type: backend init complete -> notify LVGL layer */
typedef void (*tt_counter_backend_ready_cb_t)(void);
void tt_counter_set_backend_ready_cb(tt_counter_backend_ready_cb_t cb);

/* Callback type: IMU init complete -> notify LVGL layer */
typedef void (*tt_counter_imu_ready_cb_t)(void);
void tt_counter_set_imu_ready_cb(tt_counter_imu_ready_cb_t cb);

/* Reset first-entry flag so next init_entry() does full init instead of reinit */
void tt_counter_reset_first_entry(void);

/* Clear touch debounce guard (called from buttonTimerHandle2) */
void tt_counter_touch_debounce_clear(void);

/* Reset game idle timer on any user/IMU activity (called from watch_button_task and score_refresh_cb) */
void tt_counter_reset_game_idle_timer(void);

#ifdef __cplusplus
}
#endif

#endif /* BLE_TT_COUNTER_H */
