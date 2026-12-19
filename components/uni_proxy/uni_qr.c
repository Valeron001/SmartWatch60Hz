#include "uni_qr.h"
#include "qrcodegen.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include <string.h>

static const char *TAG = "QrWidget";

static uint8_t *s_tmp;
static uint8_t *s_qr;

bool uni_qr_init(void)
{
    if (!s_tmp) {
        s_tmp = (uint8_t *)heap_caps_malloc(qrcodegen_BUFFER_LEN_MAX, MALLOC_CAP_SPIRAM);
    }
    if (!s_qr) {
        s_qr = (uint8_t *)heap_caps_malloc(qrcodegen_BUFFER_LEN_MAX, MALLOC_CAP_SPIRAM);
    }
    if (!s_tmp || !s_qr) {
        uni_qr_deinit();
        return false;
    }
    return true;
}

void uni_qr_deinit(void)
{
    if (s_tmp) {
        heap_caps_free(s_tmp);
        s_tmp = NULL;
    }
    if (s_qr) {
        heap_caps_free(s_qr);
        s_qr = NULL;
    }
}

static bool qr_build(const char *text, int region_px, int *modules_out)
{
    if (!s_tmp || !s_qr || !text || !text[0] || region_px <= 0) {
        return false;
    }
    const size_t len = strlen(text);
    if (len > qrcodegen_BUFFER_LEN_MAX) {
        return false;
    }

    memcpy(s_tmp, text, len);
    if (!qrcodegen_encodeBinary(s_tmp, len, s_qr, qrcodegen_Ecc_MEDIUM,
                                1, qrcodegen_VERSION_MAX,
                                qrcodegen_Mask_AUTO, true)) {
        return false;
    }
    int modules = qrcodegen_getSize(s_qr);
    if (modules <= 0) {
        return false;
    }
    const int scale = region_px / modules;
    if (scale < 1) {
        return false;
    }

    const int min_version = (modules - 17) / 4;
    for (int v = min_version + 1; v <= qrcodegen_VERSION_MAX; ++v) {
        if ((v * 4 + 17) * scale > region_px) {
            break;
        }
        memcpy(s_tmp, text, len);
        if (!qrcodegen_encodeBinary(s_tmp, len, s_qr, qrcodegen_Ecc_MEDIUM,
                                    v, v, qrcodegen_Mask_AUTO, true)) {
            break;
        }
        modules = qrcodegen_getSize(s_qr);
    }
    *modules_out = modules;
    return true;
}

static void fill_white(int size_px, uint16_t *dst, int stride_px, int ox, int oy)
{
    for (int y = 0; y < size_px; ++y) {
        uint16_t *row = dst + (size_t)(oy + y) * stride_px + ox;
        for (int x = 0; x < size_px; ++x) {
            row[x] = 0xFFFF;
        }
    }
}

static void draw_qr_at(uint16_t *dst, int stride_px, int ox, int oy,
                       int size_px, int modules)
{
    const int scale = size_px / modules;
    const int scaled = modules * scale;
    const int margin = (size_px - scaled) / 2;
    ESP_LOGI(TAG, "QR layout size=%d modules=%d scale=%d margin=%d",
             size_px, modules, scale, margin);
    for (int my = 0; my < modules; ++my) {
        for (int mx = 0; mx < modules; ++mx) {
            if (!qrcodegen_getModule(s_qr, mx, my)) {
                continue;
            }
            const int x0 = ox + margin + mx * scale;
            const int y0 = oy + margin + my * scale;
            for (int dy = 0; dy < scale; ++dy) {
                uint16_t *row = dst + (size_t)(y0 + dy) * stride_px + x0;
                for (int dx = 0; dx < scale; ++dx) {
                    row[dx] = 0x0000;
                }
            }
        }
    }
}

static bool render_region(const char *text, int size_px, uint16_t *dst,
                          int stride_px, int ox, int oy)
{
    int modules = 0;
    if (!qr_build(text, size_px, &modules)) {
        return false;
    }
    fill_white(size_px, dst, stride_px, ox, oy);
    draw_qr_at(dst, stride_px, ox, oy, size_px, modules);
    return true;
}

bool uni_qr_render_rgb565(const char *text, int size_px, uint16_t *dst, int stride_px)
{
    if (!dst || size_px <= 0 || stride_px < size_px) {
        return false;
    }
    return render_region(text, size_px, dst, stride_px, 0, 0);
}

bool uni_qr_render_fullscreen(const char *text, uint16_t *dst)
{
    const int W = 410;
    const int H = 502;
    const int FRAME = 7;
    const int SQ = W - 2 * FRAME;
    const int SQ_X = FRAME;
    const int SQ_Y = (H - W) / 2 + FRAME;
    const int QS = SQ - SQ / 12;
    const int QX = SQ_X + (SQ - QS) / 2;
    const int QY = SQ_Y + (SQ - QS) / 2;

    if (!dst || !text || !text[0]) {
        return false;
    }
    for (int i = 0; i < W * H; ++i) {
        dst[i] = 0x0000;
    }
    for (int y = 0; y < SQ; ++y) {
        uint16_t *row = dst + (size_t)(SQ_Y + y) * W + SQ_X;
        for (int x = 0; x < SQ; ++x) {
            row[x] = 0xFFFF;
        }
    }
    return render_region(text, QS, dst, W, QX, QY);
}
