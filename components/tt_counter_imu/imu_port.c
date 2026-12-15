#include "imu_port.h"

#include "ble_tt_counter.h"
#include "ble_api.h"
#include "imu_service.h"
#include "mpu_manager.h"
#include "qmi8658_wrapper.h"
#include "tt_counter_game_params.h"
#include "uni_ttcounter_ble.h"

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "freertos/timers.h"

#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include <math.h>

static const char *TAG = "TTC_IMU_PORT";

/* ============================================================
 *  Globals required by the exact Brookesia mpu_manager.c
 * ============================================================ */
StaticEventGroup_t xEventBuffer;
EventGroupHandle_t xEventGroup = NULL;
StaticEventGroup_t xEventBufferMpu;
EventGroupHandle_t xEventGroupMpu = NULL;

uint16_t i_inc1 = 1;
uint16_t i_inc2 = 1;

TaskHandle_t xHandleTaskButton = NULL;
TaskHandle_t xHandleMPU = NULL;
TaskHandle_t xHandleDataPLAYERWON = NULL;
TaskHandle_t xHandleDataSetOverA = NULL;
TaskHandle_t xHandleDataSetOverB = NULL;
TaskHandle_t xHandleDataPitch = NULL;
TaskHandle_t xHandleDataAccel = NULL;
TaskHandle_t xHandleDataCancel = NULL;
TaskHandle_t xHandleDataStartSet = NULL;
TaskHandle_t xHandleDataLost = NULL;
TaskHandle_t xHandleDataSetInProgress = NULL;
TaskHandle_t xHandleDataSetOut = NULL;
TaskHandle_t xHandleDataVictory = NULL;
TaskHandle_t xHandleA_MAXfalse = NULL;
TaskHandle_t xHandleDataTlow = NULL;

SemaphoreHandle_t xSemaphoreWLC = NULL;

TimerHandle_t button_timer1 = NULL;
TimerHandle_t button_timer2 = NULL;
TimerHandle_t button_timer3 = NULL;
TimerHandle_t button_timer4 = NULL;
TimerHandle_t button_timer5 = NULL;
TimerHandle_t wake_down_timer = NULL;
TimerHandle_t wake_down_disconn_timer = NULL;
TimerHandle_t battery_timer = NULL;
TimerHandle_t vibro_timer = NULL;

uint8_t deepsleepDisconnect = 6;
uint8_t deepSleep = 45;

bool win_lost = true;
volatile bool turbo = false;

float ypr[3] = {0};
int16_t accelReal[3] = {0};
int16_t accelReal_ = 0;
int16_t mainAngleDown = -85;
int16_t mainAngleUp = 85;
uint16_t delayExitT90 = 3000;
uint16_t angle_90offset = 22;
uint16_t startAngleOffSet = 8;
uint16_t delayStartSet = 3000;
uint16_t accelMax = 9000;
uint16_t accelGameOn = 7000;
uint16_t freqScan = 40;
uint16_t markEndGameTick = 1700;
uint16_t markStartGameTick = 1400;

char status_msg[256] = {0};
int len = 0;
volatile uint8_t callBackVibro = 1;

ble_ota_config_t ble_ota_config = {
    .control_ota = 0,
    .wifi_ssid = "ssid",
    .wifi_pass = "password",
    .ota_server_url = "",
    .service_info = "",
};

bool watchMode = false;

bool tt_counter_was_active = false;
bool tt_counter_was_pause = false;
bool tt_counter_was_resume = false;

static bool s_started = false;

static void imu_log_task(void *);
static esp_timer_handle_t s_vibro_suppress_timer;
static bool s_vibro_suppressed;
static uint16_t s_saved_accel_max;
static uint16_t s_saved_accel_game_on;

static void vibro_suppress_timer_cb(void *)
{
    if (!s_vibro_suppressed) {
        return;
    }
    accelMax = s_saved_accel_max;
    accelGameOn = s_saved_accel_game_on;
    s_vibro_suppressed = false;
}

