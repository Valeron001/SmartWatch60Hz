#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

bool uni_qr_init(void);
void uni_qr_deinit(void);

bool uni_qr_render_rgb565(const char *text, int size_px, uint16_t *dst, int stride_px);
bool uni_qr_render_fullscreen(const char *text, uint16_t *dst);

#ifdef __cplusplus
}
#endif
