/*
 * SPDX-FileCopyrightText: 2025
 *
 * SPDX-License-Identifier: CC0-1.0
 *
 * QMI8658 wrapper header
 */

#ifndef QMI8658_WRAPPER_H
#define QMI8658_WRAPPER_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

bool qmi8658_wrapper_init(void);
bool qmi8658_wrapper_read_ypr(float *yaw, float *pitch, float *roll);
int16_t qmi8658_wrapper_read_accel_real(void);

void imu_sampling_task(void *pvParameters);
void imu_calibration_task(void *pvParameters);

#ifdef __cplusplus
}
#endif

#endif /* QMI8658_WRAPPER_H */
