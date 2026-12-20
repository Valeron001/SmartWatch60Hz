#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

void uni_agent_log_init(void);
bool uni_agent_log_available(void);
esp_err_t uni_agent_log_arm_boot_capture(void);

bool uni_agent_log_diag_active(void);
bool uni_agent_log_suspend(uint32_t timeout_ms);
void uni_agent_log_begin_deferred_capture(void);
void uni_agent_log_after_ble_release(void);
const char *uni_agent_log_deferred_status(void);
esp_err_t uni_agent_log_diag_start(void);
void uni_agent_log_diag_stop(void);
uint32_t uni_agent_log_diag_remaining_ms(void);
const char *uni_agent_log_diag_status(void);
const char *uni_agent_log_last_error(void);

#ifdef __cplusplus
}
#endif
