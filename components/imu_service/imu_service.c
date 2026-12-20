/*
 * SPDX-FileCopyrightText: 2026
 *
 * SPDX-License-Identifier: CC0-1.0
 *
 * Shared IMU service: QMI8658 + 6-DOF Madgwick AHRS.
 */

#include "imu_service.h"
#include "qmi8658.h"
#include "bsp/esp32_s3_touch_amoled_2_06.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "nvs_flash.h"
#include "nvs.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI (3.14159265358979323846f)
#endif

static const char *TAG = "IMU_Service";

/* NVS */
#define IMU_NVS_NAMESPACE "storage"
#define IMU_NVS_KEY     "IMU_OFFSETS"

/* Sampling rate */
#define IMU_SAMPLE_RATE_MS   10
#define IMU_TASK_STACK_SIZE  6144
#define IMU_TASK_PRIORITY    3

/* Offsets layout matching TT Counter (int16_t mg / dps) */
typedef struct {
    int16_t accel_offset_x;
    int16_t accel_offset_y;
    int16_t accel_offset_z;
    int16_t gyro_offset_x;
    int16_t gyro_offset_y;
    int16_t gyro_offset_z;
    bool calibrated;
} imu_offsets_t;

/* State */
static qmi8658_dev_t s_qmi_dev;
static bool s_inited = false;
static bool s_running = false;
static bool s_suspended = false;
static volatile int s_refcount = 0;
static SemaphoreHandle_t s_mutex = NULL;
static TaskHandle_t s_task = NULL;

static imu_offsets_t s_offsets = {0};

static float s_yaw_rad = 0.0f;
static float s_pitch_rad = 0.0f;
static float s_roll_rad = 0.0f;
static float s_pitch_deg = 0.0f;
static int16_t s_accel_real = 0;
static float s_ax_g = 0.0f, s_ay_g = 0.0f, s_az_g = 0.0f;
static float s_gx_dps = 0.0f, s_gy_dps = 0.0f, s_gz_dps = 0.0f; /* gyro in dps */

/* Madgwick AHRS state.  The algorithm assumes gravity points down in the world
 * frame; our body frame has Z up, so we feed it the negated accelerometer vector.
 */
static float s_q0 = 1.0f, s_q1 = 0.0f, s_q2 = 0.0f, s_q3 = 0.0f;
static bool  s_madgwick_seeded = false;
static const float s_beta = 0.25f;  /* moderate accel correction */
static const float s_zeta = 0.05f;  /* gyro bias drift correction */
static float s_bx = 0.0f, s_by = 0.0f, s_bz = 0.0f; /* estimated gyro bias (rad/s) */



/* Extern */
extern i2c_master_bus_handle_t bsp_i2c_get_handle(void);

/* ============================================================ */
static inline float clampf(float v, float min, float max)
{
    return (v < min) ? min : ((v > max) ? max : v);
}

static inline float inv_sqrtf(float x)
{
    return 1.0f / sqrtf(x);
}

/* ============================================================ */
static void apply_offsets(float *ax_mg, float *ay_mg, float *az_mg,
                          float *gx_dps, float *gy_dps, float *gz_dps)
{
    if (!s_offsets.calibrated) return;
    if (ax_mg) *ax_mg -= s_offsets.accel_offset_x;
    if (ay_mg) *ay_mg -= s_offsets.accel_offset_y;
    if (az_mg) *az_mg -= s_offsets.accel_offset_z;
    if (gx_dps) *gx_dps -= s_offsets.gyro_offset_x;
    if (gy_dps) *gy_dps -= s_offsets.gyro_offset_y;
    if (gz_dps) *gz_dps -= s_offsets.gyro_offset_z;
}

