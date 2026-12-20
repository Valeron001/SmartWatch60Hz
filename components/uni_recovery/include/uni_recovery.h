#pragma once

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

bool uni_recovery_available(void);
esp_err_t uni_recovery_reboot(void);

/* Call once at app startup. Counts abnormal resets and switches to the
 * factory recovery partition after repeated panic/watchdog resets. */
void uni_recovery_health_init(void);

#ifdef __cplusplus
}
#endif
