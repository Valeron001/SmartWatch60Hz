#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UNI_HID_MAX_DEVICES 4
#define UNI_HID_MAX_REPORT 8
#define UNI_HID_HISTORY 4

typedef enum {
    UNI_HID_STATE_IDLE = 0,
    UNI_HID_STATE_SCANNING,
    UNI_HID_STATE_CONNECTING,
    UNI_HID_STATE_CONNECTED,
    UNI_HID_STATE_ERROR,
} uni_hid_state_t;

typedef struct {
    char name[32];
    uint8_t bda[6];
    uint8_t addr_type;
    int8_t rssi;
} uni_hid_device_t;

typedef struct {
    char usage[16];
    uint16_t report_id;
    uint16_t report_len;
    uint8_t data[UNI_HID_MAX_REPORT];
} uni_hid_report_t;

typedef struct {
    int state;
    bool scanning;
    char status[64];
    char device_name[32];
    int device_count;
    uni_hid_device_t devices[UNI_HID_MAX_DEVICES];
    uint32_t report_count;
    uint32_t press_count;
    uint16_t report_id;
    uint16_t report_len;
    uint8_t report_data[UNI_HID_MAX_REPORT];
    char usage[16];
    bool encrypted;
    uni_hid_report_t history[UNI_HID_HISTORY];
    uint8_t close_reason;
} uni_hid_snapshot_t;

typedef void (*uni_hid_notify_cb_t)(void);

void uni_hid_host_set_notify_cb(uni_hid_notify_cb_t cb);

bool uni_hid_host_acquire(void);
void uni_hid_host_release(void);
/* Non-blocking variants for UI paths: try_acquire never waits for a stopping
 * task (returns false while the old task is still winding down), release_async
 * only requests stop and returns immediately. */
bool uni_hid_host_try_acquire(void);
void uni_hid_host_release_async(void);
bool uni_hid_host_is_active(void);

void uni_hid_host_scan_restart(void);
bool uni_hid_host_connect(int index);
void uni_hid_host_disconnect(void);
void uni_hid_host_get(uni_hid_snapshot_t *out);

#ifdef __cplusplus
}
#endif
