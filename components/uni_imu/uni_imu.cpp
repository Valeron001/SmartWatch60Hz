#include "uni_imu.h"

#include <math.h>
#include <string.h>

#include "esp_heap_caps.h"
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
constexpr int CALIBRATION_SAMPLES = 3000;
constexpr int CALIBRATION_MIN_USED = 1000;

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
bool s_calibrating;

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

void uni_imu_force_release(void)
{
    if (!s_mutex) {
        return;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_refcount = 0;
    deinit_locked();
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
    if (s_calibrating) {
        xSemaphoreGive(s_mutex);
        return false;
    }
    s_calibrating = true;
    xSemaphoreGive(s_mutex);

    float *samples = (float *)heap_caps_malloc(
        (size_t)CALIBRATION_SAMPLES * 3 * sizeof(float),
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!samples) {
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        s_calibrating = false;
        xSemaphoreGive(s_mutex);
        ESP_LOGE(TAG, "calibration: no sample memory");
        return false;
    }

    int collected = 0;
    for (int i = 0; i < CALIBRATION_SAMPLES; i++) {
        float gx = 0.0f;
        float gy = 0.0f;
        float gz = 0.0f;
        if (qmi8658_read_gyro(&s_dev, &gx, &gy, &gz) == ESP_OK) {
            samples[collected * 3 + 0] = gx;
            samples[collected * 3 + 1] = gy;
            samples[collected * 3 + 2] = gz;
            collected++;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    bool ok = false;
    ImuOffsets offsets = {};
    if (collected >= CALIBRATION_SAMPLES / 2) {
        double sum_x = 0.0, sum_y = 0.0, sum_z = 0.0;
        for (int i = 0; i < collected; i++) {
            sum_x += samples[i * 3 + 0];
            sum_y += samples[i * 3 + 1];
            sum_z += samples[i * 3 + 2];
        }
        const double mean_x = sum_x / collected;
        const double mean_y = sum_y / collected;
        const double mean_z = sum_z / collected;

        double var_x = 0.0, var_y = 0.0, var_z = 0.0;
        for (int i = 0; i < collected; i++) {
            const double dx = samples[i * 3 + 0] - mean_x;
            const double dy = samples[i * 3 + 1] - mean_y;
            const double dz = samples[i * 3 + 2] - mean_z;
            var_x += dx * dx;
            var_y += dy * dy;
            var_z += dz * dz;
        }
        const double sigma_x = sqrt(var_x / collected);
        const double sigma_y = sqrt(var_y / collected);
        const double sigma_z = sqrt(var_z / collected);

        double sum_used_x = 0.0, sum_used_y = 0.0, sum_used_z = 0.0;
        int used = 0;
        int discarded = 0;
        for (int i = 0; i < collected; i++) {
            const double gx = samples[i * 3 + 0];
            const double gy = samples[i * 3 + 1];
            const double gz = samples[i * 3 + 2];
            if (fabs(gx - mean_x) <= 2.0 * sigma_x &&
                fabs(gy - mean_y) <= 2.0 * sigma_y &&
                fabs(gz - mean_z) <= 2.0 * sigma_z) {
                sum_used_x += gx;
                sum_used_y += gy;
                sum_used_z += gz;
                used++;
            } else {
                discarded++;
            }
        }

        ESP_LOGI(TAG, "calibration: collected=%d used=%d discarded=%d "
                      "sigma=%.3f/%.3f/%.3f",
                 collected, used, discarded, (float)sigma_x, (float)sigma_y,
                 (float)sigma_z);
        if (discarded > collected * 3 / 10) {
            ESP_LOGW(TAG, "calibration: too many outliers (%d/%d)", discarded,
                     collected);
        }

        if (used >= CALIBRATION_MIN_USED && used >= collected / 3) {
            const float ox = (float)(sum_used_x / used);
            const float oy = (float)(sum_used_y / used);
            const float oz = (float)(sum_used_z / used);
            offsets.gyro_offset_x = (int16_t)fmaxf(-32767.0f,
                                                   fminf(32767.0f, ox));
            offsets.gyro_offset_y = (int16_t)fmaxf(-32767.0f,
                                                   fminf(32767.0f, oy));
            offsets.gyro_offset_z = (int16_t)fmaxf(-32767.0f,
                                                   fminf(32767.0f, oz));
            offsets.calibrated = true;

            xSemaphoreTake(s_mutex, portMAX_DELAY);
            if (save_offsets(offsets) == ESP_OK) {
                s_offsets = offsets;
                s_calibrated = true;
                ok = true;
            }
            s_calibrating = false;
            xSemaphoreGive(s_mutex);
        }
    } else {
        ESP_LOGW(TAG, "calibration: only %d/%d samples", collected,
                 CALIBRATION_SAMPLES);
    }

    if (!ok) {
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        s_calibrating = false;
        xSemaphoreGive(s_mutex);
    }
    heap_caps_free(samples);

    if (ok) {
        ESP_LOGI(TAG, "calibration saved: %d, %d, %d",
                 offsets.gyro_offset_x, offsets.gyro_offset_y,
                 offsets.gyro_offset_z);
    }
    return ok;
}

esp_err_t uni_imu_read_gyro(float *gx, float *gy, float *gz)
{
    if (!gx || !gy || !gz || !s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    float raw_x = 0.0f, raw_y = 0.0f, raw_z = 0.0f;
    const esp_err_t err = qmi8658_read_gyro(&s_dev, &raw_x, &raw_y, &raw_z);
    if (err != ESP_OK) {
        return err;
    }
    if (s_mutex) {
        xSemaphoreTake(s_mutex, portMAX_DELAY);
    }
    if (s_calibrated) {
        raw_x -= (float)s_offsets.gyro_offset_x;
        raw_y -= (float)s_offsets.gyro_offset_y;
        raw_z -= (float)s_offsets.gyro_offset_z;
    }
    if (s_mutex) {
        xSemaphoreGive(s_mutex);
    }
    *gx = raw_x;
    *gy = raw_y;
    *gz = raw_z;
    return ESP_OK;
}

esp_err_t uni_imu_read_accel(float *ax, float *ay, float *az)
{
    if (!ax || !ay || !az || !s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    return qmi8658_read_accel(&s_dev, ax, ay, az);
}
