#include "uni_imu.h"

#include <math.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "qmi8658.h"

namespace {

constexpr const char *TAG = "UNI_IMU";
constexpr const char *NVS_NAMESPACE = "storage";
constexpr const char *NVS_KEY = "IMU_OFFSETS";
constexpr uint8_t IMU_I2C_ADDR = QMI8658_ADDRESS_HIGH;
constexpr int CALIBRATION_SAMPLES = 2000;
constexpr int CALIBRATION_MIN_SAMPLES = 500;

struct ImuOffsets {
    int16_t accel_offset_x;
    int16_t accel_offset_y;
    int16_t accel_offset_z;
    int16_t gyro_offset_x;
    int16_t gyro_offset_y;
    int16_t gyro_offset_z;
    bool calibrated;
};

i2c_master_bus_handle_t s_bus;
qmi8658_dev_t s_dev;
bool s_initialized;
int s_refcount;
SemaphoreHandle_t s_mutex;
ImuOffsets s_offsets;
bool s_calibrated;

void load_offsets(void)
{
    memset(&s_offsets, 0, sizeof(s_offsets));
    s_calibrated = false;

    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        return;
    }
    ImuOffsets offsets = {};
    size_t size = sizeof(offsets);
    const esp_err_t err = nvs_get_blob(handle, NVS_KEY, &offsets, &size);
    nvs_close(handle);
    if (err == ESP_OK && size == sizeof(offsets) && offsets.calibrated) {
        s_offsets = offsets;
        s_calibrated = true;
        ESP_LOGI(TAG, "loaded gyro offsets: %d, %d, %d",
                 offsets.gyro_offset_x, offsets.gyro_offset_y,
                 offsets.gyro_offset_z);
    }
}

esp_err_t save_offsets(const ImuOffsets &offsets)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_blob(handle, NVS_KEY, &offsets, sizeof(offsets));
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

bool init_locked(void)
{
    if (s_initialized) {
        return true;
    }
    if (!s_bus) {
        ESP_LOGW(TAG, "I2C bus is not bound");
        return false;
    }

    memset(&s_dev, 0, sizeof(s_dev));
    const esp_err_t err = qmi8658_init(&s_dev, s_bus, IMU_I2C_ADDR);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "QMI8658 init failed: %s", esp_err_to_name(err));
        if (s_dev.dev_handle) {
            i2c_master_bus_rm_device(s_dev.dev_handle);
            s_dev.dev_handle = nullptr;
        }
        return false;
    }

    s_initialized = true;
    load_offsets();
    ESP_LOGI(TAG, "QMI8658 ready at 0x%02X", IMU_I2C_ADDR);
    return true;
}

void deinit_locked(void)
{
    if (!s_initialized) {
        return;
    }
    qmi8658_enable_sensors(&s_dev, QMI8658_DISABLE_ALL);
    if (s_dev.dev_handle) {
        i2c_master_bus_rm_device(s_dev.dev_handle);
    }
    memset(&s_dev, 0, sizeof(s_dev));
    s_initialized = false;
    ESP_LOGI(TAG, "QMI8658 released");
}

}  // namespace

esp_err_t uni_imu_bind_i2c(i2c_master_bus_handle_t bus)
{
    if (!bus) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_mutex) {
        s_mutex = xSemaphoreCreateMutex();
        if (!s_mutex) {
            return ESP_ERR_NO_MEM;
        }
    }
    s_bus = bus;
    return ESP_OK;
}

bool uni_imu_acquire(void)
{
    if (!s_bus) {
        return false;
    }
    if (!s_mutex) {
        s_mutex = xSemaphoreCreateMutex();
        if (!s_mutex) {
            return false;
        }
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    bool ok = true;
    if (s_refcount == 0) {
        ok = init_locked();
    }
    if (ok) {
        s_refcount++;
    }
    xSemaphoreGive(s_mutex);
    return ok;
}

void uni_imu_release(void)
{
    if (!s_mutex) {
        return;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (s_refcount > 0) {
        s_refcount--;
    }
    if (s_refcount == 0) {
        deinit_locked();
    }
    xSemaphoreGive(s_mutex);
}

bool uni_imu_is_ready(void)
{
    return s_initialized;
}

bool uni_imu_is_calibrated(void)
{
    if (!s_mutex) {
        return false;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const bool calibrated = s_calibrated;
    xSemaphoreGive(s_mutex);
    return calibrated;
}

bool uni_imu_calibrate(void)
{
    if (!s_mutex) {
        return false;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (!s_initialized) {
        xSemaphoreGive(s_mutex);
        ESP_LOGW(TAG, "calibration called without acquire");
        return false;
    }

    double sum_x = 0.0;
    double sum_y = 0.0;
    double sum_z = 0.0;
    int collected = 0;
    for (int i = 0; i < CALIBRATION_SAMPLES; i++) {
        float gx = 0.0f;
        float gy = 0.0f;
        float gz = 0.0f;
        if (qmi8658_read_gyro(&s_dev, &gx, &gy, &gz) == ESP_OK) {
            sum_x += gx;
            sum_y += gy;
            sum_z += gz;
            collected++;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    if (collected < CALIBRATION_MIN_SAMPLES) {
        xSemaphoreGive(s_mutex);
        ESP_LOGW(TAG, "calibration failed: only %d samples", collected);
        return false;
    }

    ImuOffsets offsets = {};
    offsets.gyro_offset_x = (int16_t)lroundf((float)(sum_x / collected));
    offsets.gyro_offset_y = (int16_t)lroundf((float)(sum_y / collected));
    offsets.gyro_offset_z = (int16_t)lroundf((float)(sum_z / collected));
    offsets.calibrated = true;

    if (save_offsets(offsets) != ESP_OK) {
        xSemaphoreGive(s_mutex);
        ESP_LOGW(TAG, "calibration failed: NVS write");
        return false;
    }

    s_offsets = offsets;
    s_calibrated = true;
    xSemaphoreGive(s_mutex);
    ESP_LOGI(TAG, "calibration saved: %d, %d, %d",
             offsets.gyro_offset_x, offsets.gyro_offset_y,
             offsets.gyro_offset_z);
    return true;
}