void tt_counter_imu_vibro_suppress(uint32_t duration_ms)
{
    if (!s_started || !xEventGroupMpu) {
        return;
    }
    if (!s_vibro_suppress_timer) {
        esp_timer_create_args_t args = {};
        args.callback = vibro_suppress_timer_cb;
        args.name = "ttc_imu_vibro";
        if (esp_timer_create(&args, &s_vibro_suppress_timer) != ESP_OK) {
            s_vibro_suppress_timer = NULL;
            return;
        }
    }
    if (!s_vibro_suppressed) {
        s_saved_accel_max = accelMax;
        s_saved_accel_game_on = accelGameOn;
        accelMax = 65500;
        accelGameOn = 65500;
        xEventGroupClearBits(xEventGroupMpu, A_MAX | A_HIGH);
        xEventGroupSetBits(xEventGroupMpu, A_LOW);
        s_vibro_suppressed = true;
    }
    esp_timer_stop(s_vibro_suppress_timer);
    esp_timer_start_once(s_vibro_suppress_timer,
                         ((uint64_t)duration_ms + 400ULL) * 1000ULL);
}

void tt_counter_imu_apply_mpu_auto(uint8_t param, uint8_t value)
{
    switch (param) {
    case LOWER_CAPTURE_RANGE:
        angle_90offset = value;
        g_tt_counter_game_params.angle90Offset = value;
        break;
    case UPPER_CAPTURE_RANGE: {
        uint16_t delay = (uint16_t)value * 100;
        if (delay < TT_COUNTER_DEFAULT_DELAY_EXIT_T90) {
            delay = TT_COUNTER_DEFAULT_DELAY_EXIT_T90;
        }
        delayExitT90 = delay;
        g_tt_counter_game_params.delayExitT90 = delay;
        break;
    }
    case CAPTURE_TIME:
        markEndGameTick = (uint16_t)value * 100;
        g_tt_counter_game_params.markEndGameTick = (uint16_t)value * 100;
        break;
    case LOWER_RANGE_SENSIVITY:
        accelGameOn = value == 255 ? 65500 : (uint16_t)value * 100;
        g_tt_counter_game_params.accelGameOn = accelGameOn;
        break;
    case UPPER_RANGE_SENSIVITY:
        accelMax = (uint16_t)value * 100;
        g_tt_counter_game_params.accelMax = accelMax;
        break;
    case LOWER_BASE_VALUE:
        mainAngleDown = -(int16_t)value;
        g_tt_counter_game_params.mainAngleDown = mainAngleDown;
        break;
    case LOWER_BASE_VALUE_PLUS:
        mainAngleDown = (int16_t)value;
        g_tt_counter_game_params.mainAngleDown = mainAngleDown;
        break;
    case DELAY_PROGRESS:
        delayStartSet = (uint16_t)value * 100;
        g_tt_counter_game_params.delayStartSet = (uint16_t)value * 100;
        break;
    default:
        break;
    }
    tt_counter_game_params_save();
    ESP_LOGI(TAG, "MPU auto applied: param=%u value=%u", param, value);
}

static void wake_timer_cb(TimerHandle_t)
{
}

static void imu_port_base_init(void)
{
    if (xEventGroup == NULL) {
        xEventGroup = xEventGroupCreateStatic(&xEventBuffer);
        xEventGroupClearBits(xEventGroup, 0x00FFFFFFU);
    }
    if (xEventGroupMpu == NULL) {
        xEventGroupMpu = xEventGroupCreateStatic(&xEventBufferMpu);
        xEventGroupClearBits(xEventGroupMpu, 0x00FFFFFFU);
    }
    if (xSemaphoreWLC == NULL) {
        xSemaphoreWLC = xSemaphoreCreateBinary();
    }
    if (wake_down_timer == NULL) {
        wake_down_timer = xTimerCreate(
            "ttc_wake", pdMS_TO_TICKS(deepSleep * 1000), pdFALSE, NULL,
            wake_timer_cb);
    }
    if (wake_down_disconn_timer == NULL) {
        wake_down_disconn_timer = xTimerCreate(
            "ttc_wake_disconn",
            pdMS_TO_TICKS(deepsleepDisconnect * 60 * 1000), pdFALSE, NULL,
            wake_timer_cb);
    }
}

