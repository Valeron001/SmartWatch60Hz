#pragma once

#include <stdbool.h>

#include "driver/i2c_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t uni_imu_bind_i2c(i2c_master_bus_handle_t bus);
bool uni_imu_acquire(void);
void uni_imu_release(void);
void uni_imu_force_release(void);

bool uni_imu_is_ready(void);
bool uni_imu_calibrate(void);
bool uni_imu_is_calibrated(void);
esp_err_t uni_imu_read_gyro(float *gx, float *gy, float *gz);
esp_err_t uni_imu_read_accel(float *ax, float *ay, float *az);

#ifdef __cplusplus
}
#endif
