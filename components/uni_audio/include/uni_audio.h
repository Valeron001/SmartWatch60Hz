#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "driver/i2c_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t uni_audio_bind_i2c(i2c_master_bus_handle_t bus, int port);
esp_err_t uni_audio_ensure_init(void);
bool uni_audio_is_ready(void);

void uni_audio_set_volume(int percent);
int uni_audio_volume(void);

void uni_audio_play_tone(int freq_hz, int duration_ms);
void uni_audio_set_pa(bool enabled);
void uni_audio_suspend(void);

#ifdef __cplusplus
}
#endif
