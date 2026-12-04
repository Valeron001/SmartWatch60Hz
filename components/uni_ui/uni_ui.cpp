/*
 * Uni UI shell.
 *
 * A small independent UI layer on top of uni_display_v2:
 *   - band-based damage tracking and behind-scan presentation;
 *   - immediate-mode canvas (rects, circles, 5x7 bitmap font);
 *   - watch face, app launcher and placeholder app screens;
 *   - FT5x06 touch navigation (tap/back swipe);
 *   - PCF85063 RTC, demo time fallback.
 *
 * No LVGL and no reference watch UI code.
 */

#include "uni_ui.h"
#include "uni_font.h"
#include "segments.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

extern "C" const uint8_t watch_digits_face_bin_start[] asm("_binary_watch_digits_face_bin_start");
extern "C" const uint8_t watch_digits_face_bin_end[] asm("_binary_watch_digits_face_bin_end");

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "sdkconfig.h"

#if CONFIG_UNI_DISPLAY_RAW
#include "uni_display_raw.h"
#define UNI_DISPLAY_V2_WIDTH UNI_DISPLAY_RAW_WIDTH
#define UNI_DISPLAY_V2_HEIGHT UNI_DISPLAY_RAW_HEIGHT
#define UNI_DISPLAY_V2_BAND_ROWS UNI_DISPLAY_RAW_BAND_ROWS
#define uni_display_v2_begin uni_display_raw_begin
#define uni_display_v2_buffer uni_display_raw_buffer
#define uni_display_v2_send uni_display_raw_send
#define uni_display_v2_send_area uni_display_raw_send_area
#define uni_display_v2_wait_idle uni_display_raw_wait_idle
#define uni_display_v2_buffers uni_display_raw_buffers
#define uni_display_v2_free_buffers uni_display_raw_free_buffers
#define uni_display_v2_set_damage_cb uni_display_raw_set_damage_cb
#define uni_display_v2_wait_te uni_display_raw_wait_te
#define uni_display_v2_te_snapshot uni_display_raw_te_snapshot
#define uni_display_v2_te_count uni_display_raw_te_count
#define uni_display_v2_te_period uni_display_raw_te_period
#define uni_display_v2_te_rise uni_display_raw_te_rise
#define uni_display_v2_te_blank uni_display_raw_te_blank
#define uni_display_v2_set_brightness uni_display_raw_set_brightness
#define uni_display_v2_set_power uni_display_raw_set_power
#else
#include "uni_display_v2.h"
#endif

static const char *UNI_UI_TAG = "UNI_UI";

#define UI_W UNI_DISPLAY_V2_WIDTH
#define UI_H UNI_DISPLAY_V2_HEIGHT
#define UI_SEND_ROWS UNI_DISPLAY_V2_BAND_ROWS
#define UI_BAND UNI_DISPLAY_V2_BAND_ROWS
#define UI_NBANDS ((UI_H + UI_BAND - 1) / UI_BAND)

#define UI_FONT_W 5
#define UI_FONT_H 7

/* ---------------- colours (RGB565, panel byte order) ---------------- */

static inline uint16_t ui_rgb565be(uint8_t r, uint8_t g, uint8_t b)
{
    const uint16_t v = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    return __builtin_bswap16(v);
}

static const uint16_t UI_COL_BG = ui_rgb565be(0, 0, 0);
static const uint16_t UI_COL_BAR = ui_rgb565be(14, 16, 20);
static const uint16_t UI_COL_FG = ui_rgb565be(240, 240, 235);
static const uint16_t UI_COL_DIM = ui_rgb565be(86, 92, 102);
static const uint16_t UI_COL_BLUE = ui_rgb565be(80, 170, 255);
static const uint16_t UI_COL_GREEN = ui_rgb565be(80, 240, 160);
static const uint16_t UI_COL_ORANGE = ui_rgb565be(255, 150, 60);
static const uint16_t UI_COL_PURPLE = ui_rgb565be(190, 120, 255);
static const uint16_t UI_COL_CYAN = ui_rgb565be(80, 220, 240);
static const uint16_t UI_COL_YELLOW = ui_rgb565be(250, 215, 90);
static const uint16_t UI_COL_PINK = ui_rgb565be(255, 120, 180);

/* ---------------- 5x7 font ---------------- */

static const uint8_t UI_GLYPH_SPACE[UI_FONT_W] = {0, 0, 0, 0, 0};
static const uint8_t UI_GLYPH_0[UI_FONT_W] = {0x3E, 0x51, 0x49, 0x45, 0x3E};
static const uint8_t UI_GLYPH_1[UI_FONT_W] = {0x00, 0x42, 0x7F, 0x40, 0x00};
static const uint8_t UI_GLYPH_2[UI_FONT_W] = {0x42, 0x61, 0x51, 0x49, 0x46};
static const uint8_t UI_GLYPH_3[UI_FONT_W] = {0x21, 0x41, 0x45, 0x4B, 0x31};
static const uint8_t UI_GLYPH_4[UI_FONT_W] = {0x18, 0x14, 0x12, 0x7F, 0x10};
static const uint8_t UI_GLYPH_5[UI_FONT_W] = {0x27, 0x45, 0x45, 0x45, 0x39};
static const uint8_t UI_GLYPH_6[UI_FONT_W] = {0x3C, 0x4A, 0x49, 0x49, 0x30};
static const uint8_t UI_GLYPH_7[UI_FONT_W] = {0x01, 0x71, 0x09, 0x05, 0x03};
static const uint8_t UI_GLYPH_8[UI_FONT_W] = {0x36, 0x49, 0x49, 0x49, 0x36};
static const uint8_t UI_GLYPH_9[UI_FONT_W] = {0x06, 0x49, 0x49, 0x29, 0x1E};
static const uint8_t UI_GLYPH_COLON[UI_FONT_W] = {0x00, 0x36, 0x36, 0x00, 0x00};
static const uint8_t UI_GLYPH_DOT[UI_FONT_W] = {0x00, 0x60, 0x60, 0x00, 0x00};

static const uint8_t UI_GLYPH_A[UI_FONT_W] = {0x7E, 0x11, 0x11, 0x11, 0x7E};
static const uint8_t UI_GLYPH_B[UI_FONT_W] = {0x7F, 0x49, 0x49, 0x49, 0x36};
static const uint8_t UI_GLYPH_C[UI_FONT_W] = {0x3E, 0x41, 0x41, 0x41, 0x22};
static const uint8_t UI_GLYPH_D[UI_FONT_W] = {0x7F, 0x41, 0x41, 0x22, 0x1C};
static const uint8_t UI_GLYPH_E[UI_FONT_W] = {0x7F, 0x49, 0x49, 0x49, 0x41};
static const uint8_t UI_GLYPH_F[UI_FONT_W] = {0x7F, 0x09, 0x09, 0x09, 0x01};
static const uint8_t UI_GLYPH_G[UI_FONT_W] = {0x3E, 0x41, 0x49, 0x49, 0x7A};
static const uint8_t UI_GLYPH_H[UI_FONT_W] = {0x7F, 0x08, 0x08, 0x08, 0x7F};
static const uint8_t UI_GLYPH_I[UI_FONT_W] = {0x00, 0x41, 0x7F, 0x41, 0x00};
static const uint8_t UI_GLYPH_J[UI_FONT_W] = {0x20, 0x40, 0x41, 0x3F, 0x01};
static const uint8_t UI_GLYPH_K[UI_FONT_W] = {0x7F, 0x08, 0x14, 0x22, 0x41};
static const uint8_t UI_GLYPH_L[UI_FONT_W] = {0x7F, 0x40, 0x40, 0x40, 0x40};
static const uint8_t UI_GLYPH_M[UI_FONT_W] = {0x7F, 0x02, 0x0C, 0x02, 0x7F};
static const uint8_t UI_GLYPH_N[UI_FONT_W] = {0x7F, 0x04, 0x08, 0x10, 0x7F};
static const uint8_t UI_GLYPH_O[UI_FONT_W] = {0x3E, 0x41, 0x41, 0x41, 0x3E};
static const uint8_t UI_GLYPH_P[UI_FONT_W] = {0x7F, 0x09, 0x09, 0x09, 0x06};
static const uint8_t UI_GLYPH_Q[UI_FONT_W] = {0x3E, 0x41, 0x51, 0x21, 0x5E};
static const uint8_t UI_GLYPH_R[UI_FONT_W] = {0x7F, 0x09, 0x19, 0x29, 0x46};
static const uint8_t UI_GLYPH_S[UI_FONT_W] = {0x46, 0x49, 0x49, 0x49, 0x31};
static const uint8_t UI_GLYPH_T[UI_FONT_W] = {0x01, 0x01, 0x7F, 0x01, 0x01};
static const uint8_t UI_GLYPH_U[UI_FONT_W] = {0x3F, 0x40, 0x40, 0x40, 0x3F};
static const uint8_t UI_GLYPH_V[UI_FONT_W] = {0x1F, 0x20, 0x40, 0x20, 0x1F};
static const uint8_t UI_GLYPH_W[UI_FONT_W] = {0x7F, 0x20, 0x18, 0x20, 0x7F};
static const uint8_t UI_GLYPH_X[UI_FONT_W] = {0x63, 0x14, 0x08, 0x14, 0x63};
static const uint8_t UI_GLYPH_Y[UI_FONT_W] = {0x07, 0x08, 0x70, 0x08, 0x07};
static const uint8_t UI_GLYPH_Z[UI_FONT_W] = {0x61, 0x51, 0x49, 0x45, 0x43};

static const uint8_t *ui_glyph(char c)
{
    switch (c) {
    case '0': return UI_GLYPH_0;
    case '1': return UI_GLYPH_1;
    case '2': return UI_GLYPH_2;
    case '3': return UI_GLYPH_3;
    case '4': return UI_GLYPH_4;
    case '5': return UI_GLYPH_5;
    case '6': return UI_GLYPH_6;
    case '7': return UI_GLYPH_7;
    case '8': return UI_GLYPH_8;
    case '9': return UI_GLYPH_9;
    case ':': return UI_GLYPH_COLON;
    case '.': return UI_GLYPH_DOT;
    case 'A': return UI_GLYPH_A;
    case 'B': return UI_GLYPH_B;
    case 'C': return UI_GLYPH_C;
    case 'D': return UI_GLYPH_D;
    case 'E': return UI_GLYPH_E;
    case 'F': return UI_GLYPH_F;
    case 'G': return UI_GLYPH_G;
    case 'H': return UI_GLYPH_H;
    case 'I': return UI_GLYPH_I;
    case 'J': return UI_GLYPH_J;
    case 'K': return UI_GLYPH_K;
    case 'L': return UI_GLYPH_L;
    case 'M': return UI_GLYPH_M;
    case 'N': return UI_GLYPH_N;
    case 'O': return UI_GLYPH_O;
    case 'P': return UI_GLYPH_P;
    case 'Q': return UI_GLYPH_Q;
    case 'R': return UI_GLYPH_R;
    case 'S': return UI_GLYPH_S;
    case 'T': return UI_GLYPH_T;
    case 'U': return UI_GLYPH_U;
    case 'V': return UI_GLYPH_V;
    case 'W': return UI_GLYPH_W;
    case 'X': return UI_GLYPH_X;
    case 'Y': return UI_GLYPH_Y;
    case 'Z': return UI_GLYPH_Z;
    default: return UI_GLYPH_SPACE;
    }
}

/* ---------------- canvas ---------------- */

typedef struct {
    uint16_t *buf;
    int buf_x0;
    int x0;
    int x1;
    int y0;
    int y1;
    int stride;
} ui_canvas_t;

static void ui_fill_rect(ui_canvas_t *c, int x, int y, int w, int h, uint16_t color)
{
    if (y < c->y0) {
        h -= c->y0 - y;
        y = c->y0;
    }
    if (y + h - 1 > c->y1) {
        h = c->y1 - y + 1;
    }
    if (h <= 0) {
        return;
    }
    if (x < c->x0) {
        w -= c->x0 - x;
        x = c->x0;
    }
    if (x + w - 1 > c->x1) {
        w = c->x1 - x + 1;
    }
    if (w <= 0) {
        return;
    }
    for (int r = 0; r < h; r++) {
        uint16_t *row = c->buf + (size_t)(y - c->y0 + r) * c->stride + (x - c->buf_x0);
        for (int i = 0; i < w; i++) {
            row[i] = color;
        }
    }
}

static void ui_fill_circle(ui_canvas_t *c, int cx, int cy, int radius, uint16_t color)
{
    for (int dy = -radius; dy <= radius; dy++) {
        const int y = cy + dy;
        if (y < c->y0 || y > c->y1) {
            continue;
        }
        const int dx = (int)sqrtf((float)(radius * radius - dy * dy));
        ui_fill_rect(c, cx - dx, y, 2 * dx + 1, 1, color);
    }
}

static int ui_text_width(const char *s, int scale)
{
    const int n = (int)strlen(s);
    return n > 0 ? n * UI_FONT_W * scale + (n - 1) * scale : 0;
}

static void ui_draw_text(ui_canvas_t *c, int x, int y, int scale, uint16_t color, const char *s)
{
    while (*s) {
        char ch = *s++;
        if (ch >= 'a' && ch <= 'z') {
            ch = (char)(ch - 'a' + 'A');
        }
        const uint8_t *glyph = ui_glyph(ch);
        for (int col = 0; col < UI_FONT_W; col++) {
            const uint8_t bits = glyph[col];
            for (int row = 0; row < UI_FONT_H; row++) {
                if (bits & (1u << row)) {
                    ui_fill_rect(c, x + col * scale, y + row * scale, scale, scale, color);
                }
            }
        }
        x += (UI_FONT_W + 1) * scale;
    }
}

static void ui_blend_px(ui_canvas_t *c, int x, int y, uint16_t rgb, uint8_t alpha)
{
    if (x < c->x0 || x > c->x1 || y < c->y0 || y > c->y1 || alpha == 0) {
        return;
    }
    uint16_t *p = c->buf + (size_t)(y - c->y0) * c->stride + (x - c->buf_x0);
    if (alpha == 255) {
        *p = __builtin_bswap16(rgb);
        return;
    }
    const uint16_t dst = __builtin_bswap16(*p);
    const int a = alpha;
    const int ia = 255 - a;
    const int r = (((rgb >> 11) & 0x1F) * a + ((dst >> 11) & 0x1F) * ia) / 255;
    const int g = (((rgb >> 5) & 0x3F) * a + ((dst >> 5) & 0x3F) * ia) / 255;
    const int b = ((rgb & 0x1F) * a + (dst & 0x1F) * ia) / 255;
    *p = __builtin_bswap16((uint16_t)((r << 11) | (g << 5) | b));
}

