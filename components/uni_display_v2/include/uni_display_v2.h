#pragma once

#include "sdkconfig.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UNI_DISPLAY_V2_WIDTH       410
#define UNI_DISPLAY_V2_HEIGHT      502
#define UNI_DISPLAY_V2_BAND_ROWS   CONFIG_UNI_DISPLAY_BAND_ROWS

bool uni_display_v2_begin(uint32_t bus_hz, int buffers, uint8_t brightness);

uint16_t *uni_display_v2_buffer(void);
void uni_display_v2_send(int y, int rows);
void uni_display_v2_send_area(int x, int y, int w, int rows);
void uni_display_v2_wait_idle(void);

int uni_display_v2_band_rows(void);
int uni_display_v2_buffers(void);
int uni_display_v2_free_buffers(void);

bool uni_display_v2_wait_te(uint32_t count, uint32_t timeout_ms);
void uni_display_v2_te_snapshot(uint32_t *count, uint32_t *rise);
uint32_t uni_display_v2_te_count(void);
uint32_t uni_display_v2_te_period(void);
uint32_t uni_display_v2_te_rise(void);
uint32_t uni_display_v2_te_blank(void);

void uni_display_v2_set_brightness(uint8_t level);
void uni_display_v2_set_power(bool on);

#ifdef __cplusplus
}
#endif