/* ============================================================ */
static void madgwick_update_6dof(float gx, float gy, float gz,
                                 float ax, float ay, float az, float dt)
{
    float q0 = s_q0, q1 = s_q1, q2 = s_q2, q3 = s_q3;
    float recip_norm, s0, s1, s2, s3;
    float qDot0, qDot1, qDot2, qDot3;
    float _2q0, _2q1, _2q2, _2q3, _4q0, _4q1, _4q2, _8q1, _8q2;
    float q0q0, q1q1, q2q2, q3q3;

    /* Remove estimated gyro bias */
    gx -= s_bx;
    gy -= s_by;
    gz -= s_bz;

    qDot0 = 0.5f * (-q1 * gx - q2 * gy - q3 * gz);
    qDot1 = 0.5f * ( q0 * gx + q2 * gz - q3 * gy);
    qDot2 = 0.5f * ( q0 * gy - q1 * gz + q3 * gx);
    qDot3 = 0.5f * ( q0 * gz + q1 * gy - q2 * gx);

    if (!((ax == 0.0f) && (ay == 0.0f) && (az == 0.0f))) {
        recip_norm = inv_sqrtf(ax * ax + ay * ay + az * az);
        ax *= recip_norm;
        ay *= recip_norm;
        az *= recip_norm;

        _2q0 = 2.0f * q0;
        _2q1 = 2.0f * q1;
        _2q2 = 2.0f * q2;
        _2q3 = 2.0f * q3;
        _4q0 = 4.0f * q0;
        _4q1 = 4.0f * q1;
        _4q2 = 4.0f * q2;
        _8q1 = 8.0f * q1;
        _8q2 = 8.0f * q2;
        q0q0 = q0 * q0;
        q1q1 = q1 * q1;
        q2q2 = q2 * q2;
        q3q3 = q3 * q3;

        s0 = _4q0 * q2q2 + _2q2 * ax + _4q0 * q1q1 - _2q1 * ay;
        s1 = _4q1 * q3q3 - _2q3 * ax + 4.0f * q0q0 * q1 - _2q0 * ay - _4q1
             + _8q1 * q1q1 + _8q1 * q2q2 + _4q1 * az;
        s2 = 4.0f * q0q0 * q2 + _2q0 * ax + _4q2 * q3q3 - _2q3 * ay - _4q2
             + _8q2 * q1q1 + _8q2 * q2q2 + _4q2 * az;
        s3 = 4.0f * q1q1 * q3 - _2q1 * ax + 4.0f * q2q2 * q3 - _2q2 * ay;

        recip_norm = inv_sqrtf(s0 * s0 + s1 * s1 + s2 * s2 + s3 * s3);
        s0 *= recip_norm;
        s1 *= recip_norm;
        s2 *= recip_norm;
        s3 *= recip_norm;

        qDot0 -= s_beta * s0;
        qDot1 -= s_beta * s1;
        qDot2 -= s_beta * s2;
        qDot3 -= s_beta * s3;

        /* Gyro bias drift correction (zeta gain) */
        s_bx += s_zeta * (q1 * s0 - q0 * s1 - q3 * s2 + q2 * s3) * dt;
        s_by += s_zeta * (q2 * s0 + q3 * s1 - q0 * s2 - q1 * s3) * dt;
        s_bz += s_zeta * (q3 * s0 - q2 * s1 + q1 * s2 - q0 * s3) * dt;
    }

    q0 += qDot0 * dt;
    q1 += qDot1 * dt;
    q2 += qDot2 * dt;
    q3 += qDot3 * dt;

    recip_norm = inv_sqrtf(q0 * q0 + q1 * q1 + q2 * q2 + q3 * q3);
    q0 *= recip_norm;
    q1 *= recip_norm;
    q2 *= recip_norm;
    q3 *= recip_norm;

    s_q0 = q0; s_q1 = q1; s_q2 = q2; s_q3 = q3;
}

/* Convert the fused quaternion to roll/yaw for possible future use.
 * Pitch is no longer derived from the quaternion because it drifts near the
 * +/-90 singularities; TT Counter uses the low-pass filtered accel pitch.
 */
static void quat_to_angles(float *roll, float *yaw)
{
    float q0 = s_q0, q1 = s_q1, q2 = s_q2, q3 = s_q3;

    /* Roll: rotation around body X. */
    float gx_b = -2.0f * (q1 * q3 - q0 * q2);
    float gy_b = -2.0f * (q2 * q3 + q0 * q1);
    float gz_b = -1.0f + 2.0f * (q1 * q1 + q2 * q2);
    *roll = atan2f(gx_b, sqrtf(gy_b * gy_b + gz_b * gz_b));

    /* Yaw: rotation around world Z. */
    float siny_cosp = 2.0f * (q0 * q3 + q1 * q2);
    float cosy_cosp = 1.0f - 2.0f * (q2 * q2 + q3 * q3);
    *yaw = atan2f(siny_cosp, cosy_cosp);
}

