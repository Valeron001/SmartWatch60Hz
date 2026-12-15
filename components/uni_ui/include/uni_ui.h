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

/* Turn the display backlight on/off (used by the payment lock idle logic). */
void uni_ui_display_on(bool on);

/* Reset the inactivity timer from app/backend activity (touch is automatic). */
void uni_ui_note_activity(void);

/* Power off the device through the PMU (does not return). */
void uni_ui_shutdown(void);

int uni_ui_touch_history(uni_touch_sample_t *out, int max);
bool uni_ui_touch_at(uint32_t t_us, int *x, int *y, bool *down);
uint8_t uni_ui_pwr_event(void);
uint8_t uni_ui_boot_event(void);

/* Watch face options: video assets on the FAT32 SD card (bin files in
 * /sdcard/faces plus legacy /sdcard/blackhole.bin) and the built-in Галактика
 * background. Returned strings are copied into caller buffers so they stay
 * valid across face reloads. */
int uni_faces_refresh(void);
int uni_faces_count(void);
bool uni_faces_get_name(int index, char *name, int name_len);
int uni_faces_active(void);
bool uni_faces_select(int index);

#ifdef __cplusplus
}
#endif