static uint32_t ui_utf8_next(const char **s)
{
    const uint8_t *p = (const uint8_t *)*s;
    uint32_t cp;
    int n;
    if (p[0] < 0x80) {
        cp = p[0];
        n = 1;
    } else if ((p[0] & 0xE0) == 0xC0) {
        cp = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
        n = 2;
    } else if ((p[0] & 0xF0) == 0xE0) {
        cp = ((uint32_t)(p[0] & 0x0F) << 12) |
             ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        n = 3;
    } else if ((p[0] & 0xF8) == 0xF0) {
        cp = ((uint32_t)(p[0] & 0x07) << 18) |
             ((uint32_t)(p[1] & 0x3F) << 12) |
             ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
        n = 4;
    } else {
        cp = '?';
        n = 1;
    }
    *s += n;
    return cp;
}

static const uni_font_glyph_t *ui_font_glyph(const uni_font_t *font, uint32_t cp)
{
    int lo = 0;
    int hi = font->glyph_count - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const uint32_t v = font->glyphs[mid].codepoint;
        if (v == cp) {
            return &font->glyphs[mid];
        }
        if (v < cp) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return NULL;
}

static int ui_font_text_width(const uni_font_t *font, const char *text)
{
    int w = 0;
    while (text && *text) {
        const uni_font_glyph_t *g = ui_font_glyph(font, ui_utf8_next(&text));
        if (g) {
            w += g->advance;
        }
    }
    return w;
}

static void ui_draw_font(ui_canvas_t *c, const uni_font_t *font, int x, int y,
                         uint16_t color, const char *text)
{
    if (!font || !text) {
        return;
    }
    const uint16_t rgb = __builtin_bswap16(color);
    const int base_y = y;
    while (*text) {
        const uni_font_glyph_t *g = ui_font_glyph(font, ui_utf8_next(&text));
        if (!g) {
            continue;
        }
        if (g->width > 0 && g->height > 0) {
            const int gx = x + g->ofs_x;
            const int gy = base_y + g->ofs_y;
            const int row_bytes = (g->width + 1) / 2;
            for (int row = 0; row < g->height; row++) {
                for (int col = 0; col < g->width; col++) {
                    const uint8_t v = font->bitmap[g->bitmap_offset + row * row_bytes + col / 2];
                    const uint8_t q = (col & 1) ? (v & 0x0F) : (v >> 4);
                    if (q) {
                        ui_blend_px(c, gx + col, gy + row, rgb, (uint8_t)(q * 17));
                    }
                }
            }
        }
        x += g->advance;
    }
}