static void create_imu_task(TaskFunction_t fn, const char *name, uint32_t stack,
                            UBaseType_t prio, TaskHandle_t *handle)
{
    if (xTaskCreatePinnedToCoreWithCaps(fn, name, stack, NULL, prio, handle, 1,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) !=
        pdPASS) {
        ESP_LOGE(TAG, "task %s create failed", name);
        *handle = NULL;
    }
}

static void imu_log_task(void *)
{
    while (s_started) {
        float ax = 0.0f;
        float ay = 0.0f;
        float az = 0.0f;
        if (imu_service_get_accel_g(&ax, &ay, &az)) {
            const float sum_g = fabsf(ax) + fabsf(ay) + fabsf(az);
            const float old_pitch = atan2f(ay, az) * (180.0f / (float)M_PI);
            ESP_LOGI(TAG,
                     "pitch=%.1f old=%.1f accelReal=%d g=%.3f,%.3f,%.3f "
                     "sum_g=%.3f sum_counts=%.0f max=%u gameOn=%u vibro_sup=%d",
                     ypr[1] * (180.0f / (float)M_PI), old_pitch, accelReal_,
                     ax, ay, az, sum_g, sum_g * 4096.0f, accelMax, accelGameOn,
                     (int)s_vibro_suppressed);
        } else {
            ESP_LOGI(TAG, "pitch=%.1f accelReal=%d (accel unavailable)",
                     ypr[1] * (180.0f / (float)M_PI), accelReal_);
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    vTaskDelete(NULL);
}

static void tt_counter_init_imu_tasks(void)
{
    create_imu_task(&imu_sampling_task, "IMU_Sample", 1024 * 6, 3, &xHandleMPU);
    create_imu_task(&taskDataMPUpitch, "DATAMPUPITCH", 1024 * 6, 3,
                    &xHandleDataPitch);
    create_imu_task(&taskSetOverB, "SETOVERB", 1024 * 4, 3,
                    &xHandleDataSetOverB);
    create_imu_task(&taskSetOverA, "SETOVERA", 1024 * 4, 3,
                    &xHandleDataSetOverA);
    if (!watchMode) {
        create_imu_task(&taskStartSet, "START", 1024 * 4, 3,
                        &xHandleDataStartSet);
    }
    create_imu_task(&taskExitSet, "EXIT", 1024 * 4, 3, &xHandleDataSetOut);
    if (xHandleDataSetOut) {
        vTaskSuspend(xHandleDataSetOut);
    }
    create_imu_task(&taskSetIn, "SETIN", 1024 * 4, 3,
                    &xHandleDataSetInProgress);
    create_imu_task(&taskTlow, "FILTERA", 1024 * 4, 3, &xHandleDataTlow);
    create_imu_task(&taskLost, "SETLOST", 1024 * 6, 5, &xHandleDataLost);
}

bool tt_counter_imu_start(void)
{
    if (s_started) {
        return true;
    }
    imu_port_base_init();
    xEventGroupClearBits(xEventGroupMpu, 0x00FFFFFFU);
    xEventGroupSetBits(xEventGroup, EV_MPU);
    xEventGroupClearBits(xEventGroup, EV_CONN);
    tt_counter_was_active = true;
    tt_counter_was_pause = false;
    tt_counter_was_resume = false;
    win_lost = true;

    ESP_LOGI(TAG, "heap before IMU: int free=%u largest=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL |
                                               MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL |
                                                       MALLOC_CAP_8BIT));
    tt_counter_game_params_load();
    tt_counter_game_params_apply();
    turbo = false;
    ESP_LOGI(TAG, "IMU thresholds: accelMax=%u accelGameOn=%u", accelMax,
             accelGameOn);

    if (!qmi8658_wrapper_init()) {
        ESP_LOGE(TAG, "qmi8658 wrapper init failed");
        tt_counter_was_active = false;
        xEventGroupClearBits(xEventGroup, EV_MPU);
        return false;
    }

    tt_counter_init_imu_tasks();
    s_started = true;
    xTaskCreatePinnedToCoreWithCaps(imu_log_task, "ttc_imu_log", 3072, NULL, 2,
                                    NULL, 1,
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    ESP_LOGI(TAG, "exact Brookesia IMU backend started");
    return true;
}

void tt_counter_imu_stop(void)
{
    if (!s_started) {
        return;
    }
    if (s_vibro_suppress_timer) {
        esp_timer_stop(s_vibro_suppress_timer);
    }
    if (s_vibro_suppressed) {
        accelMax = s_saved_accel_max;
        accelGameOn = s_saved_accel_game_on;
        s_vibro_suppressed = false;
    }
    tt_counter_was_active = false;
    /* taskDataMPUpitch deletes its worker tasks and itself, like Brookesia. */
    vTaskDelay(pdMS_TO_TICKS(200));

    if (xHandleDataLost) {
        vTaskDelete(xHandleDataLost);
        xHandleDataLost = NULL;
    }
    xHandleDataPitch = NULL;
    xHandleMPU = NULL;
    xHandleDataSetOverA = NULL;
    xHandleDataSetOverB = NULL;
    xHandleDataSetOut = NULL;
    xHandleDataStartSet = NULL;
    xHandleDataSetInProgress = NULL;
    xHandleDataTlow = NULL;
    xHandleDataVictory = NULL;
    xHandleA_MAXfalse = NULL;

    imu_service_release();
    vTaskDelay(pdMS_TO_TICKS(50));

    xEventGroupClearBits(xEventGroup, EV_MPU | EV_CONN);
    xEventGroupClearBits(xEventGroupMpu, 0x00FFFFFFU);
    win_lost = true;
    s_started = false;
    ESP_LOGI(TAG, "exact Brookesia IMU backend stopped");
}

bool tt_counter_imu_is_running(void)
{
    return s_started;
}

void tt_counter_imu_set_connected(bool connected)
{
    if (!xEventGroup) {
        return;
    }
    if (connected) {
        xEventGroupSetBits(xEventGroup, EV_CONN);
    } else {
        xEventGroupClearBits(xEventGroup, EV_CONN);
    }
}

void tt_counter_imu_set_vibration(bool enabled)
{
    if (!xEventGroup) {
        return;
    }
    if (enabled) {
        xEventGroupSetBits(xEventGroup, EV_VIBRO);
    } else {
        xEventGroupClearBits(xEventGroup, EV_VIBRO);
    }
}

void tt_counter_imu_clear_points(void)
{
    if (xEventGroupMpu) {
        xEventGroupClearBits(xEventGroupMpu,
                             PLAYERWON | PLAYERLOST | RUN_LOST);
    }
    win_lost = true;
}

uint8_t tt_counter_imu_poll_point(void)
{
    if (!xEventGroupMpu || !win_lost) {
        return 0;
    }
    const EventBits_t bits = xEventGroupGetBits(xEventGroupMpu);
    if (bits & PLAYERWON) {
        win_lost = false;
        return 1;
    }
    if (bits & PLAYERLOST) {
        win_lost = false;
        return 2;
    }
    return 0;
}

/* Compatibility stubs used by copied Brookesia sources. */
void gatts_set_OTA_attr_value(char *info, int length)
{
    (void)info;
    (void)length;
}

void send_calib_message_to_phone(const char *message)
{
    (void)message;
}
