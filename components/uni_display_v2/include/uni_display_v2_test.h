#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Temporary Stage 1-style test screen for the v2 backend.
 * It is removed once the real Uni UI is ported on top of uni_display_v2.
 */
bool uni_display_v2_test_begin(void);

#ifdef __cplusplus
}
#endif
