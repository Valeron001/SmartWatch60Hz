/*
 * SPDX-FileCopyrightText: 2025
 *
 * SPDX-License-Identifier: CC0-1.0
 *
 * QMI8658 wrapper — thin adapter over shared imu_service.
 */

#include "ble_tt_counter.h"
#include "qmi8658_wrapper.h"
#include "imu_service.h"

#include <math.h>
#include <string.h>

static const char *TAG = "QMI8658_Wrapper";

bool qmi8658_wrapper_init(void)
{
    /* Lazy-init shared IMU service: app_main no longer initializes it globally. */
    if (!imu_service_init()) {
        ESP_LOGE(TAG, "Failed to initialize IMU service");
        return false;
    }

    if (!imu_service_acquire()) {
        ESP_LOGE(TAG, "Failed to acquire IMU service");
        return false;
    }
    ESP_LOGI(TAG, "Acquired shared IMU service");
    return true;
}

bool qmi8658_wrapper_read_ypr(float *yaw, float *pitch, float *roll)
{
    return imu_service_get_ypr_rad(yaw, pitch, roll);
}

int16_t qmi8658_wrapper_read_accel_real(void)
{
    int16_t val = 0;
    imu_service_get_accel_real(&val);
    return val;
}

/* ============================================================
 *  IMU sampling task — NO-OP: shared service already provides data.
 *  Kept for binary compatibility with legacy task creation code.
 * ============================================================ */
void imu_sampling_task(void *pvParameters)
{
    (void)pvParameters;
    ESP_LOGI(TAG, "Legacy imu_sampling_task is a no-op (shared imu_service active)");
    vTaskDelete(NULL);
}

/* ============================================================
 *  IMU calibration task — delegates to shared imu_service.
 * ============================================================ */
void imu_calibration_task(void *pvParameters)
{
    (void)pvParameters;
    ESP_LOGI(TAG, "Calibration delegated to imu_service");
    bool ok = imu_service_calibrate();
    if (ok) {
        imu_service_reset_madgwick();
        send_calib_message_to_phone("CALIB OK via shared service");
    } else {
        send_calib_message_to_phone("CALIB FAIL via shared service");
    }
    vTaskDelete(NULL);
}
