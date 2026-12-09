#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UNI_PWR_CLICK 0x01
#define UNI_PWR_LONG  0x02

#define UNI_BOOT_CLICK 0x01
#define UNI_BOOT_LONG 0x02
#define UNI_BOOT_BOTH 0x04

typedef struct {
    int16_t x;
    int16_t y;
    uint32_t t_us;
    bool down;
} uni_touch_sample_t;

bool uni_ui_begin(void);

int uni_ui_touch_history(uni_touch_sample_t *out, int max);
bool uni_ui_touch_at(uint32_t t_us, int *x, int *y, bool *down);
uint8_t uni_ui_pwr_event(void);
uint8_t uni_ui_boot_event(void);

#ifdef __cplusplus
}
#endif
