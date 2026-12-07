#pragma once

#include "sdkconfig.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UNI_DISPLAY_RAW_WIDTH       410
#define UNI_DISPLAY_RAW_HEIGHT      502
#define UNI_DISPLAY_RAW_BAND_ROWS   CONFIG_UNI_DISPLAY_BAND_ROWS

typedef void (*uni_display_raw_damage_cb_t)(int y0, int y1);

void uni_display_raw_set_damage_cb(uni_display_raw_damage_cb_t cb);
bool uni_display_raw_begin(uint32_t bus_hz, int buffers, uint8_t brightness);

uint16_t *uni_display_raw_buffer(void);
void uni_display_raw_send(int y, int rows);
void uni_display_raw_send_area(int x, int y, int w, int rows);
void uni_display_raw_wait_idle(void);
int uni_display_raw_buffers(void);
int uni_display_raw_free_buffers(void);

bool uni_display_raw_wait_te(uint32_t count, uint32_t timeout_ms);
void uni_display_raw_te_snapshot(uint32_t *count, uint32_t *rise);
uint32_t uni_display_raw_te_count(void);
uint32_t uni_display_raw_te_period(void);
uint32_t uni_display_raw_te_rise(void);
uint32_t uni_display_raw_te_blank(void);

void uni_display_raw_set_brightness(uint8_t level);
void uni_display_raw_set_power(bool on);

#ifdef __cplusplus
}
#endif
