/*
 * SPDX-FileCopyrightText: 2026
 *
 * SPDX-License-Identifier: CC0-1.0
 *
 * Shared IMU service: QMI8658 + 6-DOF Madgwick AHRS.
 * One task on Core 1, 50 Hz. Apps acquire/release via refcount.
 */

#ifndef IMU_SERVICE_H
#define IMU_SERVICE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize IMU service (QMI8658 + Madgwick AHRS).
 *        Call once from app_main after bsp_i2c_init().
 * @return true on success
 */
bool imu_service_init(void);

/**
 * @brief Deinitialize IMU service. Stops sampling task.
 */
void imu_service_deinit(void);

/**
 * @brief Acquire/release reference. The sampling task delivers data
 *        as long as refcount > 0.
 */
bool imu_service_acquire(void);
void imu_service_release(void);
void imu_service_force_release(void);

/**
 * @brief Suspend/resume for deep/light sleep.
 */
void imu_service_suspend(void);
void imu_service_resume(void);

/**
 * @brief Get latest pitch in degrees (elevation of body Y from horizontal).
 *        +90 = Y up, -90 = Y down, 0 = Y horizontal.
 */
bool imu_service_get_pitch_deg(float *pitch_deg);

/**
 * @brief Get latest YPR in radians (Madgwick fused AHRS).
 *        Pitch/roll are filtered by gyro+accel fusion and are robust
 *        against short impact spikes; raw accel magnitude is available
 *        via imu_service_get_accel_real() for impact detection.
 */
bool imu_service_get_ypr_rad(float *yaw, float *pitch, float *roll);

/**
 * @brief Get latest accel magnitude sum (abs raw), for TT Counter thresholds.
 */
bool imu_service_get_accel_real(int16_t *accel_real);

/**
 * @brief Get latest accel in g.
 */
bool imu_service_get_accel_g(float *ax, float *ay, float *az);

/**
 * @brief Get latest gyroscope in dps (body frame, signs match accel).
 */
bool imu_service_get_gyro_dps(float *gx, float *gy, float *gz);

/**
 * @brief Blocking calibration: collect samples, compute gyro offsets, save to NVS.
 * @return true on success
 */
bool imu_service_calibrate(void);

/**
 * @brief Check if offsets are calibrated.
 */
bool imu_service_is_calibrated(void);

/**
 * @brief Reset Madgwick quaternion (call after calibration).
 */
void imu_service_reset_madgwick(void);

#ifdef __cplusplus
}
#endif

#endif /* IMU_SERVICE_H */