/* ============================================================ */
static bool read_and_update(void)
{
    if (!s_inited) return false;

    /* Atomic read of accel + gyro + timestamp from the QMI8658 FIFO-less
     * burst.  This guarantees the two sensors are sampled at the same
     * instant and avoids inter-read aliasing.
     */
    qmi8658_data_t data;
    if (qmi8658_read_sensor_data(&s_qmi_dev, &data) != ESP_OK) return false;

    float ax_mg = data.accelX;
    float ay_mg = data.accelY;
    float az_mg = data.accelZ;
    float gx_dps = data.gyroX;
    float gy_dps = data.gyroY;
    float gz_dps = data.gyroZ;

    apply_offsets(&ax_mg, &ay_mg, &az_mg, &gx_dps, &gy_dps, &gz_dps);

    /* Body coordinate frame on Waveshare ESP32-S3-Touch-AMOLED-2.06:
     *   X -> right (through the buttons)
     *   Y -> up along the screen
     *   Z -> out of the screen (upwards)
     * The QMI8658 internal Z axis points into the screen/down, so invert Z.
     */
    float ax_b = ax_mg * 0.001f;
    float ay_b = ay_mg * 0.001f;
    float az_b = -az_mg * 0.001f;

    float gx_b = gx_dps * (float)(M_PI / 180.0);
    float gy_b = -gy_dps * (float)(M_PI / 180.0);
    float gz_b = -gz_dps * (float)(M_PI / 180.0);

    float accel_len = sqrtf(ax_b * ax_b + ay_b * ay_b + az_b * az_b);

    /* Seed Madgwick quaternion from accel if it has not converged yet.
     * Gravity in body frame is (ax_b, ay_b, az_b); in world frame it points
     * down, so the initial tilt is computed from -accel and converted to a
     * quaternion with zero yaw.
     */
    if (!s_madgwick_seeded) {
        if (accel_len > 0.1f) {
            float ax_n = -ax_b / accel_len;
            float ay_n = -ay_b / accel_len;
            float az_n = -az_b / accel_len;
            /* World gravity points down, so use -az_n as the reference. */
            float roll0  = atan2f(-ay_n, -az_n);
            float pitch0 = atan2f(ax_n, sqrtf(ay_n * ay_n + az_n * az_n));
            float cr = cosf(roll0 * 0.5f), sr = sinf(roll0 * 0.5f);
            float cp = cosf(pitch0 * 0.5f), sp = sinf(pitch0 * 0.5f);
            s_q0 = cr * cp;
            s_q1 = sr * cp;
            s_q2 = cr * sp;
            s_q3 = -sr * sp;
            s_madgwick_seeded = true;
        }
    }

    /* Update Madgwick AHRS.  dt = 10 ms at 100 Hz. */
    madgwick_update_6dof(gx_b, gy_b, gz_b, ax_b, ay_b, az_b, 0.010f);

    float yaw, tc_roll;
    quat_to_angles(&tc_roll, &yaw);

    /* Stable pitch estimate for TT Counter: low-pass gravity vector.
     * During calm periods the accelerometer reads mostly gravity, so we can
     * track it. During impacts/motion the estimate is frozen so orientation
     * is not corrupted by large linear accelerations. A faster alpha plus a
     * one-shot convergence on large orientation jumps keeps the pitch
     * responsive when the wrist moves between P90 / P_C / P_90 positions.
     */
    static float grav_ax = 0.0f, grav_ay = 0.0f, grav_az = 0.0f;
    static bool grav_init = false;
    if (!grav_init) {
        grav_ax = ax_b;
        grav_ay = ay_b;
        grav_az = az_b;
        grav_init = true;
    }

    const float calm_threshold_g = 0.15f;  /* |accel_norm - 1g| must be < this */
    const float jump_threshold_g = 0.25f;  /* allow one-shot convergence during moderate motion */
    const float alpha_grav_calm  = 0.30f;  /* fast enough for wrist gestures */

    float instant_pitch = atan2f(ay_b, sqrtf(ax_b * ax_b + az_b * az_b));
    float accel_pitch   = atan2f(grav_ay,
                                 sqrtf(grav_ax * grav_ax + grav_az * grav_az));

    if (fabsf(accel_len - 1.0f) < calm_threshold_g) {
        /* One-shot: if measured pitch differs a lot from the filtered estimate,
         * reset the gravity vector immediately. This removes the lag when the
         * hand moves quickly into a new static pose. The calm gate keeps it
         * from triggering on hard impacts (|accel_len - 1g| >= threshold).
         */
        const float jump_threshold_deg = 30.0f * (float)(M_PI / 180.0f);
        float pitch_delta = fabsf(atan2f(sinf(instant_pitch - accel_pitch),
                                         cosf(instant_pitch - accel_pitch)));
        if (pitch_delta > jump_threshold_deg) {
            grav_ax = ax_b;
            grav_ay = ay_b;
            grav_az = az_b;
        } else {
            grav_ax = alpha_grav_calm * ax_b + (1.0f - alpha_grav_calm) * grav_ax;
            grav_ay = alpha_grav_calm * ay_b + (1.0f - alpha_grav_calm) * grav_ay;
            grav_az = alpha_grav_calm * az_b + (1.0f - alpha_grav_calm) * grav_az;
        }
    } else if (fabsf(accel_len - 1.0f) < jump_threshold_g) {
        /* Moderate motion: still track, but slower, so the estimate does not
         * run away from true gravity during transitional movements.
         */
        const float alpha_grav_moderate = 0.10f;
        grav_ax = alpha_grav_moderate * ax_b + (1.0f - alpha_grav_moderate) * grav_ax;
        grav_ay = alpha_grav_moderate * ay_b + (1.0f - alpha_grav_moderate) * grav_ay;
        grav_az = alpha_grav_moderate * az_b + (1.0f - alpha_grav_moderate) * grav_az;
    }

    accel_pitch = atan2f(grav_ay,
                         sqrtf(grav_ax * grav_ax + grav_az * grav_az));


    int16_t ax_raw = (int16_t)(ax_mg * 4.096f);
    int16_t ay_raw = (int16_t)(ay_mg * 4.096f);
    int16_t az_raw = (int16_t)(az_mg * 4.096f);
    int16_t accel_real = (int16_t)(abs(ax_raw) + abs(ay_raw) + abs(az_raw));

    /* Gyro in dps. Signs match the body frame used above. */
    float gx_dps_body = gx_dps;   /* body X, no sign flip */
    float gy_dps_body = -gy_dps;  /* body Y inverted */
    float gz_dps_body = -gz_dps;  /* body Z inverted */

    /* Publish filtered AHRS state.
     * Use gravity-based pitch for TT Counter (stable when hand is still) and
     * Madgwick roll/yaw for other consumers.
     */
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_yaw_rad   = yaw;
    s_pitch_rad = accel_pitch;
    s_roll_rad  = tc_roll;
    s_pitch_deg = accel_pitch * (180.0f / (float)M_PI);
    s_accel_real = accel_real;
    s_ax_g = ax_b; s_ay_g = ay_b; s_az_g = az_b;
    s_gx_dps = gx_dps_body; s_gy_dps = gy_dps_body; s_gz_dps = gz_dps_body;
    xSemaphoreGive(s_mutex);

    return true;
}