static void ui_draw_image(ui_canvas_t *c, int x, int y, int w, int h,
                          const uint8_t *data, int stride, uint8_t format)
{
    if (!data) {
        return;
    }
    if (format == 1) {
        const int alpha_off = w * h * 2;
        for (int row = 0; row < h; row++) {
            const int gy = y + row;
            if (gy < c->y0 || gy > c->y1) {
                continue;
            }
            for (int col = 0; col < w; col++) {
                const int gx = x + col;
                if (gx < c->x0 || gx > c->x1) {
                    continue;
                }
                const uint8_t *p = data + row * stride + col * 2;
                const uint16_t rgb = (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
                const uint8_t alpha = data[alpha_off + row * w + col];
                if (alpha) {
                    ui_blend_px(c, gx, gy, rgb, alpha);
                }
            }
        }
    } else {
        for (int row = 0; row < h; row++) {
            const int gy = y + row;
            if (gy < c->y0 || gy > c->y1) {
                continue;
            }
            for (int col = 0; col < w; col++) {
                const int gx = x + col;
                if (gx < c->x0 || gx > c->x1) {
                    continue;
                }
                const uint8_t *p = data + row * stride + col * 2;
                const uint16_t rgb = (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
                ui_blend_px(c, gx, gy, rgb, 255);
            }
        }
    }
}

static void ui_draw_mask(ui_canvas_t *c, int x, int y, int w, int h,
                         const uint8_t *mask, uint16_t color)
{
    if (!mask) {
        return;
    }
    const uint16_t rgb = __builtin_bswap16(color);
    for (int row = 0; row < h; row++) {
        const int gy = y + row;
        if (gy < c->y0 || gy > c->y1) {
            continue;
        }
        for (int col = 0; col < w; col++) {
            const int gx = x + col;
            if (gx < c->x0 || gx > c->x1) {
                continue;
            }
            const uint8_t a = mask[row * w + col];
            if (a) {
                ui_blend_px(c, gx, gy, rgb, a);
            }
        }
    }
}

static void ui_fill_rrect(ui_canvas_t *c, int x, int y, int w, int h, int r, uint16_t color)
{
    if (r <= 0 || r * 2 > w || r * 2 > h) {
        ui_fill_rect(c, x, y, w, h, color);
        return;
    }
    for (int row = 0; row < h; row++) {
        int inset = 0;
        if (row < r) {
            const int dy = r - row - 1;
            inset = r - (int)sqrtf((float)(r * r - dy * dy));
        } else if (row >= h - r) {
            const int dy = row - (h - r);
            inset = r - (int)sqrtf((float)(r * r - dy * dy));
        }
        ui_fill_rect(c, x + inset, y + row, w - inset * 2, 1, color);
    }
}

/* ---------------- unitem ---------------- */

#define UNITEM_MAX 160

enum {
    UNITEM_NONE,
    UNITEM_RECT,
    UNITEM_RRECT,
    UNITEM_CIRCLE,
    UNITEM_TEXT,
    UNITEM_IMAGE,
    UNITEM_MASK,
    UNITEM_FONT,
};

typedef struct {
    uint8_t kind;
    int x;
    int y;
    int w;
    int h;
    int r;
    uint16_t color;
    const char *text;
    int scale;
    const uni_font_t *font;
    const uint8_t *image;
    int image_stride;
    uint8_t image_format;
    int16_t b[4];
    uint32_t hash;
    bool shown;
} unitem;

static unitem ui_watch_items[UNITEM_MAX];
static int ui_watch_item_count;
static unitem ui_launcher_items[UNITEM_MAX];
static int ui_launcher_item_count;
static unitem ui_scroll_items[UNITEM_MAX];
static int ui_scroll_item_count;
static unitem ui_pong_items[UNITEM_MAX];
static int ui_pong_item_count;
static char ui_scroll_row_text[24][16];
static char ui_pong_row_text[24][24];
static unitem ui_item_prev[UNITEM_MAX];
static int ui_item_prev_count;
static int ui_item_prev_screen = -1;
static int ui_item_prev_app = -1;

static unitem *unitem_alloc(unitem *items, int *count)
{
    if (*count >= UNITEM_MAX) {
        return NULL;
    }
    unitem *it = &items[(*count)++];
    *it = (unitem){};
    return it;
}

static uint32_t unitem_mix(uint32_t h, uint32_t v)
{
    h ^= v;
    h *= 16777619u;
    return h;
}

static void unitem_commit(unitem *it)
{
    switch (it->kind) {
    case UNITEM_RECT:
    case UNITEM_RRECT:
    case UNITEM_IMAGE:
    case UNITEM_MASK:
        it->b[0] = (int16_t)it->x;
        it->b[1] = (int16_t)it->y;
        it->b[2] = (int16_t)(it->x + it->w - 1);
        it->b[3] = (int16_t)(it->y + it->h - 1);
        break;
    case UNITEM_CIRCLE:
        it->b[0] = (int16_t)(it->x - it->r);
        it->b[1] = (int16_t)(it->y - it->r);
        it->b[2] = (int16_t)(it->x + it->r);
        it->b[3] = (int16_t)(it->y + it->r);
        break;
    case UNITEM_TEXT: {
        const int tw = it->text ? ui_text_width(it->text, it->scale) : 0;
        const int th = UI_FONT_H * it->scale;
        it->b[0] = (int16_t)it->x;
        it->b[1] = (int16_t)it->y;
        it->b[2] = (int16_t)(it->x + tw - 1);
        it->b[3] = (int16_t)(it->y + th - 1);
        break;
    }
    case UNITEM_FONT: {
        const int tw = it->font ? ui_font_text_width(it->font, it->text) : 0;
        const int th = it->font ? it->font->line_height : 0;
        it->b[0] = (int16_t)it->x;
        it->b[1] = (int16_t)it->y;
        it->b[2] = (int16_t)(it->x + tw - 1);
        it->b[3] = (int16_t)(it->y + th - 1);
        break;
    }
    default:
        it->b[0] = it->b[1] = 0;
        it->b[2] = it->b[3] = -1;
        break;
    }

    uint32_t h = 2166136261u;
    h = unitem_mix(h, it->kind);
    h = unitem_mix(h, (uint32_t)it->x);
    h = unitem_mix(h, (uint32_t)it->y);
    h = unitem_mix(h, (uint32_t)it->w);
    h = unitem_mix(h, (uint32_t)it->h);
    h = unitem_mix(h, (uint32_t)it->r);
    h = unitem_mix(h, it->color);
    h = unitem_mix(h, (uint32_t)it->scale);
    h = unitem_mix(h, (uint32_t)(uintptr_t)it->font);
    h = unitem_mix(h, (uint32_t)(uintptr_t)it->image);
    h = unitem_mix(h, (uint32_t)it->image_stride);
    h = unitem_mix(h, it->image_format);
    if (it->text) {
        for (const char *p = it->text; *p; p++) {
            h = unitem_mix(h, (uint8_t)*p);
        }
    }
    it->hash = h;
    it->shown = true;
}

static unitem *unitem_rect(unitem *items, int *count, int x, int y, int w, int h, uint16_t color)
{
    unitem *it = unitem_alloc(items, count);
    if (!it) return NULL;
    it->kind = UNITEM_RECT;
    it->x = x;
    it->y = y;
    it->w = w;
    it->h = h;
    it->color = color;
    unitem_commit(it);
    return it;
}

static unitem *unitem_circle(unitem *items, int *count, int x, int y, int r, uint16_t color)
{
    unitem *it = unitem_alloc(items, count);
    if (!it) return NULL;
    it->kind = UNITEM_CIRCLE;
    it->x = x;
    it->y = y;
    it->r = r;
    it->color = color;
    unitem_commit(it);
    return it;
}

static unitem *unitem_text(unitem *items, int *count, int x, int y, int scale, uint16_t color, const char *text)
{
    unitem *it = unitem_alloc(items, count);
    if (!it) return NULL;
    it->kind = UNITEM_TEXT;
    it->x = x;
    it->y = y;
    it->scale = scale;
    it->color = color;
    it->text = text;
    unitem_commit(it);
    return it;
}

static unitem *unitem_rrect(unitem *items, int *count, int x, int y, int w, int h, int r, uint16_t color)
{
    unitem *it = unitem_alloc(items, count);
    if (!it) return NULL;
    it->kind = UNITEM_RRECT;
    it->x = x;
    it->y = y;
    it->w = w;
    it->h = h;
    it->r = r;
    it->color = color;
    unitem_commit(it);
    return it;
}

static unitem *unitem_image(unitem *items, int *count, int x, int y, int w, int h,
                            const uint8_t *image, int stride, uint8_t format)
{
    unitem *it = unitem_alloc(items, count);
    if (!it) return NULL;
    it->kind = UNITEM_IMAGE;
    it->x = x;
    it->y = y;
    it->w = w;
    it->h = h;
    it->image = image;
    it->image_stride = stride;
    it->image_format = format;
    unitem_commit(it);
    return it;
}

static unitem *unitem_mask(unitem *items, int *count, int x, int y, int w, int h,
                           const uint8_t *mask, uint16_t color)
{
    unitem *it = unitem_alloc(items, count);
    if (!it) return NULL;
    it->kind = UNITEM_MASK;
    it->x = x;
    it->y = y;
    it->w = w;
    it->h = h;
    it->image = mask;
    it->color = color;
    unitem_commit(it);
    return it;
}

static unitem *unitem_font(unitem *items, int *count, const uni_font_t *font,
                           int x, int y, uint16_t color, const char *text)
{
    unitem *it = unitem_alloc(items, count);
    if (!it) return NULL;
    it->kind = UNITEM_FONT;
    it->font = font;
    it->x = x;
    it->y = y;
    it->color = color;
    it->text = text;
    unitem_commit(it);
    return it;
}

static void unitem_draw(const unitem *it, ui_canvas_t *c)
{
    if (!it->shown || it->b[2] < c->x0 || it->b[0] > c->x1 ||
        it->b[3] < c->y0 || it->b[1] > c->y1) {
        return;
    }
    switch (it->kind) {
    case UNITEM_RECT:
        ui_fill_rect(c, it->x, it->y, it->w, it->h, it->color);
        break;
    case UNITEM_RRECT:
        ui_fill_rrect(c, it->x, it->y, it->w, it->h, it->r, it->color);
        break;
    case UNITEM_CIRCLE:
        ui_fill_circle(c, it->x, it->y, it->r, it->color);
        break;
    case UNITEM_TEXT:
        ui_draw_text(c, it->x, it->y, it->scale, it->color, it->text);
        break;
    case UNITEM_IMAGE:
        ui_draw_image(c, it->x, it->y, it->w, it->h, it->image, it->image_stride, it->image_format);
        break;
    case UNITEM_MASK:
        ui_draw_mask(c, it->x, it->y, it->w, it->h, it->image, it->color);
        break;
    case UNITEM_FONT:
        ui_draw_font(c, it->font, it->x, it->y, it->color, it->text);
        break;
    default:
        break;
    }
}

static void unitem_draw_all(const unitem *items, int count, ui_canvas_t *c)
{
    for (int i = 0; i < count; i++) {
        unitem_draw(&items[i], c);
    }
}

/* ---------------- apps ---------------- */

#define UI_APP_COUNT 7
#define UI_CACHE_COUNT (1 + UI_APP_COUNT)

static const char *const UI_APP_LABELS[UI_APP_COUNT] = {
    "SCRL", "PONG", "SET", "PRX", "AI", "WIFI", "PAY",
};
static const char *const UI_APP_TITLES[UI_APP_COUNT] = {
    "SCROLL TEST", "STEP PONG", "SETTINGS", "SELECTOR", "AGENT AI", "WIFI OTA", "PAY TICKET",
};
static const uint16_t UI_APP_COLORS[UI_APP_COUNT] = {
    UI_COL_BLUE, UI_COL_GREEN, UI_COL_ORANGE, UI_COL_PURPLE, UI_COL_CYAN, UI_COL_YELLOW, UI_COL_PINK,
};

enum {
    UI_SCREEN_WATCH = 0,
    UI_SCREEN_LAUNCHER,
    UI_SCREEN_APP,
};

static int ui_screen = UI_SCREEN_WATCH;
static int ui_app_index;

enum {
    UI_WATCH_FACE_CLASSIC = 0,
    UI_WATCH_FACE_DIGITS,
};
static int ui_watch_face = UI_WATCH_FACE_CLASSIC;

static int16_t ui_dmg_x0[UI_NBANDS];
static int16_t ui_dmg_x1[UI_NBANDS];
static uint16_t *ui_full_canvas;
static uint16_t *ui_watch_bg;
static bool ui_watch_bg_ready;
static uint16_t *ui_cache[UI_CACHE_COUNT];
static bool ui_cache_ready[UI_CACHE_COUNT];
static const uint16_t *ui_full_source;
static bool ui_full_redraw;
static uint32_t ui_anim_us;
static uint32_t ui_last_show_us;
static int ui_dot_x;
static bool ui_aod;
static uint32_t ui_last_interaction_ms;
static uint16_t ui_accent = UI_COL_BLUE;

static char ui_time_str[16] = "--:--";
static char ui_date_str[24] = "--.--.----";
static char ui_sec_str[16] = "SEC --";

static i2c_master_bus_handle_t ui_i2c_bus;
static i2c_master_dev_handle_t ui_touch_dev;
static i2c_master_dev_handle_t ui_rtc_dev;
static i2c_master_dev_handle_t ui_pmu_dev;
static SemaphoreHandle_t ui_i2c_mutex;
static int ui_battery_pct = -1;
static int ui_battery_mv;
static bool ui_battery_charging;
static uint32_t ui_battery_last_ms;
static volatile uint8_t ui_pwr_events;
static bool ui_touch_ok;
static bool ui_touch_prev;
static bool ui_touch_ignore;
static uint32_t ui_touch_fail;
static int ui_touch_x;
static int ui_touch_y;
static int ui_touch_start_x;
static int ui_touch_start_y;
static uint32_t ui_touch_start_us;
static int ui_touch_last_x;
static int ui_touch_last_y;
static uint32_t ui_touch_last_us;
static int ui_touch_vx;
static int ui_touch_vy;
static uint32_t ui_last_motion_ms;
static uint32_t ui_sticky_ahead_until_ms;
static bool ui_touch_active;
static volatile uint32_t ui_touch_irq_us;
static volatile uint32_t ui_touch_irq_count;
static uint32_t ui_touch_last_report_ms;
static TaskHandle_t ui_touch_task_handle;
static int ui_touch_task_x;
static int ui_touch_task_y;
static uint32_t ui_pmu_at;

#define UI_TOUCH_Q 16
static uni_touch_sample_t ui_touch_q[UI_TOUCH_Q];
static int ui_touch_q_head;
static int ui_touch_q_tail;
static int ui_touch_q_count;
static int ui_touch_hist_count;
static portMUX_TYPE ui_touch_mux = portMUX_INITIALIZER_UNLOCKED;

enum {
    UI_EDGE_NONE = 0,
    UI_EDGE_TOP,
    UI_EDGE_BOTTOM,
    UI_EDGE_LEFT,
    UI_EDGE_RIGHT,
};

static uint16_t *ui_back_snap;
static uint16_t *ui_back_prev;
static bool ui_back_active;
static bool ui_back_vertical;
static int ui_back_dx;

static bool ui_face_active;
static bool ui_face_dragging;
static bool ui_face_anim;
static int ui_face_from = UI_WATCH_FACE_CLASSIC;
static int ui_face_to = UI_WATCH_FACE_DIGITS;
static float ui_face_offset;
static float ui_face_settle;
static uint32_t ui_face_last_us;
static int ui_back_dy;
static int ui_edge_zone;
static int ui_gesture_axis;
static bool ui_gesture_dragging;

#define UI_SCROLL_ROWS 24
#define UI_SCROLL_ROW_H 56
#define UI_SCROLL_TOP 0
#define UI_SCROLL_CONTENT_H (UI_SCROLL_ROWS * UI_SCROLL_ROW_H + 16)
#define UI_STATUS_H 0
#define UI_SYSTEM_BOTTOM 0
#define UI_PONG_TOP UI_SYSTEM_BOTTOM
#define UI_PONG_ROWS 24
#define UI_PONG_ROW_H 56
#define UI_PONG_CONTENT_H (UI_PONG_ROWS * UI_PONG_ROW_H + 16)
#define UI_LAUNCH_TOP UI_SYSTEM_BOTTOM
#define UI_LAUNCH_ROW_H 130
#define UI_LAUNCH_ROWS ((UI_APP_COUNT + 1) / 2)
#define UI_LAUNCH_BODY_H (UI_LAUNCH_ROWS * UI_LAUNCH_ROW_H)
static float ui_scroll_y;
static float ui_scroll_v;
static float ui_scroll_drag_start;
static int ui_scroll_drag_y;
static bool ui_scroll_dragging;
static bool ui_scroll_owned;
static bool ui_scroll_anim;
static uint32_t ui_scroll_last_us;

static void IRAM_ATTR ui_touch_isr(void *arg)
{
    (void)arg;
    ui_touch_irq_us = (uint32_t)esp_timer_get_time();
    ui_touch_irq_count = ui_touch_irq_count + 1;
    BaseType_t woken = pdFALSE;
    if (ui_touch_task_handle) {
        vTaskNotifyGiveFromISR(ui_touch_task_handle, &woken);
    }
    if (woken) {
        portYIELD_FROM_ISR();
    }
}

static inline uint32_t ui_now_us(void)
{
    return (uint32_t)esp_timer_get_time();
}

static inline uint32_t ui_now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void ui_wait_until(uint32_t t)
{
    int32_t left = (int32_t)(t - ui_now_us());
    if (left > 2500) {
        vTaskDelay(pdMS_TO_TICKS(left / 1000 - 1));
    }
    while ((int32_t)(t - ui_now_us()) > 0) {
    }
}

static void ui_clear_damage(void)
{
    for (int b = 0; b < UI_NBANDS; b++) {
        ui_dmg_x0[b] = UI_W;
        ui_dmg_x1[b] = -1;
    }
}

static void ui_mark_damage(int x0, int y0, int x1, int y1);

#if CONFIG_UNI_DISPLAY_RAW
static void ui_display_damage_cb(int y0, int y1)
{
    ui_mark_damage(0, y0, UI_W - 1, y1);
}
#endif
static void ui_mark_damage(int x0, int y0, int x1, int y1)
{
    if (x0 < 0) {
        x0 = 0;
    }
    if (x1 >= UI_W) {
        x1 = UI_W - 1;
    }
    if (y0 < 0) {
        y0 = 0;
    }
    if (y1 >= UI_H) {
        y1 = UI_H - 1;
    }
    if (x0 > x1 || y0 > y1) {
        return;
    }
    const int b0 = y0 / UI_BAND;
    const int b1 = y1 / UI_BAND;
    for (int b = b0; b <= b1; b++) {
        if (x0 < ui_dmg_x0[b]) {
            ui_dmg_x0[b] = (int16_t)x0;
        }
        if (x1 > ui_dmg_x1[b]) {
            ui_dmg_x1[b] = (int16_t)x1;
        }
    }
}

static void ui_item_mark(const unitem *it)
{
    if (!it->shown || it->b[2] < it->b[0] || it->b[3] < it->b[1]) {
        return;
    }
    ui_mark_damage(it->b[0], it->b[1], it->b[2], it->b[3]);
}

static void ui_item_diff(const unitem *items, int count)
{
    if (ui_item_prev_screen != ui_screen || ui_item_prev_app != ui_app_index) {
        for (int i = 0; i < ui_item_prev_count; i++) {
            ui_item_mark(&ui_item_prev[i]);
        }
        for (int i = 0; i < count; i++) {
            ui_item_mark(&items[i]);
        }
    } else {
        const int common = count < ui_item_prev_count ? count : ui_item_prev_count;
        for (int i = 0; i < common; i++) {
            if (items[i].hash != ui_item_prev[i].hash) {
                ui_item_mark(&ui_item_prev[i]);
                ui_item_mark(&items[i]);
            }
        }
        for (int i = common; i < ui_item_prev_count; i++) {
            ui_item_mark(&ui_item_prev[i]);
        }
        for (int i = common; i < count; i++) {
            ui_item_mark(&items[i]);
        }
    }

    if (count > 0) {
        memcpy(ui_item_prev, items, (size_t)count * sizeof(unitem));
    }
    ui_item_prev_count = count;
    ui_item_prev_screen = ui_screen;
    ui_item_prev_app = ui_app_index;
}

static void ui_mark_all(void)
{
    for (int b = 0; b < UI_NBANDS; b++) {
        ui_dmg_x0[b] = 0;
        ui_dmg_x1[b] = UI_W - 1;
    }
}

static bool ui_any_dirty(void)
{
    for (int b = 0; b < UI_NBANDS; b++) {
        if (ui_dmg_x0[b] <= ui_dmg_x1[b]) {
            return true;
        }
    }
    return false;
}

static float ui_scroll_max(void)
{
    float content = 0;
    float view = 0;
    if (ui_screen == UI_SCREEN_LAUNCHER) {
        content = (float)UI_LAUNCH_BODY_H;
        view = (float)(UI_H - UI_LAUNCH_TOP);
    } else if (ui_screen == UI_SCREEN_APP && ui_app_index == 0) {
        content = (float)UI_SCROLL_CONTENT_H;
        view = (float)(UI_H - UI_SCROLL_TOP);
    } else if (ui_screen == UI_SCREEN_APP && ui_app_index == 1) {
        content = (float)UI_PONG_CONTENT_H;
        view = (float)(UI_H - UI_PONG_TOP);
    }
    const float range = content - view;
    return range > 0 ? range : 0;
}

static float ui_scroll_rubber(float d)
{
    return d * 0.40f;
}

static void ui_scroll_drag_to(float raw)
{
    const float max = ui_scroll_max();
    if (raw < 0) {
        raw = -ui_scroll_rubber(-raw);
    } else if (raw > max) {
        raw = max + ui_scroll_rubber(raw - max);
    }
    ui_scroll_y = raw;
    ui_mark_all();
}

static void ui_scroll_reset(void)
{
    ui_scroll_y = 0;
    ui_scroll_v = 0;
    ui_scroll_anim = false;
    ui_scroll_dragging = false;
    ui_scroll_owned = false;
    ui_scroll_last_us = ui_now_us();
}

static void ui_scroll_tick(void)
{
    if (!ui_scroll_anim || ui_scroll_dragging) {
        ui_scroll_last_us = ui_now_us();
        return;
    }
    const uint32_t now = ui_now_us();
    float dt = (float)(now - ui_scroll_last_us) / 1000000.0f;
    ui_scroll_last_us = now;
    if (dt < 0.001f) dt = 0.001f;
    if (dt > 0.05f) dt = 0.05f;

    const float max = ui_scroll_max();
    if (ui_scroll_y < 0 || ui_scroll_y > max) {
        const float target = ui_scroll_y < 0 ? 0 : max;
        ui_scroll_v += (target - ui_scroll_y) * 90.0f * dt;
        ui_scroll_v *= expf(-9.0f * dt);
        ui_scroll_y += ui_scroll_v * dt;
        if (fabsf(ui_scroll_y - target) < 0.5f && fabsf(ui_scroll_v) < 8.0f) {
            ui_scroll_y = target;
            ui_scroll_v = 0;
            ui_scroll_anim = false;
        }
    } else {
        ui_scroll_y += ui_scroll_v * dt;
        ui_scroll_v *= expf(-3.2f * dt);
        if (fabsf(ui_scroll_v) < 8.0f) {
            ui_scroll_v = 0;
            ui_scroll_anim = false;
        }
        if (ui_scroll_y < 0 || ui_scroll_y > max) {
            ui_scroll_anim = true;
        }
    }
    ui_mark_all();
}

static void ui_draw_status_bar(ui_canvas_t *c);
static void ui_cache_update_top(uint16_t *canvas);

static void ui_set_screen(int screen, int app)
{
    if (screen == ui_screen && app == ui_app_index) {
        return;
    }
    ui_screen = screen;
    ui_app_index = app;
    ui_clear_damage();
    ui_aod = false;
    ui_last_interaction_ms = ui_now_ms();
    if ((screen == UI_SCREEN_APP && app <= 1) ||
        screen == UI_SCREEN_LAUNCHER) {
        ui_scroll_reset();
    }
    ui_full_source = NULL;
    ui_full_redraw = false;
    ui_mark_all();
    ESP_LOGI(UNI_UI_TAG, "screen %d app %d", screen, app);
}

/* ---------------- time / RTC ---------------- */

static bool ui_is_leap(int year)
{
    return (year % 4 == 0) && ((year % 100 != 0) || (year % 400 == 0));
}

static time_t ui_utc_epoch(int year, int mon, int day, int hour, int min, int sec)
{
    static const int mdays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int days = 0;
    for (int y = 1970; y < year; y++) {
        days += ui_is_leap(y) ? 366 : 365;
    }
    for (int m = 0; m < mon; m++) {
        days += mdays[m];
        if (m == 1 && ui_is_leap(year)) {
            days++;
        }
    }
    days += day - 1;
    return (time_t)days * 86400 + hour * 3600 + min * 60 + sec;
}

static uint8_t ui_bcd2bin(uint8_t v)
{
    return (uint8_t)(((v >> 4) * 10) + (v & 0x0F));
}

static bool ui_i2c_init(void)
{
    if (ui_i2c_bus) {
        return true;
    }
    i2c_master_bus_config_t bus_cfg = {};
    bus_cfg.i2c_port = I2C_NUM_1;
    bus_cfg.sda_io_num = GPIO_NUM_15;
    bus_cfg.scl_io_num = GPIO_NUM_14;
    bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    bus_cfg.glitch_ignore_cnt = 7;
    bus_cfg.flags.enable_internal_pullup = true;
    if (i2c_new_master_bus(&bus_cfg, &ui_i2c_bus) != ESP_OK) {
        ESP_LOGW(UNI_UI_TAG, "I2C bus init failed");
        ui_i2c_bus = NULL;
        return false;
    }
    ui_i2c_mutex = xSemaphoreCreateMutex();
    return true;
}

static void ui_i2c_lock(void)
{
    if (ui_i2c_mutex) {
        xSemaphoreTake(ui_i2c_mutex, portMAX_DELAY);
    }
}

static void ui_i2c_unlock(void)
{
    if (ui_i2c_mutex) {
        xSemaphoreGive(ui_i2c_mutex);
    }
}

static bool ui_rtc_init(void)
{
    if (!ui_i2c_bus) {
        return false;
    }
    i2c_device_config_t cfg = {};
    cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    cfg.device_address = 0x51;
    cfg.scl_speed_hz = 100000;
    if (i2c_master_bus_add_device(ui_i2c_bus, &cfg, &ui_rtc_dev) != ESP_OK) {
        ESP_LOGW(UNI_UI_TAG, "RTC: add device failed");
        return false;
    }

    uint8_t ctrl = 0;
    const uint8_t ctrl_reg = 0x00;
    if (i2c_master_transmit_receive(ui_rtc_dev, &ctrl_reg, 1, &ctrl, 1, 50) != ESP_OK) {
        ESP_LOGW(UNI_UI_TAG, "RTC: not responding on 0x51");
        return false;
    }
    ctrl &= (uint8_t)~0x20u; /* clear STOP */
    ctrl &= (uint8_t)~0x04u; /* 24-hour mode */
    uint8_t wr[2] = {ctrl_reg, ctrl};
    i2c_master_transmit(ui_rtc_dev, wr, sizeof(wr), 50);

    uint8_t regs[7] = {0};
    const uint8_t time_reg = 0x04;
    if (i2c_master_transmit_receive(ui_rtc_dev, &time_reg, 1, regs, sizeof(regs), 50) != ESP_OK) {
        ESP_LOGW(UNI_UI_TAG, "RTC: read failed");
        return false;
    }

    const int sec = ui_bcd2bin(regs[0] & 0x7F);
    const int min = ui_bcd2bin(regs[1] & 0x7F);
    const int hour = ui_bcd2bin(regs[2] & 0x3F);
    const int mday = ui_bcd2bin(regs[3] & 0x3F);
    const int mon = ui_bcd2bin(regs[5] & 0x1F);
    const int year = 2000 + ui_bcd2bin(regs[6]);

    if (sec > 59 || min > 59 || hour > 23 || mday < 1 || mday > 31 || mon < 1 || mon > 12) {
        ESP_LOGW(UNI_UI_TAG, "RTC: invalid time");
        return false;
    }

    struct timeval tv = {};
    tv.tv_sec = ui_utc_epoch(year, mon - 1, mday, hour, min, sec);
    settimeofday(&tv, NULL);
    ESP_LOGI(UNI_UI_TAG, "RTC: %04d-%02d-%02d %02d:%02d:%02d UTC", year, mon, mday, hour, min, sec);
    return true;
}

static bool ui_pmu_read(uint8_t reg, uint8_t *buf, size_t len)
{
    if (!ui_pmu_dev) {
        return false;
    }
    return i2c_master_transmit_receive(ui_pmu_dev, &reg, 1, buf, len, 50) == ESP_OK;
}

static bool ui_pmu_write(uint8_t reg, uint8_t val)
{
    if (!ui_pmu_dev) {
        return false;
    }
    const uint8_t w[2] = {reg, val};
    return i2c_master_transmit(ui_pmu_dev, w, 2, 50) == ESP_OK;
}

static void ui_pmu_set_bits(uint8_t reg, uint8_t bits)
{
    uint8_t v = 0;
    if (ui_pmu_read(reg, &v, 1)) {
        ui_pmu_write(reg, (uint8_t)(v | bits));
    }
}

static bool ui_battery_init(void)
{
    if (!ui_i2c_bus) {
        return false;
    }
    i2c_device_config_t cfg = {};
    cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    cfg.device_address = 0x34;
    cfg.scl_speed_hz = 100000;
    if (i2c_master_bus_add_device(ui_i2c_bus, &cfg, &ui_pmu_dev) != ESP_OK) {
        ESP_LOGW(UNI_UI_TAG, "PMU: AXP2101 add failed");
        ui_pmu_dev = NULL;
        return false;
    }

    ui_i2c_lock();
    uint8_t status = 0;
    if (!ui_pmu_read(0x00, &status, 1)) {
        ui_i2c_unlock();
        ESP_LOGW(UNI_UI_TAG, "PMU: AXP2101 not responding on 0x34");
        return false;
    }
    ui_pmu_set_bits(0x41, 0x0C);
    ui_pmu_write(0x49, 0x0C);
    ui_pmu_set_bits(0x30, 0x01);
    ui_pmu_set_bits(0x18, 0x08);
    ui_pmu_set_bits(0x68, 0x01);
    uint8_t pct = 0;
    if ((status & 0x08) && ui_pmu_read(0xA4, &pct, 1) && pct <= 100) {
        ui_battery_pct = pct;
    }
    ui_i2c_unlock();

    ui_battery_last_ms = ui_now_ms();
    ESP_LOGI(UNI_UI_TAG, "PMU: AXP2101 ready, battery %d%%", ui_battery_pct);
    return true;
}

static bool ui_battery_update(bool force)
{
    if (!ui_pmu_dev) {
        return false;
    }
    const uint32_t now = ui_now_ms();
    if (!force && (int32_t)(now - ui_battery_last_ms) < 2000) {
        return false;
    }
    ui_battery_last_ms = now;

    uint8_t status1 = 0;
    uint8_t status2 = 0;
    uint8_t pct = 0;
    uint8_t vh = 0;
    uint8_t vl = 0;

    ui_i2c_lock();
    ui_pmu_read(0x00, &status1, 1);
    ui_pmu_read(0x01, &status2, 1);
    const bool present = (status1 & 0x08) != 0;
    const int new_pct = (present && ui_pmu_read(0xA4, &pct, 1) && pct <= 100)
                            ? (int)pct
                            : -1;
    const bool charging = ((status2 >> 5) & 0x07) == 0x01;
    if (present && ui_pmu_read(0x34, &vh, 1) && ui_pmu_read(0x35, &vl, 1)) {
        ui_battery_mv = (int)(((vh & 0x1F) << 8) | vl);
    }
    ui_i2c_unlock();

    if (new_pct == ui_battery_pct && charging == ui_battery_charging) {
        return false;
    }
    ui_battery_pct = new_pct;
    ui_battery_charging = charging;
    ESP_LOGI(UNI_UI_TAG, "PMU: battery %d%%, %d mV%s", ui_battery_pct,
             ui_battery_mv, charging ? ", charging" : "");
    return true;
}

static void ui_pmu_poll(void)
{
    if (!ui_pmu_dev) {
        return;
    }
    const uint32_t now = ui_now_ms();
    if ((int32_t)(now - ui_pmu_at) < 100) {
        return;
    }
    ui_pmu_at = now;

    uint8_t st = 0;
    ui_i2c_lock();
    const bool ok = ui_pmu_read(0x49, &st, 1);
    if (ok && (st & 0x0C)) {
        ui_pmu_write(0x49, (uint8_t)(st & 0x0C));
    }
    ui_i2c_unlock();
    if (!ok || !(st & 0x0C)) {
        return;
    }
    const uint8_t ev = (st & 0x08 ? UNI_PWR_CLICK : 0) |
                       (st & 0x04 ? UNI_PWR_LONG : 0);
    __atomic_fetch_or(&ui_pwr_events, ev, __ATOMIC_RELAXED);
    ESP_LOGI(UNI_UI_TAG, "PMU: pwr%s%s", (ev & UNI_PWR_CLICK) ? " click" : "",
             (ev & UNI_PWR_LONG) ? " long" : "");
}

uint8_t uni_ui_pwr_event(void)
{
    return __atomic_exchange_n(&ui_pwr_events, 0, __ATOMIC_RELAXED);
}

static void ui_set_demo_time(void)
{
    struct timeval tv = {};
    tv.tv_sec = ui_utc_epoch(2026, 11, 3, 9, 34, 0); /* 12:34 MSK */
    settimeofday(&tv, NULL);
    ESP_LOGW(UNI_UI_TAG, "RTC unavailable, demo time 12:34 MSK");
}

static void ui_update_time(void)
{
    const time_t now = time(NULL);
    struct tm t;
    localtime_r(&now, &t);

    char tbuf[16];
    char dbuf[24];
    char sbuf[16];
    strftime(tbuf, sizeof(tbuf), "%H:%M", &t);
    strftime(dbuf, sizeof(dbuf), "%d.%m.%Y", &t);
    strftime(sbuf, sizeof(sbuf), "SEC %S", &t);

    if (strcmp(tbuf, ui_time_str) != 0) {
        snprintf(ui_time_str, sizeof(ui_time_str), "%s", tbuf);
        ui_mark_damage(150, 0, 260, 36);
        if (ui_screen == UI_SCREEN_WATCH) {
            ui_mark_damage(40, 150, 370, 230);
        }
    }
    if (ui_screen == UI_SCREEN_WATCH && strcmp(dbuf, ui_date_str) != 0) {
        snprintf(ui_date_str, sizeof(ui_date_str), "%s", dbuf);
        ui_mark_damage(80, 260, 330, 290);
    }
    if (ui_screen == UI_SCREEN_WATCH && !ui_aod && strcmp(sbuf, ui_sec_str) != 0) {
        snprintf(ui_sec_str, sizeof(ui_sec_str), "%s", sbuf);
        ui_mark_damage(100, 320, 310, 355);
    }
}

/* ---------------- touch ---------------- */

static bool ui_touch_write(uint8_t reg, uint8_t val)
{
    const uint8_t buf[2] = {reg, val};
    ui_i2c_lock();
    const bool ok = i2c_master_transmit(ui_touch_dev, buf, sizeof(buf), 50) == ESP_OK;
    ui_i2c_unlock();
    return ok;
}

static void ui_touch_task(void *arg);

static bool ui_touch_init(void)
{
    if (!ui_i2c_bus) {
        return false;
    }

    gpio_config_t rst = {};
    rst.pin_bit_mask = 1ull << 9;
    rst.mode = GPIO_MODE_OUTPUT;
    gpio_config(&rst);
    gpio_set_level(GPIO_NUM_9, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(GPIO_NUM_9, 1);
    vTaskDelay(pdMS_TO_TICKS(50));

    gpio_config_t int_cfg = {};
    int_cfg.pin_bit_mask = 1ull << 38;
    int_cfg.mode = GPIO_MODE_INPUT;
    int_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
    int_cfg.intr_type = GPIO_INTR_NEGEDGE;
    gpio_config(&int_cfg);

    i2c_device_config_t dev_cfg = {};
    dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dev_cfg.device_address = 0x38;
    dev_cfg.scl_speed_hz = 400000;
    if (i2c_master_bus_add_device(ui_i2c_bus, &dev_cfg, &ui_touch_dev) != ESP_OK) {
        ESP_LOGW(UNI_UI_TAG, "touch: FT5x06 add failed");
        return false;
    }

    static const struct {
        uint8_t reg;
        uint8_t val;
    } init_seq[] = {
        {0x80, 70}, {0x81, 60}, {0x82, 16}, {0x83, 60}, {0x84, 10}, {0x85, 20},
        {0x87, 2},  {0x88, 12}, {0x89, 40}, {0xA4, 0},
    };
    for (size_t i = 0; i < sizeof(init_seq) / sizeof(init_seq[0]); i++) {
        if (!ui_touch_write(init_seq[i].reg, init_seq[i].val)) {
            ESP_LOGW(UNI_UI_TAG, "touch: init reg 0x%02x failed", init_seq[i].reg);
        }
    }

    const uint8_t reg = 0x02;
    uint8_t points = 0;
    if (i2c_master_transmit_receive(ui_touch_dev, &reg, 1, &points, 1, 50) != ESP_OK) {
        ESP_LOGW(UNI_UI_TAG, "touch: FT5x06 did not answer");
        return false;
    }

    ui_touch_ok = true;
    if (gpio_isr_handler_add(GPIO_NUM_38, ui_touch_isr, NULL) != ESP_OK) {
        ESP_LOGW(UNI_UI_TAG, "touch: INT handler add failed");
    }
    ESP_LOGI(UNI_UI_TAG, "touch: FT5x06 ready (INT GPIO38)");
    return true;
}

static void ui_handle_tap(int x, int y);
static void ui_go_back(void);
static void ui_watch_mark_dynamic(void);
static void ui_back_start(bool vertical);
static bool ui_face_start(int from_face);

static void ui_touch_push(int x, int y, uint32_t t_us, bool down)
{
    portENTER_CRITICAL(&ui_touch_mux);
    if (ui_touch_q_count == UI_TOUCH_Q) {
        ui_touch_q_tail = (ui_touch_q_tail + 1) % UI_TOUCH_Q;
        ui_touch_q_count--;
    }
    ui_touch_q[ui_touch_q_head] = {(int16_t)x, (int16_t)y, t_us, down};
    ui_touch_q_head = (ui_touch_q_head + 1) % UI_TOUCH_Q;
    ui_touch_q_count++;
    if (down) {
        if (ui_touch_hist_count < UI_TOUCH_Q) {
            ui_touch_hist_count++;
        }
    } else {
        ui_touch_hist_count = 0;
    }
    portEXIT_CRITICAL(&ui_touch_mux);
}

static bool ui_touch_take(uni_touch_sample_t *out)
{
    bool ok = false;
    portENTER_CRITICAL(&ui_touch_mux);
    if (ui_touch_q_count > 0) {
        *out = ui_touch_q[ui_touch_q_tail];
        ui_touch_q_tail = (ui_touch_q_tail + 1) % UI_TOUCH_Q;
        ui_touch_q_count--;
        ok = true;
    }
    portEXIT_CRITICAL(&ui_touch_mux);
    return ok;
}

static void ui_touch_task(void *arg)
{
    (void)arg;
    bool down = false;
    for (;;) {
        const bool notified = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(60)) > 0;
        ui_pmu_poll();
        if (!notified && !down) {
            continue;
        }

        uint8_t points = 0;
        const uint8_t points_reg = 0x02;
        ui_i2c_lock();
        const bool ok = i2c_master_transmit_receive(ui_touch_dev, &points_reg, 1,
                                                    &points, 1, 50) == ESP_OK;
        ui_i2c_unlock();
        if (!ok) {
            ui_touch_fail++;
            if (ui_touch_fail == 1 || (ui_touch_fail % 100) == 0) {
                ESP_LOGW(UNI_UI_TAG, "touch: read failed %lu times, retrying",
                         (unsigned long)ui_touch_fail);
            }
            continue;
        }
        ui_touch_fail = 0;

        if (points > 0 && points <= 5) {
            uint8_t data[6] = {0};
            const uint8_t data_reg = 0x03;
            ui_i2c_lock();
            const bool data_ok = i2c_master_transmit_receive(
                ui_touch_dev, &data_reg, 1, data, sizeof(data), 50) == ESP_OK;
            ui_i2c_unlock();
            if (!data_ok) {
                continue;
            }
            ui_touch_task_x = (int)((((uint16_t)data[0] & 0x0F) << 8) + data[1]);
            ui_touch_task_y = (int)((((uint16_t)data[2] & 0x0F) << 8) + data[3]);
            const uint32_t t_us = (notified && ui_touch_irq_us) ? ui_touch_irq_us
                                                               : ui_now_us();
            ui_touch_push(ui_touch_task_x, ui_touch_task_y, t_us, true);
            down = true;
        } else if (down) {
            const uint32_t t_us = (notified && ui_touch_irq_us) ? ui_touch_irq_us
                                                               : ui_now_us();
            ui_touch_push(ui_touch_task_x, ui_touch_task_y, t_us, false);
            down = false;
        }
    }
}

static void ui_touch_poll(void)
{
    uni_touch_sample_t s;
    while (ui_touch_take(&s)) {
        if (s.down) {
            const uint32_t now_ms = s.t_us / 1000;
            ui_touch_x = s.x;
            ui_touch_y = s.y;
            if (ui_touch_prev && s.t_us > ui_touch_last_us) {
                const uint32_t dt = s.t_us - ui_touch_last_us;
                ui_touch_vx = (int)((int64_t)(s.x - ui_touch_last_x) * 1000000 / dt);
                ui_touch_vy = (int)((int64_t)(s.y - ui_touch_last_y) * 1000000 / dt);
                if (ui_touch_vx > 4000) ui_touch_vx = 4000;
                if (ui_touch_vx < -4000) ui_touch_vx = -4000;
                if (ui_touch_vy > 4000) ui_touch_vy = 4000;
                if (ui_touch_vy < -4000) ui_touch_vy = -4000;
            } else {
                ui_touch_vx = 0;
                ui_touch_vy = 0;
            }
            if (!ui_touch_prev) {
                if (ui_aod) {
                    ui_aod = false;
                    ui_touch_ignore = true;
                    uni_display_v2_set_brightness(180);
                    ui_mark_all();
                    ESP_LOGI(UNI_UI_TAG, "AOD wake");
                } else {
                    ui_touch_ignore = false;
                }
                ui_touch_start_x = s.x;
                ui_touch_start_y = s.y;
                ui_touch_start_us = s.t_us;
                ui_edge_zone = (s.y < 46) ? UI_EDGE_TOP
                            : (s.y > UI_H - 46) ? UI_EDGE_BOTTOM
                            : (s.x < 36) ? UI_EDGE_LEFT
                            : (s.x > UI_W - 36) ? UI_EDGE_RIGHT
                            : UI_EDGE_NONE;
                ui_gesture_axis = 0;
                ui_gesture_dragging = false;
                ui_back_dx = 0;
                ui_back_active = false;
                ui_back_vertical = false;
                ui_back_dy = 0;
                ui_scroll_owned = false;
                ui_scroll_dragging = false;
                ui_scroll_anim = false;
            } else {
                const int tdx = s.x - ui_touch_start_x;
                const int tdy = s.y - ui_touch_start_y;
                if (!ui_gesture_dragging &&
                    (abs(tdx) > 10 || abs(tdy) > 10)) {
                    ui_gesture_dragging = true;
                    ui_gesture_axis = abs(tdx) > abs(tdy) ? 1 : 2;
                    if (!ui_touch_ignore && ui_screen == UI_SCREEN_WATCH &&
                        ui_gesture_axis == 2 &&
                        ((ui_watch_face == UI_WATCH_FACE_CLASSIC && tdy > 10) ||
                         (ui_watch_face == UI_WATCH_FACE_DIGITS && tdy < -10))) {
                        if (ui_face_start(ui_watch_face)) {
                            ui_face_dragging = true;
                            ui_face_offset = (ui_face_from == UI_WATCH_FACE_CLASSIC)
                                                 ? (float)tdy
                                                 : (float)(-tdy);
                            if (ui_face_offset < 0) ui_face_offset = 0;
                            if (ui_face_offset > UI_H) ui_face_offset = UI_H;
                        }
                    } else if (!ui_touch_ignore && ui_edge_zone == UI_EDGE_LEFT &&
                        ui_gesture_axis == 1 && tdx > 0 &&
                        ui_screen != UI_SCREEN_WATCH) {
                        ui_back_start(false);
                        ui_back_dx = tdx;
                    } else if (!ui_touch_ignore &&
                               ui_edge_zone == UI_EDGE_BOTTOM &&
                               ui_gesture_axis == 2 && tdy < 0 &&
                               ui_screen != UI_SCREEN_WATCH) {
                        ui_back_start(true);
                        ui_back_dy = -tdy;
                    } else if (ui_gesture_axis == 2 &&
                               (ui_screen == UI_SCREEN_LAUNCHER ||
                                (ui_screen == UI_SCREEN_APP && ui_app_index <= 1)) &&
                               ui_edge_zone != UI_EDGE_TOP &&
                               ui_edge_zone != UI_EDGE_BOTTOM) {
                        ui_scroll_owned = true;
                        ui_scroll_dragging = true;
                        ui_scroll_drag_start = ui_scroll_y;
                        ui_scroll_drag_y = ui_touch_start_y;
                    }
                }
                if (ui_face_dragging) {
                    const int tdy = s.y - ui_touch_start_y;
                    ui_face_offset = (ui_face_from == UI_WATCH_FACE_CLASSIC)
                                         ? (float)tdy
                                         : (float)(-tdy);
                    if (ui_face_offset < 0) ui_face_offset = 0;
                    if (ui_face_offset > UI_H) ui_face_offset = UI_H;
                } else if (ui_back_active) {
                    if (ui_back_vertical) {
                        const int tdyv = -(s.y - ui_touch_start_y);
                        ui_back_dy = tdyv < 0 ? 0 : (tdyv > UI_H ? UI_H : tdyv);
                    } else {
                        ui_back_dx = tdx < 0 ? 0 : (tdx > UI_W ? UI_W : tdx);
                    }
                }
                if (ui_scroll_owned) {
                    ui_scroll_drag_to(ui_scroll_drag_start -
                                      (float)(s.y - ui_scroll_drag_y));
                }
            }
            ui_touch_last_x = s.x;
            ui_touch_last_y = s.y;
            ui_touch_last_us = s.t_us;
            ui_touch_last_report_ms = now_ms;
            ui_last_motion_ms = now_ms;
            ui_last_interaction_ms = now_ms;
            ui_touch_active = true;
            if (abs(ui_touch_vx) > 700 || abs(ui_touch_vy) > 700) {
                ui_sticky_ahead_until_ms = ui_now_ms() + 350;
            }
            ui_touch_prev = true;
        } else {
            if (ui_touch_prev) {
                const uint32_t now_ms = s.t_us / 1000;
                ui_touch_active = false;
                ui_last_motion_ms = now_ms;
                if (ui_touch_ignore) {
                    ui_touch_ignore = false;
                } else {
                    const int dx = s.x - ui_touch_start_x;
                    const int dy = s.y - ui_touch_start_y;
                    const uint32_t dt = (s.t_us - ui_touch_start_us) / 1000;
                    if (abs(ui_touch_vx) > 700 || abs(ui_touch_vy) > 700) {
                        ui_sticky_ahead_until_ms = ui_now_ms() + 250;
                    }
                    const bool was_face = ui_face_dragging;
                    const bool was_scroll = ui_scroll_owned;
                    const bool was_back = ui_back_active;
                    if (was_face) {
                        ui_face_dragging = false;
                        bool to_digits;
                        if (ui_face_from == UI_WATCH_FACE_CLASSIC) {
                            to_digits = ui_face_offset > UI_H / 3 ||
                                        ui_touch_vy > 600;
                        } else {
                            to_digits = !(ui_face_offset > UI_H / 3 ||
                                          ui_touch_vy < -600);
                        }
                        ui_face_to = to_digits ? UI_WATCH_FACE_DIGITS
                                               : UI_WATCH_FACE_CLASSIC;
                        ui_face_settle = (ui_face_to == ui_face_from) ? 0.0f
                                                                     : (float)UI_H;
                        ui_face_anim = true;
                        ui_face_last_us = ui_now_us();
                    } else if (was_scroll) {
                        ui_scroll_owned = false;
                        ui_scroll_dragging = false;
                        float v = -(float)ui_touch_vy;
                        if (v > 3000.0f) v = 3000.0f;
                        if (v < -3000.0f) v = -3000.0f;
                        ui_scroll_v = v;
                        ui_scroll_anim = true;
                        ui_scroll_last_us = ui_now_us();
                        ui_mark_all();
                    } else if (was_back) {
                        const bool was_vertical = ui_back_vertical;
                        ui_back_active = false;
                        ui_back_dx = 0;
                        if (was_vertical) {
                            if (ui_back_dy > UI_H / 3 || ui_touch_vy < -600) {
                                ui_set_screen(UI_SCREEN_WATCH, 0);
                            } else {
                                ui_mark_all();
                            }
                            ui_back_dy = 0;
                            ui_back_vertical = false;
                        } else if (dx > UI_W / 3 || ui_touch_vx > 600) {
                            ui_go_back();
                        } else {
                            ui_mark_all();
                        }
                    } else if (ui_gesture_dragging) {
                        if (ui_gesture_axis == 1 && ui_edge_zone == UI_EDGE_LEFT &&
                            dx > 36) {
                            ui_go_back();
                        } else if (ui_gesture_axis == 2 &&
                                   ui_edge_zone == UI_EDGE_BOTTOM && dy < -60) {
                            ui_set_screen(UI_SCREEN_WATCH, 0);
                        } else if (ui_gesture_axis == 2 &&
                                   ui_edge_zone == UI_EDGE_TOP && dy > 60) {
                            ui_set_screen(UI_SCREEN_WATCH, 0);
                        } else if (ui_gesture_axis == 2 &&
                                   ui_screen == UI_SCREEN_WATCH && dy < -60) {
                            ui_set_screen(UI_SCREEN_LAUNCHER, 0);
                        }
                    } else if (dt < 400 && abs(dx) < 10 && abs(dy) < 10) {
                        ui_handle_tap(s.x, s.y);
                    }
                }
                ui_scroll_owned = false;
                ui_scroll_dragging = false;
                ui_gesture_dragging = false;
                ui_gesture_axis = 0;
                ui_edge_zone = UI_EDGE_NONE;
            }
            ui_touch_prev = false;
        }
    }
}
int uni_ui_touch_history(uni_touch_sample_t *out, int max)
{
    if (!out || max <= 0) {
        return 0;
    }
    portENTER_CRITICAL(&ui_touch_mux);
    int n = ui_touch_hist_count < max ? ui_touch_hist_count : max;
    for (int i = 0; i < n; i++) {
        out[i] = ui_touch_q[(ui_touch_q_head - 1 - i + UI_TOUCH_Q) % UI_TOUCH_Q];
    }
    portEXIT_CRITICAL(&ui_touch_mux);
    return n;
}

bool uni_ui_touch_at(uint32_t t_us, int *x, int *y, bool *down)
{
    uni_touch_sample_t h[UI_TOUCH_Q];
    const int n = uni_ui_touch_history(h, UI_TOUCH_Q);
    if (n == 0) {
        return false;
    }
    if ((int32_t)(t_us - h[0].t_us) >= 0) {
        if (x) *x = h[0].x;
        if (y) *y = h[0].y;
        if (down) *down = h[0].down;
        return true;
    }
    for (int i = 1; i < n; i++) {
        if ((int32_t)(t_us - h[i].t_us) >= 0) {
            const uint32_t span = h[i - 1].t_us - h[i].t_us;
            if (span == 0) {
                if (x) *x = h[i - 1].x;
                if (y) *y = h[i - 1].y;
            } else {
                const int32_t frac = (int32_t)(t_us - h[i].t_us);
                if (x) *x = h[i].x + (int)((int64_t)(h[i - 1].x - h[i].x) * frac / (int)span);
                if (y) *y = h[i].y + (int)((int64_t)(h[i - 1].y - h[i].y) * frac / (int)span);
            }
            if (down) *down = h[i].down;
            return true;
        }
    }
    return false;
}
/* ---------------- screen drawing ---------------- */

static void ui_draw_status_bar(ui_canvas_t *c)
{
    (void)c;
}
static void ui_cache_update_top(uint16_t *canvas)
{
    if (canvas == ui_cache[0]) {
        memset(canvas, 0, (size_t)UI_W * UI_STATUS_H * 2);
        ui_canvas_t top = {canvas, 0, 0, UI_W - 1, 0, UI_STATUS_H - 1, UI_W};
        ui_draw_status_bar(&top);
        return;
    }
    memset(canvas, 0, (size_t)UI_W * 40 * 2);
    ui_canvas_t top = {canvas, 0, 0, UI_W - 1, 0, 39, UI_W};
    ui_draw_status_bar(&top);
}

static const char *const UI_MONTHS_RU[12] = {
    "Января", "Февраля", "Марта", "Апреля", "Мая", "Июня",
    "Июля", "Августа", "Сентября", "Октября", "Ноября", "Декабря",
};

static const uint8_t UI_SEGMENT_MASK[10] = {
    0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F,
};

static int ui_days_in_month(int year, int month)
{
    static const int dim[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) {
        return 31;
    }
    int days = dim[month - 1];
    if (month == 2 && ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0)) {
        days = 29;
    }
    return days;
}

static int ui_first_weekday(int year, int month)
{
    struct tm tm = {};
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = 1;
    mktime(&tm);
    return tm.tm_wday;
}

static void ui_watch_digits_layout(void)
{
    ui_watch_item_count = 0;
    unitem_rect(ui_watch_items, &ui_watch_item_count, 0, 0, UI_W, UI_H, UI_COL_BG);
    unitem_image(ui_watch_items, &ui_watch_item_count, 0, 0, UI_W, UI_H,
                 watch_digits_face_bin_start, UI_W * 2, 1);

    struct tm now = {};
    const time_t t = time(NULL);
    localtime_r(&t, &now);

    const int digits[6] = {
        now.tm_hour / 10, now.tm_hour % 10,
        now.tm_min / 10, now.tm_min % 10,
        now.tm_sec / 10, now.tm_sec % 10,
    };

    const int CELL_W = 42;
    const int CELL_H = 74;
    const int GAP = 4;
    const int COLON_W = 8;
    const int TOTAL_W = 6 * CELL_W + 2 * COLON_W + 7 * GAP;
    const int START_X = (UI_W - TOTAL_W) / 2;
    const int START_Y = 35;
    const int SEG_A_W = 32, SEG_A_H = 11;
    const int SEG_B_W = 11, SEG_B_H = 26;
    const int SEG_C_W = 11, SEG_C_H = 26;
    const int SEG_D_W = 32, SEG_D_H = 11;
    const int SEG_E_W = 11, SEG_E_H = 26;
    const int SEG_F_W = 11, SEG_F_H = 27;
    const int SEG_G_W = 31, SEG_G_H = 11;
    const int HORIZ_X = (CELL_W - SEG_A_W) / 2;
    const int OVERLAP = 3;
    const int MID_GAP_TOP = -3;
    const int MID_GAP_BOT = -3;
    const int seg_x[7] = {
        HORIZ_X, CELL_W - SEG_B_W, CELL_W - SEG_C_W, HORIZ_X,
        0, 0, (CELL_W - SEG_G_W) / 2,
    };
    int seg_y[7] = {
        0, SEG_A_H - OVERLAP, 0, 0, 0, SEG_A_H - OVERLAP,
        SEG_A_H - OVERLAP + SEG_F_H + MID_GAP_TOP,
    };
    seg_y[4] = seg_y[6] + SEG_G_H + MID_GAP_BOT;
    seg_y[2] = seg_y[4];
    seg_y[3] = seg_y[4] + SEG_E_H - OVERLAP;

    const int seg_w[7] = {SEG_A_W, SEG_B_W, SEG_C_W, SEG_D_W, SEG_E_W, SEG_F_W, SEG_G_W};
    const int seg_h[7] = {SEG_A_H, SEG_B_H, SEG_C_H, SEG_D_H, SEG_E_H, SEG_F_H, SEG_G_H};
    const uint16_t inactive = ui_rgb565be(64, 64, 64);

    static const uint8_t *const seg_mask_active[7] = {
        seg_a_seg_active, seg_b_seg_active, seg_c_seg_active, seg_d_seg_active,
        seg_e_seg_active, seg_f_seg_active, seg_g_seg_active,
    };
    static const uint8_t *const seg_mask_inactive[7] = {
        seg_a_seg_inactive, seg_b_seg_inactive, seg_c_seg_inactive, seg_d_seg_inactive,
        seg_e_seg_inactive, seg_f_seg_inactive, seg_g_seg_inactive,
    };

    for (int i = 0; i < 6; i++) {
        const int cell_x = START_X + i * CELL_W + (i / 2) * (COLON_W + GAP) + i * GAP;
        for (int seg = 0; seg < 7; seg++) {
            const bool active = (UI_SEGMENT_MASK[digits[i]] >> seg) & 1;
            unitem_mask(ui_watch_items, &ui_watch_item_count,
                        cell_x + seg_x[seg], START_Y + seg_y[seg],
                        seg_w[seg], seg_h[seg],
                        active ? seg_mask_active[seg] : seg_mask_inactive[seg],
                        active ? UI_COL_FG : inactive);
        }
    }

    for (int c = 0; c < 2; c++) {
        const int left_end = START_X + (1 + 2 * c) * CELL_W +
                             ((1 + 2 * c) / 2) * (COLON_W + GAP) + (1 + 2 * c) * GAP;
        const int right_start = START_X + (2 + 2 * c) * CELL_W +
                                ((2 + 2 * c) / 2) * (COLON_W + GAP) + (2 + 2 * c) * GAP;
        const int x = (left_end + right_start - 6) / 2 + 22;
        const int top_y = START_Y + CELL_H / 3 - 3;
        const int bot_y = START_Y + 2 * CELL_H / 3 - 3;
        unitem_mask(ui_watch_items, &ui_watch_item_count,
                    x, top_y, 6, 6, seg_colon_dot, UI_COL_FG);
        unitem_mask(ui_watch_items, &ui_watch_item_count,
                    x, bot_y, 6, 6, seg_colon_dot, UI_COL_FG);
    }

    static char date_text[40];
    snprintf(date_text, sizeof(date_text), "%s %d", UI_MONTHS_RU[now.tm_mon], now.tm_year + 1900);
    const int date_w = ui_font_text_width(&uni_font_cyr24, date_text);
    unitem_font(ui_watch_items, &ui_watch_item_count, &uni_font_cyr24,
                (UI_W - date_w) / 2, 124, UI_COL_FG, date_text);

    static char day_text[42][16];
    static char battery_text[16];
    const int year = now.tm_year + 1900;
    const int month = now.tm_mon + 1;
    const int dim = ui_days_in_month(year, month);
    const int start_wd = ui_first_weekday(year, month);
    const int GRID_W = 370;
    const int GRID_H = 271;
    const int CAL_CELL_W = GRID_W / 8;
    const int CAL_CELL_H = GRID_H / 7;
    const int CAL_X = (UI_W - GRID_W) / 2 + 12;
    const int CAL_Y = 195;

    int current = 1;
    for (int row = 0; row < 6; row++) {
        for (int col = 0; col < 7; col++) {
            const int idx = row * 7 + col;
            const int day = (idx >= start_wd && current <= dim) ? current++ : -1;
            if (day < 0) {
                continue;
            }
            snprintf(day_text[idx], sizeof(day_text[idx]), "%2d", day);
            const int tw = ui_font_text_width(&uni_font_cyr24, day_text[idx]);
            const int x = CAL_X + col * CAL_CELL_W + 12 + (CAL_CELL_W - 4 - tw) / 2;
            const int y = CAL_Y + row * (CAL_CELL_H - 5) + 1;
            if (day == now.tm_mday) {
                unitem_rrect(ui_watch_items, &ui_watch_item_count,
                             x - 4, y - 2, tw + 8, 33, 12, ui_rgb565be(33, 150, 243));
            }
            uint16_t color = UI_COL_FG;
            if (col == 0) {
                color = ui_rgb565be(244, 67, 54);
            } else if (col == 6) {
                color = ui_rgb565be(255, 235, 59);
            }
            unitem_font(ui_watch_items, &ui_watch_item_count, &uni_font_cyr24,
                        x, y, color, day_text[idx]);
        }
    }

    const int bx = 180;
    const int by = 412;
    unitem_rrect(ui_watch_items, &ui_watch_item_count, bx, by, 50, 31, 2, UI_COL_FG);
    unitem_rrect(ui_watch_items, &ui_watch_item_count, bx + 3, by + 3, 44, 25, 1, UI_COL_BG);
    const int pct = ui_battery_pct < 0 ? 0 : (ui_battery_pct > 100 ? 100 : ui_battery_pct);
    if (pct > 0) {
        uint16_t bcol = pct > 50 ? ui_rgb565be(0, 255, 0)
                       : pct > 30 ? ui_rgb565be(255, 165, 0)
                                  : ui_rgb565be(255, 0, 0);
        unitem_rect(ui_watch_items, &ui_watch_item_count,
                    bx + 5, by + 5, (40 * pct) / 100, 21, bcol);
    }
    if (ui_battery_pct < 0) {
        snprintf(battery_text, sizeof(battery_text), "--%%");
    } else {
        snprintf(battery_text, sizeof(battery_text), "%d%%", ui_battery_pct);
    }
    const int bw = ui_font_text_width(&uni_font_cyr24, battery_text);
    unitem_font(ui_watch_items, &ui_watch_item_count, &uni_font_cyr24,
                bx + (50 - bw) / 2, by + 35, UI_COL_FG, battery_text);
}

static void ui_watch_layout(void)
{
    if (ui_watch_face == UI_WATCH_FACE_DIGITS) {
        ui_watch_digits_layout();
        return;
    }
    ui_watch_item_count = 0;
    unitem_rect(ui_watch_items, &ui_watch_item_count, 0, 0, UI_W, UI_H, UI_COL_BG);

    const int tw = ui_text_width(ui_time_str, 10);
    unitem_text(ui_watch_items, &ui_watch_item_count,
                (UI_W - tw) / 2, 150, 10, UI_COL_FG, ui_time_str);

    const int dw = ui_text_width(ui_date_str, 3);
    unitem_text(ui_watch_items, &ui_watch_item_count,
                (UI_W - dw) / 2, 260, 3, UI_COL_DIM, ui_date_str);

    const int sw = ui_text_width(ui_sec_str, 4);
    unitem_text(ui_watch_items, &ui_watch_item_count,
                (UI_W - sw) / 2, 320, 4, ui_accent, ui_sec_str);

    unitem_rect(ui_watch_items, &ui_watch_item_count,
                20, 464, UI_W - 40, 2, UI_COL_DIM);
    unitem_circle(ui_watch_items, &ui_watch_item_count,
                  ui_dot_x, 465, 7, ui_accent);
}

static void ui_draw_watch(ui_canvas_t *c)
{
    unitem_draw_all(ui_watch_items, ui_watch_item_count, c);
    ui_draw_status_bar(c);
}

static void ui_watch_mark_dynamic(void)
{
    ui_mark_damage(0, 0, UI_W - 1, 39);
    ui_mark_damage(0, 140, UI_W - 1, 230);
    ui_mark_damage(0, 250, UI_W - 1, 295);
    ui_mark_damage(0, 310, UI_W - 1, 360);
    ui_mark_damage(0, 455, UI_W - 1, 480);
}

static void ui_tile_rect(int i, int *x, int *y, int *w, int *h)
{
    const int col = i % 2;
    const int row = i / 2;
    *w = 180;
    *h = 92;
    *x = 20 + col * 195;
    *y = UI_LAUNCH_TOP + row * UI_LAUNCH_ROW_H - (int)(ui_scroll_y + 0.5f);
}

static void ui_launcher_layout(void)
{
    ui_launcher_item_count = 0;
    unitem_rect(ui_launcher_items, &ui_launcher_item_count,
                0, 0, UI_W, UI_H, UI_COL_BG);

    for (int i = 0; i < UI_APP_COUNT; i++) {
        int x, y, w, h;
        ui_tile_rect(i, &x, &y, &w, &h);
        unitem_rect(ui_launcher_items, &ui_launcher_item_count,
                    x, y, w, h, UI_COL_BAR);
        unitem_rect(ui_launcher_items, &ui_launcher_item_count,
                    x, y, w, 3, UI_APP_COLORS[i]);
        unitem_circle(ui_launcher_items, &ui_launcher_item_count,
                      x + 32, y + h / 2, 18, UI_APP_COLORS[i]);
        unitem_text(ui_launcher_items, &ui_launcher_item_count,
                    x + 64, y + 18, 3, UI_COL_FG, UI_APP_LABELS[i]);
        unitem_text(ui_launcher_items, &ui_launcher_item_count,
                    x + 64, y + 56, 2, UI_COL_DIM, "OPEN");
    }
}

static void ui_draw_launcher(ui_canvas_t *c)
{
    ui_canvas_t body = *c;
    if (body.y0 < UI_LAUNCH_TOP) {
        body.y0 = UI_LAUNCH_TOP;
    }

    unitem_draw(&ui_launcher_items[0], c);
    for (int i = 1; i < ui_launcher_item_count; i++) {
        unitem_draw(&ui_launcher_items[i], &body);
    }
    ui_draw_status_bar(c);
}

static void ui_scroll_layout(void);
static void ui_pong_layout(void);

static void ui_layout_current(void)
{
    const unitem *items = NULL;
    int count = 0;

    if (ui_screen == UI_SCREEN_LAUNCHER) {
        ui_launcher_layout();
        items = ui_launcher_items;
        count = ui_launcher_item_count;
    } else if (ui_screen == UI_SCREEN_WATCH) {
        ui_watch_layout();
        items = ui_watch_items;
        count = ui_watch_item_count;
    } else if (ui_screen == UI_SCREEN_APP && ui_app_index == 0) {
        ui_scroll_layout();
        items = ui_scroll_items;
        count = ui_scroll_item_count;
    } else if (ui_screen == UI_SCREEN_APP && ui_app_index == 1) {
        ui_pong_layout();
        items = ui_pong_items;
        count = ui_pong_item_count;
    }

    ui_item_diff(items, count);
}

static void ui_scroll_layout(void)
{
    ui_scroll_item_count = 0;
    unitem_rect(ui_scroll_items, &ui_scroll_item_count,
                0, 0, UI_W, UI_H, UI_COL_BG);

    const int scroll = (int)(ui_scroll_y + 0.5f);
    for (int i = 0; i < UI_SCROLL_ROWS; i++) {
        const int y = UI_SCROLL_TOP + i * UI_SCROLL_ROW_H - scroll;
        const int x = 16;
        const int w = UI_W - 44;
        const int h = UI_SCROLL_ROW_H - 8;
        const uint16_t col = UI_APP_COLORS[i % UI_APP_COUNT];
        unitem_rect(ui_scroll_items, &ui_scroll_item_count,
                    x, y + 4, w, h, UI_COL_BAR);
        unitem_rect(ui_scroll_items, &ui_scroll_item_count,
                    x, y + 4, 5, h, col);
        snprintf(ui_scroll_row_text[i], sizeof(ui_scroll_row_text[i]), "ROW %02d", i + 1);
        unitem_text(ui_scroll_items, &ui_scroll_item_count,
                    x + 18, y + 12, 3, UI_COL_FG, ui_scroll_row_text[i]);
        unitem_text(ui_scroll_items, &ui_scroll_item_count,
                    x + 18, y + 36, 2, UI_COL_DIM, "SWIPE / FLING");
    }

    const int max = (int)ui_scroll_max();
    if (max > 0) {
        const int track_x = UI_W - 10;
        const int track_y = UI_SCROLL_TOP;
        const int track_h = UI_H - UI_SCROLL_TOP - 4;
        const int thumb_h = track_h * (UI_H - UI_SCROLL_TOP) / UI_SCROLL_CONTENT_H;
        const int thumb_y = track_y + (track_h - thumb_h) * (int)(ui_scroll_y * 100.0f) / (max * 100);
        unitem_rect(ui_scroll_items, &ui_scroll_item_count,
                    track_x, track_y, 4, track_h, UI_COL_DIM);
        unitem_rect(ui_scroll_items, &ui_scroll_item_count,
                    track_x, thumb_y, 4, thumb_h < 12 ? 12 : thumb_h, UI_COL_CYAN);
    }
}

static void ui_draw_scroll(ui_canvas_t *c)
{
    ui_canvas_t body = *c;
    if (body.y0 < UI_SCROLL_TOP) {
        body.y0 = UI_SCROLL_TOP;
    }
    unitem_draw(&ui_scroll_items[0], c);
    for (int i = 1; i < ui_scroll_item_count; i++) {
        unitem_draw(&ui_scroll_items[i], &body);
    }
    ui_draw_status_bar(c);
}

static void ui_pong_layout(void)
{
    ui_pong_item_count = 0;
    unitem_rect(ui_pong_items, &ui_pong_item_count,
                0, 0, UI_W, UI_H, UI_COL_FG);

    const int scroll = (int)(ui_scroll_y + 0.5f);
    for (int i = 0; i < UI_PONG_ROWS; i++) {
        const int y = UI_PONG_TOP + i * UI_PONG_ROW_H - scroll;
        const int h = UI_PONG_ROW_H - 8;
        unitem_rect(ui_pong_items, &ui_pong_item_count,
                    20, y + 4, UI_W - 40, h, UI_COL_BAR);
        unitem_rect(ui_pong_items, &ui_pong_item_count,
                    20, y + 4, 5, h, UI_APP_COLORS[1]);
        snprintf(ui_pong_row_text[i], sizeof(ui_pong_row_text[i]), "PONG ROW %02d", i + 1);
        unitem_text(ui_pong_items, &ui_pong_item_count,
                    40, y + 16, 3, UI_COL_FG, ui_pong_row_text[i]);
        unitem_text(ui_pong_items, &ui_pong_item_count,
                    40, y + 40, 2, UI_COL_DIM, "SCROLL TEST");
    }

    const int max = (int)ui_scroll_max();
    if (max > 0) {
        const int track_x = UI_W - 6;
        const int track_y = UI_PONG_TOP;
        const int track_h = UI_H - UI_PONG_TOP - 4;
        const int thumb_h = track_h * (UI_H - UI_PONG_TOP) / UI_PONG_CONTENT_H;
        const int thumb_y = track_y + (track_h - thumb_h) * (int)(ui_scroll_y * 100.0f) / (max * 100);
        unitem_rect(ui_pong_items, &ui_pong_item_count,
                    track_x, track_y, 4, track_h, UI_COL_DIM);
        unitem_rect(ui_pong_items, &ui_pong_item_count,
                    track_x, thumb_y, 4, thumb_h < 12 ? 12 : thumb_h, UI_COL_CYAN);
    }
}

static void ui_draw_pong(ui_canvas_t *c)
{
    ui_canvas_t body = *c;
    if (body.y0 < UI_PONG_TOP) {
        body.y0 = UI_PONG_TOP;
    }
    unitem_draw(&ui_pong_items[0], c);
    for (int i = 1; i < ui_pong_item_count; i++) {
        unitem_draw(&ui_pong_items[i], &body);
    }
    ui_draw_status_bar(c);
}

static void ui_draw_app(ui_canvas_t *c)
{
    const int index = (ui_app_index >= 0 && ui_app_index < UI_APP_COUNT) ? ui_app_index : 0;
    if (index == 0) {
        ui_draw_scroll(c);
        return;
    }
    if (index == 1) {
        ui_draw_pong(c);
        return;
    }

    ui_fill_rect(c, 0, 0, UI_W, UI_H, UI_COL_BG);
    ui_draw_status_bar(c);

    const char *title = UI_APP_TITLES[index];
    const int tw = ui_text_width(title, 5);
    ui_draw_text(c, (UI_W - tw) / 2, 150, 5, UI_COL_FG, title);

    ui_fill_circle(c, UI_W / 2, 270, 50, UI_APP_COLORS[index]);

    const int bw = ui_text_width("TAP TO BACK", 3);
    ui_draw_text(c, (UI_W - bw) / 2, 380, 3, UI_COL_DIM, "TAP TO BACK");
}

static void ui_draw_current(ui_canvas_t *c)
{
    switch (ui_screen) {
    case UI_SCREEN_LAUNCHER:
        ui_draw_launcher(c);
        break;
    case UI_SCREEN_APP:
        ui_draw_app(c);
        break;
    case UI_SCREEN_WATCH:
    default:
        ui_draw_watch(c);
        break;
    }
}

static SemaphoreHandle_t ui_half_go;
static SemaphoreHandle_t ui_half_done;
static ui_canvas_t ui_half_canvas;

static void ui_helper_task(void *arg)
{
    (void)arg;
    for (;;) {
        xSemaphoreTake(ui_half_go, portMAX_DELAY);
        ui_draw_current(&ui_half_canvas);
        xSemaphoreGive(ui_half_done);
    }
}

static void ui_draw_split(uint16_t *buf, int buf_x0, int x0, int x1, int y0, int y1, int stride)
{
    ui_layout_current();
    const int width = x1 - x0 + 1;
    if (ui_half_go && width >= 160) {
        const int mid = x0 + width / 2;
        ui_canvas_t left = {buf, buf_x0, x0, mid - 1, y0, y1, stride};
        ui_half_canvas = (ui_canvas_t){buf, buf_x0, mid, x1, y0, y1, stride};
        xSemaphoreGive(ui_half_go);
        ui_draw_current(&left);
        xSemaphoreTake(ui_half_done, portMAX_DELAY);
    } else {
        ui_canvas_t all = {buf, buf_x0, x0, x1, y0, y1, stride};
        ui_draw_current(&all);
    }
}

static bool ui_face_start(int from_face)
{
    if (ui_screen != UI_SCREEN_WATCH || ui_face_active || ui_back_active ||
        !ui_back_snap || !ui_back_prev) {
        return false;
    }
    const int to_face = (from_face == UI_WATCH_FACE_CLASSIC)
                            ? UI_WATCH_FACE_DIGITS
                            : UI_WATCH_FACE_CLASSIC;
    const size_t bytes = (size_t)UI_W * UI_H * 2;
    const int saved_face = ui_watch_face;

    ui_watch_face = from_face;
    memset(ui_back_snap, 0, bytes);
    ui_draw_split(ui_back_snap, 0, 0, UI_W - 1, 0, UI_H - 1, UI_W);

    ui_watch_face = to_face;
    memset(ui_back_prev, 0, bytes);
    ui_draw_split(ui_back_prev, 0, 0, UI_W - 1, 0, UI_H - 1, UI_W);

    ui_watch_face = saved_face;
    ui_face_from = from_face;
    ui_face_to = to_face;
    ui_face_offset = 0.0f;
    ui_face_settle = 0.0f;
    ui_face_anim = false;
    ui_face_active = true;
    return true;
}

static void ui_face_step(void)
{
    if (!ui_face_active || !ui_face_anim) {
        return;
    }
    const uint32_t now = ui_now_us();
    const uint32_t dt_us = now - ui_face_last_us;
    ui_face_last_us = now;
    if (dt_us == 0) {
        return;
    }
    const float dt = (float)dt_us / 1000000.0f;
    const float speed = (float)UI_H / 0.18f;
    if (ui_face_offset < ui_face_settle) {
        ui_face_offset += speed * dt;
        if (ui_face_offset > ui_face_settle) {
            ui_face_offset = ui_face_settle;
        }
    } else if (ui_face_offset > ui_face_settle) {
        ui_face_offset -= speed * dt;
        if (ui_face_offset < ui_face_settle) {
            ui_face_offset = ui_face_settle;
        }
    }
    if (fabsf(ui_face_offset - ui_face_settle) < 0.5f) {
        ui_face_offset = ui_face_settle;
        ui_face_anim = false;
        ui_face_active = false;
        ui_watch_face = ui_face_to;
        ui_mark_all();
    }
}

static void ui_face_draw_frame(uint32_t plan_te, bool *te_ok)
{
    if (!ui_face_active || !ui_back_snap || !ui_back_prev) {
        return;
    }
    if (*te_ok && !uni_display_v2_wait_te(plan_te, 60)) {
        *te_ok = false;
    }
    const uint32_t period = uni_display_v2_te_period() ? uni_display_v2_te_period() : 16650;
    const uint32_t blank = uni_display_v2_te_blank();
    const uint32_t te_rise = uni_display_v2_te_rise();
    const float row_us = (float)(period - blank) / (float)UI_H;
    const uint32_t scan_start = te_rise + blank;
    const bool pace = *te_ok;
    const int split = (int)(ui_face_offset + 0.5f);
    const bool from_bottom = (ui_face_from == UI_WATCH_FACE_DIGITS);
    const int line_y = from_bottom ? (UI_H - split) : split;

    for (int b = 0; b < UI_NBANDS; b++) {
        const int y = b * UI_BAND;
        const int rows = (UI_H - y) < UI_BAND ? (UI_H - y) : UI_BAND;
        uint16_t *dst = uni_display_v2_buffer();
        for (int r = 0; r < rows; r++) {
            const int gy = y + r;
            const uint16_t *src;
            if (from_bottom) {
                src = (gy < line_y) ? ui_back_snap : ui_back_prev;
            } else {
                src = (gy < split) ? ui_back_prev : ui_back_snap;
            }
            uint16_t *d = dst + (size_t)r * UI_W;
            memcpy(d, src + (size_t)gy * UI_W, UI_W * 2);
            if (gy == line_y && line_y > 0 && line_y < UI_H) {
                for (int x = 0; x < UI_W; x++) {
                    d[x] = UI_COL_BLUE;
                }
            }
        }
        if (pace) {
            const uint32_t t = scan_start + (uint32_t)((float)(y + rows) * row_us) + 40u;
            ui_wait_until(t);
        }
        uni_display_v2_send(y, rows);
    }
    uni_display_v2_wait_idle();
}

static void ui_back_start(bool vertical)
{
    if (!ui_back_snap || ui_screen == UI_SCREEN_WATCH) {
        return;
    }

    const size_t bytes = (size_t)UI_W * UI_H * 2;
    const uint16_t *cur = NULL;
    if (ui_screen == UI_SCREEN_LAUNCHER && ui_scroll_y < 0.5f) {
        cur = ui_cache[0];
    } else if (ui_screen == UI_SCREEN_APP && ui_app_index >= 0 &&
               ui_app_index < UI_APP_COUNT) {
        cur = ui_cache[1 + ui_app_index];
    }
    if (cur) {
        memcpy(ui_back_snap, cur, bytes);
    } else {
        memset(ui_back_snap, 0, bytes);
        ui_draw_split(ui_back_snap, 0, 0, UI_W - 1, 0, UI_H - 1, UI_W);
    }

    if (ui_back_prev) {
        const int saved_screen = ui_screen;
        const int saved_app = ui_app_index;
        if (vertical) {
            ui_screen = UI_SCREEN_WATCH;
            ui_app_index = 0;
            memset(ui_back_prev, 0, bytes);
            ui_draw_split(ui_back_prev, 0, 0, UI_W - 1, 0, UI_H - 1, UI_W);
            ui_screen = saved_screen;
            ui_app_index = saved_app;
        } else if (saved_screen == UI_SCREEN_APP && ui_cache_ready[0]) {
            memcpy(ui_back_prev, ui_cache[0], bytes);
        } else {
            ui_screen = saved_screen == UI_SCREEN_APP ? UI_SCREEN_LAUNCHER
                                                      : UI_SCREEN_WATCH;
            ui_app_index = 0;
            memset(ui_back_prev, 0, bytes);
            ui_draw_split(ui_back_prev, 0, 0, UI_W - 1, 0, UI_H - 1, UI_W);
            ui_screen = saved_screen;
            ui_app_index = saved_app;
        }
    }
    ui_back_vertical = vertical;
    ui_back_dx = 0;
    ui_back_dy = 0;
    ui_back_active = true;
}
static void ui_handle_tap(int x, int y)
{
    if (ui_screen == UI_SCREEN_WATCH) {
        ui_set_screen(UI_SCREEN_LAUNCHER, 0);
        return;
    }
    if (ui_screen == UI_SCREEN_LAUNCHER) {
        for (int i = 0; i < UI_APP_COUNT; i++) {
            int tx, ty, tw, th;
            ui_tile_rect(i, &tx, &ty, &tw, &th);
            if (x >= tx && x < tx + tw && y >= ty && y < ty + th) {
                ui_set_screen(UI_SCREEN_APP, i);
                ESP_LOGI(UNI_UI_TAG, "open app %d", i);
                return;
            }
        }
        return;
    }
    if (ui_screen == UI_SCREEN_APP) {
        if (ui_app_index == 0) {
            return;
        }
        ui_set_screen(UI_SCREEN_LAUNCHER, 0);
    }
}

static void ui_go_back(void)
{
    if (ui_screen == UI_SCREEN_APP) {
        ui_set_screen(UI_SCREEN_LAUNCHER, 0);
    } else if (ui_screen == UI_SCREEN_LAUNCHER) {
        ui_set_screen(UI_SCREEN_WATCH, 0);
    }
}

/* ---------------- frame engine ---------------- */

typedef struct {
    uint32_t frames;
    uint32_t missed;
    uint32_t late;
    uint32_t bands;
    uint32_t pixels;
    uint32_t sum_us;
    uint32_t max_us;
    uint32_t last_ms;
} ui_stats_t;

static void ui_log_stats(ui_stats_t *st, uint32_t elapsed_ms)
{
    if (st->frames == 0) {
        ESP_LOGI(UNI_UI_TAG, "idle, aod=%d, touch=%s", ui_aod ? 1 : 0, ui_touch_ok ? "ready" : "off");
        st->last_ms = ui_now_ms();
        return;
    }
    const uint32_t fps10 = elapsed_ms ? (st->frames * 10000u / elapsed_ms) : 0;
    const uint32_t avg = st->frames ? (st->sum_us / st->frames) : 0;
    const uint32_t px = st->frames ? (st->pixels / st->frames) : 0;
    ESP_LOGI(UNI_UI_TAG,
             "%lu.%lu fps, frame avg %lu us, max %lu us, missed %lu, late %lu, bands %lu, px %lu, free %d",
             (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10), (unsigned long)avg,
             (unsigned long)st->max_us, (unsigned long)st->missed, (unsigned long)st->late,
             (unsigned long)st->bands, (unsigned long)px, uni_display_v2_free_buffers());
    st->frames = 0;
    st->missed = 0;
    st->late = 0;
    st->bands = 0;
    st->pixels = 0;
    st->sum_us = 0;
    st->max_us = 0;
    st->last_ms = ui_now_ms();
}

#if CONFIG_UNI_FRAME_BENCH
static uint32_t ui_bench_next_ms;
static int ui_bench_state;
static int ui_bench_app;
static bool ui_bench_done;

static void ui_bench_step(void)
{
    if (ui_bench_done) {
        return;
    }
    const uint32_t now = ui_now_ms();
    if ((int32_t)(now - ui_bench_next_ms) < 0) {
        return;
    }

    switch (ui_bench_state) {
    case 0:
        ESP_LOGW(UNI_UI_TAG, "BENCH watch idle");
        ui_bench_next_ms = now + 2000;
        ui_bench_state = 1;
        break;
    case 1:
        ESP_LOGW(UNI_UI_TAG, "BENCH watch->apps");
        ui_handle_tap(UI_W / 2, UI_H / 2);
        ui_bench_next_ms = now + 900;
        ui_bench_state = 2;
        break;
    case 2: {
        int x, y, w, h;
        ui_tile_rect(ui_bench_app, &x, &y, &w, &h);
        ESP_LOGW(UNI_UI_TAG, "BENCH open app %d", ui_bench_app);
        ui_handle_tap(x + w / 2, y + h / 2);
        ui_bench_next_ms = now + 900;
        ui_bench_state = 3;
        break;
    }
    case 3:
        ESP_LOGW(UNI_UI_TAG, "BENCH app->apps");
        ui_go_back();
        ui_bench_next_ms = now + 700;
        ui_bench_state = 4;
        break;
    case 4:
        ESP_LOGW(UNI_UI_TAG, "BENCH apps->watch");
        ui_go_back();
        ui_bench_app++;
        if (ui_bench_app < UI_APP_COUNT) {
            ui_bench_next_ms = now + 500;
            ui_bench_state = 1;
        } else {
            ui_bench_next_ms = now + 1500;
            ui_bench_state = 5;
        }
        break;
    case 5:
        ESP_LOGW(UNI_UI_TAG, "BENCH AOD force");
        ui_last_interaction_ms = now - 11000;
        ui_bench_next_ms = now + 1000;
        ui_bench_state = 6;
        break;
    case 6:
        ESP_LOGW(UNI_UI_TAG, "BENCH AOD wake");
        ui_aod = false;
        ui_last_interaction_ms = now;
        uni_display_v2_set_brightness(180);
        ui_mark_all();
        ui_bench_next_ms = now + 1500;
        ui_bench_state = 7;
        break;
    default:
        ESP_LOGW(UNI_UI_TAG, "BENCH done");
        ui_bench_done = true;
        break;
    }
}
#endif

static void ui_frame_task(void *arg)
{
    (void)arg;
    uint32_t plan_te = uni_display_v2_te_count() + 1;
    bool te_ok = true;
    ui_stats_t st = {};
    st.last_ms = ui_now_ms();
    for (;;) {
        ui_update_time();
        ui_touch_poll();
        if (ui_battery_update(false)) {
            for (int i = 0; i < UI_CACHE_COUNT; i++) {
                if (ui_cache_ready[i]) {
                    ui_cache_update_top(ui_cache[i]);
                }
            }
            ui_mark_damage(0, 0, UI_W - 1, 39);
        }
#if CONFIG_UNI_FRAME_BENCH
        ui_bench_step();
#endif
        if (ui_screen == UI_SCREEN_LAUNCHER ||
            (ui_screen == UI_SCREEN_APP && ui_app_index <= 1)) {
            ui_scroll_tick();
        }

        ui_layout_current();
        if (ui_screen == UI_SCREEN_WATCH &&
            ui_watch_face == UI_WATCH_FACE_DIGITS && !ui_face_active) {
            ui_mark_all();
        }

        if (ui_face_active) {
            ui_face_step();
            if (ui_face_active) {
                ui_face_draw_frame(plan_te, &te_ok);
                plan_te = uni_display_v2_te_count() + 1;
                continue;
            }
        }

        if (ui_back_active && ui_back_snap) {
            if (te_ok && !uni_display_v2_wait_te(plan_te, 60)) {
                te_ok = false;
            }
            const uint32_t period = uni_display_v2_te_period() ? uni_display_v2_te_period() : 16650;
            const uint32_t blank = uni_display_v2_te_blank();
            const uint32_t te_rise = uni_display_v2_te_rise();
            const float row_us = (float)(period - blank) / (float)UI_H;
            const uint32_t scan_start = te_rise + blank;
            const bool vertical = ui_back_vertical;
            const int dx = ui_back_dx < 0 ? 0
                         : (ui_back_dx > UI_W ? UI_W : ui_back_dx);
            const int dy = ui_back_dy < 0 ? 0
                         : (ui_back_dy > UI_H ? UI_H : ui_back_dy);
            const int sheet_top = UI_H - dy;
            for (int b = 0; b < UI_NBANDS; b++) {
                const int y = b * UI_BAND;
                const int rows = (UI_H - y) < UI_BAND ? (UI_H - y) : UI_BAND;
                uint16_t *dst = uni_display_v2_buffer();
                for (int r = 0; r < rows; r++) {
                    uint16_t *d = dst + (size_t)r * UI_W;
                    const int gy = y + r;
                    const uint16_t *src = ui_back_snap + (size_t)gy * UI_W;
                    if (vertical) {
                        if (gy < sheet_top || !ui_back_prev) {
                            memcpy(d, src, (size_t)UI_W * 2);
                        } else {
                            const uint16_t *wat = ui_back_prev +
                                                  (size_t)(gy - sheet_top) * UI_W;
                            memcpy(d, wat, (size_t)UI_W * 2);
                        }
                        if (gy == sheet_top && sheet_top >= 0 &&
                            sheet_top < UI_H) {
                            for (int x = 0; x < UI_W; x++) {
                                d[x] = UI_COL_CYAN;
                            }
                        }
                    } else {
                        const uint16_t *prev = ui_back_prev
                                                   ? ui_back_prev + (size_t)gy * UI_W
                                                   : NULL;
                        for (int x = 0; x < dx; x++) {
                            d[x] = prev ? prev[x] : UI_COL_BAR;
                        }
                        for (int x = 0; x < UI_W - dx; x++) {
                            d[x + dx] = src[x];
                        }
                        if (dx > 0 && dx < UI_W) {
                            d[dx - 1] = UI_COL_CYAN;
                        }
                    }
                }
                if (te_ok) {
                    const uint32_t t = scan_start +
                                       (uint32_t)((float)(y + rows) * row_us) + 40u;
                    ui_wait_until(t);
                }
                uni_display_v2_send(y, rows);
            }
            uni_display_v2_wait_idle();
            plan_te = uni_display_v2_te_count() + 1;
            continue;
        }

        if (ui_full_redraw && ui_full_canvas) {
            const uint32_t t0 = ui_now_us();
            const uint16_t *src = ui_full_source;
            if (!src) {
                memset(ui_full_canvas, 0, (size_t)UI_W * UI_H * 2);
                ui_draw_split(ui_full_canvas, 0, 0, UI_W - 1, 0, UI_H - 1, UI_W);
                src = ui_full_canvas;
            }
            const bool watch_bg = (src == ui_watch_bg);
            const uint32_t render_us = ui_now_us() - t0;
            ui_full_source = NULL;
            ui_full_redraw = false;
            ui_clear_damage();

            const uint32_t period = uni_display_v2_te_period() ? uni_display_v2_te_period() : 16650;
            const uint32_t blank = uni_display_v2_te_blank();
            const uint32_t te_rise = uni_display_v2_te_rise();
            const float row_us = (float)(period - blank) / (float)UI_H;
            const uint32_t scan_start = te_rise + blank;
            const bool pace = te_ok && !watch_bg;
            const uint32_t send_start = ui_now_us();

            for (int b = 0; b < UI_NBANDS; b++) {
                const int y = b * UI_BAND;
                const int rows = (UI_H - y) < UI_SEND_ROWS ? (UI_H - y) : UI_SEND_ROWS;
                uint16_t *dst = uni_display_v2_buffer();
                memcpy(dst, src + (size_t)y * UI_W, (size_t)rows * UI_W * 2);
                if (pace) {
                    const uint32_t t = scan_start + (uint32_t)((float)(y + rows) * row_us) + 40u;
                    ui_wait_until(t);
                }
                uni_display_v2_send(y, rows);
            }
            uni_display_v2_wait_idle();
            if (watch_bg) {
                ui_watch_mark_dynamic();
            }
            const uint32_t send_us = ui_now_us() - send_start;

            const uint32_t frame_us = ui_now_us() - t0;
            ESP_LOGI(UNI_UI_TAG, "full: render %lu us, send %lu us, total %lu us, %s",
                     (unsigned long)render_us, (unsigned long)send_us,
                     (unsigned long)frame_us, src == ui_full_canvas ? "draw" : "cache");
            st.frames++;
            st.bands += UI_NBANDS;
            st.pixels += (uint32_t)UI_W * UI_H;
            st.sum_us += frame_us;
            if (frame_us > st.max_us) {
                st.max_us = frame_us;
            }
            if ((int32_t)(ui_now_ms() - st.last_ms) >= 2000) {
                ui_log_stats(&st, ui_now_ms() - st.last_ms);
            }
            plan_te = uni_display_v2_te_count() + 1;
            continue;
        }

        if (ui_screen == UI_SCREEN_WATCH && !ui_aod &&
            (int32_t)(ui_now_ms() - ui_last_interaction_ms) >= 10000) {
            ui_aod = true;
            uni_display_v2_set_brightness(60);
            ESP_LOGI(UNI_UI_TAG, "idle: AOD dim");
        }
        const bool watch_anim = (ui_screen == UI_SCREEN_WATCH && !ui_aod);

        if (!ui_any_dirty() && !watch_anim) {
            vTaskDelay(pdMS_TO_TICKS(10));
            plan_te = uni_display_v2_te_count() + 1;
            if ((int32_t)(ui_now_ms() - st.last_ms) >= 10000) {
                ui_log_stats(&st, ui_now_ms() - st.last_ms);
            }
            continue;
        }

        if (te_ok) {
            if (!uni_display_v2_wait_te(plan_te, 60)) {
                ESP_LOGW(UNI_UI_TAG, "TE timeout, timer pacing");
                te_ok = false;
            }
        } else {
            vTaskDelay(pdMS_TO_TICKS(16));
        }

        const uint32_t te = uni_display_v2_te_count();
        if (te_ok && (int32_t)(te - plan_te) > 0) {
            st.missed += te - plan_te;
        }
        if (te_ok && te != plan_te) {
            st.late++;
        }

        const uint32_t period = uni_display_v2_te_period() ? uni_display_v2_te_period() : 16650;
        const uint32_t blank = uni_display_v2_te_blank();
        const uint32_t te_rise = uni_display_v2_te_rise();

        if (watch_anim) {
            const uint32_t show_us = te_rise + period; /* behind: shown on the next pass */
            int32_t dt = (int32_t)(show_us - ui_last_show_us);
            if (dt <= 0 || dt > 100000) {
                dt = (int32_t)period;
            }
            ui_last_show_us = show_us;
            ui_anim_us += (uint32_t)dt;

            const int travel = UI_W - 44;
            const uint32_t p = (ui_anim_us * 180u / 1000000u) % (uint32_t)(2 * travel);
            const int x = (p < (uint32_t)travel) ? (int)p : (2 * travel - (int)p);
            const int new_x = 22 + x;
            const int old_x = ui_dot_x;
            ui_dot_x = new_x;
            const int mx0 = (old_x < new_x ? old_x : new_x) - 10;
            const int mx1 = (old_x > new_x ? old_x : new_x) + 10;
            ui_mark_damage(mx0, 457, mx1, 473);
        }

        int16_t x0s[UI_NBANDS];
        int16_t x1s[UI_NBANDS];
        memcpy(x0s, ui_dmg_x0, sizeof(x0s));
        memcpy(x1s, ui_dmg_x1, sizeof(x1s));
        ui_clear_damage();

        const uint32_t t0 = ui_now_us();
        const float row_us = (float)(period - blank) / (float)UI_H;
        const uint32_t scan_start = te_rise + blank;
        const bool sticky_ahead =
            ui_touch_active ||
            (int32_t)(ui_sticky_ahead_until_ms - ui_now_ms()) > 0 ||
            (int32_t)(ui_now_ms() - ui_last_motion_ms) < 200;
        const bool behind = te_ok && (!sticky_ahead || watch_anim);
        uint32_t bands = 0;
        uint32_t pixels = 0;

        for (int b = 0; b < UI_NBANDS; b++) {
            const int x0 = x0s[b];
            const int x1 = x1s[b];
            if (x0 > x1) {
                continue;
            }
            const int w = x1 - x0 + 1;
            const int y = b * UI_BAND;
            const int rows = (UI_H - y) < UI_SEND_ROWS ? (UI_H - y) : UI_SEND_ROWS;
            uint16_t *buf = uni_display_v2_buffer();
            memset(buf, 0, (size_t)w * rows * 2);
            ui_draw_split(buf, x0, x0, x1, y, y + rows - 1, w);
            if (behind) {
                const uint32_t t = scan_start + (uint32_t)((float)(y + rows) * row_us) + 40u;
                ui_wait_until(t);
            }
            uni_display_v2_send_area(x0, y, w, rows);
            bands++;
            pixels += (uint32_t)w * rows;
        }

        uni_display_v2_wait_idle();
        const uint32_t frame_us = ui_now_us() - t0;
        st.frames++;
        st.bands += bands;
        st.pixels += pixels;
        st.sum_us += frame_us;
        if (frame_us > st.max_us) {
            st.max_us = frame_us;
        }

        if ((int32_t)(ui_now_ms() - st.last_ms) >= 2000) {
            ui_log_stats(&st, ui_now_ms() - st.last_ms);
        }

        uint32_t te_now = 0;
        uni_display_v2_te_snapshot(&te_now, NULL);
        plan_te = (te_now != te) ? te_now : (te_now + 1);
    }
}

bool uni_ui_begin(void)
{
    setenv("TZ", "MSK-3", 1);
    tzset();

#if CONFIG_UNI_DISPLAY_RAW
    uni_display_v2_set_damage_cb(ui_display_damage_cb);
#endif
    if (!uni_display_v2_begin(80000000, 3, 180)) {
        ESP_LOGE(UNI_UI_TAG, "display v2 init failed");
        return false;
    }

    ui_half_go = xSemaphoreCreateBinary();
    ui_half_done = xSemaphoreCreateBinary();
    if (!ui_half_go || !ui_half_done) {
        ESP_LOGE(UNI_UI_TAG, "half-band semaphores failed");
        return false;
    }

    ui_i2c_init();
    ui_touch_init();
    ui_battery_init();
    if (!ui_rtc_init()) {
        ui_set_demo_time();
    }
    ui_update_time();
    if (ui_touch_ok) {
        xTaskCreatePinnedToCore(ui_touch_task, "uni_touch", 3072, NULL, 12,
                                &ui_touch_task_handle, 0);
    }
    ui_screen = UI_SCREEN_WATCH;
    ui_last_interaction_ms = ui_now_ms();
    ui_last_show_us = 0;
    ui_anim_us = 0;
    ui_dot_x = 22;
    ui_clear_damage();

    ui_full_canvas = NULL;
    ui_full_redraw = false;
    ui_mark_all();

    ui_watch_bg = (uint16_t *)heap_caps_malloc((size_t)UI_W * UI_H * 2, MALLOC_CAP_SPIRAM);
    if (ui_watch_bg) {
        ui_canvas_t bg = {ui_watch_bg, 0, 0, UI_W - 1, 0, UI_H - 1, UI_W};
        ui_fill_rect(&bg, 0, 0, UI_W, UI_H, UI_COL_BG);
        ui_fill_rect(&bg, 20, 464, UI_W - 40, 2, UI_COL_DIM);
        ui_watch_bg_ready = true;
    } else {
        ESP_LOGW(UNI_UI_TAG, "watch background allocation failed");
    }

    ui_back_snap = (uint16_t *)heap_caps_malloc((size_t)UI_W * UI_H * 2, MALLOC_CAP_SPIRAM);
    if (!ui_back_snap) {
        ESP_LOGW(UNI_UI_TAG, "back-swipe snapshot allocation failed");
    }
    ui_back_prev = (uint16_t *)heap_caps_malloc((size_t)UI_W * UI_H * 2, MALLOC_CAP_SPIRAM);
    if (!ui_back_prev) {
        ESP_LOGW(UNI_UI_TAG, "back-swipe previous allocation failed");
    }

    for (int i = 0; i < UI_CACHE_COUNT; i++) {
        if (i == 1) {
            continue;
        }
        ui_cache[i] = (uint16_t *)heap_caps_malloc((size_t)UI_W * UI_H * 2, MALLOC_CAP_SPIRAM);
        if (!ui_cache[i]) {
            ESP_LOGW(UNI_UI_TAG, "screen cache %d allocation failed", i);
        }
    }
    ESP_LOGI(UNI_UI_TAG, "PSRAM free after caches: %u KB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));

    xTaskCreatePinnedToCore(ui_helper_task, "uni_helper", 4096, NULL, 10, NULL, 0);

    for (int i = 0; i < UI_CACHE_COUNT; i++) {
        if (i == 1 || !ui_cache[i]) {
            continue;
        }
        memset(ui_cache[i], 0, (size_t)UI_W * UI_H * 2);
        if (i == 0) {
            ui_screen = UI_SCREEN_LAUNCHER;
            ui_app_index = 0;
        } else {
            ui_screen = UI_SCREEN_APP;
            ui_app_index = i - 1;
        }
        ui_draw_split(ui_cache[i], 0, 0, UI_W - 1, 0, UI_H - 1, UI_W);
        ui_cache_ready[i] = true;
    }
    ui_screen = UI_SCREEN_WATCH;
    ui_app_index = 0;
    ui_full_source = NULL;

    xTaskCreatePinnedToCore(ui_frame_task, "uni_ui", 6144, NULL, 8, NULL, 1);
    ESP_LOGI(UNI_UI_TAG, "Uni UI shell started");
    return true;
}
