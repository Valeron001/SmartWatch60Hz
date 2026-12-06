#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int battery_pct;
    int battery_mv;
    bool charging;
} uni_power_info_t;

void uni_settings_get_power(uni_power_info_t *out);
int uni_settings_brightness_percent(void);
int uni_settings_volume_percent(void);
bool uni_settings_set_datetime(int year, int month, int day,
                               int hour, int minute);