/* ============================================================ */
static void imu_service_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "Task started on Core %d", xPortGetCoreID());

    //uint32_t heartbeat = 0;
    while (s_running) {
        if (s_suspended) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        read_and_update();
        /*if ((++heartbeat & 0x63) == 0) {
            ESP_LOGI(TAG, "Heartbeat: running=%d suspended=%d refcount=%d",
                     (int)s_running, (int)s_suspended, (int)s_refcount);
        }*/
        vTaskDelay(pdMS_TO_TICKS(IMU_SAMPLE_RATE_MS));
    }

    ESP_LOGI(TAG, "Task exiting");
    vTaskDelete(NULL);
}

/* ============================================================ */
static void load_offsets_from_nvs(void)
{
    nvs_handle_t handle;
    if (nvs_open(IMU_NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) return;

    imu_offsets_t offsets = {0};
    size_t sz = sizeof(imu_offsets_t);
    esp_err_t err = nvs_get_blob(handle, IMU_NVS_KEY, &offsets, &sz);
    nvs_close(handle);

    if (err == ESP_OK && offsets.calibrated) {
        s_offsets = offsets;
        ESP_LOGI(TAG, "Loaded offsets: accel=%d,%d,%d gyro=%d,%d,%d",
                 offsets.accel_offset_x, offsets.accel_offset_y, offsets.accel_offset_z,
                 offsets.gyro_offset_x, offsets.gyro_offset_y, offsets.gyro_offset_z);
    } else {
        ESP_LOGW(TAG, "No calibrated offsets found");
    }
}

static esp_err_t save_offsets_to_nvs(const imu_offsets_t *offsets)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(IMU_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(handle, IMU_NVS_KEY, offsets, sizeof(*offsets));
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    return err;
}

/* ============================================================ */
bool imu_service_init(void)
{
    if (s_inited) return true;

    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();
    if (bus == NULL) {
        ESP_LOGE(TAG, "BSP I2C bus not initialized");
        return false;
    }

    if (qmi8658_init(&s_qmi_dev, bus, QMI8658_ADDRESS_HIGH) != ESP_OK) {
        ESP_LOGE(TAG, "QMI8658 init failed");
        return false;
    }

    s_mutex = xSemaphoreCreateMutex();
    if (!s_mutex) {
        ESP_LOGE(TAG, "Failed to create mutex");
        return false;
    }

    s_inited = true;
    s_running = false;
    s_refcount = 0;
    s_suspended = false;

    load_offsets_from_nvs();

    /* Reset orientation state; seed will be taken on next sample. */
    s_q0 = 1.0f; s_q1 = 0.0f; s_q2 = 0.0f; s_q3 = 0.0f;
    s_bx = 0.0f; s_by = 0.0f; s_bz = 0.0f;
    s_madgwick_seeded = false;

    ESP_LOGI(TAG, "Init OK");
    return true;
}

void imu_service_deinit(void)
{
    if (!s_inited) return;
    s_running = false;
    if (s_task) {
        vTaskDelay(pdMS_TO_TICKS(50));
        s_task = NULL;
    }
    if (s_mutex) {
        vSemaphoreDelete(s_mutex);
        s_mutex = NULL;
    }
    s_inited = false;
}

/* ============================================================ */
bool imu_service_acquire(void)
{
    if (!s_inited) return false;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_refcount++;
    bool first = (s_refcount == 1);
    xSemaphoreGive(s_mutex);

    if (first) {
        s_running = true;
        BaseType_t ret = xTaskCreatePinnedToCore(
            imu_service_task,
            "IMU_Srv",
            IMU_TASK_STACK_SIZE,
            NULL,
            IMU_TASK_PRIORITY,
            &s_task,
            1);
        if (ret != pdPASS) {
            ESP_LOGE(TAG, "Failed to create task");
            xSemaphoreTake(s_mutex, portMAX_DELAY);
            s_refcount--;
            xSemaphoreGive(s_mutex);
            return false;
        }
        ESP_LOGI(TAG, "Acquired (ref=%d), task started", s_refcount);
    }
    return true;
}

void imu_service_release(void)
{
    if (!s_inited) return;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (s_refcount > 0) s_refcount--;
    bool last = (s_refcount == 0);
    xSemaphoreGive(s_mutex);

    if (last) {
        s_running = false;
        ESP_LOGI(TAG, "Released (ref=0), task stopping");
    }
}

void imu_service_force_release(void)
{
    if (!s_inited || !s_mutex) return;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const bool was_active = s_running || s_refcount > 0;
    s_refcount = 0;
    s_running = false;
    xSemaphoreGive(s_mutex);
    if (was_active) {
        ESP_LOGI(TAG, "Force released (ref=0), task stopping");
    }
}

/* ============================================================ */
void imu_service_suspend(void)
{
    s_suspended = true;
}

void imu_service_resume(void)
{
    s_suspended = false;
}

/* ============================================================ */
bool imu_service_get_pitch_deg(float *pitch_deg)
{
    if (!s_inited || !pitch_deg) return false;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    *pitch_deg = s_pitch_deg;
    xSemaphoreGive(s_mutex);
    return true;
}

bool imu_service_get_ypr_rad(float *yaw, float *pitch, float *roll)
{
    if (!s_inited) return false;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (yaw)   *yaw   = s_yaw_rad;
    if (pitch) *pitch = s_pitch_rad;
    if (roll)  *roll  = s_roll_rad;
    xSemaphoreGive(s_mutex);
    return true;
}

bool imu_service_get_accel_real(int16_t *accel_real)
{
    if (!s_inited || !accel_real) return false;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    *accel_real = s_accel_real;
    xSemaphoreGive(s_mutex);
    return true;
}

bool imu_service_get_accel_g(float *ax, float *ay, float *az)
{
    if (!s_inited) return false;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (ax) *ax = s_ax_g;
    if (ay) *ay = s_ay_g;
    if (az) *az = s_az_g;
    xSemaphoreGive(s_mutex);
    return true;
}

bool imu_service_get_gyro_dps(float *gx, float *gy, float *gz)
{
    if (!s_inited) return false;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (gx) *gx = s_gx_dps;
    if (gy) *gy = s_gy_dps;
    if (gz) *gz = s_gz_dps;
    xSemaphoreGive(s_mutex);
    return true;
}

/* ============================================================ */
bool imu_service_calibrate(void)
{
    if (!s_inited) {
        ESP_LOGE(TAG, "Calibration failed: not initialized");
        return false;
    }

    const int samples = 3000;
    const float max_discard_ratio = 0.30f;  /* allow up to 30% outliers */
    const TickType_t delay_ticks = pdMS_TO_TICKS(1); /* ~3 s total, keep Core 1 responsive */
    const int yield_every = 50;

    ESP_LOGI(TAG, "Calibration started: %d samples", samples);

    double sum_ax = 0.0, sum_ay = 0.0, sum_az = 0.0;
    double sum_gx = 0.0, sum_gy = 0.0, sum_gz = 0.0;

    /* Allocate sample buffers on heap to avoid stack overflow in caller task. */
    double *raw_ax = (double *)malloc(samples * sizeof(double));
    double *raw_ay = (double *)malloc(samples * sizeof(double));
    double *raw_az = (double *)malloc(samples * sizeof(double));
    double *raw_gx = (double *)malloc(samples * sizeof(double));
    double *raw_gy = (double *)malloc(samples * sizeof(double));
    double *raw_gz = (double *)malloc(samples * sizeof(double));
    if (!raw_ax || !raw_ay || !raw_az || !raw_gx || !raw_gy || !raw_gz) {
        free(raw_ax); free(raw_ay); free(raw_az);
        free(raw_gx); free(raw_gy); free(raw_gz);
        ESP_LOGE(TAG, "Calibration failed: out of memory");
        return false;
    }

    int collected = 0;

    for (int i = 0; i < samples; ++i) {
        float ax_mg, ay_mg, az_mg;
        float gx_dps, gy_dps, gz_dps;
        if (qmi8658_read_accel(&s_qmi_dev, &ax_mg, &ay_mg, &az_mg) != ESP_OK) continue;
        if (qmi8658_read_gyro(&s_qmi_dev, &gx_dps, &gy_dps, &gz_dps) != ESP_OK) continue;

        raw_ax[collected] = ax_mg;
        raw_ay[collected] = ay_mg;
        raw_az[collected] = az_mg;
        raw_gx[collected] = gx_dps;
        raw_gy[collected] = gy_dps;
        raw_gz[collected] = gz_dps;
        collected++;

        if ((i % yield_every) == 0) {
            vTaskDelay(delay_ticks + 1);
        } else {
            vTaskDelay(delay_ticks);
        }
    }

    if (collected < samples / 2) {
        ESP_LOGE(TAG, "Calibration failed: only %d/%d samples", collected, samples);
        return false;
    }

    /* First pass: compute mean */
    for (int i = 0; i < collected; ++i) {
        sum_ax += raw_ax[i]; sum_ay += raw_ay[i]; sum_az += raw_az[i];
        sum_gx += raw_gx[i]; sum_gy += raw_gy[i]; sum_gz += raw_gz[i];
    }
    double mean_ax = sum_ax / collected;
    double mean_ay = sum_ay / collected;
    double mean_az = sum_az / collected;
    double mean_gx = sum_gx / collected;
    double mean_gy = sum_gy / collected;
    double mean_gz = sum_gz / collected;

    /* Second pass: compute stddev */
    double var_ax = 0.0, var_ay = 0.0, var_az = 0.0;
    double var_gx = 0.0, var_gy = 0.0, var_gz = 0.0;
    for (int i = 0; i < collected; ++i) {
        double dx = raw_ax[i] - mean_ax;
        double dy = raw_ay[i] - mean_ay;
        double dz = raw_az[i] - mean_az;
        var_ax += dx * dx; var_ay += dy * dy; var_az += dz * dz;

        double dgx = raw_gx[i] - mean_gx;
        double dgy = raw_gy[i] - mean_gy;
        double dgz = raw_gz[i] - mean_gz;
        var_gx += dgx * dgx; var_gy += dgy * dgy; var_gz += dgz * dgz;
    }
    var_ax /= collected; var_ay /= collected; var_az /= collected;
    var_gx /= collected; var_gy /= collected; var_gz /= collected;
    double sigma_ax = sqrtf((float)var_ax);
    double sigma_ay = sqrtf((float)var_ay);
    double sigma_az = sqrtf((float)var_az);
    double sigma_gx = sqrtf((float)var_gx);
    double sigma_gy = sqrtf((float)var_gy);
    double sigma_gz = sqrtf((float)var_gz);

    /* Third pass: reject outliers > 2 sigma per axis, recompute mean */
    double fsum_ax = 0.0, fsum_ay = 0.0, fsum_az = 0.0;
    double fsum_gx = 0.0, fsum_gy = 0.0, fsum_gz = 0.0;
    int used = 0;
    int discarded = 0;
    for (int i = 0; i < collected; ++i) {
        bool accel_ok = fabs(raw_ax[i] - mean_ax) <= 2.0 * sigma_ax &&
                        fabs(raw_ay[i] - mean_ay) <= 2.0 * sigma_ay &&
                        fabs(raw_az[i] - mean_az) <= 2.0 * sigma_az;
        bool gyro_ok  = fabs(raw_gx[i] - mean_gx) <= 2.0 * sigma_gx &&
                        fabs(raw_gy[i] - mean_gy) <= 2.0 * sigma_gy &&
                        fabs(raw_gz[i] - mean_gz) <= 2.0 * sigma_gz;
        if (accel_ok && gyro_ok) {
            fsum_ax += raw_ax[i]; fsum_ay += raw_ay[i]; fsum_az += raw_az[i];
            fsum_gx += raw_gx[i]; fsum_gy += raw_gy[i]; fsum_gz += raw_gz[i];
            used++;
        } else {
            discarded++;
        }
    }

    if (discarded > (int)(collected * max_discard_ratio)) {
        ESP_LOGW(TAG, "Calibration: too many outliers (%d/%d, %.1f%%)",
                 discarded, collected, 100.0f * (float)discarded / (float)collected);
    }

    if (used < samples / 3) {
        ESP_LOGE(TAG, "Calibration failed: only %d/%d usable samples", used, samples);
        free(raw_ax); free(raw_ay); free(raw_az);
        free(raw_gx); free(raw_gy); free(raw_gz);
        return false;
    }

    /* Accel offsets are NOT estimated from static average: in a single
     * orientation the average equals the local gravity vector, so storing it
     * as offset would remove gravity and break absolute tilt estimation.
     * Only gyro zero-rate offsets are calibrated.
     */
    imu_offsets_t offsets = {
        .accel_offset_x = 0,
        .accel_offset_y = 0,
        .accel_offset_z = 0,
        .gyro_offset_x  = (int16_t)lroundf((float)(fsum_gx / used)),
        .gyro_offset_y  = (int16_t)lroundf((float)(fsum_gy / used)),
        .gyro_offset_z  = (int16_t)lroundf((float)(fsum_gz / used)),
        .calibrated     = true,
    };

    if (save_offsets_to_nvs(&offsets) != ESP_OK) {
        ESP_LOGE(TAG, "Calibration failed: NVS write error");
        free(raw_ax); free(raw_ay); free(raw_az);
        free(raw_gx); free(raw_gy); free(raw_gz);
        return false;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_offsets = offsets;
    xSemaphoreGive(s_mutex);

    /* Reset orientation state; seed will be taken on next sample. */
    s_q0 = 1.0f; s_q1 = 0.0f; s_q2 = 0.0f; s_q3 = 0.0f;
    s_bx = 0.0f; s_by = 0.0f; s_bz = 0.0f;
    s_madgwick_seeded = false;

    free(raw_ax); free(raw_ay); free(raw_az);
    free(raw_gx); free(raw_gy); free(raw_gz);

    ESP_LOGI(TAG, "Calibration OK used=%d/%d accel=%d,%d,%d gyro=%d,%d,%d",
             used, collected,
             offsets.accel_offset_x, offsets.accel_offset_y, offsets.accel_offset_z,
             offsets.gyro_offset_x, offsets.gyro_offset_y, offsets.gyro_offset_z);
    return true;
}

bool imu_service_is_calibrated(void)
{
    return s_offsets.calibrated;
}

void imu_service_reset_madgwick(void)
{
    s_q0 = 1.0f; s_q1 = 0.0f; s_q2 = 0.0f; s_q3 = 0.0f;
    s_bx = 0.0f; s_by = 0.0f; s_bz = 0.0f;
    s_madgwick_seeded = false;
}
