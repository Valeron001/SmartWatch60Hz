#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UNI_HID_MAX_DEVICES 8
#define UNI_HID_MAX_LINKS 2
#define UNI_HID_MAX_REPORT 8

typedef enum {
    UNI_HID_STATE_IDLE = 0,
    UNI_HID_STATE_SCANNING,
    UNI_HID_STATE_CONNECTING,
    UNI_HID_STATE_CONNECTED,
    UNI_HID_STATE_ERROR,
} uni_hid_state_t;

typedef struct {
    uint8_t bda[6];
    uint8_t addr_type;
} uni_hid_target_t;

typedef struct {
    char name[32];
    uint8_t bda[6];
    uint8_t addr_type;
    int8_t rssi;
} uni_hid_device_t;

typedef struct {
    bool used;
    uint8_t bda[6];
    uint8_t addr_type;
    char name[32];
    int8_t rssi;
    bool encrypted;
    uint8_t battery; // 0..100%, 0xFF = unknown
    uint32_t report_count;
    uint32_t press_count;
    uint16_t report_id;
    uint16_t report_len;
    uint8_t report_data[UNI_HID_MAX_REPORT];
    char usage[16];
    uint8_t close_reason;
} uni_hid_link_t;

typedef struct {
    int state;
    bool scanning;
    bool connecting;
    uint8_t connecting_bda[6];
    char status[64];
    int link_count;
    uni_hid_link_t links[UNI_HID_MAX_LINKS];
    int device_count;
    uni_hid_device_t devices[UNI_HID_MAX_DEVICES];
} uni_hid_snapshot_t;

typedef void (*uni_hid_notify_cb_t)(void);

void uni_hid_host_set_notify_cb(uni_hid_notify_cb_t cb);

/* Desired set: fixed MAC targets plus wildcard S01 links.  Total count must
 * not exceed UNI_HID_MAX_LINKS.  Safe to call before acquire() and while the
 * host is running (connected links are reconciled by bt_task). */
bool uni_hid_host_set_targets(const uni_hid_target_t *fixed, int fixed_count,
                              int wildcard_count);

bool uni_hid_host_acquire(void);
void uni_hid_host_release(void);
/* Non-blocking variants for UI paths: try_acquire never waits for a stopping
 * task (returns false while the old task is still winding down), release_async
 * only requests stop and returns immediately. */
bool uni_hid_host_try_acquire(void);
void uni_hid_host_release_async(void);
bool uni_hid_host_is_active(void);

void uni_hid_host_scan_restart(void);
void uni_hid_host_get(uni_hid_snapshot_t *out);

#ifdef __cplusplus
}
#endif
