#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

bool tt_counter_imu_start(void);
void tt_counter_imu_stop(void);
bool tt_counter_imu_is_running(void);

void tt_counter_imu_set_connected(bool connected);
void tt_counter_imu_set_vibration(bool enabled);
void tt_counter_imu_clear_points(void);
void tt_counter_imu_vibro_suppress(uint32_t duration_ms);
void tt_counter_imu_apply_mpu_auto(uint8_t param, uint8_t value);

/* Exact Brookesia score_refresh_cb mapping: 1 = PLAYERWON, 2 = PLAYERLOST. */
uint8_t tt_counter_imu_poll_point(void);

#ifdef __cplusplus
}
#endif
