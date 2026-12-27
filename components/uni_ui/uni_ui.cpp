/*
 * Uni UI shell.
 *
 * A small independent UI layer on top of uni_display_raw:
 *   - band-based damage tracking and behind-scan presentation;
 *   - immediate-mode canvas (rects, circles, 5x7 bitmap font);
 *   - watch face, app launcher and placeholder app screens;
 *   - FT5x06 touch navigation (tap/back swipe);
 *   - PCF85063 RTC, demo time fallback.
 *
 * No LVGL and no reference watch UI code.
 */

#include "uni_ui.h"
#include "uni_app.h"
#include "uni_scene.h"
#include "uni_settings.h"
#include "uni_audio.h"
#include "uni_imu.h"
#include "uni_radio.h"
#include "imu_service.h"
#include "imu_service_port.h"
#include "imu_port.h"
#include "uni_wifi.h"
#include "uni_font.h"
#include "brookesia_fonts.h"
#include "segments.h"
#include "slip_glyphs.h"
#include "pay_ticket.hpp"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

extern "C" const uint8_t watch_digits_face_bin_start[] asm("_binary_watch_digits_face_bin_start");
extern "C" const uint8_t watch_digits_face_bin_end[] asm("_binary_watch_digits_face_bin_end");
extern "C" const uint8_t ttc_icon_bin_start[] asm("_binary_ttc_icon_bin_start");
extern "C" const uint8_t hermes_icon_bin_start[] asm("_binary_hermes_icon_bin_start");
extern "C" const uint8_t proxy_icon_bin_start[] asm("_binary_proxy_icon_bin_start");
extern "C" const uint8_t wifi_icon_bin_start[] asm("_binary_wifi_icon_bin_start");
extern "C" const uint8_t settings_icon_bin_start[] asm("_binary_settings_icon_bin_start");

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdmmc_cmd.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/sdmmc_host.h"
#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "sdkconfig.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

#include "uni_display_raw.h"
#include "uni_diag_journal.h"

static const char *UNI_UI_TAG = "UNI_UI";

#define UI_W UNI_DISPLAY_RAW_WIDTH
#define UI_H UNI_DISPLAY_RAW_HEIGHT
#define UI_SEND_ROWS UNI_DISPLAY_RAW_BAND_ROWS
#define UI_BAND UNI_DISPLAY_RAW_BAND_ROWS
#define UI_NBANDS ((UI_H + UI_BAND - 1) / UI_BAND)

#define UI_WATCH_BG_GALAXY 0
#define UI_WATCH_BG_BLACKHOLE 1
#ifndef UI_WATCH_BG
#define UI_WATCH_BG UI_WATCH_BG_BLACKHOLE
#endif

#define UI_BH_WIDTH 410
#define UI_BH_HEIGHT 502
#define UI_BH_Y 0
#define UI_BH_HEADER_SIZE 4096u
#define UI_BH_MAGIC 0x41484255u
#define UI_BH_PALETTE_BYTES 512u
#define UI_BH_SD_PATH "/sdcard/blackhole.bin"
#define UI_BH_FACES_DIR "/sdcard/faces"
#define UI_FACE_GALAXY_PATH "@galaxy"
#define UI_BH_MOUNT_POINT "/sdcard"
#define UI_BH_SLOTS_MAX 8
#define UI_BH_SLOTS_MIN 2
#define UI_FACES_MAX 25
#define UI_FACE_NAME_MAX 36
#define UI_FACE_PATH_MAX 288

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t format;
    uint16_t width;
    uint16_t height;
    uint16_t frames;
    uint16_t fps;
    uint32_t frame_bytes;
    uint32_t crc32;
    uint32_t reserved[10];
} ui_bh_header_t;

static TaskHandle_t ui_bh_task_handle;
static sdmmc_card_t *ui_bh_card;
static bool ui_bh_spi3_ready;
static uint8_t *ui_bh_slots[UI_BH_SLOTS_MAX];
static int ui_bh_slot_count;
static uint32_t ui_bh_slot_seq[UI_BH_SLOTS_MAX];
static uint16_t ui_bh_src_w;
static uint16_t ui_bh_src_h;
static uint16_t ui_bh_frame_count;
static uint32_t ui_bh_frame_bytes;
static uint32_t ui_bh_loop_ms;
static uint8_t ui_bh_format;
static uint8_t ui_bh_mode;
static uint32_t ui_bh_ready;
static uint32_t ui_bh_display_seq;
static uint32_t ui_bh_want_seq;
static bool ui_bh_display_valid;
static uint64_t ui_bh_total_us;
static uint32_t ui_bh_last_anim_us;
static bool ui_bh_time_init;
static uint8_t ui_bh_hdr_buf[UI_BH_HEADER_SIZE];
static portMUX_TYPE ui_bh_time_mux = portMUX_INITIALIZER_UNLOCKED;
static char ui_bh_active_path[UI_FACE_PATH_MAX] = UI_BH_SD_PATH;
static uint32_t ui_bh_reload_gen;
static uint32_t ui_bh_pp_gen = 0xFFFFFFFFu;
static uint32_t ui_bh_pp_cycle;
static bool ui_bh_pp_wake_pending;
static EXT_RAM_BSS_ATTR char ui_faces_paths[UI_FACES_MAX][UI_FACE_PATH_MAX];
static char ui_faces_names[UI_FACES_MAX][UI_FACE_NAME_MAX];
static int ui_faces_count;
static int ui_faces_active = -1;
static SemaphoreHandle_t ui_faces_lock;

/* Inactivity policy */
static constexpr uint32_t UI_WATCH_DIM_MS = 10 * 1000;
static constexpr uint32_t UI_WATCH_OFF_MS = 10 * 60 * 1000;
static constexpr uint32_t UI_LAUNCHER_SLEEP_MS = 45 * 1000;
static constexpr uint32_t UI_LAUNCHER_OFF_MS = 120 * 1000;
static constexpr uint32_t UI_APP_IDLE_CLOSE_MS = 45 * 1000;

#define UI_FONT_W 5
#define UI_FONT_H 7

/* ---------------- colours (RGB565, panel byte order) ---------------- */

static inline uint16_t ui_rgb565be(uint8_t r, uint8_t g, uint8_t b)
{
    const uint16_t v = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    return __builtin_bswap16(v);
}

static const uint16_t UI_COL_BG = UI_COLOR_BG;
static const uint16_t UI_COL_BAR = UI_COLOR_BAR;
static const uint16_t UI_COL_FG = UI_COLOR_FG;
static const uint16_t UI_COL_DIM = UI_COLOR_DIM;
static const uint16_t UI_COL_BLUE = UI_COLOR_BLUE;
static const uint16_t UI_COL_GREEN = UI_COLOR_GREEN;
static const uint16_t UI_COL_ORANGE = UI_COLOR_ORANGE;
static const uint16_t UI_COL_PURPLE = UI_COLOR_PURPLE;
static const uint16_t UI_COL_CYAN = UI_COLOR_CYAN;
static const uint16_t UI_COL_YELLOW = UI_COLOR_YELLOW;
static const uint16_t UI_COL_PINK = UI_COLOR_PINK;

static const uint16_t UI_COL_BATT_GREEN = ui_rgb565be(0, 90, 20);
static const uint16_t UI_COL_BATT_YELLOW = ui_rgb565be(120, 100, 0);
static const uint16_t UI_COL_BATT_RED = ui_rgb565be(110, 0, 0);

static const uint16_t UI_COL_CONST_LINE = ui_rgb565be(24, 74, 102);
static const uint16_t UI_COL_CONST_GLOW = ui_rgb565be(30, 130, 170);
static const uint16_t UI_COL_NEON_GHOST = ui_rgb565be(0, 6, 15);
static const uint16_t UI_COL_NEON_GLOW = ui_rgb565be(0, 16, 42);
static const uint16_t UI_COL_NEON_MID = ui_rgb565be(0, 58, 120);
static const uint16_t UI_COL_SELECT_BG = ui_rgb565be(0, 45, 100);

static const ui_wheel_style_t UI_WHEEL_DEFAULT_STYLE = {56, 36};

const ui_wheel_style_t *uni_wheel_default_style(void)
{
    return &UI_WHEEL_DEFAULT_STYLE;
}

#define UI_CLOCK_STYLE_CONSTELLATION 0
#define UI_CLOCK_STYLE_NEON 1

#ifndef UI_CLOCK_STYLE
#define UI_CLOCK_STYLE UI_CLOCK_STYLE_NEON
#endif

#define UI_BATT_BAR_H 4
#define UI_BATT_BAR_Y (UI_H - UI_BATT_BAR_H)

#define CLOCK_CELL 14
#define CLOCK_GAP 6
#define CLOCK_DIGIT_W (UI_FONT_W * CLOCK_CELL)
#define CLOCK_COLON_W CLOCK_CELL
#define CLOCK_W (4 * CLOCK_DIGIT_W + CLOCK_COLON_W + 4 * CLOCK_GAP)
#define CLOCK_H (UI_FONT_H * CLOCK_CELL)
#define CLOCK_Y 342

#define NEON_SPRITE_X 26
#define NEON_SPRITE_Y 330
#define NEON_SPRITE_W 358
#define NEON_SPRITE_H 120

static const ui_theme_t UI_THEME = {
    UI_W, UI_H, UI_FONT_H,
    UI_COL_BG, UI_COL_BAR, UI_COL_FG, UI_COL_DIM,
    UI_COL_BLUE, UI_COL_GREEN, UI_COL_ORANGE, UI_COL_PURPLE,
    UI_COL_CYAN, UI_COL_YELLOW, UI_COL_PINK,
};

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

static inline uint16_t ui_blend565(uint16_t dst_panel, uint16_t rgb, uint8_t alpha)
{
    const uint16_t dst = __builtin_bswap16(dst_panel);
    const uint32_t a = alpha;
    const uint32_t ia = 255 - a;
    const uint32_t r =
        ((((rgb >> 11) & 0x1F) * a + ((dst >> 11) & 0x1F) * ia) + 128) >> 8;
    const uint32_t g =
        ((((rgb >> 5) & 0x3F) * a + ((dst >> 5) & 0x3F) * ia) + 128) >> 8;
    const uint32_t b =
        (((rgb & 0x1F) * a + (dst & 0x1F) * ia) + 128) >> 8;
    return __builtin_bswap16((uint16_t)((r << 11) | (g << 5) | b));
}

static void ui_blend_px(ui_canvas_t *c, int x, int y, uint16_t rgb, uint8_t alpha)
{
    if (x < c->x0 || x > c->x1 || y < c->y0 || y > c->y1 || alpha == 0) {
        return;
    }
    uint16_t *p = c->buf + (size_t)(y - c->y0) * c->stride + (x - c->buf_x0);
    if (alpha == 255) {
        *p = __builtin_bswap16(rgb);
    } else {
        *p = ui_blend565(*p, rgb, alpha);
    }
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
            const int y0 = gy > c->y0 ? gy : c->y0;
            const int y1 = (gy + g->height - 1) < c->y1
                               ? (gy + g->height - 1) : c->y1;
            const int x0 = gx > c->x0 ? gx : c->x0;
            const int x1 = (gx + g->width - 1) < c->x1
                               ? (gx + g->width - 1) : c->x1;
            if (y0 > y1 || x0 > x1) {
                x += g->advance;
                continue;
            }
            for (int row = y0 - gy; row <= y1 - gy; row++) {
                const uint8_t *bits = font->bitmap + g->bitmap_offset +
                                      (size_t)row * row_bytes;
                uint16_t *dst = c->buf + (size_t)(gy + row - c->y0) * c->stride +
                                (x0 - c->buf_x0);
                for (int col = x0 - gx; col <= x1 - gx; col++) {
                    const uint8_t v = bits[col / 2];
                    const uint8_t q = (col & 1) ? (v & 0x0F) : (v >> 4);
                    if (q) {
                        const uint8_t a = (uint8_t)(q * 17);
                        *dst = a == 255 ? __builtin_bswap16(rgb)
                                        : ui_blend565(*dst, rgb, a);
                    }
                    dst++;
                }
            }
        }
        x += g->advance;
    }
}

static int ui_font_scaled_width(const uni_font_t *font, const char *text, float sx)
{
    if (!font || !text) {
        return 0;
    }
    int w = 0;
    const char *p = text;
    while (*p) {
        const uni_font_glyph_t *g = ui_font_glyph(font, ui_utf8_next(&p));
        if (g) {
            w += (int)((float)g->advance * sx + 0.5f);
        }
    }
    return w;
}

static void ui_draw_font_scaled(ui_canvas_t *c, const uni_font_t *font,
                                int x, int y, uint16_t color, const char *text,
                                float sx, float sy, uint8_t alpha)
{
    if (!font || !text || sx <= 0.0f || sy <= 0.0f || alpha == 0) {
        return;
    }
    const uint16_t rgb = __builtin_bswap16(color);
    int cursor = x;
    while (*text) {
        const uni_font_glyph_t *g = ui_font_glyph(font, ui_utf8_next(&text));
        if (!g) {
            continue;
        }
        if (g->width > 0 && g->height > 0) {
            const int dw = (int)((float)g->width * sx + 0.5f);
            const int dh = (int)((float)g->height * sy + 0.5f);
            const int row_bytes = (g->width + 1) / 2;
            const int gx = cursor + (int)((float)g->ofs_x * sx);
            const int gy = y + (int)((float)g->ofs_y * sy);
            for (int dy = 0; dy < dh; dy++) {
                const int src_row = (int)((float)dy / sy);
                if (src_row >= g->height) {
                    continue;
                }
                for (int dx = 0; dx < dw; dx++) {
                    const int src_col = (int)((float)dx / sx);
                    if (src_col >= g->width) {
                        continue;
                    }
                    const uint8_t v = font->bitmap[g->bitmap_offset +
                                                   src_row * row_bytes + src_col / 2];
                    const uint8_t q = (src_col & 1) ? (v & 0x0F) : (v >> 4);
                    if (q) {
                        ui_blend_px(c, gx + dx, gy + dy, rgb,
                                    (uint8_t)(q * 17 * alpha / 255));
                    }
                }
            }
        }
        cursor += (int)((float)g->advance * sx + 0.5f);
    }
}

static void ui_fill_rrect(ui_canvas_t *c, int x, int y, int w, int h, int r, uint16_t color);

static void ui_wheel_draw(ui_canvas_t *c, int x, int y, int w, int h,
                          const ui_wheel_field_t *field)
{
    const ui_wheel_t *wheel = field ? field->wheel : NULL;
    if (!wheel || !wheel->items || wheel->count <= 0) {
        return;
    }

    ui_canvas_t wc = *c;
    const int old_y0 = wc.y0;
    if (wc.x0 < x) wc.x0 = x;
    if (wc.y0 < y) wc.y0 = y;
    if (wc.x1 > x + w - 1) wc.x1 = x + w - 1;
    if (wc.y1 > y + h - 1) wc.y1 = y + h - 1;
    if (wc.x0 > wc.x1 || wc.y0 > wc.y1) {
        return;
    }
    wc.buf += (size_t)(wc.y0 - old_y0) * wc.stride;

    const uni_font_t *font = field->font ? field->font : &uni_font_cyr36;
    const int center_x = x + w / 2;
    const int center_y = y + h / 2;
    const float base_scale = field->scale > 0.0f ? field->scale : 1.0f;
    const float spacing = (field->vertical ? (float)h : (float)w) *
                          (field->spacing > 0.0f ? field->spacing : 0.5f);
    int box_w = field->box_w;
    int box_h = field->box_h;
    if (box_w > w) box_w = w;
    if (box_h > h) box_h = h;
    if (box_w < 0) box_w = 0;
    if (box_h < 0) box_h = 0;
    const int bx = center_x - box_w / 2;
    const int by = center_y - box_h / 2 + field->box_dy;

    if (box_w > 0 && box_h > 0) {
        int box_r = 10;
        if (box_r * 2 > box_w) box_r = box_w / 2;
        if (box_r * 2 > box_h) box_r = box_h / 2;
        const uint16_t box_color = field->box_color ? field->box_color
                                                     : UI_COL_SELECT_BG;
        ui_fill_rrect(&wc, bx, by, box_w, box_h, box_r, box_color);
    }

    const int center_i = (int)roundf(wheel->offset);
    const int first = (int)floorf(wheel->offset) - 2;
    const int last = (int)ceilf(wheel->offset) + 2;

    auto draw_value = [&](int i, bool selected) {
        const float d = (float)i - wheel->offset;
        const float ad = fabsf(d);
        int idx = i % wheel->count;
        if (idx < 0) idx += wheel->count;
        const char *text = wheel->items[idx];
        const float sx = base_scale;
        const float sy = base_scale;
        const uint8_t alpha = selected ? 255
                            : ad < 0.25f ? 255
                            : (uint8_t)(235.0f - ad * 76.0f);
        const uint16_t color = UI_COL_BG;
        const int tw = ui_font_scaled_width(font, text, sx);
        const int tx = field->vertical
                           ? center_x - tw / 2
                           : center_x + (int)roundf(d * spacing) - tw / 2;
        const int ty = center_y + (field->vertical ? (int)roundf(d * spacing) : 0) -
                       (int)((float)font->line_height * sy * 0.5f);

        ui_canvas_t vc = wc;
        if (box_w > 0 && box_h > 0) {
            if (d < 0.0f) {
                if (field->vertical) {
                    if (vc.y1 >= by) vc.y1 = by - 1;
                } else {
                    if (vc.x1 >= bx) vc.x1 = bx - 1;
                }
            } else {
                if (field->vertical) {
                    if (vc.y0 <= by + box_h - 1) vc.y0 = by + box_h;
                } else {
                    if (vc.x0 <= bx + box_w - 1) vc.x0 = bx + box_w;
                }
            }
        }
        if (vc.x0 <= vc.x1) {
            ui_draw_font_scaled(&vc, font, tx, ty, color, text, sx, sy, alpha);
        }
    };

    for (int i = first; i <= last; i++) {
        if (i == center_i) {
            continue;
        }
        const float ad = fabsf((float)i - wheel->offset);
        if (ad > 2.5f) {
            continue;
        }
        draw_value(i, false);
    }

    const char *selected_text = wheel->items[
        ((center_i % wheel->count) + wheel->count) % wheel->count];
    const int selected_w = ui_font_scaled_width(font, selected_text, base_scale);
    const int selected_x = field->vertical
                               ? center_x - selected_w / 2
                               : center_x + (int)roundf(((float)center_i - wheel->offset) * spacing) -
                                     selected_w / 2;
    const int selected_y = field->vertical
                               ? center_y +
                                     (int)roundf(((float)center_i - wheel->offset) * spacing) -
                                     (int)((float)font->line_height * base_scale * 0.5f)
                               : center_y - (int)((float)font->line_height * base_scale * 0.5f);
    ui_draw_font_scaled(&wc, font, selected_x, selected_y, UI_COL_FG,
                        selected_text, base_scale, base_scale, 255);
}

static void ui_draw_image(ui_canvas_t *c, int x, int y, int w, int h,
                          const uint8_t *data, int stride, uint8_t format)
{
    if (!data || w <= 0 || h <= 0) {
        return;
    }
    const int y0 = y > c->y0 ? y : c->y0;
    const int y1 = (y + h - 1) < c->y1 ? (y + h - 1) : c->y1;
    const int x0 = x > c->x0 ? x : c->x0;
    const int x1 = (x + w - 1) < c->x1 ? (x + w - 1) : c->x1;
    if (x0 > x1 || y0 > y1) {
        return;
    }
    const int col0 = x0 - x;
    const int col1 = x1 - x;

    if (format == 1) {
        const int alpha_off = w * h * 2;
        for (int row = y0 - y; row <= y1 - y; row++) {
            const uint8_t *p = data + (size_t)row * stride + (size_t)col0 * 2;
            const uint8_t *am = data + alpha_off + (size_t)row * w + col0;
            uint16_t *dst = c->buf + (size_t)(y + row - c->y0) * c->stride +
                            (x0 - c->buf_x0);
            for (int col = col0; col <= col1; col++) {
                const uint8_t alpha = *am++;
                if (alpha) {
                    const uint16_t rgb =
                        (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
                    *dst = alpha == 255 ? __builtin_bswap16(rgb)
                                        : ui_blend565(*dst, rgb, alpha);
                }
                p += 2;
                dst++;
            }
        }
    } else if (format == 2) {
        const uint8_t *pal = data + (size_t)w * h;
        for (int row = y0 - y; row <= y1 - y; row++) {
            const uint8_t *p = data + (size_t)row * stride + col0;
            uint16_t *dst = c->buf + (size_t)(y + row - c->y0) * c->stride +
                            (x0 - c->buf_x0);
            for (int col = col0; col <= col1; col++) {
                const uint8_t idx = *p++;
                const uint16_t rgb =
                    (uint16_t)(pal[(size_t)idx * 2] |
                               ((uint16_t)pal[(size_t)idx * 2 + 1] << 8));
                *dst++ = __builtin_bswap16(rgb);
            }
        }
    } else {
        for (int row = y0 - y; row <= y1 - y; row++) {
            const uint8_t *p = data + (size_t)row * stride + (size_t)col0 * 2;
            uint16_t *dst = c->buf + (size_t)(y + row - c->y0) * c->stride +
                            (x0 - c->buf_x0);
            for (int col = col0; col <= col1; col++) {
                const uint16_t rgb =
                    (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
                *dst++ = __builtin_bswap16(rgb);
                p += 2;
            }
        }
    }
}

static inline uint32_t ui_div255(uint32_t x)
{
    return (x + 1u + (x >> 8)) >> 8;
}

static inline uint16_t ui_mix565(uint16_t a, uint16_t b, uint8_t t)
{
    const uint32_t it = 255u - t;
    const uint32_t r = ui_div255(((a >> 11) & 0x1F) * it + ((b >> 11) & 0x1F) * t);
    const uint32_t g = ui_div255(((a >> 5) & 0x3F) * it + ((b >> 5) & 0x3F) * t);
    const uint32_t bl = ui_div255((a & 0x1F) * it + (b & 0x1F) * t);
    return (uint16_t)((r << 11) | (g << 5) | bl);
}

static void ui_draw_image_mix(ui_canvas_t *c, int x, int y, int w, int h,
                              const uint8_t *a, const uint8_t *b, uint8_t mix,
                              int stride, uint8_t format)
{
    if (!a || !b || w <= 0 || h <= 0) {
        return;
    }
    const int y0 = y > c->y0 ? y : c->y0;
    const int y1 = (y + h - 1) < c->y1 ? (y + h - 1) : c->y1;
    const int x0 = x > c->x0 ? x : c->x0;
    const int x1 = (x + w - 1) < c->x1 ? (x + w - 1) : c->x1;
    if (x0 > x1 || y0 > y1) {
        return;
    }
    const int col0 = x0 - x;
    const int col1 = x1 - x;
    if (format == 2) {
        const uint8_t *pal_a = a + (size_t)w * h;
        const uint8_t *pal_b = b + (size_t)w * h;
        for (int row = y0 - y; row <= y1 - y; row++) {
            const uint8_t *pa = a + (size_t)row * stride + col0;
            const uint8_t *pb = b + (size_t)row * stride + col0;
            uint16_t *dst = c->buf + (size_t)(y + row - c->y0) * c->stride +
                            (x0 - c->buf_x0);
            for (int col = col0; col <= col1; col++) {
                const uint8_t ia = *pa++;
                const uint8_t ib = *pb++;
                const uint16_t ca =
                    (uint16_t)(pal_a[(size_t)ia * 2] |
                               ((uint16_t)pal_a[(size_t)ia * 2 + 1] << 8));
                const uint16_t cb =
                    (uint16_t)(pal_b[(size_t)ib * 2] |
                               ((uint16_t)pal_b[(size_t)ib * 2 + 1] << 8));
                *dst++ = __builtin_bswap16(ui_mix565(ca, cb, mix));
            }
        }
    } else {
        for (int row = y0 - y; row <= y1 - y; row++) {
            const uint8_t *pa = a + (size_t)row * stride + (size_t)col0 * 2;
            const uint8_t *pb = b + (size_t)row * stride + (size_t)col0 * 2;
            uint16_t *dst = c->buf + (size_t)(y + row - c->y0) * c->stride +
                            (x0 - c->buf_x0);
            for (int col = col0; col <= col1; col++) {
                const uint16_t ca = (uint16_t)(pa[0] | ((uint16_t)pa[1] << 8));
                const uint16_t cb = (uint16_t)(pb[0] | ((uint16_t)pb[1] << 8));
                *dst++ = __builtin_bswap16(ui_mix565(ca, cb, mix));
                pa += 2;
                pb += 2;
            }
        }
    }
}

static void ui_draw_image_scaled(ui_canvas_t *c, int x, int y, int w, int h,
                                 const uint8_t *data, int src_w, int src_h,
                                 int stride, uint8_t format)
{
    if (!data || w <= 0 || h <= 0 || src_w <= 0 || src_h <= 0) {
        return;
    }
    const int y0 = y > c->y0 ? y : c->y0;
    const int y1 = (y + h - 1) < c->y1 ? (y + h - 1) : c->y1;
    const int x0 = x > c->x0 ? x : c->x0;
    const int x1 = (x + w - 1) < c->x1 ? (x + w - 1) : c->x1;
    if (x0 > x1 || y0 > y1) {
        return;
    }
    const int col0 = x0 - x;
    const int col1 = x1 - x;
    const uint8_t *pal = data + (size_t)src_w * src_h;
    for (int row = y0 - y; row <= y1 - y; row++) {
        const int sy = (row * src_h) / h;
        const uint8_t *p = data + (size_t)sy * stride;
        uint16_t *dst = c->buf + (size_t)(y + row - c->y0) * c->stride +
                        (x0 - c->buf_x0);
        for (int col = col0; col <= col1; col++) {
            const int sx = (col * src_w) / w;
            const uint8_t idx = p[sx];
            const uint16_t rgb =
                (uint16_t)(pal[(size_t)idx * 2] |
                           ((uint16_t)pal[(size_t)idx * 2 + 1] << 8));
            *dst++ = __builtin_bswap16(rgb);
        }
    }
}

static void ui_draw_mask(ui_canvas_t *c, int x, int y, int w, int h,
                         const uint8_t *mask, uint16_t color)
{
    if (!mask || w <= 0 || h <= 0) {
        return;
    }
    const int y0 = y > c->y0 ? y : c->y0;
    const int y1 = (y + h - 1) < c->y1 ? (y + h - 1) : c->y1;
    const int x0 = x > c->x0 ? x : c->x0;
    const int x1 = (x + w - 1) < c->x1 ? (x + w - 1) : c->x1;
    if (x0 > x1 || y0 > y1) {
        return;
    }
    const uint16_t rgb = __builtin_bswap16(color);
    const int col0 = x0 - x;
    const int col1 = x1 - x;
    for (int row = y0 - y; row <= y1 - y; row++) {
        const uint8_t *m = mask + (size_t)row * w + col0;
        uint16_t *dst = c->buf + (size_t)(y + row - c->y0) * c->stride +
                        (x0 - c->buf_x0);
        for (int col = col0; col <= col1; col++) {
            const uint8_t a = *m++;
            if (a) {
                *dst = a == 255 ? __builtin_bswap16(rgb)
                                : ui_blend565(*dst, rgb, a);
            }
            dst++;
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

static void ui_fill_rect_alpha(ui_canvas_t *c, int x, int y, int w, int h,
                               uint16_t color, uint8_t alpha)
{
    if (alpha == 255) {
        ui_fill_rect(c, x, y, w, h, color);
        return;
    }
    if (alpha == 0 || w <= 0 || h <= 0) {
        return;
    }
    const uint16_t rgb = __builtin_bswap16(color);
    int x0 = x, y0 = y, x1 = x + w - 1, y1 = y + h - 1;
    if (x0 < c->x0) x0 = c->x0;
    if (y0 < c->y0) y0 = c->y0;
    if (x1 > c->x1) x1 = c->x1;
    if (y1 > c->y1) y1 = c->y1;
    for (int yy = y0; yy <= y1; yy++) {
        for (int xx = x0; xx <= x1; xx++) {
            ui_blend_px(c, xx, yy, rgb, alpha);
        }
    }
}

static void ui_fill_rrect_alpha(ui_canvas_t *c, int x, int y, int w, int h,
                                int r, uint16_t color, uint8_t alpha)
{
    if (alpha == 255) {
        ui_fill_rrect(c, x, y, w, h, r, color);
        return;
    }
    if (r <= 0 || r * 2 > w || r * 2 > h) {
        ui_fill_rect_alpha(c, x, y, w, h, color, alpha);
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
        ui_fill_rect_alpha(c, x + inset, y + row, w - inset * 2, 1,
                           color, alpha);
    }
}

static void ui_wheel_field_draw(ui_canvas_t *c, const ui_wheel_field_t *field)
{
    if (!field || !field->wheel) {
        return;
    }
    const int x = field->x;
    const int y = field->y;
    const int w = field->w;
    const int h = field->h;
    const int wheel_x = x + w - 20 - field->wheel_w;
    const int wheel_y = y + 5;

    ui_fill_rect(c, x, y, w, h, UI_COL_BG);
    if (field->label) {
        ui_draw_font(c, &uni_font_cyr24, x + 26, y + h / 2 - 12,
                     UI_COL_FG, field->label);
    }
    if (field->frame_w > 0 && field->frame_color) {
        const int fw = field->frame_w;
        ui_fill_rrect(c, wheel_x - fw, wheel_y - fw,
                      field->wheel_w + fw * 2, field->wheel_h + fw * 2,
                      10 + fw, field->frame_color);
    }
    ui_fill_rrect(c, wheel_x, wheel_y, field->wheel_w,
                  field->wheel_h, 10, UI_COL_FG);
    ui_wheel_draw(c, wheel_x, wheel_y, field->wheel_w, field->wheel_h,
                  field);
}

/* ---------------- unitem ---------------- */

#define UNITEM_MAX 160

enum {
    UNITEM_NONE,
    UNITEM_RECT,
    UNITEM_RRECT,
    UNITEM_CIRCLE,
    UNITEM_ARC,
    UNITEM_TEXT,
    UNITEM_IMAGE,
    UNITEM_MASK,
    UNITEM_GALAXY,
    UNITEM_CONSTELLATION,
    UNITEM_NEON_CLOCK,
    UNITEM_WHEEL_FIELD,
    UNITEM_FONT,
    UNITEM_HIT,
};

typedef struct {
    uint8_t kind;
    uint16_t id;
    int x;
    int y;
    int w;
    int h;
    int src_w;
    int src_h;
    int r;
    uint16_t color;
    uint16_t fill_color;
    uint8_t alpha;
    const char *text;
    int scale;
    const uni_font_t *font;
    const uint8_t *image;
    const uint8_t *image2;
    uint8_t mix;
    int image_stride;
    uint8_t image_format;
    const void *widget;
    int16_t b[4];
    int16_t hb[4];
    int16_t clip[4];
    bool clip_valid;
    bool hit_valid;
    uint32_t tag;
    uint32_t hash;
    bool shown;
} unitem;

static EXT_RAM_BSS_ATTR unitem ui_watch_items[UNITEM_MAX];
static int ui_watch_item_count;
static EXT_RAM_BSS_ATTR unitem ui_launcher_items[UNITEM_MAX];
static int ui_launcher_item_count;
static EXT_RAM_BSS_ATTR unitem ui_app_items[UNITEM_MAX];
static int ui_app_item_count;
static UiBuilder ui_app_builder(ui_app_items, &ui_app_item_count);
static const unitem *ui_app_draw_items;
static int ui_app_draw_count;
static EXT_RAM_BSS_ATTR unitem ui_sys_items[UNITEM_MAX];
static int ui_sys_item_count;
static UiBuilder ui_sys_builder(ui_sys_items, &ui_sys_item_count);
static const unitem *ui_sys_draw_items;
static int ui_sys_draw_count;
static bool ui_lock_return_launcher;
static bool ui_setup_return_launcher;
static unitem *ui_item_prev;
static int ui_item_prev_count;
static int ui_item_prev_screen = -1;
static int ui_item_prev_app = -1;

static const unitem *ui_cur_draw_items;
static int ui_cur_draw_count;
static const unitem *ui_band_items[UNITEM_MAX];
static int ui_band_item_count;
static bool ui_band_filter_active;
static bool ui_band_skip_first;

static unitem *unitem_alloc(unitem *items, int *count)
{
    if (*count >= UNITEM_MAX) {
        return NULL;
    }
    unitem *it = &items[(*count)++];
    *it = (unitem){};
    it->alpha = 255;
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
    case UNITEM_NEON_CLOCK:
        it->b[0] = (int16_t)(it->x - 20);
        it->b[1] = (int16_t)(it->y - 20);
        it->b[2] = (int16_t)(it->x + it->w + 20);
        it->b[3] = (int16_t)(it->y + it->h + 20);
        break;
    case UNITEM_RECT:
    case UNITEM_RRECT:
    case UNITEM_IMAGE:
    case UNITEM_MASK:
    case UNITEM_GALAXY:
    case UNITEM_CONSTELLATION:
    case UNITEM_WHEEL_FIELD:
    case UNITEM_HIT:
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
    case UNITEM_ARC:
        it->b[0] = (int16_t)it->x;
        it->b[1] = (int16_t)it->y;
        it->b[2] = (int16_t)(it->x + it->w - 1);
        it->b[3] = (int16_t)(it->y + it->h - 1);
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
        int left = it->x;
        int top = it->y;
        int right = it->x - 1;
        int bottom = it->y - 1;
        if (it->font && it->text) {
            int cursor_x = it->x;
            const char *text = it->text;
            while (*text) {
                const uni_font_glyph_t *g =
                    ui_font_glyph(it->font, ui_utf8_next(&text));
                if (g && g->width > 0 && g->height > 0) {
                    const int gx = cursor_x + g->ofs_x;
                    const int gy = it->y + g->ofs_y;
                    if (gx < left) left = gx;
                    if (gy < top) top = gy;
                    if (gx + g->width - 1 > right) right = gx + g->width - 1;
                    if (gy + g->height - 1 > bottom) bottom = gy + g->height - 1;
                }
                if (g) {
                    cursor_x += g->advance;
                }
            }
        }
        if (right >= left && bottom >= top) {
            left -= 2;
            top -= 2;
            right += 2;
            bottom += 2;
        }
        it->b[0] = (int16_t)left;
        it->b[1] = (int16_t)top;
        it->b[2] = (int16_t)right;
        it->b[3] = (int16_t)bottom;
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
    h = unitem_mix(h, (uint32_t)it->src_w);
    h = unitem_mix(h, (uint32_t)it->src_h);
    h = unitem_mix(h, (uint32_t)it->r);
    h = unitem_mix(h, it->color);
    h = unitem_mix(h, it->fill_color);
    h = unitem_mix(h, it->alpha);
    h = unitem_mix(h, (uint32_t)it->scale);
    h = unitem_mix(h, (uint32_t)(uintptr_t)it->font);
    h = unitem_mix(h, (uint32_t)(uintptr_t)it->image);
    h = unitem_mix(h, (uint32_t)(uintptr_t)it->image2);
    h = unitem_mix(h, it->mix);
    h = unitem_mix(h, (uint32_t)it->image_stride);
    h = unitem_mix(h, it->image_format);
    h = unitem_mix(h, (uint32_t)(uintptr_t)it->widget);
    h = unitem_mix(h, it->clip_valid ? 1u : 0u);
    if (it->clip_valid) {
        h = unitem_mix(h, (uint32_t)(uint16_t)it->clip[0]);
        h = unitem_mix(h, (uint32_t)(uint16_t)it->clip[1]);
        h = unitem_mix(h, (uint32_t)(uint16_t)it->clip[2]);
        h = unitem_mix(h, (uint32_t)(uint16_t)it->clip[3]);
    }
    h = unitem_mix(h, it->tag);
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

static unitem *unitem_arc(unitem *items, int *count, int x, int y, int w,
                          int h, int thickness, uint16_t track,
                          uint16_t fill, int percent)
{
    unitem *it = unitem_alloc(items, count);
    if (!it) return NULL;
    it->kind = UNITEM_ARC;
    it->x = x;
    it->y = y;
    it->w = w;
    it->h = h;
    it->r = thickness;
    it->color = track;
    it->fill_color = fill;
    it->scale = percent;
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

static unitem *unitem_hit(unitem *items, int *count, uint16_t id,
                           int x, int y, int w, int h)
{
    unitem *it = unitem_alloc(items, count);
    if (!it) return NULL;
    it->kind = UNITEM_HIT;
    it->id = id;
    it->x = x;
    it->y = y;
    it->w = w;
    it->h = h;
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

static unitem *unitem_rrect_alpha(unitem *items, int *count, int x, int y,
                                     int w, int h, int r, uint16_t color,
                                     uint8_t alpha)
{
    unitem *it = unitem_rrect(items, count, x, y, w, h, r, color);
    if (it) {
        it->alpha = alpha;
        unitem_commit(it);
    }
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

static unitem *unitem_image_mix(unitem *items, int *count, int x, int y,
                                int w, int h, const uint8_t *image,
                                const uint8_t *image2, uint8_t mix,
                                int stride, uint8_t format)
{
    unitem *it = unitem_alloc(items, count);
    if (!it) return NULL;
    it->kind = UNITEM_IMAGE;
    it->x = x;
    it->y = y;
    it->w = w;
    it->h = h;
    it->image = image;
    it->image2 = image2;
    it->mix = mix;
    it->image_stride = stride;
    it->image_format = format;
    unitem_commit(it);
    return it;
}

static unitem *unitem_image_scaled(unitem *items, int *count, int x, int y,
                                   int w, int h, int src_w, int src_h,
                                   const uint8_t *image, int stride,
                                   uint8_t format)
{
    unitem *it = unitem_alloc(items, count);
    if (!it) return NULL;
    it->kind = UNITEM_IMAGE;
    it->x = x;
    it->y = y;
    it->w = w;
    it->h = h;
    it->src_w = src_w;
    it->src_h = src_h;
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

static unitem *unitem_galaxy(unitem *items, int *count, int x, int y, int w, int h,
                             uint32_t tag)
{
    unitem *it = unitem_alloc(items, count);
    if (!it) return NULL;
    it->kind = UNITEM_GALAXY;
    it->x = x;
    it->y = y;
    it->w = w;
    it->h = h;
    it->tag = tag;
    unitem_commit(it);
    return it;
}

[[maybe_unused]] static unitem *unitem_constellation(unitem *items, int *count, int x, int y,
                                                      int w, int h, uint32_t tag)
{
    unitem *it = unitem_alloc(items, count);
    if (!it) return NULL;
    it->kind = UNITEM_CONSTELLATION;
    it->x = x;
    it->y = y;
    it->w = w;
    it->h = h;
    it->tag = tag;
    unitem_commit(it);
    return it;
}

[[maybe_unused]] static unitem *unitem_neon_clock(unitem *items, int *count, int x, int y,
                                                  int w, int h, uint32_t tag)
{
    unitem *it = unitem_alloc(items, count);
    if (!it) return NULL;
    it->kind = UNITEM_NEON_CLOCK;
    it->x = x;
    it->y = y;
    it->w = w;
    it->h = h;
    it->tag = tag;
    unitem_commit(it);
    return it;
}

[[maybe_unused]] static unitem *unitem_wheel_field(unitem *items, int *count,
                                                   int x, int y, int w, int h,
                                                   const ui_wheel_field_t *field,
                                                   uint32_t tag)
{
    unitem *it = unitem_alloc(items, count);
    if (!it) return NULL;
    it->kind = UNITEM_WHEEL_FIELD;
    it->x = x - 4;
    it->y = y - 4;
    it->w = w + 8;
    it->h = h + 8;
    it->widget = field;
    it->tag = tag;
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

static void ui_galaxy_draw(ui_canvas_t *c);
static void ui_constellation_draw(ui_canvas_t *c, int x, int y, int w, int h);
static void ui_neon_clock_draw(ui_canvas_t *c, int x, int y, int w, int h);
static void ui_wheel_draw(ui_canvas_t *c, int x, int y, int w, int h,
                           const ui_wheel_field_t *field);
static void ui_wheel_field_draw(ui_canvas_t *c, const ui_wheel_field_t *field);

static void ui_draw_arc(ui_canvas_t *c, int x, int y, int w, int h,
                        int thickness, uint16_t track, uint16_t fill,
                        int percent)
{
    if (w <= 0 || h <= 0 || thickness <= 0) {
        return;
    }
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    const int cx = x + w / 2;
    const int cy = y + h / 2;
    int outer = (w < h ? w : h) / 2;
    if (outer <= 0) {
        return;
    }
    int inner = outer - thickness;
    if (inner < 0) inner = 0;
    const int outer2 = outer * outer;
    const int inner2 = inner * inner;
    const float limit = (float)percent * 3.6f;
    const uint16_t fill_rgb = __builtin_bswap16(fill);
    const uint16_t track_rgb = __builtin_bswap16(track);
    int x0 = cx - outer;
    int x1 = cx + outer;
    int y0 = cy - outer;
    int y1 = cy + outer;
    if (x0 < c->x0) x0 = c->x0;
    if (x1 > c->x1) x1 = c->x1;
    if (y0 < c->y0) y0 = c->y0;
    if (y1 > c->y1) y1 = c->y1;
    for (int py = y0; py <= y1; py++) {
        const int dy = py - cy;
        for (int px = x0; px <= x1; px++) {
            const int dx = px - cx;
            const int d2 = dx * dx + dy * dy;
            if (d2 > outer2 || d2 < inner2) {
                continue;
            }
            float angle = atan2f((float)dx, (float)-dy) * 57.2957795f;
            if (angle < 0.0f) angle += 360.0f;
            const uint16_t rgb = angle <= limit ? fill_rgb : track_rgb;
            ui_blend_px(c, px, py, rgb, 255);
        }
    }
}

static void unitem_draw_impl(const unitem *it, ui_canvas_t *c)
{
    if (!it->shown || it->b[2] < c->x0 || it->b[0] > c->x1 ||
        it->b[3] < c->y0 || it->b[1] > c->y1) {
        return;
    }
    switch (it->kind) {
    case UNITEM_RECT:
        if (it->alpha < 255) {
            ui_fill_rect_alpha(c, it->x, it->y, it->w, it->h, it->color,
                               it->alpha);
        } else {
            ui_fill_rect(c, it->x, it->y, it->w, it->h, it->color);
        }
        break;
    case UNITEM_RRECT:
        if (it->alpha < 255) {
            ui_fill_rrect_alpha(c, it->x, it->y, it->w, it->h, it->r,
                                it->color, it->alpha);
        } else {
            ui_fill_rrect(c, it->x, it->y, it->w, it->h, it->r, it->color);
        }
        break;
    case UNITEM_CIRCLE:
        ui_fill_circle(c, it->x, it->y, it->r, it->color);
        break;
    case UNITEM_ARC:
        ui_draw_arc(c, it->x, it->y, it->w, it->h, it->r, it->color,
                    it->fill_color, it->scale);
        break;
    case UNITEM_TEXT:
        ui_draw_text(c, it->x, it->y, it->scale, it->color, it->text);
        break;
    case UNITEM_IMAGE:
        if (it->src_w > 0 && it->src_h > 0) {
            ui_draw_image_scaled(c, it->x, it->y, it->w, it->h, it->image,
                                 it->src_w, it->src_h, it->image_stride,
                                 it->image_format);
        } else if (it->image2) {
            ui_draw_image_mix(c, it->x, it->y, it->w, it->h, it->image,
                              it->image2, it->mix, it->image_stride,
                              it->image_format);
        } else {
            ui_draw_image(c, it->x, it->y, it->w, it->h, it->image,
                          it->image_stride, it->image_format);
        }
        break;
    case UNITEM_MASK:
        ui_draw_mask(c, it->x, it->y, it->w, it->h, it->image, it->color);
        break;
    case UNITEM_GALAXY:
        ui_galaxy_draw(c);
        break;
    case UNITEM_CONSTELLATION:
        ui_constellation_draw(c, it->x, it->y, it->w, it->h);
        break;
    case UNITEM_NEON_CLOCK:
        ui_neon_clock_draw(c, it->x, it->y, it->w, it->h);
        break;
    case UNITEM_WHEEL_FIELD:
        ui_wheel_field_draw(c, (const ui_wheel_field_t *)it->widget);
        break;
    case UNITEM_FONT:
        ui_draw_font(c, it->font, it->x, it->y, it->color, it->text);
        break;
    default:
        break;
    }
}

static void unitem_draw(const unitem *it, ui_canvas_t *c)
{
    if (!it->clip_valid) {
        unitem_draw_impl(it, c);
        return;
    }
    ui_canvas_t cc = *c;
    const int old_y0 = cc.y0;
    if (cc.x0 < it->clip[0]) cc.x0 = it->clip[0];
    if (cc.y0 < it->clip[1]) cc.y0 = it->clip[1];
    if (cc.x1 > it->clip[2]) cc.x1 = it->clip[2];
    if (cc.y1 > it->clip[3]) cc.y1 = it->clip[3];
    if (cc.x0 > cc.x1 || cc.y0 > cc.y1) {
        return;
    }
    cc.buf += (size_t)(cc.y0 - old_y0) * cc.stride;
    unitem_draw_impl(it, &cc);
}

static void ui_band_filter_build(int y0, int y1, bool skip_first)
{
    ui_band_filter_active = false;
    ui_band_item_count = 0;
    if (!ui_cur_draw_items || ui_cur_draw_count <= 0) {
        return;
    }
    if (y1 - y0 + 1 > UI_BAND) {
        return;
    }
    int n = 0;
    const int first = skip_first ? 1 : 0;
    for (int i = first; i < ui_cur_draw_count && n < UNITEM_MAX; i++) {
        const unitem *it = &ui_cur_draw_items[i];
        if (!it->shown || it->b[3] < y0 || it->b[1] > y1) {
            continue;
        }
        ui_band_items[n++] = it;
    }
    ui_band_item_count = n;
    ui_band_filter_active = true;
}

static bool ui_bg_covers(int x0, int x1, int y0, int y1)
{
    if (!ui_cur_draw_items || ui_cur_draw_count <= 0) {
        return false;
    }
    const unitem *it = &ui_cur_draw_items[0];
    if (!it->shown || it->alpha != 255) {
        return false;
    }
    if (it->b[0] > x0 || it->b[1] > y0 || it->b[2] < x1 || it->b[3] < y1) {
        return false;
    }
    if (it->kind == UNITEM_RECT) {
        return true;
    }
    if (it->kind == UNITEM_IMAGE && it->image && it->image_format == 0) {
        return true;
    }
    return false;
}

static bool ui_bg_black(void)
{
    if (!ui_cur_draw_items || ui_cur_draw_count <= 0) {
        return false;
    }
    const unitem *it = &ui_cur_draw_items[0];
    return it->shown && it->kind == UNITEM_RECT && it->alpha == 255 &&
           it->color == 0 && it->b[0] <= 0 && it->b[1] <= 0 &&
           it->b[2] >= UI_W - 1 && it->b[3] >= UI_H - 1;
}

static void unitem_draw_all(const unitem *items, int count, ui_canvas_t *c)
{
    if (ui_band_filter_active && items == ui_cur_draw_items) {
        for (int i = 0; i < ui_band_item_count; i++) {
            unitem_draw(ui_band_items[i], c);
        }
        return;
    }
    for (int i = 0; i < count; i++) {
        unitem_draw(&items[i], c);
    }
}

bool uni_ui_snapshot_scene(uni_scene::Scene *scene, uint16_t *dst, int stride)
{
    if (!scene || !dst || stride < UI_W) {
        return false;
    }
    unitem *items = (unitem *)heap_caps_malloc(
        sizeof(unitem) * UNITEM_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!items) {
        return false;
    }
    int count = 0;
    UiBuilder builder(items, &count);
    builder.begin();
    builder.screen(UI_COL_BG);
    scene->emit(builder);
    memset(dst, 0, (size_t)stride * UI_H * 2);
    ui_canvas_t canvas = {dst, 0, 0, UI_W - 1, 0, UI_H - 1, stride};
    unitem_draw_all(items, count, &canvas);
    heap_caps_free(items);
    return true;
}

static uint16_t ui_hit_test(const unitem *items, int count, int x, int y)
{
    for (int i = count - 1; i >= 0; i--) {
        const unitem *it = &items[i];
        if (it->id == 0) {
            continue;
        }
        int x0 = it->hit_valid ? it->hb[0] : it->b[0];
        int y0 = it->hit_valid ? it->hb[1] : it->b[1];
        int x1 = it->hit_valid ? it->hb[2] : it->b[2];
        int y1 = it->hit_valid ? it->hb[3] : it->b[3];
        if (it->clip_valid) {
            if (x0 < it->clip[0]) x0 = it->clip[0];
            if (y0 < it->clip[1]) y0 = it->clip[1];
            if (x1 > it->clip[2]) x1 = it->clip[2];
            if (y1 > it->clip[3]) y1 = it->clip[3];
        }
        if (x >= x0 && x <= x1 && y >= y0 && y <= y1) {
            return it->id;
        }
    }
    return 0;
}

UiBuilder::UiBuilder(void *items, int *count)
    : items_(items), count_(count), clip_depth_(0)
{
    memset(clip_, 0, sizeof(clip_));
}

void UiBuilder::begin()
{
    *count_ = 0;
    clip_depth_ = 0;
}

void UiBuilder::push_clip(int x0, int y0, int x1, int y1)
{
    if (clip_depth_ >= 8) {
        return;
    }
    if (clip_depth_ > 0) {
        const int16_t *p = clip_[clip_depth_ - 1];
        if (x0 < p[0]) x0 = p[0];
        if (y0 < p[1]) y0 = p[1];
        if (x1 > p[2]) x1 = p[2];
        if (y1 > p[3]) y1 = p[3];
    }
    clip_[clip_depth_][0] = (int16_t)x0;
    clip_[clip_depth_][1] = (int16_t)y0;
    clip_[clip_depth_][2] = (int16_t)x1;
    clip_[clip_depth_][3] = (int16_t)y1;
    clip_depth_++;
}

void UiBuilder::pop_clip()
{
    if (clip_depth_ > 0) {
        clip_depth_--;
    }
}

void UiBuilder::apply_clip(void *item)
{
    if (!item || clip_depth_ <= 0) {
        return;
    }
    unitem *it = (unitem *)item;
    const int16_t *p = clip_[clip_depth_ - 1];
    it->clip_valid = true;
    it->clip[0] = p[0];
    it->clip[1] = p[1];
    it->clip[2] = p[2];
    it->clip[3] = p[3];
    unitem_commit(it);
}

void UiBuilder::screen(uint16_t color)
{
    unitem *it = unitem_rect((unitem *)items_, count_, 0, 0, UI_W, UI_H, color);
    apply_clip(it);
}

void UiBuilder::rect(int x, int y, int w, int h, uint16_t color)
{
    unitem *it = unitem_rect((unitem *)items_, count_, x, y, w, h, color);
    apply_clip(it);
}

void UiBuilder::rrect(int x, int y, int w, int h, int r, uint16_t color)
{
    unitem *it = unitem_rrect((unitem *)items_, count_, x, y, w, h, r, color);
    apply_clip(it);
}

void UiBuilder::rrect_alpha(int x, int y, int w, int h, int r,
                            uint16_t color, uint8_t alpha)
{
    unitem *it = unitem_rrect_alpha((unitem *)items_, count_, x, y, w, h,
                                    r, color, alpha);
    apply_clip(it);
}

void UiBuilder::circle(int x, int y, int r, uint16_t color)
{
    unitem *it = unitem_circle((unitem *)items_, count_, x, y, r, color);
    apply_clip(it);
}

void UiBuilder::arc(int x, int y, int w, int h, int thickness,
                    uint16_t track, uint16_t fill, int percent)
{
    unitem *it = unitem_arc((unitem *)items_, count_, x, y, w, h, thickness,
                            track, fill, percent);
    apply_clip(it);
}

void UiBuilder::slider(int x, int y, int w, int h, int min_value,
                       int max_value, int value, uint16_t track,
                       uint16_t fill, uint16_t knob)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    const int track_h = 8;
    const int track_y = y + (h - track_h) / 2;
    const int range = max_value - min_value;
    int fill_w = range > 0 ? (value - min_value) * w / range : 0;
    if (fill_w < 0) fill_w = 0;
    if (fill_w > w) fill_w = w;

    rrect(x, track_y, w, track_h, track_h / 2, track);
    if (fill_w > 0) {
        rrect(x, track_y, fill_w, track_h, track_h / 2, fill);
    }

    int knob_r = h / 2 - 5;
    if (knob_r < 8) knob_r = 8;
    if (knob_r > 14) knob_r = 14;
    int knob_x = x + fill_w;
    if (knob_x < x + knob_r) knob_x = x + knob_r;
    if (knob_x > x + w - knob_r) knob_x = x + w - knob_r;
    circle(knob_x, y + h / 2, knob_r, knob);
}

void UiBuilder::image(int x, int y, int w, int h, const uint8_t *data,
                      int stride, uint8_t format)
{
    unitem *it = unitem_image((unitem *)items_, count_, x, y, w, h, data,
                              stride, format);
    apply_clip(it);
}

void UiBuilder::text(int x, int y, int scale, uint16_t color, const char *text)
{
    unitem *it = unitem_text((unitem *)items_, count_, x, y, scale, color, text);
    apply_clip(it);
}

int UiBuilder::text_width(const char *text, int scale) const
{
    return ui_text_width(text, scale);
}

void UiBuilder::font(const uni_font_t *font, int x, int y, uint16_t color, const char *text)
{
    unitem *it = unitem_font((unitem *)items_, count_, font, x, y, color, text);
    apply_clip(it);
}

int UiBuilder::font_width(const uni_font_t *font, const char *text) const
{
    return ui_font_text_width(font, text);
}

void UiBuilder::wheel_field(uint16_t id, const ui_wheel_field_t *field, uint32_t tag)
{
    if (!field) {
        return;
    }
    unitem *it = unitem_wheel_field((unitem *)items_, count_,
                                    field->x, field->y, field->w, field->h,
                                    field, tag);
    if (it) {
        const int wheel_x = field->x + field->w - 20 - field->wheel_w;
        const int wheel_y = field->y + 5;
        it->id = id;
        it->hit_valid = true;
        it->hb[0] = (int16_t)wheel_x;
        it->hb[1] = (int16_t)wheel_y;
        it->hb[2] = (int16_t)(wheel_x + field->wheel_w - 1);
        it->hb[3] = (int16_t)(wheel_y + field->wheel_h - 1);
        it->tag = tag;
        unitem_commit(it);
        apply_clip(it);
    }
}

void UiBuilder::panel(uint16_t id, int x, int y, int w, int h, int r,
                      uint16_t color, uint32_t tag)
{
    unitem *it = unitem_rrect((unitem *)items_, count_, x, y, w, h, r, color);
    if (it) {
        it->id = id;
        it->tag = tag;
        unitem_commit(it);
        apply_clip(it);
    }
}

void UiBuilder::hit(uint16_t id, int x, int y, int w, int h)
{
    unitem *it = unitem_hit((unitem *)items_, count_, id, x, y, w, h);
    apply_clip(it);
}

void UiBuilder::button(uint16_t id, int x, int y, int w, int h, const char *label)
{
    unitem *bg = unitem_rrect((unitem *)items_, count_, x, y, w, h, 10, UI_COL_BAR);
    if (bg) {
        bg->id = id;
        unitem_commit(bg);
        apply_clip(bg);
    }
    const int tw = ui_text_width(label, 3);
    unitem *tx = unitem_text((unitem *)items_, count_, x + (w - tw) / 2,
                             y + (h - UI_FONT_H * 3) / 2, 3, UI_COL_FG, label);
    apply_clip(tx);
}

/* ---------------- apps ---------------- */

#define UI_CACHE_MAX (1 + UI_APP_MAX)

enum {
    UI_SCREEN_WATCH = 0,
    UI_SCREEN_LAUNCHER,
    UI_SCREEN_APP,
    UI_SCREEN_LOCK,
    UI_SCREEN_SETUP,
};

void ui_payticket_begin(bool in_grace_period);
void ui_payticket_kick(void);
void ui_payticket_press(uint16_t id);
void ui_payticket_release(uint16_t id);
void ui_payticket_layout(ui_app_ctx_t *ctx);
void ui_payticket_tap(uint16_t id);
bool ui_payticket_tick(void);

void ui_payticket_setup_begin(void);
void ui_payticket_setup_press(uint16_t id);
void ui_payticket_setup_release(uint16_t id);
void ui_payticket_setup_layout(ui_app_ctx_t *ctx);
bool ui_payticket_setup_tick(void);

static int ui_screen = UI_SCREEN_WATCH;
static int ui_app_index;
static ui_app_ctx_t ui_app_ctx = {};
static uint8_t ui_saved_screen = UI_SCREEN_WATCH;
static char ui_saved_app[16] = {0};
static void ui_scroll_reset(void);
static void ui_state_save(void);

static const ui_app_t *ui_app_at(int index)
{
    if (index < 0 || index >= UI_APP_COUNT) {
        return NULL;
    }
    return &UI_APPS[index];
}

static bool ui_current_app_has(uint32_t flag)
{
    const ui_app_t *app = ui_app_at(ui_app_index);
    return ui_screen == UI_SCREEN_APP && app && (app->flags & flag);
}

static void ui_app_enter(int index)
{
    const ui_app_t *app = ui_app_at(index);
    if (!app) {
        return;
    }
    ui_app_ctx.index = index;
    ui_app_ctx.now_us = 0;
    ui_app_ctx.width = UI_W;
    ui_app_ctx.height = UI_H;
    ui_app_ctx.font_h = UI_FONT_H;
    ui_app_ctx.theme = &UI_THEME;
    ui_app_ctx.ui = &ui_app_builder;
    ui_app_ctx.app = app;
    ui_app_ctx.state = NULL;
    if (app->enter) {
        app->enter(&ui_app_ctx);
    }
}

static void ui_app_cleanup_resources(int index)
{
    if (uni_radio_ble_active()) {
        ESP_LOGW(UNI_UI_TAG, "app %d exit: BLE still active, forcing shutdown",
                 index);
        uni_radio_force_release_ble();
    }
    tt_counter_imu_stop();
    imu_service_force_release();
    uni_imu_force_release();
}

static void ui_app_exit(int index)
{
    const ui_app_t *app = ui_app_at(index);
    if (!app) {
        return;
    }
    ui_app_ctx.index = index;
    if (app->exit) {
        app->exit(&ui_app_ctx);
    }
    ui_app_cleanup_resources(index);
}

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
static uint16_t *ui_cache[UI_CACHE_MAX];
static bool ui_cache_ready[UI_CACHE_MAX];
static const uint16_t *ui_full_source;
static bool ui_full_redraw;
static volatile bool ui_relayout_requested;
static volatile bool ui_layout_pending;
static bool ui_in_layout;
static uint32_t ui_idle_layout_ms;
static bool ui_snapshot_mode;
static uint32_t ui_anim_us;
static uint32_t ui_last_show_us;
static bool ui_aod;
static uint32_t ui_aod_since_ms;
static volatile int ui_font_count_probe;
static uint32_t ui_last_interaction_ms;

static char ui_time_str[16] = "--:--";
static char ui_date_str[24] = "--.--.----";

static i2c_master_bus_handle_t ui_i2c_bus;
static i2c_master_dev_handle_t ui_touch_dev;
static i2c_master_dev_handle_t ui_rtc_dev;
static i2c_master_dev_handle_t ui_pmu_dev;
static SemaphoreHandle_t ui_i2c_mutex;
static bool ui_combo_suppress(void);
static int ui_battery_pct = -1;
static int ui_battery_mv;
static bool ui_battery_charging;
static bool ui_battery_vbus;
static float ui_battery_temp_c;
static bool ui_battery_temp_valid;
static uint32_t ui_battery_last_ms;
static uint32_t ui_battery_anim_start_us;

static int ui_battery_anim_pct(int pct);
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
static bool ui_app_touch_capture;
static uint16_t ui_app_touch_id;
static int ui_app_touch_start_x;
static int ui_app_touch_start_y;
static uint32_t ui_app_touch_start_us;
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
static uint16_t *ui_live_frame;
static bool ui_live_valid;
static bool ui_back_active;
static bool ui_back_vertical;
static int ui_back_dx;
static bool ui_fwd_active;
static uint32_t ui_fwd_start_us;
static uint32_t ui_fwd_duration_us;
static volatile bool ui_launcher_requested;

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

#define UI_STATUS_H 0
#define UI_SYSTEM_BOTTOM 0
#define UI_LAUNCH_TOP UI_SYSTEM_BOTTOM
#define UI_LAUNCH_CARD_W 190
#define UI_LAUNCH_CARD_H 150
#define UI_LAUNCH_GAP_X 10
#define UI_LAUNCH_MARGIN_X 10
#define UI_LAUNCH_ROW_H 160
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

void uni_ui_note_activity(void)
{
    ui_last_interaction_ms = ui_now_ms();
    ui_layout_pending = true;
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

static void ui_display_damage_cb(int y0, int y1)
{
    ui_mark_damage(0, y0, UI_W - 1, y1);
}
static void ui_mark_damage(int x0, int y0, int x1, int y1)
{
    if (!ui_in_layout) {
        ui_layout_pending = true;
    }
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
    if (!ui_item_prev) {
        return;
    }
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
    ui_layout_pending = true;
    for (int b = 0; b < UI_NBANDS; b++) {
        ui_dmg_x0[b] = 0;
        ui_dmg_x1[b] = UI_W - 1;
    }
}

void uni_app_request_redraw(void)
{
    ui_layout_pending = true;
    ui_relayout_requested = true;
}

void uni_app_request_launcher(void)
{
    ui_launcher_requested = true;
}

void uni_app_request_damage(int x0, int y0, int x1, int y1)
{
    if (ui_snapshot_mode) {
        return;
    }
    ui_mark_damage(x0, y0, x1, y1);
}

int ui_slider_value_at(int x, int x0, int w, int min_value, int max_value,
                       int step)
{
    if (max_value < min_value) {
        const int swap = min_value;
        min_value = max_value;
        max_value = swap;
    }
    int value = min_value;
    if (w > 1) {
        value = min_value + (x - x0) * (max_value - min_value) / (w - 1);
    }
    if (value < min_value) value = min_value;
    if (value > max_value) value = max_value;
    if (step > 1) {
        value = min_value +
                ((value - min_value + step / 2) / step) * step;
        if (value > max_value) value = max_value;
    }
    return value;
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
    } else if (ui_screen == UI_SCREEN_APP) {
        const ui_app_t *app = ui_app_at(ui_app_index);
        if (app && app->scroll_max) {
            return app->scroll_max(&ui_app_ctx);
        }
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

void ui_scroll_app_enter(ui_app_ctx_t *ctx)
{
    (void)ctx;
    ui_scroll_reset();
}

static void ui_scroll_tick(void)
{
    if (!ui_scroll_anim || ui_scroll_dragging) {
        ui_scroll_last_us = ui_now_us();
        return;
    }
    ui_layout_pending = true;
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
}

static void ui_draw_status_bar(ui_canvas_t *c);
static void ui_cache_update_top(uint16_t *canvas);

static void ui_set_screen(int screen, int app)
{
    if (screen == ui_screen && app == ui_app_index) {
        return;
    }
    if (ui_app_touch_capture && ui_screen == UI_SCREEN_APP) {
        const ui_app_t *current = ui_app_at(ui_app_index);
        if (current && current->on_touch) {
            current->on_touch(&ui_app_ctx, UI_TOUCH_CANCEL, ui_app_touch_id,
                              ui_app_touch_start_x, ui_app_touch_start_y, 0, 0);
        }
    }
    if (ui_screen == UI_SCREEN_APP && (screen != UI_SCREEN_APP || app != ui_app_index)) {
        ui_app_exit(ui_app_index);
    }
    ui_screen = screen;
    ui_app_index = app;
    ui_live_valid = false;
    ui_fwd_active = false;
    ui_app_touch_capture = false;
    ui_clear_damage();
    ui_aod = false;
    ui_aod_since_ms = 0;
    ui_last_interaction_ms = ui_now_ms();
    if (screen == UI_SCREEN_LAUNCHER) {
        ui_scroll_reset();
    }
    ui_full_source = NULL;
    ui_full_redraw = false;
    if (screen == UI_SCREEN_APP) {
        const ui_app_t *opened = ui_app_at(app);
        if (opened && (opened->flags & UI_APP_FLAG_SCROLL)) {
            ui_scroll_reset();
        }
        ui_app_enter(app);
    }
    ui_mark_all();
    ESP_LOGI(UNI_UI_TAG, "screen %d app %d", screen, app);
    ui_state_save();
}

/* ---------------- payment lock ---------------- */

static void ui_lock_activate(bool in_grace_period)
{
    if (ui_screen == UI_SCREEN_APP) {
        const ui_app_t *current = ui_app_at(ui_app_index);
        if (ui_app_touch_capture && current && current->on_touch) {
            current->on_touch(&ui_app_ctx, UI_TOUCH_CANCEL, ui_app_touch_id,
                              ui_app_touch_start_x, ui_app_touch_start_y, 0, 0);
        }
        ui_app_exit(ui_app_index);
    }
    ui_lock_return_launcher = (ui_screen == UI_SCREEN_LAUNCHER);
    ui_payticket_begin(in_grace_period);
    ui_screen = UI_SCREEN_LOCK;
    ui_app_index = 0;
    ui_live_valid = false;
    ui_app_touch_capture = false;
    ui_full_source = NULL;
    ui_full_redraw = false;
    ui_aod = false;
    ui_aod_since_ms = 0;
    ui_touch_prev = false;
    ui_touch_active = false;
    ui_last_interaction_ms = ui_now_ms();
    (void)uni_ui_pwr_event();
    ui_mark_all();
    ESP_LOGI(UNI_UI_TAG, "pay_ticket lock screen (grace=%d)",
             in_grace_period ? 1 : 0);
}

static void ui_setup_activate(void)
{
    if (ui_screen == UI_SCREEN_APP) {
        const ui_app_t *current = ui_app_at(ui_app_index);
        if (ui_app_touch_capture && current && current->on_touch) {
            current->on_touch(&ui_app_ctx, UI_TOUCH_CANCEL, ui_app_touch_id,
                              ui_app_touch_start_x, ui_app_touch_start_y, 0, 0);
        }
        ui_app_exit(ui_app_index);
    }
    ui_setup_return_launcher = (ui_screen == UI_SCREEN_LAUNCHER);
    ui_payticket_setup_begin();
    ui_screen = UI_SCREEN_SETUP;
    ui_app_index = 0;
    ui_live_valid = false;
    ui_app_touch_capture = false;
    ui_full_source = NULL;
    ui_full_redraw = false;
    ui_aod = false;
    ui_aod_since_ms = 0;
    ui_touch_prev = false;
    ui_touch_active = false;
    ui_last_interaction_ms = ui_now_ms();
    (void)uni_ui_pwr_event();
    ui_mark_all();
    ESP_LOGI(UNI_UI_TAG, "pay_ticket first-boot setup");
}

static void ui_lock_boot_check(void)
{
    pay_ticket_init();

    bool grace = false;
    bool should_lock = pay_ticket_should_block(&grace);
    if (!should_lock) {
        bool requested_grace = false;
        if (pay_ticket_take_lock_request(&requested_grace)) {
            should_lock = true;
            grace = requested_grace;
        }
    }
    if (!should_lock) {
        return;
    }

    if (ui_saved_screen == UI_SCREEN_APP &&
        strcmp(ui_saved_app, "ttcounter") == 0) {
        ESP_LOGI(UNI_UI_TAG, "pay_ticket bypass: TT Counter was active");
        return;
    }

    ui_lock_activate(grace);
}

static void ui_lock_poll_request(void)
{
    if (ui_screen == UI_SCREEN_LOCK || ui_screen == UI_SCREEN_SETUP) {
        return;
    }
    bool grace = false;
    if (pay_ticket_take_lock_request(&grace)) {
        ui_lock_activate(grace);
    }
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

static uint8_t ui_bin2bcd(int v);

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

typedef struct {
    bool io_ok;
    uint8_t ctrl1;
    uint8_t ctrl2;
    uint8_t raw[7];
    int sec;
    int min;
    int hour;
    int mday;
    int mon;
    int year;
    bool os;
    bool stopped;
    bool mode12;
    bool valid;
} ui_rtc_sample_t;

static bool ui_rtc_sample_read(ui_rtc_sample_t *out)
{
    if (!out) {
        return false;
    }
    *out = {};
    if (!ui_i2c_bus || !ui_rtc_dev) {
        return false;
    }

    uint8_t ctrl1 = 0;
    uint8_t ctrl2 = 0;
    uint8_t raw[7] = {0};
    const uint8_t reg_ctrl1 = 0x00;
    const uint8_t reg_ctrl2 = 0x01;
    const uint8_t reg_time = 0x04;

    ui_i2c_lock();
    const bool ok1 = i2c_master_transmit_receive(ui_rtc_dev, &reg_ctrl1, 1,
                                                 &ctrl1, 1, 50) == ESP_OK;
    const bool ok2 = i2c_master_transmit_receive(ui_rtc_dev, &reg_ctrl2, 1,
                                                 &ctrl2, 1, 50) == ESP_OK;
    const bool ok3 = i2c_master_transmit_receive(ui_rtc_dev, &reg_time, 1,
                                                 raw, sizeof(raw), 50) == ESP_OK;
    ui_i2c_unlock();

    out->io_ok = ok1 && ok2 && ok3;
    out->ctrl1 = ctrl1;
    out->ctrl2 = ctrl2;
    memcpy(out->raw, raw, sizeof(raw));
    out->os = (raw[0] & 0x80) != 0;
    out->stopped = (ctrl1 & 0x20) != 0;
    out->mode12 = (ctrl1 & 0x02) != 0;
    out->sec = ui_bcd2bin(raw[0] & 0x7F);
    out->min = ui_bcd2bin(raw[1] & 0x7F);
    out->hour = ui_bcd2bin(raw[2] & 0x3F);
    out->mday = ui_bcd2bin(raw[3] & 0x3F);
    out->mon = ui_bcd2bin(raw[5] & 0x1F);
    out->year = 2000 + ui_bcd2bin(raw[6]);
    out->valid = out->sec <= 59 && out->min <= 59 && out->hour <= 23 &&
                 out->mday >= 1 && out->mday <= 31 &&
                 out->mon >= 1 && out->mon <= 12;
    return out->io_ok;
}

static void ui_rtc_sample_log(const char *context, const ui_rtc_sample_t *s)
{
    if (!context || !s) {
        return;
    }
    if (!s->io_ok) {
        ESP_LOGW(UNI_UI_TAG, "RTC[%s]: I2C read failed", context);
        return;
    }

    const uint8_t *r = s->raw;
    const bool warn = !s->valid || s->os || s->stopped || s->mode12;
    if (warn) {
        ESP_LOGW(UNI_UI_TAG,
                 "RTC[%s]: ctrl1=0x%02X ctrl2=0x%02X stop=%d 12h=%d os=%d "
                 "raw=%02X %02X %02X %02X %02X %02X %02X -> "
                 "%04d-%02d-%02d %02d:%02d:%02d valid=%d",
                 context, s->ctrl1, s->ctrl2, s->stopped ? 1 : 0,
                 s->mode12 ? 1 : 0, s->os ? 1 : 0,
                 r[0], r[1], r[2], r[3], r[4], r[5], r[6],
                 s->year, s->mon, s->mday, s->hour, s->min, s->sec,
                 s->valid ? 1 : 0);
    } else {
        ESP_LOGI(UNI_UI_TAG,
                 "RTC[%s]: ctrl1=0x%02X ctrl2=0x%02X stop=%d 12h=%d os=%d "
                 "raw=%02X %02X %02X %02X %02X %02X %02X -> "
                 "%04d-%02d-%02d %02d:%02d:%02d",
                 context, s->ctrl1, s->ctrl2, s->stopped ? 1 : 0,
                 s->mode12 ? 1 : 0, s->os ? 1 : 0,
                 r[0], r[1], r[2], r[3], r[4], r[5], r[6],
                 s->year, s->mon, s->mday, s->hour, s->min, s->sec);
    }
}

static void ui_rtc_monitor_tick(void)
{
    if (!ui_rtc_dev) {
        return;
    }
    static uint32_t last_ms;
    static uint32_t last_log_ms;
    static int last_state = -1;
    const uint32_t now = ui_now_ms();
    if ((int32_t)(now - last_ms) < 5000) {
        return;
    }
    last_ms = now;

    ui_rtc_sample_t s;
    const bool io = ui_rtc_sample_read(&s);
    int state;
    if (!io) {
        state = 8;
    } else {
        state = (s.valid ? 0 : 4) | (s.os ? 2 : 0) |
                (s.stopped ? 1 : 0) | (s.mode12 ? 16 : 0);
    }
    if (state != last_state ||
        (int32_t)(now - last_log_ms) >= 60000) {
        ui_rtc_sample_log("monitor", &s);
        last_state = state;
        last_log_ms = now;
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

    ui_rtc_sample_t sample;
    if (ui_rtc_sample_read(&sample)) {
        ui_rtc_sample_log("boot", &sample);
    }

    uint8_t ctrl = 0;
    const uint8_t ctrl_reg = 0x00;
    if (i2c_master_transmit_receive(ui_rtc_dev, &ctrl_reg, 1, &ctrl, 1, 50) != ESP_OK) {
        ESP_LOGW(UNI_UI_TAG, "RTC: not responding on 0x51");
        return false;
    }
    const bool was12h = (ctrl & 0x02) != 0;
    ESP_LOGI(UNI_UI_TAG, "RTC: control read 0x%02X (STOP=%d 12h=%d)", ctrl,
             (ctrl & 0x20) ? 1 : 0, was12h ? 1 : 0);

    uint8_t regs[7] = {0};
    const uint8_t time_reg = 0x04;
    if (i2c_master_transmit_receive(ui_rtc_dev, &time_reg, 1, regs, sizeof(regs), 50) != ESP_OK) {
        ESP_LOGW(UNI_UI_TAG, "RTC: read failed");
        return false;
    }

    /* Force 24-hour mode, run the clock, clear test/reset/CIE bits.
       CAP_SEL (bit 0) is the only bit preserved. */
    const uint8_t sanitized = (uint8_t)(ctrl & 0x01u);
    uint8_t wr[2] = {ctrl_reg, sanitized};
    const esp_err_t ctrl_err = i2c_master_transmit(ui_rtc_dev, wr, sizeof(wr), 50);
    if (ctrl_err != ESP_OK) {
        ESP_LOGW(UNI_UI_TAG, "RTC: control write failed: %s", esp_err_to_name(ctrl_err));
    } else if (sanitized != ctrl) {
        ESP_LOGI(UNI_UI_TAG, "RTC: control normalized 0x%02X -> 0x%02X (24h, run)",
                 ctrl, sanitized);
    }

    const int sec = ui_bcd2bin(regs[0] & 0x7F);
    const int min = ui_bcd2bin(regs[1] & 0x7F);
    int h12 = 0;
    bool pm = false;
    int hour = 0;
    if (was12h) {
        h12 = ui_bcd2bin(regs[2] & 0x1F);
        pm = (regs[2] & 0x20) != 0;
        hour = (h12 % 12) + (pm ? 12 : 0);
    } else {
        hour = ui_bcd2bin(regs[2] & 0x3F);
    }
    const int mday = ui_bcd2bin(regs[3] & 0x3F);
    const int mon = ui_bcd2bin(regs[5] & 0x1F);
    const int year = 2000 + ui_bcd2bin(regs[6]);

    const bool hour_bad = was12h ? (h12 < 1 || h12 > 12) : (hour > 23);
    if (sec > 59 || min > 59 || hour_bad || mday < 1 || mday > 31 ||
        mon < 1 || mon > 12) {
        ESP_LOGW(UNI_UI_TAG,
                 "RTC: invalid time sec=%d min=%d hour=%d mday=%d mon=%d year=%d "
                 "ctrl=0x%02X raw=%02X %02X %02X %02X %02X %02X %02X",
                 sec, min, hour, mday, mon, year, ctrl,
                 regs[0], regs[1], regs[2], regs[3], regs[4], regs[5], regs[6]);
        return false;
    }

    if (was12h) {
        const uint8_t utc_regs[8] = {
            0x04,
            ui_bin2bcd(sec),
            ui_bin2bcd(min),
            ui_bin2bcd(hour),
            ui_bin2bcd(mday),
            (uint8_t)(regs[4] & 0x07),
            ui_bin2bcd(mon),
            ui_bin2bcd(year % 100),
        };
        const esp_err_t time_err = i2c_master_transmit(ui_rtc_dev, utc_regs,
                                                       sizeof(utc_regs), 50);
        ESP_LOGI(UNI_UI_TAG,
                 "RTC: converted 12h->24h %04d-%02d-%02d %02d:%02d:%02d UTC (%s)",
                 year, mon, mday, hour, min, sec,
                 time_err == ESP_OK ? "ok" : "i2c fail");
    }

    struct timeval tv = {};
    tv.tv_sec = ui_utc_epoch(year, mon - 1, mday, hour, min, sec);
    settimeofday(&tv, NULL);
    ESP_LOGI(UNI_UI_TAG, "RTC: %04d-%02d-%02d %02d:%02d:%02d UTC", year, mon, mday, hour, min, sec);
    if (ui_rtc_sample_read(&sample)) {
        ui_rtc_sample_log("boot-after-init", &sample);
    }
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
    ui_pmu_set_bits(0x30, 0x15);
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
    uint8_t th = 0;
    uint8_t tl = 0;

    ui_i2c_lock();
    ui_pmu_read(0x00, &status1, 1);
    ui_pmu_read(0x01, &status2, 1);
    const bool present = (status1 & 0x08) != 0;
    const int new_pct = (present && ui_pmu_read(0xA4, &pct, 1) && pct <= 100)
                            ? (int)pct
                            : -1;
    const bool charging = ((status2 >> 5) & 0x07) == 0x01;
    const bool vbus = (status1 & 0x20) != 0;
    if (present && ui_pmu_read(0x34, &vh, 1) && ui_pmu_read(0x35, &vl, 1)) {
        ui_battery_mv = (int)(((vh & 0x1F) << 8) | vl);
    }
    ui_battery_vbus = vbus;
    if (ui_pmu_read(0x3C, &th, 1) && ui_pmu_read(0x3D, &tl, 1)) {
        const uint16_t raw = (uint16_t)(((th & 0x3F) << 8) | tl);
        if (raw <= 16383) {
            ui_battery_temp_c = 22.0f + (7274.0f - (float)raw) / 20.0f;
            ui_battery_temp_valid = true;
        } else {
            ui_battery_temp_valid = false;
        }
    }
    ui_i2c_unlock();

    if (new_pct == ui_battery_pct && charging == ui_battery_charging) {
        return false;
    }
    const bool was_charging = ui_battery_charging;
    ui_battery_pct = new_pct;
    ui_battery_charging = charging;
    if (charging && !was_charging) {
        ui_battery_anim_start_us = ui_anim_us;
    }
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
    if (ui_combo_suppress()) {
        return;
    }
    const uint8_t ev = (st & 0x08 ? UNI_PWR_CLICK : 0) |
                       (st & 0x04 ? UNI_PWR_LONG : 0);
    __atomic_fetch_or(&ui_pwr_events, ev, __ATOMIC_RELAXED);
    ui_layout_pending = true;
    ESP_LOGI(UNI_UI_TAG, "PMU: pwr%s%s", (ev & UNI_PWR_CLICK) ? " click" : "",
             (ev & UNI_PWR_LONG) ? " long" : "");
}

uint8_t uni_ui_pwr_event(void)
{
    return __atomic_exchange_n(&ui_pwr_events, 0, __ATOMIC_RELAXED);
}

static int ui_brightness_percent = 70;
static int ui_volume_percent = 30;

static uint8_t ui_brightness_level(void)
{
    return (uint8_t)((ui_brightness_percent * 255 + 50) / 100);
}


void uni_settings_get_power(uni_power_info_t *out)
{
    if (!out) {
        return;
    }
    out->battery_pct = ui_battery_pct;
    out->battery_mv = ui_battery_mv;
    out->charging = ui_battery_charging;
    out->vbus = ui_battery_vbus;
    out->temperature_c = ui_battery_temp_c;
    out->temperature_valid = ui_battery_temp_valid;
}

int uni_settings_brightness_percent(void)
{
    return ui_brightness_percent;
}

int uni_settings_volume_percent(void)
{
    return ui_volume_percent;
}

void uni_settings_set_brightness_percent(int percent)
{
    if (percent < 20) percent = 20;
    if (percent > 100) percent = 100;
    ui_brightness_percent = percent;
    uni_display_raw_set_brightness(ui_brightness_level());
}

void uni_settings_set_volume_percent(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    ui_volume_percent = percent;
    uni_audio_ensure_init();
    uni_audio_set_volume(ui_volume_percent);
}

#define UI_BOOT_GPIO GPIO_NUM_0
#define UI_POWER_GPIO GPIO_NUM_10
#define UI_BOOT_DEBOUNCE_MS 80
#define UI_BOOT_LONG_MS 1500
#define UI_BUTTON_STABLE_COUNT 4
#define UI_BOTH_PRESS_WINDOW_MS 250
#define UI_COMBO_SUPPRESS_MS 500

static bool ui_boot_prev;
static bool ui_boot_off;
static bool ui_boot_reported;
static bool ui_boot_long_reported;
static uint32_t ui_boot_press_ms;
static volatile uint8_t ui_boot_events;

static uint8_t ui_boot_stable;
static uint8_t ui_power_stable;
static bool ui_boot_stable_prev;
static bool ui_power_stable_prev;
static uint32_t ui_boot_stable_ms;
static uint32_t ui_power_stable_ms;
static bool ui_combo_reported;
static uint32_t ui_combo_suppress_until;

static void ui_state_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGW(UNI_UI_TAG, "NVS init failed: %s", esp_err_to_name(err));
    }
}

static void ui_state_save(void)
{
    if (uni_wifi_is_busy() ||
        uni_wifi_get_state() == UNI_WIFI_OTA_RUNNING) {
        return;
    }
    nvs_handle_t h;
    if (nvs_open("uni_ui", NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    const bool persist_screen =
        (ui_screen != UI_SCREEN_LOCK && ui_screen != UI_SCREEN_SETUP);
    uint8_t screen = persist_screen ? (uint8_t)ui_screen : ui_saved_screen;
    const char *app_id = ui_saved_app;
    if (persist_screen) {
        app_id = "";
        if (ui_screen == UI_SCREEN_APP && ui_app_index >= 0 &&
            ui_app_index < UI_APP_COUNT) {
            app_id = UI_APPS[ui_app_index].id;
        }
    }
    uint8_t face = (uint8_t)ui_watch_face;
    nvs_set_u8(h, "screen", screen);
    nvs_set_str(h, "app_id", app_id);
    nvs_set_u8(h, "face", face);
    nvs_set_u8(h, "bright", (uint8_t)ui_brightness_percent);
    nvs_set_u8(h, "volume", (uint8_t)ui_volume_percent);
    nvs_commit(h);
    nvs_close(h);
    if (persist_screen) {
        ui_saved_screen = screen;
        strlcpy(ui_saved_app, app_id, sizeof(ui_saved_app));
    }
}

static void ui_state_load(void)
{
    nvs_handle_t h;
    uint8_t screen = (uint8_t)ui_screen;
    char app_id[16] = {0};
    size_t app_len = sizeof(app_id);
    uint8_t face = (uint8_t)ui_watch_face;
    uint8_t bright = (uint8_t)ui_brightness_percent;
    uint8_t volume = (uint8_t)ui_volume_percent;

    if (nvs_open("uni_ui", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, "screen", &screen);
        nvs_get_str(h, "app_id", app_id, &app_len);
        nvs_get_u8(h, "face", &face);
        nvs_get_u8(h, "bright", &bright);
        nvs_get_u8(h, "volume", &volume);
        nvs_close(h);
    }

    if (screen > UI_SCREEN_APP) {
        screen = UI_SCREEN_WATCH;
    }
    ui_saved_screen = screen;
    strlcpy(ui_saved_app, app_id, sizeof(ui_saved_app));

    if (bright >= 5 && bright <= 100) {
        ui_brightness_percent = bright;
    }
    if (ui_brightness_percent < 20) {
        ui_brightness_percent = 20;
    }
    if (volume <= 100) {
        ui_volume_percent = volume;
    }
    uni_display_raw_set_brightness(ui_brightness_level());

    if (face > UI_WATCH_FACE_DIGITS) {
        face = UI_WATCH_FACE_CLASSIC;
    }
    ui_watch_face = face;
    uni_audio_set_volume(ui_volume_percent);

    if (screen == UI_SCREEN_LAUNCHER) {
        ui_screen = UI_SCREEN_LAUNCHER;
        ui_app_index = 0;
    } else {
        ui_screen = UI_SCREEN_WATCH;
        ui_app_index = 0;
    }

    if (uni_wifi_has_ota_success()) {
        for (int i = 0; i < UI_APP_COUNT; i++) {
            if (strcmp(UI_APPS[i].id, "wifi") == 0) {
                ESP_LOGI(UNI_UI_TAG, "OTA success: opening WIFI OTA app");
                ui_set_screen(UI_SCREEN_APP, i);
                return;
            }
        }
    }
    ESP_LOGI(UNI_UI_TAG, "restore screen %d face %d", ui_screen, ui_watch_face);
}

static void ui_power_off(void)
{
    ESP_LOGW(UNI_UI_TAG, "Power off: PMU shutdown");
    if (ui_screen == UI_SCREEN_APP) {
        ui_app_exit(ui_app_index);
    } else {
        ui_app_cleanup_resources(-1);
    }
    ui_rtc_sample_t rtc_state;
    if (ui_rtc_sample_read(&rtc_state)) {
        ui_rtc_sample_log("power-off", &rtc_state);
    }
    uni_diag_journal_logf('W', "BOOTLOG",
                          "pmu shutdown screen=%d app=%d batt=%d%% %dmV",
                          ui_screen, ui_app_index, ui_battery_pct,
                          ui_battery_mv);
    ui_boot_off = true;
    ui_state_save();
    uni_display_raw_set_brightness(0);
    uni_display_raw_set_power(false);

    ui_i2c_lock();
    uint8_t cfg = 0;
    if (ui_pmu_read(0x10, &cfg, 1)) {
        ui_pmu_write(0x10, (uint8_t)(cfg | 0x01));
    }
    ui_i2c_unlock();

    vTaskDelay(pdMS_TO_TICKS(100));
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    esp_deep_sleep_start();
    while (1) {
        vTaskDelay(portMAX_DELAY);
    }
}

void uni_ui_display_on(bool on)
{
    if (on) {
        uni_display_raw_set_brightness(ui_brightness_level());
        ui_mark_all();
    } else {
        uni_display_raw_set_brightness(0);
    }
}

void uni_ui_shutdown(void)
{
    ui_power_off();
}

static void ui_boot_init(void)
{
    gpio_config_t cfg = {};
    cfg.pin_bit_mask = (1ULL << UI_BOOT_GPIO) | (1ULL << UI_POWER_GPIO);
    cfg.mode = GPIO_MODE_INPUT;
    cfg.pull_up_en = GPIO_PULLUP_ENABLE;
    cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    cfg.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&cfg);
    ui_boot_prev = gpio_get_level(UI_BOOT_GPIO) == 0;
    ui_boot_off = false;
    ui_boot_reported = ui_boot_prev;
    ui_boot_long_reported = false;
    ui_boot_events = 0;
    ui_boot_press_ms = ui_now_ms();
    ui_boot_stable = 0;
    ui_power_stable = 0;
    ui_boot_stable_prev = false;
    ui_power_stable_prev = false;
    ui_boot_stable_ms = 0;
    ui_power_stable_ms = 0;
    ui_combo_reported = false;
    ui_combo_suppress_until = 0;
}

static void ui_boot_poll(void)
{
    if (ui_boot_off) {
        return;
    }
    const bool pressed = gpio_get_level(UI_BOOT_GPIO) == 0;
    const bool released = !pressed && ui_boot_prev;
    const uint32_t now = ui_now_ms();
    if (pressed && !ui_boot_prev) {
        ui_boot_press_ms = now;
        ui_boot_reported = false;
        ui_boot_long_reported = false;
    }
    ui_boot_prev = pressed;
    const uint32_t held = (uint32_t)(now - ui_boot_press_ms);

    if (ui_screen == UI_SCREEN_APP) {
        if (pressed && !ui_boot_long_reported && !ui_combo_suppress() &&
            held >= UI_BOOT_LONG_MS) {
            ui_boot_long_reported = true;
            __atomic_fetch_or(&ui_boot_events, UNI_BOOT_LONG, __ATOMIC_RELAXED);
            ui_layout_pending = true;
        } else if (released && !ui_boot_long_reported &&
                   !ui_combo_suppress() && held >= UI_BOOT_DEBOUNCE_MS) {
            __atomic_fetch_or(&ui_boot_events, UNI_BOOT_CLICK, __ATOMIC_RELAXED);
            ui_layout_pending = true;
        }
        return;
    }

    if (!pressed || held < UI_BOOT_DEBOUNCE_MS) {
        return;
    }
    if (ui_boot_reported) {
        return;
    }
    ui_boot_reported = true;
    ui_power_off();
}

static bool ui_combo_suppress(void)
{
    if (ui_combo_reported) {
        return true;
    }
    return (int32_t)(ui_combo_suppress_until - ui_now_ms()) > 0;
}

static void ui_combo_poll(void)
{
    if (ui_boot_off) {
        return;
    }
    const bool boot_pressed = gpio_get_level(UI_BOOT_GPIO) == 0;
    const bool power_pressed = gpio_get_level(UI_POWER_GPIO) != 0;

    if (boot_pressed) {
        if (ui_boot_stable < UI_BUTTON_STABLE_COUNT) {
            ui_boot_stable++;
        }
    } else if (ui_boot_stable > 0) {
        ui_boot_stable--;
    }
    if (power_pressed) {
        if (ui_power_stable < UI_BUTTON_STABLE_COUNT) {
            ui_power_stable++;
        }
    } else if (ui_power_stable > 0) {
        ui_power_stable--;
    }

    const uint32_t now = ui_now_ms();
    const bool boot_ok = ui_boot_stable >= UI_BUTTON_STABLE_COUNT;
    const bool power_ok = ui_power_stable >= UI_BUTTON_STABLE_COUNT;
    if (boot_ok && !ui_boot_stable_prev) {
        ui_boot_stable_ms = now;
    }
    if (power_ok && !ui_power_stable_prev) {
        ui_power_stable_ms = now;
    }
    if (!boot_ok) {
        ui_boot_stable_ms = 0;
    }
    if (!power_ok) {
        ui_power_stable_ms = 0;
    }

    if (ui_screen == UI_SCREEN_APP && boot_ok && power_ok &&
        !ui_combo_reported) {
        int32_t delta =
            (int32_t)ui_boot_stable_ms - (int32_t)ui_power_stable_ms;
        if (delta < 0) {
            delta = -delta;
        }
        if (delta <= UI_BOTH_PRESS_WINDOW_MS) {
            ui_combo_reported = true;
            __atomic_fetch_or(&ui_boot_events, UNI_BOOT_BOTH,
                              __ATOMIC_RELAXED);
            ui_layout_pending = true;
            ESP_LOGI(UNI_UI_TAG, "buttons: BOOT+POWER combo");
        }
    }
    if (ui_combo_reported && !boot_ok && !power_ok) {
        ui_combo_reported = false;
        ui_combo_suppress_until = now + UI_COMBO_SUPPRESS_MS;
    }

    ui_boot_stable_prev = boot_ok;
    ui_power_stable_prev = power_ok;
}

uint8_t uni_ui_boot_event(void)
{
    return __atomic_exchange_n(&ui_boot_events, 0, __ATOMIC_RELAXED);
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
    strftime(tbuf, sizeof(tbuf), "%H:%M", &t);
    strftime(dbuf, sizeof(dbuf), "%d.%m.%Y", &t);

    if (strcmp(tbuf, ui_time_str) != 0) {
        snprintf(ui_time_str, sizeof(ui_time_str), "%s", tbuf);
        ui_layout_pending = true;
    }
    if (strcmp(dbuf, ui_date_str) != 0) {
        snprintf(ui_date_str, sizeof(ui_date_str), "%s", dbuf);
        ui_layout_pending = true;
    }
}

static uint8_t ui_bin2bcd(int v)
{
    return (uint8_t)(((v / 10) << 4) | (v % 10));
}

bool uni_settings_set_datetime(int year, int month, int day,
                               int hour, int minute)
{
    if (year < 2000 || year > 2099 || month < 1 || month > 12 ||
        day < 1 || day > 31 || hour < 0 || hour > 23 ||
        minute < 0 || minute > 59) {
        return false;
    }

    struct tm local = {};
    local.tm_year = year - 1900;
    local.tm_mon = month - 1;
    local.tm_mday = day;
    local.tm_hour = hour;
    local.tm_min = minute;
    local.tm_sec = 0;
    local.tm_isdst = 0;
    const time_t epoch = mktime(&local);

    struct timeval tv = {};
    tv.tv_sec = epoch;
    settimeofday(&tv, NULL);

    if (!ui_rtc_dev) {
        ui_update_time();
        return false;
    }

    struct tm utc;
    gmtime_r(&epoch, &utc);
    const uint8_t regs[8] = {
        0x04,
        ui_bin2bcd(utc.tm_sec),
        ui_bin2bcd(utc.tm_min),
        ui_bin2bcd(utc.tm_hour),
        ui_bin2bcd(utc.tm_mday),
        (uint8_t)utc.tm_wday,
        ui_bin2bcd(utc.tm_mon + 1),
        ui_bin2bcd(utc.tm_year % 100),
    };

    ui_i2c_lock();
    const bool ok = i2c_master_transmit(ui_rtc_dev, regs, sizeof(regs), 50) == ESP_OK;
    ui_i2c_unlock();
    ui_update_time();
    ui_rtc_sample_t rtc_state;
    if (ui_rtc_sample_read(&rtc_state)) {
        ui_rtc_sample_log("set", &rtc_state);
    }
    ESP_LOGI(UNI_UI_TAG, "RTC set: %04d-%02d-%02d %02d:%02d MSK (%s)",
             year, month, day, hour, minute, ok ? "ok" : "i2c fail");
    return ok;
}

bool uni_settings_sync_rtc_from_system(void)
{
    ui_update_time();
    if (!ui_rtc_dev) {
        return false;
    }

    const time_t now = time(NULL);
    struct tm utc;
    gmtime_r(&now, &utc);
    const uint8_t regs[8] = {
        0x04,
        ui_bin2bcd(utc.tm_sec),
        ui_bin2bcd(utc.tm_min),
        ui_bin2bcd(utc.tm_hour),
        ui_bin2bcd(utc.tm_mday),
        (uint8_t)utc.tm_wday,
        ui_bin2bcd(utc.tm_mon + 1),
        ui_bin2bcd(utc.tm_year % 100),
    };

    ui_i2c_lock();
    const bool ok = i2c_master_transmit(ui_rtc_dev, regs, sizeof(regs), 50) == ESP_OK;
    ui_i2c_unlock();
    ui_rtc_sample_t rtc_state;
    if (ui_rtc_sample_read(&rtc_state)) {
        ui_rtc_sample_log("ntp-set", &rtc_state);
    }
    ESP_LOGI(UNI_UI_TAG, "RTC synced from system time: %04d-%02d-%02d %02d:%02d:%02d UTC (%s)",
             utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday, utc.tm_hour,
             utc.tm_min, utc.tm_sec, ok ? "ok" : "i2c fail");
    return ok;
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

static bool ui_app_back_swipe(const ui_app_t *app, int x, int y)
{
    if (!app || !ui_app_touch_capture || ui_screen == UI_SCREEN_WATCH ||
        !ui_back_snap || !ui_back_prev) {
        return false;
    }
    const bool priority =
        app->back_priority && app->back_priority(&ui_app_ctx);
    if (ui_app_touch_id != 0 && !priority) {
        return false;
    }
    const int dx = x - ui_app_touch_start_x;
    const int dy = y - ui_app_touch_start_y;
    if (dx <= 40 || dx <= abs(dy)) {
        return false;
    }

    app->on_touch(&ui_app_ctx, UI_TOUCH_CANCEL, ui_app_touch_id,
                  ui_app_touch_start_x, ui_app_touch_start_y, 0, 0);
    ui_app_touch_capture = false;

    ui_touch_start_x = ui_app_touch_start_x;
    ui_touch_start_y = ui_app_touch_start_y;
    ui_touch_start_us = ui_app_touch_start_us;
    ui_touch_last_x = ui_app_touch_start_x;
    ui_touch_last_y = ui_app_touch_start_y;
    ui_touch_last_us = ui_app_touch_start_us;
    ui_touch_vx = 0;
    ui_touch_vy = 0;
    ui_touch_active = true;
    ui_touch_prev = true;
    ui_touch_ignore = false;
    ui_scroll_owned = false;
    ui_scroll_dragging = false;
    ui_gesture_dragging = true;
    ui_gesture_axis = 1;
    ui_edge_zone = UI_EDGE_NONE;
    const bool animate_back = !priority ||
                              (app->flags & UI_APP_FLAG_BACK_ANIM);
    if (animate_back) {
        ui_back_start(false);
        ui_back_dx = dx;
    }
    return true;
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

static void ui_touch_system_screen(const uni_touch_sample_t &s,
                                   const unitem *items, int count,
                                   void (*press)(uint16_t),
                                   void (*release)(uint16_t))
{
    if (s.down && !ui_touch_prev) {
        ui_touch_start_x = s.x;
        ui_touch_start_y = s.y;
        ui_touch_start_us = s.t_us;
        ui_touch_last_x = s.x;
        ui_touch_last_y = s.y;
        ui_touch_last_us = s.t_us;
        const uint16_t id =
            (items && count > 0) ? ui_hit_test(items, count, s.x, s.y) : 0;
        press(id);
        ui_touch_prev = true;
    } else if (!s.down && ui_touch_prev) {
        const uint16_t id =
            (items && count > 0) ? ui_hit_test(items, count, s.x, s.y) : 0;
        release(id);
        ui_touch_prev = false;
    }
}

static void ui_touch_poll(void)
{
    uni_touch_sample_t s;
    if (ui_fwd_active) {
        while (ui_touch_take(&s)) {
        }
        ui_app_touch_capture = false;
        ui_touch_prev = false;
        return;
    }
    while (ui_touch_take(&s)) {
        ui_layout_pending = true;
        if (ui_screen == UI_SCREEN_LOCK) {
            ui_payticket_kick();
            ui_touch_system_screen(s, ui_sys_draw_items, ui_sys_draw_count,
                                   ui_payticket_press, ui_payticket_release);
            ui_last_interaction_ms = ui_now_ms();
            continue;
        }
        if (ui_screen == UI_SCREEN_SETUP) {
            ui_touch_system_screen(s, ui_sys_draw_items, ui_sys_draw_count,
                                   ui_payticket_setup_press,
                                   ui_payticket_setup_release);
            ui_last_interaction_ms = ui_now_ms();
            continue;
        }
        const ui_app_t *app = ui_screen == UI_SCREEN_APP
                                  ? ui_app_at(ui_app_index) : NULL;
        if (app && app->on_touch) {
            if (!ui_app_touch_capture && s.down && !ui_touch_prev) {
                const uint16_t id = ui_hit_test(ui_app_draw_items,
                                               ui_app_draw_count, s.x, s.y);
                if (app->on_touch(&ui_app_ctx, UI_TOUCH_DOWN, id,
                                  s.x, s.y, 0, 0)) {
                    ui_app_touch_capture = true;
                    ui_app_touch_id = id;
                    ui_app_touch_start_x = s.x;
                    ui_app_touch_start_y = s.y;
                    ui_app_touch_start_us = s.t_us;
                    ui_touch_prev = true;
                    ui_last_interaction_ms = ui_now_ms();
                    continue;
                }
            } else if (ui_app_touch_capture && s.down) {
                if (ui_app_back_swipe(app, s.x, s.y)) {
                    ui_last_interaction_ms = ui_now_ms();
                    continue;
                }
                app->on_touch(&ui_app_ctx, UI_TOUCH_MOVE, ui_app_touch_id,
                              s.x, s.y,
                              s.x - ui_app_touch_start_x,
                              s.y - ui_app_touch_start_y);
                ui_touch_prev = true;
                ui_last_interaction_ms = ui_now_ms();
                continue;
            } else if (ui_app_touch_capture && !s.down) {
                app->on_touch(&ui_app_ctx, UI_TOUCH_UP, ui_app_touch_id,
                              s.x, s.y,
                              s.x - ui_app_touch_start_x,
                              s.y - ui_app_touch_start_y);
                ui_app_touch_capture = false;
                ui_touch_prev = false;
                ui_last_interaction_ms = ui_now_ms();
                continue;
            }
        }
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
                    ui_aod_since_ms = 0;
                    ui_touch_ignore = true;
                    ui_bh_pp_wake_pending = true;
                    uni_display_raw_set_brightness(ui_brightness_level());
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
                    } else if (!ui_touch_ignore && ui_gesture_axis == 1 &&
                        tdx > 0 && ui_screen != UI_SCREEN_WATCH) {
                        ui_back_start(false);
                        ui_back_dx = tdx;
                    } else if (ui_gesture_axis == 2 &&
                               (ui_screen == UI_SCREEN_LAUNCHER ||
                                ui_current_app_has(UI_APP_FLAG_SCROLL)) &&
                               ui_edge_zone != UI_EDGE_TOP) {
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
                        } else {
                            const ui_app_t *back_app =
                                ui_screen == UI_SCREEN_APP
                                    ? ui_app_at(ui_app_index)
                                    : nullptr;
                            const bool easy_back =
                                back_app &&
                                (back_app->flags & UI_APP_FLAG_BACK_EASY);
                            const int back_px = easy_back ? 60 : UI_W / 3;
                            if (dx > back_px || ui_touch_vx > 600) {
                                ui_go_back();
                            } else {
                                ui_mark_all();
                            }
                        }
                    } else if (ui_gesture_dragging) {
                        bool swipe_handled = false;
                        if (ui_screen == UI_SCREEN_APP &&
                            abs(dx) > 30 && abs(dx) > abs(dy)) {
                            const ui_app_t *app = ui_app_at(ui_app_index);
                            const uint16_t id = ui_hit_test(ui_app_draw_items,
                                                           ui_app_draw_count,
                                                           s.x, s.y);
                            if (app && app->on_swipe &&
                                app->on_swipe(&ui_app_ctx, id, dx, dy)) {
                                swipe_handled = true;
                            }
                        }
                        if (!swipe_handled) {
                            if (ui_gesture_axis == 1 && dx > 36) {
                                ui_go_back();
                            } else if (ui_gesture_axis == 2 &&
                                       ui_edge_zone == UI_EDGE_TOP && dy > 60) {
                                ui_set_screen(UI_SCREEN_WATCH, 0);
                            } else if (ui_gesture_axis == 2 &&
                                       ui_screen == UI_SCREEN_WATCH && dy < -60) {
                                ui_set_screen(UI_SCREEN_LAUNCHER, 0);
                            }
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
    unitem_image(ui_watch_items, &ui_watch_item_count, 0, 0, UI_W, UI_H,
                 watch_digits_face_bin_start, UI_W * 2, 0);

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

    static int ui_digits_prev_sec = -1;
    if (!ui_snapshot_mode && now.tm_sec != ui_digits_prev_sec) {
        ui_digits_prev_sec = now.tm_sec;
        ui_mark_damage(START_X - 2, START_Y - 2,
                       START_X + TOTAL_W + 1, START_Y + CELL_H + 1);
    }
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
    const int shown_pct = ui_battery_anim_pct(pct);
    if (shown_pct > 0) {
        uint16_t bcol = pct > 50 ? ui_rgb565be(0, 255, 0)
                       : pct > 30 ? ui_rgb565be(255, 165, 0)
                                  : ui_rgb565be(255, 0, 0);
        unitem_rect(ui_watch_items, &ui_watch_item_count,
                    bx + 5, by + 5, (40 * shown_pct) / 100, 21, bcol);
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

typedef struct {
    const int8_t *pts;
    uint8_t count;
    bool closed;
} ui_neon_path_t;

typedef struct {
    const ui_neon_path_t *paths;
    uint8_t count;
} ui_neon_digit_t;

static const int8_t neon_d0_0[] = {55, 49, 52, 67, 45, 80, 35, 85, 25, 80, 18, 67, 15, 49, 18, 31, 25, 18, 35, 13, 45, 18, 52, 31};
static const ui_neon_path_t neon_p0[] = {
    {neon_d0_0, 12, true},
};

static const int8_t neon_d1_0[] = {42, 18, 42, 86};
static const int8_t neon_d1_1[] = {32, 28, 42, 18};
static const ui_neon_path_t neon_p1[] = {
    {neon_d1_0, 2, false},
    {neon_d1_1, 2, false},
};

static const int8_t neon_d2_0[] = {16, 24, 24, 14, 48, 14, 57, 23, 54, 37, 20, 76, 15, 85, 58, 85};
static const ui_neon_path_t neon_p2[] = {
    {neon_d2_0, 8, false},
};

static const int8_t neon_d3_0[] = {18, 16, 52, 16, 58, 26, 57, 38, 44, 49, 57, 60, 58, 72, 50, 84, 16, 84};
static const ui_neon_path_t neon_p3[] = {
    {neon_d3_0, 9, false},
};

static const int8_t neon_d4_0[] = {48, 14, 16, 62, 62, 62};
static const int8_t neon_d4_1[] = {48, 14, 48, 86};
static const ui_neon_path_t neon_p4[] = {
    {neon_d4_0, 3, false},
    {neon_d4_1, 2, false},
};

static const int8_t neon_d5_0[] = {58, 14, 22, 14, 18, 45, 45, 45, 58, 57, 56, 74, 42, 85, 16, 85};
static const ui_neon_path_t neon_p5[] = {
    {neon_d5_0, 8, false},
};

static const int8_t neon_d6_0[] = {50, 14, 28, 18, 17, 34, 14, 56, 17, 76, 32, 86, 50, 84, 58, 70, 54, 55, 44, 49, 28, 50, 17, 59};
static const ui_neon_path_t neon_p6[] = {
    {neon_d6_0, 12, false},
};

static const int8_t neon_d7_0[] = {14, 14, 58, 14, 34, 86};
static const ui_neon_path_t neon_p7[] = {
    {neon_d7_0, 3, false},
};

static const int8_t neon_d8_0[] = {54, 28, 51, 36, 44, 41, 35, 43, 26, 41, 19, 36, 16, 28, 19, 21, 25, 15, 35, 13, 44, 15, 51, 20};
static const int8_t neon_d8_1[] = {56, 69, 53, 78, 46, 85, 35, 88, 25, 85, 17, 78, 14, 69, 17, 60, 24, 53, 35, 50, 46, 53, 53, 59};
static const ui_neon_path_t neon_p8[] = {
    {neon_d8_0, 12, true},
    {neon_d8_1, 12, true},
};

static const int8_t neon_d9_0[] = {54, 30, 51, 38, 44, 44, 35, 46, 26, 44, 19, 38, 16, 30, 19, 22, 25, 16, 35, 14, 44, 16, 51, 22};
static const int8_t neon_d9_1[] = {54, 30, 54, 84};
static const ui_neon_path_t neon_p9[] = {
    {neon_d9_0, 12, true},
    {neon_d9_1, 2, false},
};

static const ui_neon_digit_t UI_NEON_DIGITS[10] = {
    {neon_p0, 1},
    {neon_p1, 2},
    {neon_p2, 1},
    {neon_p3, 1},
    {neon_p4, 2},
    {neon_p5, 1},
    {neon_p6, 1},
    {neon_p7, 1},
    {neon_p8, 2},
    {neon_p9, 2},
};

enum {
    UI_NEON_GHOST,
    UI_NEON_GLOW,
    UI_NEON_MID,
    UI_NEON_CORE,
};

static int ui_neon_xf(int v, int center, float scale)
{
    return center + (int)(((float)(v - center) * scale) + (v >= center ? 0.5f : -0.5f));
}

static void ui_neon_stroke(ui_canvas_t *c, int x0, int y0, int x1, int y1,
                           float scale, int center_x, int center_y,
                           int radius, uint16_t color)
{
    const int dx = abs(x1 - x0);
    const int dy = abs(y1 - y0);
    const int len = dx > dy ? dx : dy;
    const int step = radius >= 8 ? radius / 2 : (radius >= 4 ? 2 : 1);
    int n = len / step;
    if (n < 1) {
        n = 1;
    }

    for (int i = 0; i <= n; i++) {
        const int px = x0 + (x1 - x0) * i / n;
        const int py = y0 + (y1 - y0) * i / n;
        ui_fill_circle(c, ui_neon_xf(px, center_x, scale),
                       ui_neon_xf(py, center_y, scale), radius, color);
    }
}

static void ui_neon_path(ui_canvas_t *c, const ui_neon_path_t *path,
                         int ox, int oy, float scale,
                         int center_x, int center_y, int radius, uint16_t color)
{
    const int segments = path->closed ? path->count : path->count - 1;
    for (int i = 0; i < segments; i++) {
        const int j = (i + 1) % path->count;
        ui_neon_stroke(c, ox + path->pts[i * 2], oy + path->pts[i * 2 + 1],
                       ox + path->pts[j * 2], oy + path->pts[j * 2 + 1],
                       scale, center_x, center_y, radius, color);
    }
}

static void ui_neon_digit(ui_canvas_t *c, int ox, int oy, float scale,
                          int center_x, int center_y, char ch, int pass)
{
    int radius;
    uint16_t color;

    if (pass == UI_NEON_GHOST) {
        radius = 7;
        color = UI_COL_NEON_GHOST;
    } else if (pass == UI_NEON_GLOW) {
        radius = 13;
        color = UI_COL_NEON_GLOW;
    } else if (pass == UI_NEON_MID) {
        radius = 6;
        color = UI_COL_NEON_MID;
    } else {
        radius = 4;
        color = UI_COL_FG;
    }

    const ui_neon_digit_t *digit = &UI_NEON_DIGITS[ch - '0'];
    for (int i = 0; i < digit->count; i++) {
        ui_neon_path(c, &digit->paths[i], ox, oy, scale,
                     center_x, center_y, radius, color);
    }
}

static void ui_neon_dot(ui_canvas_t *c, int x, int y, float scale,
                        int center_x, int center_y, int pass)
{
    int radius;
    uint16_t color;
    uint8_t alpha;

    if (pass == UI_NEON_GHOST) {
        radius = 10;
        color = UI_COL_NEON_GHOST;
        alpha = 255;
    } else if (pass == UI_NEON_GLOW) {
        radius = 18;
        color = UI_COL_NEON_GLOW;
        alpha = 255;
    } else if (pass == UI_NEON_MID) {
        radius = 8;
        color = UI_COL_NEON_MID;
        alpha = 255;
    } else {
        radius = 4;
        color = UI_COL_FG;
        alpha = 255;
    }

    const int cx = ui_neon_xf(x, center_x, scale);
    const int cy = ui_neon_xf(y, center_y, scale);
    for (int dy = -radius; dy <= radius; dy++) {
        for (int dx = -radius; dx <= radius; dx++) {
            if (dx * dx + dy * dy > radius * radius) {
                continue;
            }
            if (alpha == 255) {
                ui_blend_px(c, cx + dx, cy + dy, __builtin_bswap16(color), 255);
            } else {
                ui_blend_px(c, cx + dx, cy + dy, __builtin_bswap16(color), alpha);
            }
        }
    }
}

static void ui_neon_time_pass(ui_canvas_t *c, int x, int y, float scale,
                              int center_x, int center_y, int pass)
{
    int cursor = x;

    for (const char *p = ui_time_str; *p; p++) {
        if (*p >= '0' && *p <= '9') {
            ui_neon_digit(c, cursor, y, scale, center_x, center_y,
                          *p, pass);
            cursor += CLOCK_DIGIT_W + CLOCK_GAP;
        } else if (*p == ':') {
            ui_neon_dot(c, cursor + CLOCK_COLON_W / 2, y + 32,
                        scale, center_x, center_y, pass);
            ui_neon_dot(c, cursor + CLOCK_COLON_W / 2, y + 66,
                        scale, center_x, center_y, pass);
            cursor += CLOCK_COLON_W + CLOCK_GAP;
        }
    }
}

static void ui_neon_clock_draw(ui_canvas_t *c, int x, int y, int w, int h)
{
    (void)w;
    (void)h;
    const int center_x = x + CLOCK_W / 2;
    const int center_y = y + CLOCK_H / 2;

    ui_neon_time_pass(c, x, y, 1.12f, center_x, center_y, UI_NEON_GHOST);
    ui_neon_time_pass(c, x, y, 1.0f, center_x, center_y, UI_NEON_GLOW);
    ui_neon_time_pass(c, x, y, 1.0f, center_x, center_y, UI_NEON_MID);
    ui_neon_time_pass(c, x, y, 1.0f, center_x, center_y, UI_NEON_CORE);
}

typedef struct {
    uint16_t *rgb;
    uint8_t *alpha;
    int x0;
    int y0;
} ui_neon_sprite_t;

static void ui_neon_spr_blit(ui_neon_sprite_t *s, const slip_glyph_t *g,
                             int x, int y, uint16_t color, uint8_t alpha_scale)
{
    for (int row = 0; row < g->h; row++) {
        const int gy = y + row;
        if (gy < s->y0 || gy >= s->y0 + NEON_SPRITE_H) {
            continue;
        }
        for (int col = 0; col < g->w; col++) {
            const int gx = x + col;
            if (gx < s->x0 || gx >= s->x0 + NEON_SPRITE_W) {
                continue;
            }
            const uint8_t v = g->mask[(size_t)row * g->w + col];
            if (v == 0) {
                continue;
            }
            const uint8_t a = (uint8_t)(((uint16_t)v * alpha_scale + 127) / 255);
            if (a == 0) {
                continue;
            }
            const int lx = gx - s->x0;
            const int ly = gy - s->y0;
            const size_t i = (size_t)ly * NEON_SPRITE_W + lx;
            if (a >= s->alpha[i]) {
                s->rgb[i] = color;
                s->alpha[i] = a;
            }
        }
    }
}

static uint8_t *ui_neon_cache;
static uint32_t ui_neon_cache_tag;
static bool ui_neon_cache_valid;

static bool ui_neon_cache_build(uint32_t tag)
{
    const size_t pixels = (size_t)NEON_SPRITE_W * NEON_SPRITE_H;
    if (!ui_neon_cache) {
        ui_neon_cache = (uint8_t *)heap_caps_malloc(pixels * 3, MALLOC_CAP_SPIRAM);
        if (!ui_neon_cache) {
            return false;
        }
    }

    ui_neon_sprite_t s = {
        (uint16_t *)ui_neon_cache,
        ui_neon_cache + pixels * 2,
        NEON_SPRITE_X,
        NEON_SPRITE_Y,
    };
    memset(s.alpha, 0, pixels);

    int glyph[5];
    int pos[5];
    int count = 0;
    int cursor = 0;

    for (const char *p = ui_time_str; *p && count < 5; p++) {
        int idx = -1;
        if (*p >= '0' && *p <= '9') {
            idx = *p - '0';
        } else if (*p == ':') {
            idx = 10;
        }
        if (idx < 0) {
            continue;
        }
        glyph[count] = idx;
        pos[count] = cursor;
        count++;
        cursor += slip_glyphs[idx].advance - 8;
    }

    if (count == 0) {
        ui_neon_cache_tag = tag;
        ui_neon_cache_valid = true;
        return true;
    }

    int minx = 10000;
    int maxx = -10000;
    for (int i = 0; i < count; i++) {
        const slip_glyph_t *g = &slip_glyphs[glyph[i]];
        const int x = pos[i] + g->ofs_x;
        if (x < minx) minx = x;
        if (x + g->w > maxx) maxx = x + g->w;
    }
    const int start = (UI_W - (maxx - minx)) / 2 - minx;
    const int baseline = 428;

    const uint16_t ghost = __builtin_bswap16(UI_COL_NEON_GHOST);
    const uint16_t glow = __builtin_bswap16(UI_COL_NEON_GLOW);
    const uint16_t mid = __builtin_bswap16(UI_COL_NEON_MID);
    const uint16_t core = __builtin_bswap16(UI_COL_FG);

    for (int i = 0; i < count; i++) {
        const slip_glyph_t *g = &slip_glyphs[glyph[i]];
        ui_neon_spr_blit(&s, g, start + pos[i] + g->ofs_x + 6,
                         baseline + g->ofs_y + 6, ghost, 80);
    }

    for (int k = 0; k < 24; k++) {
        const float a = 6.2831853f * (float)k / 24.0f;
        const int dx = (int)roundf(cosf(a) * 12.0f);
        const int dy = (int)roundf(sinf(a) * 12.0f);
        for (int i = 0; i < count; i++) {
            const slip_glyph_t *g = &slip_glyphs[glyph[i]];
            ui_neon_spr_blit(&s, g, start + pos[i] + g->ofs_x + dx,
                             baseline + g->ofs_y + dy, glow, 140);
        }
    }

    for (int k = 0; k < 16; k++) {
        const float a = 6.2831853f * (float)k / 16.0f;
        const int dx = (int)roundf(cosf(a) * 5.0f);
        const int dy = (int)roundf(sinf(a) * 5.0f);
        for (int i = 0; i < count; i++) {
            const slip_glyph_t *g = &slip_glyphs[glyph[i]];
            ui_neon_spr_blit(&s, g, start + pos[i] + g->ofs_x + dx,
                             baseline + g->ofs_y + dy, mid, 220);
        }
    }

    for (int i = 0; i < count; i++) {
        const slip_glyph_t *g = &slip_glyphs[glyph[i]];
        ui_neon_spr_blit(&s, g, start + pos[i] + g->ofs_x,
                         baseline + g->ofs_y, core, 255);
    }

    ui_neon_cache_tag = tag;
    ui_neon_cache_valid = true;
    return true;
}

[[maybe_unused]] static void ui_neon_cache_update(uint32_t tag)
{
    if (ui_neon_cache_valid && ui_neon_cache_tag == tag) {
        return;
    }
    if (ui_neon_cache_build(tag)) {
        ui_neon_cache_valid = true;
    }
}

static void ui_const_line(ui_canvas_t *c, int x0, int y0, int x1, int y1)
{
    int dx = abs(x1 - x0);
    int sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0);
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    const uint16_t rgb = __builtin_bswap16(UI_COL_CONST_LINE);

    for (;;) {
        ui_blend_px(c, x0, y0, rgb, 150);
        if (x0 == x1 && y0 == y1) {
            break;
        }
        const int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

static void ui_const_node(ui_canvas_t *c, int cx, int cy, bool accent)
{
    const uint16_t glow = __builtin_bswap16(accent ? UI_COL_CYAN : UI_COL_CONST_GLOW);
    for (int dy = -5; dy <= 5; dy++) {
        for (int dx = -5; dx <= 5; dx++) {
            const int d2 = dx * dx + dy * dy;
            if (d2 > 25 || d2 == 0) {
                continue;
            }
            const uint8_t alpha = (uint8_t)(70 * (25 - d2) / 25);
            ui_blend_px(c, cx + dx, cy + dy, glow, alpha);
        }
    }
    ui_fill_circle(c, cx, cy, 2, accent ? UI_COL_CYAN : UI_COL_FG);
    ui_fill_circle(c, cx, cy, 1, UI_COL_FG);
}

static void ui_const_digit(ui_canvas_t *c, int ox, int oy, char ch, int digit)
{
    const uint8_t *glyph = ui_glyph(ch);
    bool lit[UI_FONT_W][UI_FONT_H] = {};

    for (int col = 0; col < UI_FONT_W; col++) {
        for (int row = 0; row < UI_FONT_H; row++) {
            lit[col][row] = (glyph[col] & (1u << row)) != 0;
        }
    }

    for (int col = 0; col < UI_FONT_W; col++) {
        for (int row = 0; row < UI_FONT_H; row++) {
            if (!lit[col][row]) {
                continue;
            }
            const int cx = ox + col * CLOCK_CELL + CLOCK_CELL / 2;
            const int cy = oy + row * CLOCK_CELL + CLOCK_CELL / 2;
            if (col + 1 < UI_FONT_W && lit[col + 1][row]) {
                ui_const_line(c, cx, cy,
                              cx + CLOCK_CELL, cy);
            }
            if (row + 1 < UI_FONT_H && lit[col][row + 1]) {
                ui_const_line(c, cx, cy,
                              cx, cy + CLOCK_CELL);
            }
        }
    }

    for (int col = 0; col < UI_FONT_W; col++) {
        for (int row = 0; row < UI_FONT_H; row++) {
            if (!lit[col][row]) {
                continue;
            }
            const int cx = ox + col * CLOCK_CELL + CLOCK_CELL / 2;
            const int cy = oy + row * CLOCK_CELL + CLOCK_CELL / 2;
            const bool accent = ((row * 3 + col + digit * 5) % 9) == 0;
            ui_const_node(c, cx, cy, accent);
        }
    }
}

static void ui_constellation_draw(ui_canvas_t *c, int x, int y, int w, int h)
{
    (void)w;
    (void)h;
    int cursor = x;
    int digit = 0;

    for (const char *p = ui_time_str; *p; p++) {
        if (*p >= '0' && *p <= '9') {
            ui_const_digit(c, cursor, y, *p, digit++);
            cursor += CLOCK_DIGIT_W + CLOCK_GAP;
        } else if (*p == ':') {
            ui_const_node(c, cursor + CLOCK_COLON_W / 2,
                          y + 2 * CLOCK_CELL + CLOCK_CELL / 2, true);
            ui_const_node(c, cursor + CLOCK_COLON_W / 2,
                          y + 4 * CLOCK_CELL + CLOCK_CELL / 2, true);
            cursor += CLOCK_COLON_W + CLOCK_GAP;
        }
    }
}

static uint32_t ui_constellation_tag(void)
{
    uint32_t h = 2166136261u;
    for (const char *p = ui_time_str; *p; p++) {
        h ^= (uint8_t)*p;
        h *= 16777619u;
    }
    return h;
}

#define UI_GALAXY_STARS 900
#define UI_GALAXY_CX 205
#define UI_GALAXY_CY 225
#define UI_GALAXY_RX 480
#define UI_GALAXY_RY 260
#define UI_GALAXY_PERIOD_US 16667u

typedef struct {
    float r;
    float angle;
    float speed;
    float phase;
    uint8_t bright;
    uint8_t size;
    uint16_t color;
} ui_galaxy_star_t;

static ui_galaxy_star_t *ui_galaxy_stars;
static int16_t ui_galaxy_px[UI_GALAXY_STARS];
static int16_t ui_galaxy_py[UI_GALAXY_STARS];
static uint8_t ui_galaxy_pa[UI_GALAXY_STARS];
static uint8_t ui_galaxy_ps[UI_GALAXY_STARS];
static uint16_t ui_galaxy_band_start[UI_NBANDS + 1];
static uint16_t ui_galaxy_band_items[UI_GALAXY_STARS];
static uint32_t ui_galaxy_pos_tag;
#define UI_SIN_N 256
static float ui_sin_lut[UI_SIN_N];
static bool ui_galaxy_pos_ready;
static bool ui_galaxy_ready;
static uint32_t ui_galaxy_seed = 0x51A7C0DEu;

static uint32_t ui_galaxy_rand(void)
{
    ui_galaxy_seed = ui_galaxy_seed * 1664525u + 1013904223u;
    return ui_galaxy_seed;
}

static inline uint16_t ui_galaxy_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static const uint16_t UI_GALAXY_COLORS[3] = {
    ui_galaxy_rgb(150, 18, 18),
    ui_galaxy_rgb(30, 85, 210),
    ui_galaxy_rgb(235, 205, 35),
};

static void ui_galaxy_init(void)
{
    if (ui_galaxy_ready) {
        return;
    }
    for (int i = 0; i < UI_SIN_N; i++) {
        ui_sin_lut[i] = sinf(6.2831853f * (float)i / (float)UI_SIN_N);
    }
    if (!ui_galaxy_stars) {
        ui_galaxy_stars = (ui_galaxy_star_t *)heap_caps_malloc(
            sizeof(ui_galaxy_star_t) * UI_GALAXY_STARS,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!ui_galaxy_stars) {
            ESP_LOGW(UNI_UI_TAG, "galaxy: no PSRAM");
            return;
        }
    }
    const int core_count = 100;
    const int per_arm = (UI_GALAXY_STARS - core_count) / 4;
    for (int i = 0; i < UI_GALAXY_STARS; i++) {
        ui_galaxy_star_t *s = &ui_galaxy_stars[i];
        if (i < core_count) {
            s->r = 0.03f + (float)(ui_galaxy_rand() % 1000) / 1000.0f * 0.20f;
            s->angle = (float)(ui_galaxy_rand() % 6283) / 1000.0f;
            s->bright = (uint8_t)(205 + ui_galaxy_rand() % 50);
            s->size = (uint8_t)(1 + ui_galaxy_rand() % 3);
        } else {
            const int j = i - core_count;
            const bool field = (j % 11) == 0;
            if (field) {
                s->r = 0.18f + (float)(ui_galaxy_rand() % 1000) / 1000.0f * 0.82f;
                s->angle = (float)(ui_galaxy_rand() % 6283) / 1000.0f;
                s->bright = (uint8_t)(60 + ui_galaxy_rand() % 70);
                s->size = (uint8_t)(1 + ui_galaxy_rand() % 2);
            } else {
                const int arm = j % 4;
                const int k = j / 4;
                float t = (float)(k + 1) / (float)per_arm;
                s->r = 0.10f + 0.90f * sqrtf(t);
                s->angle = (float)arm * 1.5707963f +
                           2.90f * logf(1.0f + s->r * 3.0f) +
                           ((float)(ui_galaxy_rand() % 1000) / 1000.0f - 0.5f) * 0.24f;
                s->bright = (uint8_t)(110 + ui_galaxy_rand() % 120 +
                                      (s->r < 0.35f ? 20 : 0));
                s->size = ((ui_galaxy_rand() % 100) < 8)
                              ? (uint8_t)(4 + ui_galaxy_rand() % 7)
                              : (uint8_t)(1 + ui_galaxy_rand() % 3);
            }
        }
        s->speed = 0.035f + 0.16f / (0.25f + s->r);
        s->phase = (float)(ui_galaxy_rand() % 6283) / 1000.0f;
        s->color = ((ui_galaxy_rand() % 100) < 10)
                       ? UI_GALAXY_COLORS[ui_galaxy_rand() % 3]
                       : 0xFFFF;
    }
    ui_galaxy_ready = true;
}

static inline float ui_sin_tab(float x)
{
    x *= (float)UI_SIN_N / 6.2831853f;
    const int raw = (int)x;
    const float f = x - (float)raw;
    const int i = raw & (UI_SIN_N - 1);
    const float a = ui_sin_lut[i];
    const float b = ui_sin_lut[(i + 1) & (UI_SIN_N - 1)];
    return a + (b - a) * f;
}

static inline float ui_cos_tab(float x)
{
    return ui_sin_tab(x + 1.5707963f);
}

static void ui_galaxy_update_positions(void)
{
    if (!ui_galaxy_stars) {
        return;
    }
    const uint32_t tag = ui_anim_us / UI_GALAXY_PERIOD_US;
    if (ui_galaxy_pos_ready && tag == ui_galaxy_pos_tag) {
        return;
    }
    float dt = (float)UI_GALAXY_PERIOD_US / 1000000.0f;
    if (ui_galaxy_pos_ready) {
        const uint32_t steps = tag - ui_galaxy_pos_tag;
        dt *= (float)steps;
        if (dt > 0.10f) {
            dt = 0.10f;
        }
    } else {
        dt = 0.0f;
    }
    ui_galaxy_pos_tag = tag;
    const float two_pi = 6.2831853f;
    for (int i = 0; i < UI_GALAXY_STARS; i++) {
        ui_galaxy_star_t *s = &ui_galaxy_stars[i];
        s->angle += s->speed * dt;
        if (s->angle >= two_pi) {
            s->angle -= two_pi;
        }
        s->phase += 1.7f * dt;
        if (s->phase >= two_pi) {
            s->phase -= two_pi;
        }
        ui_galaxy_px[i] = (int16_t)(UI_GALAXY_CX +
                                    (int)(ui_cos_tab(s->angle) * s->r * UI_GALAXY_RX));
        ui_galaxy_py[i] = (int16_t)(UI_GALAXY_CY +
                                    (int)(ui_sin_tab(s->angle) * s->r * UI_GALAXY_RY));
        const float tw = 0.86f + 0.14f * ui_sin_tab(s->phase);
        ui_galaxy_pa[i] = (uint8_t)(s->bright * tw);
        ui_galaxy_ps[i] = s->size;
    }

    uint16_t counts[UI_NBANDS] = {};
    for (int i = 0; i < UI_GALAXY_STARS; i++) {
        int band = ui_galaxy_py[i] / UI_BAND;
        if (band < 0) band = 0;
        if (band >= UI_NBANDS) band = UI_NBANDS - 1;
        counts[band]++;
    }
    uint16_t total = 0;
    for (int b = 0; b < UI_NBANDS; b++) {
        ui_galaxy_band_start[b] = total;
        total += counts[b];
    }
    ui_galaxy_band_start[UI_NBANDS] = total;
    uint16_t fill[UI_NBANDS];
    memcpy(fill, ui_galaxy_band_start, sizeof(fill));
    for (int i = 0; i < UI_GALAXY_STARS; i++) {
        int band = ui_galaxy_py[i] / UI_BAND;
        if (band < 0) band = 0;
        if (band >= UI_NBANDS) band = UI_NBANDS - 1;
        ui_galaxy_band_items[fill[band]++] = (uint16_t)i;
    }
    ui_galaxy_pos_ready = true;
}

static void ui_galaxy_draw(ui_canvas_t *c)
{
    if (!ui_galaxy_stars) {
        return;
    }
    int first = 0;
    int last = UI_GALAXY_STARS;
    bool banded = false;
    if (c->y1 - c->y0 + 1 <= UI_BAND) {
        const int band = c->y0 / UI_BAND;
        if (band >= 0 && band < UI_NBANDS) {
            first = ui_galaxy_band_start[band];
            last = ui_galaxy_band_start[band + 1];
            banded = true;
        }
    }
    for (int k = first; k < last; k++) {
        const int i = banded ? ui_galaxy_band_items[k] : k;
        const int x = ui_galaxy_px[i];
        const int y = ui_galaxy_py[i];
        const int r = ui_galaxy_ps[i] - 1;
        if (x < c->x0 - r || x > c->x1 + r ||
            y < c->y0 - r || y > c->y1 + r) {
            continue;
        }
        const int alpha = ui_galaxy_pa[i];
        const uint16_t color = ui_galaxy_stars[i].color;
        if (r <= 2) {
            for (int dy = -r; dy <= r; dy++) {
                for (int dx = -r; dx <= r; dx++) {
                    const int d = abs(dx) + abs(dy);
                    if (d <= r) {
                        const uint8_t a = (d == 0) ? (uint8_t)alpha
                                                  : (uint8_t)(alpha / (2 + d));
                        ui_blend_px(c, x + dx, y + dy, color, a);
                    }
                }
            }
        } else {
            for (int d = 0; d <= r; d++) {
                const uint8_t a = (uint8_t)(alpha / (1 + d / 2));
                ui_blend_px(c, x + d, y, color, a);
                ui_blend_px(c, x - d, y, color, a);
                ui_blend_px(c, x, y + d, color, a);
                ui_blend_px(c, x, y - d, color, a);
            }
        }
    }
}

static uint16_t ui_battery_bar_color(int pct)
{
    if (pct >= 100) {
        return UI_COL_BLUE;
    }
    if (pct >= 60) {
        return UI_COL_BATT_GREEN;
    }
    if (pct >= 20) {
        return UI_COL_BATT_YELLOW;
    }
    return UI_COL_BATT_RED;
}

static int ui_battery_anim_pct(int pct)
{
    if (!ui_battery_charging || pct >= 100) {
        return pct;
    }
    const uint32_t period = 3333333u;
    const uint32_t elapsed = ui_anim_us - ui_battery_anim_start_us;
    const float phase = 0.5f - 0.5f * cosf(6.2831853f *
                                             (float)(elapsed % period) / (float)period);
    return pct + (int)((float)(100 - pct) * phase + 0.5f);
}

static inline uint32_t ui_bh_atomic_load(uint32_t *p)
{
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}

static inline void ui_bh_atomic_store(uint32_t *p, uint32_t v)
{
    __atomic_store_n(p, v, __ATOMIC_RELEASE);
}

static void ui_bh_notify(void)
{
    if (ui_bh_task_handle) {
        xTaskNotifyGive(ui_bh_task_handle);
    }
}

static bool ui_bh_header_valid(const ui_bh_header_t *h, uint64_t max_size)
{
    if (h->magic != UI_BH_MAGIC || h->version != 1) {
        return false;
    }
    if (h->format != 0 && h->format != 2) {
        return false;
    }
    if (h->width == 0 || h->height == 0 || h->width > 1024 || h->height > 1024) {
        return false;
    }
    if (h->frames == 0 || h->frames > 4096) {
        return false;
    }
    uint64_t need = (uint64_t)h->width * h->height;
    if (h->format == 2) {
        need += UI_BH_PALETTE_BYTES;
    } else {
        need *= 2u;
    }
    if (h->frame_bytes < need || h->frame_bytes > (1024u * 1024u)) {
        return false;
    }
    const uint64_t total = (uint64_t)UI_BH_HEADER_SIZE +
                           (uint64_t)h->frames * h->frame_bytes;
    return total <= max_size;
}

static void ui_bh_free_slots(void)
{
    for (int i = 0; i < UI_BH_SLOTS_MAX; i++) {
        if (ui_bh_slots[i]) {
            heap_caps_free(ui_bh_slots[i]);
            ui_bh_slots[i] = NULL;
        }
    }
    ui_bh_slot_count = 0;
}

static bool ui_bh_alloc_slots(uint32_t frame_bytes)
{
    ui_bh_free_slots();
    int target = (int)((700u * 1024u) / frame_bytes);
    if (target > UI_BH_SLOTS_MAX) {
        target = UI_BH_SLOTS_MAX;
    }
    if (target < UI_BH_SLOTS_MIN) {
        target = UI_BH_SLOTS_MIN;
    }
    for (int attempt = target; attempt >= UI_BH_SLOTS_MIN; attempt--) {
        int got = 0;
        for (int i = 0; i < attempt; i++) {
            uint8_t *p = (uint8_t *)heap_caps_malloc(
                frame_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!p) {
                break;
            }
            ui_bh_slots[i] = p;
            got++;
        }
        if (got == attempt) {
            ui_bh_slot_count = attempt;
            for (int i = 0; i < UI_BH_SLOTS_MAX; i++) {
                ui_bh_atomic_store(&ui_bh_slot_seq[i], 0xFFFFFFFFu);
            }
            return true;
        }
        for (int i = 0; i < got; i++) {
            heap_caps_free(ui_bh_slots[i]);
            ui_bh_slots[i] = NULL;
        }
    }
    return false;
}

static bool ui_bh_read_full(int fd, void *buf, size_t len)
{
    uint8_t *p = (uint8_t *)buf;
    size_t got = 0;
    while (got < len) {
        const ssize_t r = read(fd, p + got, len - got);
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (r == 0) {
            return false;
        }
        got += (size_t)r;
    }
    return true;
}

static int ui_bh_open_asset(const char *path, ui_bh_header_t *hdr,
                             uint64_t *out_size)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        ESP_LOGW(UNI_UI_TAG, "sd: open %s failed (%d)", path, errno);
        return -1;
    }
    const off_t end = lseek(fd, 0, SEEK_END);
    if (end < 0 || lseek(fd, 0, SEEK_SET) < 0) {
        close(fd);
        return -1;
    }
    if (!ui_bh_read_full(fd, ui_bh_hdr_buf, UI_BH_HEADER_SIZE)) {
        ESP_LOGW(UNI_UI_TAG, "sd: cannot read asset header");
        close(fd);
        return -1;
    }
    memcpy(hdr, ui_bh_hdr_buf, sizeof(*hdr));
    if (!ui_bh_header_valid(hdr, (uint64_t)end)) {
        ESP_LOGW(UNI_UI_TAG,
                 "sd: bad asset %s magic=%08lx v=%u f=%u %ux%u frames=%u "
                 "frame_bytes=%lu size=%llu",
                 path, (unsigned long)hdr->magic, hdr->version, hdr->format,
                 hdr->width, hdr->height, hdr->frames,
                 (unsigned long)hdr->frame_bytes, (unsigned long long)end);
        close(fd);
        return -1;
    }
    *out_size = (uint64_t)end;
    return fd;
}

static void ui_faces_lock_take(void)
{
    if (ui_faces_lock) {
        xSemaphoreTake(ui_faces_lock, portMAX_DELAY);
    }
}

static void ui_faces_lock_give(void)
{
    if (ui_faces_lock) {
        xSemaphoreGive(ui_faces_lock);
    }
}

static bool ui_faces_has_bin_ext(const char *name)
{
    const size_t len = strlen(name);
    if (len <= 4) {
        return false;
    }
    const char *e = name + len - 4;
    return e[0] == '.' && tolower((unsigned char)e[1]) == 'b' &&
           tolower((unsigned char)e[2]) == 'i' &&
           tolower((unsigned char)e[3]) == 'n';
}

static int ui_faces_ci_cmp(const char *a, const char *b)
{
    while (*a && *b) {
        const int ca = tolower((unsigned char)*a++);
        const int cb = tolower((unsigned char)*b++);
        if (ca != cb) {
            return ca - cb;
        }
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

static void ui_faces_strcpy(char *dst, size_t cap, const char *src)
{
    if (!dst || cap == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void ui_faces_make_name(const char *file, char *out, size_t out_size)
{
    if (!out || out_size == 0) {
        return;
    }
    out[0] = '\0';
    const size_t len = strlen(file);
    const size_t stem = ui_faces_has_bin_ext(file) ? len - 4 : len;
    if (stem == 0) {
        return;
    }
    const size_t max_full = 28;
    if (stem > max_full && out_size > 8) {
        size_t cut = max_full - 3;
        if (cut >= out_size - 3) {
            cut = out_size - 4;
        }
        while (cut > 1 && (((unsigned char)file[cut] & 0xC0) == 0x80)) {
            cut--;
        }
        if (cut >= out_size - 3) {
            cut = out_size - 4;
        }
        memcpy(out, file, cut);
        out[cut] = '\0';
        strncat(out, "...", out_size - strlen(out) - 1);
    } else {
        size_t n = stem;
        if (n >= out_size) {
            n = out_size - 1;
        }
        memcpy(out, file, n);
        out[n] = '\0';
    }
}

static bool ui_faces_validate_file(const char *path)
{
    const int fd = open(path, O_RDONLY);
    if (fd < 0) {
        return false;
    }
    const off_t end = lseek(fd, 0, SEEK_END);
    ui_bh_header_t hdr;
    bool ok = false;
    if (end > 0 && lseek(fd, 0, SEEK_SET) >= 0 &&
        ui_bh_read_full(fd, &hdr, sizeof(hdr))) {
        ok = ui_bh_header_valid(&hdr, (uint64_t)end);
    }
    close(fd);
    return ok;
}

static void ui_faces_fix_active_locked(void)
{
    int found = -1;
    for (int i = 0; i < ui_faces_count; i++) {
        if (ui_faces_ci_cmp(ui_bh_active_path, ui_faces_paths[i]) == 0) {
            found = i;
            break;
        }
    }
    if (found < 0 && ui_faces_count > 0) {
        found = 0;
        for (int i = 0; i < ui_faces_count; i++) {
            if (strcmp(ui_faces_paths[i], UI_FACE_GALAXY_PATH) != 0) {
                found = i;
                break;
            }
        }
        if (strcmp(ui_faces_paths[found], UI_FACE_GALAXY_PATH) != 0) {
            ESP_LOGW(UNI_UI_TAG, "faces: selected asset missing, using %s",
                     ui_faces_paths[found]);
        } else {
            ESP_LOGI(UNI_UI_TAG, "faces: no SD assets, using Галактика");
        }
    }
    ui_faces_active = found;
    if (found >= 0) {
        ui_faces_strcpy(ui_bh_active_path, sizeof(ui_bh_active_path),
                        ui_faces_paths[found]);
    }
}

static void ui_faces_scan_locked(void)
{
    int count = 0;
    DIR *dir = opendir(UI_BH_FACES_DIR);
    if (dir) {
        struct dirent *de;
        while (count < UI_FACES_MAX - 1 && (de = readdir(dir)) != nullptr) {
            const char *name = de->d_name;
            if (!name || name[0] == '.' || !ui_faces_has_bin_ext(name)) {
                continue;
            }
            if (de->d_type == DT_DIR) {
                continue;
            }
            char path[UI_FACE_PATH_MAX];
            const int n =
                snprintf(path, sizeof(path), "%s/%s", UI_BH_FACES_DIR, name);
            if (n <= 0 || n >= (int)sizeof(path)) {
                continue;
            }
            if (!ui_faces_validate_file(path)) {
                continue;
            }
            ui_faces_strcpy(ui_faces_paths[count],
                            sizeof(ui_faces_paths[count]), path);
            ui_faces_make_name(name, ui_faces_names[count],
                               sizeof(ui_faces_names[count]));
            if (ui_faces_ci_cmp(ui_faces_names[count], "mermaid1") == 0 ||
                ui_faces_ci_cmp(ui_faces_names[count], "mermaid") == 0) {
                ui_faces_strcpy(ui_faces_names[count],
                                sizeof(ui_faces_names[count]), "Русалка");
            }
            count++;
        }
        closedir(dir);
    }
    if (count < UI_FACES_MAX - 1 && ui_faces_validate_file(UI_BH_SD_PATH)) {
        ui_faces_strcpy(ui_faces_paths[count],
                        sizeof(ui_faces_paths[count]), UI_BH_SD_PATH);
        ui_faces_strcpy(ui_faces_names[count],
                        sizeof(ui_faces_names[count]), "Кот в шляпе");
        count++;
    }
    for (int i = 1; i < count; i++) {
        char key_path[UI_FACE_PATH_MAX];
        char key_name[UI_FACE_NAME_MAX];
        ui_faces_strcpy(key_path, sizeof(key_path), ui_faces_paths[i]);
        ui_faces_strcpy(key_name, sizeof(key_name), ui_faces_names[i]);
        int j = i - 1;
        while (j >= 0) {
            int cmp = ui_faces_ci_cmp(ui_faces_names[j], key_name);
            if (cmp == 0) {
                cmp = ui_faces_ci_cmp(ui_faces_paths[j], key_path);
            }
            if (cmp <= 0) {
                break;
            }
            ui_faces_strcpy(ui_faces_paths[j + 1],
                            sizeof(ui_faces_paths[j + 1]),
                            ui_faces_paths[j]);
            ui_faces_strcpy(ui_faces_names[j + 1],
                            sizeof(ui_faces_names[j + 1]),
                            ui_faces_names[j]);
            j--;
        }
        ui_faces_strcpy(ui_faces_paths[j + 1],
                        sizeof(ui_faces_paths[j + 1]), key_path);
        ui_faces_strcpy(ui_faces_names[j + 1],
                        sizeof(ui_faces_names[j + 1]), key_name);
    }
    if (count < UI_FACES_MAX) {
        ui_faces_strcpy(ui_faces_paths[count],
                        sizeof(ui_faces_paths[count]), UI_FACE_GALAXY_PATH);
        ui_faces_strcpy(ui_faces_names[count],
                        sizeof(ui_faces_names[count]), "Галактика");
        count++;
    }
    ui_faces_count = count;
    ui_faces_fix_active_locked();
    ESP_LOGI(UNI_UI_TAG, "faces: %d assets, active %d (%s)", ui_faces_count,
             ui_faces_active, ui_bh_active_path);
}

static void ui_bh_nvs_load_face_path(void)
{
    nvs_handle_t h;
    if (nvs_open("uni_ui", NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    char buf[UI_FACE_PATH_MAX];
    size_t len = sizeof(buf);
    if (nvs_get_str(h, "face_path", buf, &len) == ESP_OK && buf[0]) {
        ui_faces_strcpy(ui_bh_active_path, sizeof(ui_bh_active_path), buf);
    }
    nvs_close(h);
}

static void ui_bh_nvs_save_face_path(void)
{
    nvs_handle_t h;
    if (nvs_open("uni_ui", NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_str(h, "face_path", ui_bh_active_path);
    nvs_commit(h);
    nvs_close(h);
}

int uni_faces_refresh(void)
{
    ui_faces_lock_take();
    ui_faces_scan_locked();
    const int count = ui_faces_count;
    ui_faces_lock_give();
    return count;
}

int uni_faces_count(void)
{
    ui_faces_lock_take();
    const int count = ui_faces_count;
    ui_faces_lock_give();
    return count;
}

bool uni_faces_get_name(int index, char *name, int name_len)
{
    if (!name || name_len <= 0) {
        return false;
    }
    name[0] = '\0';
    ui_faces_lock_take();
    const bool ok = index >= 0 && index < ui_faces_count;
    if (ok) {
        ui_faces_strcpy(name, (size_t)name_len, ui_faces_names[index]);
    }
    ui_faces_lock_give();
    return ok;
}

int uni_faces_active(void)
{
    ui_faces_lock_take();
    const int active = ui_faces_active;
    ui_faces_lock_give();
    return active;
}

bool uni_faces_select(int index)
{
    ui_faces_lock_take();
    if (index < 0 || index >= ui_faces_count || !ui_faces_paths[index][0]) {
        ui_faces_lock_give();
        return false;
    }
    const bool changed =
        strcmp(ui_bh_active_path, ui_faces_paths[index]) != 0;
    if (changed) {
        ui_faces_strcpy(ui_bh_active_path, sizeof(ui_bh_active_path),
                        ui_faces_paths[index]);
        const uint32_t gen =
            __atomic_load_n(&ui_bh_reload_gen, __ATOMIC_RELAXED) + 1u;
        __atomic_store_n(&ui_bh_reload_gen, gen, __ATOMIC_RELEASE);
        ui_bh_nvs_save_face_path();
    }
    ui_faces_active = index;
    ui_faces_lock_give();
    if (changed) {
        ui_bh_notify();
    }
    return true;
}

static bool ui_faces_get_active_path(char *out, size_t out_size)
{
    ui_faces_lock_take();
    const bool ok = ui_faces_count > 0 && ui_faces_active >= 0 &&
                    ui_faces_active < ui_faces_count && out_size > 0;
    if (ok) {
        ui_faces_strcpy(out, out_size, ui_faces_paths[ui_faces_active]);
    }
    ui_faces_lock_give();
    return ok;
}

static bool ui_bh_mount_sd_locked(void)
{
    if (ui_bh_card) {
        return true;
    }

    gpio_config_t d3 = {};
    d3.pin_bit_mask = 1ULL << 17;
    d3.mode = GPIO_MODE_INPUT;
    d3.pull_up_en = GPIO_PULLUP_ENABLE;
    d3.pull_down_en = GPIO_PULLDOWN_DISABLE;
    d3.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&d3);

    esp_vfs_fat_mount_config_t mcfg = {};
    mcfg.format_if_mount_failed = false;
    mcfg.max_files = 4;
    mcfg.allocation_unit_size = 16 * 1024;

    sdmmc_card_t *card = NULL;
    {
        sdmmc_host_t host = SDMMC_HOST_DEFAULT();
        host.slot = SDMMC_HOST_SLOT_1;
        host.max_freq_khz = SDMMC_FREQ_HIGHSPEED;
        sdmmc_slot_config_t slot = {};
        slot.clk = GPIO_NUM_2;
        slot.cmd = GPIO_NUM_1;
        slot.d0 = GPIO_NUM_3;
        slot.d1 = GPIO_NUM_NC;
        slot.d2 = GPIO_NUM_NC;
        slot.d3 = GPIO_NUM_NC;
        slot.d4 = GPIO_NUM_NC;
        slot.d5 = GPIO_NUM_NC;
        slot.d6 = GPIO_NUM_NC;
        slot.d7 = GPIO_NUM_NC;
        slot.cd = SDMMC_SLOT_NO_CD;
        slot.wp = SDMMC_SLOT_NO_WP;
        slot.width = 1;
        slot.flags = 0;
        const esp_err_t err = esp_vfs_fat_sdmmc_mount(
            UI_BH_MOUNT_POINT, &host, &slot, &mcfg, &card);
        if (err == ESP_OK) {
            ui_bh_card = card;
            ESP_LOGI(UNI_UI_TAG, "sd: mounted %.8s via sdmmc 1-bit, %llu MB",
                     card->cid.name,
                     (unsigned long long)(((uint64_t)card->csd.capacity *
                                           card->csd.sector_size) >>
                                          20));
            return true;
        }
        ESP_LOGD(UNI_UI_TAG, "sd: sdmmc mount failed: %s",
                 esp_err_to_name(err));
    }

    if (!ui_bh_spi3_ready) {
        spi_bus_config_t bus = {};
        bus.mosi_io_num = GPIO_NUM_1;
        bus.miso_io_num = GPIO_NUM_3;
        bus.sclk_io_num = GPIO_NUM_2;
        bus.quadwp_io_num = GPIO_NUM_NC;
        bus.quadhd_io_num = GPIO_NUM_NC;
        bus.max_transfer_sz = 4096;
        const esp_err_t err =
            spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_CH_AUTO);
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            ESP_LOGD(UNI_UI_TAG, "sd: spi3 init failed: %s",
                     esp_err_to_name(err));
            return false;
        }
        ui_bh_spi3_ready = true;
    }
    {
        sdmmc_host_t host = SDSPI_HOST_DEFAULT();
        host.slot = SPI3_HOST;
        host.max_freq_khz = 400;
        sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
        slot.gpio_cs = GPIO_NUM_17;
        slot.gpio_cd = SDSPI_SLOT_NO_CD;
        slot.gpio_wp = SDSPI_SLOT_NO_WP;
        slot.host_id = SPI3_HOST;
        const esp_err_t err = esp_vfs_fat_sdspi_mount(
            UI_BH_MOUNT_POINT, &host, &slot, &mcfg, &card);
        if (err == ESP_OK) {
            const esp_err_t cerr =
                card->host.set_card_clk(card->host.slot, 20000);
            if (cerr != ESP_OK) {
                ESP_LOGW(UNI_UI_TAG, "sd: cannot raise spi clock: %s",
                         esp_err_to_name(cerr));
            }
            ui_bh_card = card;
            ESP_LOGI(UNI_UI_TAG, "sd: mounted %.8s via sdspi, %llu MB",
                     card->cid.name,
                     (unsigned long long)(((uint64_t)card->csd.capacity *
                                           card->csd.sector_size) >>
                                          20));
            return true;
        }
        ESP_LOGD(UNI_UI_TAG, "sd: sdspi mount failed: %s",
                 esp_err_to_name(err));
    }
    return false;
}

static bool ui_bh_mount_sd(void)
{
    ui_faces_lock_take();
    const bool ok = ui_bh_mount_sd_locked();
    ui_faces_lock_give();
    return ok;
}

static void ui_bh_unmount_sd(void)
{
    ui_faces_lock_take();
    if (ui_bh_card) {
        const esp_err_t err =
            esp_vfs_fat_sdcard_unmount(UI_BH_MOUNT_POINT, ui_bh_card);
        if (err != ESP_OK) {
            ESP_LOGW(UNI_UI_TAG, "sd: unmount failed: %s",
                     esp_err_to_name(err));
        }
        ui_bh_card = NULL;
    }
    ui_faces_lock_give();
}

static uint32_t ui_bh_sequence_frame(uint32_t seq)
{
    const uint32_t n = ui_bh_frame_count;
    if (n <= 1) {
        return 0;
    }
    if (ui_bh_mode != 2) {
        return seq % n;
    }
    const uint32_t span = 2u * (n - 1u);
    const uint32_t pos = seq % span;
    return pos < n ? pos : span - pos;
}

static void ui_bh_task(void *arg)
{
    (void)arg;
    ui_faces_lock_take();
    ui_bh_nvs_load_face_path();
    ui_faces_lock_give();

    bool mount_warned = false;
    uint32_t last_mount_warn_ms = 0;
    bool assets_warned = false;
    uint32_t last_assets_warn_ms = 0;
    for (;;) {
        if (!ui_bh_mount_sd()) {
            const uint32_t now = ui_now_ms();
            if (!mount_warned ||
                (uint32_t)(now - last_mount_warn_ms) >= 60000u) {
                ESP_LOGW(UNI_UI_TAG, "sd: not mounted");
                last_mount_warn_ms = now;
                mount_warned = true;
            }
            vTaskDelay(pdMS_TO_TICKS(3000));
            continue;
        }
        mount_warned = false;
        (void)uni_faces_refresh();

        const uint32_t load_gen =
            __atomic_load_n(&ui_bh_reload_gen, __ATOMIC_ACQUIRE);
        char path[UI_FACE_PATH_MAX];
        if (!ui_faces_get_active_path(path, sizeof(path))) {
            const uint32_t now = ui_now_ms();
            if (!assets_warned ||
                (uint32_t)(now - last_assets_warn_ms) >= 60000u) {
                ESP_LOGW(UNI_UI_TAG,
                         "sd: no watch-face assets -> galaxy fallback");
                last_assets_warn_ms = now;
                assets_warned = true;
            }
            ui_bh_atomic_store(&ui_bh_ready, 0);
            ui_bh_unmount_sd();
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }
        assets_warned = false;
        if (strcmp(path, UI_FACE_GALAXY_PATH) == 0) {
            ui_bh_atomic_store(&ui_bh_ready, 0);
            ESP_LOGI(UNI_UI_TAG, "sd: galaxy background selected");
            while (__atomic_load_n(&ui_bh_reload_gen, __ATOMIC_ACQUIRE) ==
                   load_gen) {
                vTaskDelay(pdMS_TO_TICKS(100));
            }
            continue;
        }
        ui_bh_header_t hdr;
        uint64_t file_size = 0;
        const int fd = ui_bh_open_asset(path, &hdr, &file_size);
        if (fd < 0) {
            ESP_LOGW(UNI_UI_TAG, "sd: cannot open %s -> galaxy fallback",
                     path);
            ui_bh_atomic_store(&ui_bh_ready, 0);
            ui_bh_unmount_sd();
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }
        if (!ui_bh_alloc_slots(hdr.frame_bytes)) {
            ESP_LOGW(UNI_UI_TAG,
                     "sd: cannot allocate frame buffers (%lu bytes/frame)",
                     (unsigned long)hdr.frame_bytes);
            close(fd);
            ui_bh_atomic_store(&ui_bh_ready, 0);
            ui_bh_unmount_sd();
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }
        ui_bh_src_w = hdr.width;
        ui_bh_src_h = hdr.height;
        ui_bh_frame_count = hdr.frames;
        ui_bh_frame_bytes = hdr.frame_bytes;
        ui_bh_format = (uint8_t)hdr.format;
        ui_bh_mode = (uint8_t)(hdr.reserved[1] & 0xFFu);
        ui_bh_loop_ms = hdr.reserved[0] ? hdr.reserved[0] : 5000u;
        if (ui_bh_mode != 0 && ui_bh_mode != 2) {
            ESP_LOGW(UNI_UI_TAG, "sd: asset mode %u played as sequence",
                     (unsigned)ui_bh_mode);
        } else if (ui_bh_mode == 2) {
            ESP_LOGI(UNI_UI_TAG, "sd: ping-pong mode");
        }

        uint32_t next_seq;
        if (ui_bh_mode == 2 && ui_bh_frame_count > 1) {
            next_seq = 0;
        } else {
            uint64_t total_us;
            portENTER_CRITICAL(&ui_bh_time_mux);
            total_us = ui_bh_total_us;
            portEXIT_CRITICAL(&ui_bh_time_mux);
            next_seq =
                (uint32_t)((total_us * ui_bh_frame_count) /
                           ((uint64_t)ui_bh_loop_ms * 1000ull));
        }
        ui_bh_atomic_store(&ui_bh_want_seq, next_seq);
        ui_bh_atomic_store(&ui_bh_display_seq, next_seq);
        for (int i = 0; i < UI_BH_SLOTS_MAX; i++) {
            ui_bh_atomic_store(&ui_bh_slot_seq[i], 0xFFFFFFFFu);
        }

        off_t cur_pos = UI_BH_HEADER_SIZE;
        uint32_t read_frames = 0;
        uint32_t read_avg_us = 0;
        uint32_t read_max_us = 0;
        int64_t stats_t0 = esp_timer_get_time();
        bool first = true;
        bool failed = false;
        bool switched = false;

        for (;;) {
            if (__atomic_load_n(&ui_bh_reload_gen, __ATOMIC_ACQUIRE) !=
                load_gen) {
                switched = true;
                break;
            }
            const uint32_t disp = ui_bh_atomic_load(&ui_bh_display_seq);
            if ((int32_t)(next_seq - disp) >= ui_bh_slot_count) {
                ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(20));
                continue;
            }
            const uint32_t idx = ui_bh_sequence_frame(next_seq);
            const off_t off = (off_t)UI_BH_HEADER_SIZE +
                              (off_t)idx * (off_t)ui_bh_frame_bytes;
            if (off != cur_pos) {
                if (lseek(fd, off, SEEK_SET) < 0) {
                    failed = true;
                    break;
                }
                cur_pos = off;
            }
            const int slot = (int)(next_seq % (uint32_t)ui_bh_slot_count);
            ui_bh_atomic_store(&ui_bh_slot_seq[slot], 0xFFFFFFFFu);
            const int64_t t0 = esp_timer_get_time();
            if (!ui_bh_read_full(fd, ui_bh_slots[slot], ui_bh_frame_bytes)) {
                failed = true;
                break;
            }
            const int64_t t1 = esp_timer_get_time();
            cur_pos += (off_t)ui_bh_frame_bytes;
            ui_bh_atomic_store(&ui_bh_slot_seq[slot], next_seq);

            if (first) {
                first = false;
                ui_bh_atomic_store(&ui_bh_ready, 1);
                ESP_LOGI(UNI_UI_TAG,
                         "sd: asset %s %ux%u, %u frames, %lu bytes/frame, "
                         "fmt %u, loop %lu ms, slots %d, start %lu",
                         path, ui_bh_src_w, ui_bh_src_h,
                         ui_bh_frame_count, (unsigned long)ui_bh_frame_bytes,
                         ui_bh_format, (unsigned long)ui_bh_loop_ms,
                         ui_bh_slot_count, (unsigned long)next_seq);
            }

            const uint32_t us = (uint32_t)(t1 - t0);
            read_frames++;
            read_avg_us += us;
            if (us > read_max_us) {
                read_max_us = us;
            }
            if (t1 - stats_t0 >= 5000000) {
                ESP_LOGD(UNI_UI_TAG,
                         "sd: read %lu frames, avg %lu us, max %lu us",
                         (unsigned long)read_frames,
                         (unsigned long)(read_avg_us / read_frames),
                         (unsigned long)read_max_us);
                stats_t0 = t1;
                read_frames = 0;
                read_avg_us = 0;
                read_max_us = 0;
            }
            next_seq++;
        }

        if (switched) {
            ESP_LOGI(UNI_UI_TAG, "sd: switching asset");
        } else if (failed) {
            ESP_LOGW(UNI_UI_TAG, "sd: read failed -> galaxy fallback");
        }
        ui_bh_atomic_store(&ui_bh_ready, 0);
        close(fd);
        vTaskDelay(pdMS_TO_TICKS(150));
        ui_bh_free_slots();
        if (!switched) {
            ui_bh_unmount_sd();
            vTaskDelay(pdMS_TO_TICKS(3000));
        }
    }
}

static const uint8_t *ui_bh_pick(uint32_t *out_seq)
{
    const uint32_t us = ui_anim_us;
    uint64_t total_us;
    portENTER_CRITICAL(&ui_bh_time_mux);
    if (!ui_bh_time_init) {
        ui_bh_time_init = true;
        ui_bh_total_us = us;
        ui_bh_last_anim_us = us;
    } else {
        const uint32_t d = us - ui_bh_last_anim_us;
        ui_bh_last_anim_us = us;
        if (d < 1000000u) {
            ui_bh_total_us += d;
        } else {
            ui_bh_total_us = us;
        }
    }
    total_us = ui_bh_total_us;
    portEXIT_CRITICAL(&ui_bh_time_mux);

    if (!ui_bh_atomic_load(&ui_bh_ready)) {
        ui_bh_display_valid = false;
        return NULL;
    }

    const uint16_t frames = ui_bh_frame_count;
    const uint32_t loop_ms = ui_bh_loop_ms ? ui_bh_loop_ms : 5000u;
    uint32_t want;
    if (ui_bh_mode == 2 && frames > 1) {
        const uint32_t gen =
            __atomic_load_n(&ui_bh_reload_gen, __ATOMIC_ACQUIRE);
        if (gen != ui_bh_pp_gen) {
            ui_bh_pp_gen = gen;
            ui_bh_pp_cycle = 0;
            ui_bh_pp_wake_pending = false;
            if (!ui_aod && ui_screen == UI_SCREEN_WATCH) {
                ui_last_interaction_ms = ui_now_ms();
            }
        }
        if (ui_bh_pp_wake_pending) {
            ui_bh_pp_wake_pending = false;
            ui_bh_pp_cycle++;
        }
        uint32_t elapsed = ui_now_ms() - ui_last_interaction_ms;
        if (elapsed > UI_WATCH_DIM_MS) {
            elapsed = UI_WATCH_DIM_MS;
        }
        uint32_t idx = (uint32_t)(
            ((uint64_t)elapsed * frames) / UI_WATCH_DIM_MS);
        if (idx >= frames) {
            idx = frames - 1u;
        }
        want = ui_bh_pp_cycle * (uint32_t)(frames - 1u) + idx;
    } else {
        want =
            (uint32_t)((total_us * frames) / ((uint64_t)loop_ms * 1000ull));
    }
    ui_bh_atomic_store(&ui_bh_want_seq, want);

    const int n = ui_bh_slot_count;
    if (n <= 0) {
        ui_bh_display_valid = false;
        return NULL;
    }

    uint32_t disp = ui_bh_atomic_load(&ui_bh_display_seq);
    if (ui_bh_display_valid) {
        const int dslot = (int)(disp % (uint32_t)n);
        if (ui_bh_atomic_load(&ui_bh_slot_seq[dslot]) != disp) {
            ui_bh_display_valid = false;
        }
    }

    uint32_t best_seq = 0;
    bool have_best = false;
    for (int i = 0; i < n; i++) {
        const uint32_t s = ui_bh_atomic_load(&ui_bh_slot_seq[i]);
        if (s == 0xFFFFFFFFu) {
            continue;
        }
        if (ui_bh_display_valid && (int32_t)(s - disp) <= 0) {
            continue;
        }
        if ((int32_t)(s - want) > 0) {
            continue;
        }
        if (!have_best || (int32_t)(s - best_seq) > 0) {
            best_seq = s;
            have_best = true;
        }
    }

    uint32_t use_seq;
    if (have_best) {
        use_seq = best_seq;
    } else if (ui_bh_display_valid) {
        use_seq = disp;
    } else {
        return NULL;
    }
    const int slot = (int)(use_seq % (uint32_t)n);
    if (ui_bh_atomic_load(&ui_bh_slot_seq[slot]) != use_seq) {
        ui_bh_display_valid = false;
        return NULL;
    }
    if (!ui_bh_display_valid || use_seq != disp) {
        ui_bh_atomic_store(&ui_bh_display_seq, use_seq);
        ui_bh_display_valid = true;
        ui_bh_notify();
    }
    *out_seq = use_seq;
    return ui_bh_slots[slot];
}

static void ui_watch_layout(void)
{
    if (ui_watch_face == UI_WATCH_FACE_DIGITS) {
        ui_watch_digits_layout();
        return;
    }
    ui_watch_item_count = 0;
    unitem_rect(ui_watch_items, &ui_watch_item_count, 0, 0, UI_W, UI_H, UI_COL_BG);

    bool bh_drawn = false;
#if UI_WATCH_BG == UI_WATCH_BG_BLACKHOLE
    {
        uint32_t frame_seq = 0;
        const uint8_t *frame = ui_bh_pick(&frame_seq);
        if (frame) {
            const int stride =
                ui_bh_format == 0 ? (int)ui_bh_src_w * 2 : (int)ui_bh_src_w;
            unitem *it = unitem_image_scaled(
                ui_watch_items, &ui_watch_item_count, 0, UI_BH_Y,
                UI_BH_WIDTH, UI_BH_HEIGHT, ui_bh_src_w, ui_bh_src_h, frame,
                stride, ui_bh_format);
            if (it) {
                it->tag = frame_seq;
                unitem_commit(it);
                bh_drawn = true;
            }
        }
    }
#endif
    if (!bh_drawn) {
        const uint32_t gtag =
            (ui_anim_us / UI_GALAXY_PERIOD_US) * UI_GALAXY_PERIOD_US;
        unitem_galaxy(ui_watch_items, &ui_watch_item_count,
                      0, 0, UI_W, UI_H, gtag);
    }

#if UI_CLOCK_STYLE == UI_CLOCK_STYLE_NEON
    const uint32_t clock_tag = ui_constellation_tag();
    ui_neon_cache_update(clock_tag);
    if (ui_neon_cache_valid) {
        unitem *it = unitem_image(ui_watch_items, &ui_watch_item_count,
                                  NEON_SPRITE_X, NEON_SPRITE_Y,
                                  NEON_SPRITE_W, NEON_SPRITE_H,
                                  ui_neon_cache, NEON_SPRITE_W * 2, 1);
        if (it) {
            it->tag = clock_tag;
            unitem_commit(it);
        }
    } else {
        unitem_neon_clock(ui_watch_items, &ui_watch_item_count,
                          (UI_W - CLOCK_W) / 2, CLOCK_Y, CLOCK_W, CLOCK_H,
                          clock_tag);
    }
#else
    unitem_constellation(ui_watch_items, &ui_watch_item_count,
                         (UI_W - CLOCK_W) / 2, CLOCK_Y, CLOCK_W, CLOCK_H,
                         ui_constellation_tag());
#endif

    const int dw = ui_text_width(ui_date_str, 3);
    unitem_text(ui_watch_items, &ui_watch_item_count,
                (UI_W - dw) / 2, 450, 3, UI_COL_DIM, ui_date_str);

    const int pct = ui_battery_pct < 0 ? 0 : (ui_battery_pct > 100 ? 100 : ui_battery_pct);
    const int shown_pct = ui_battery_anim_pct(pct);
    const int min_w = UI_W / 4;
    const int bat_w = min_w + (UI_W - min_w) * shown_pct / 100;
    unitem_rect(ui_watch_items, &ui_watch_item_count,
                0, UI_BATT_BAR_Y, bat_w, UI_BATT_BAR_H, ui_battery_bar_color(pct));
}

static void ui_draw_watch(ui_canvas_t *c)
{
    unitem_draw_all(ui_watch_items, ui_watch_item_count, c);
    ui_draw_status_bar(c);
}

static void ui_watch_mark_dynamic(void)
{
    ui_mark_damage(0, 0, UI_W - 1, 240);
    ui_mark_damage(0, 350, UI_W - 1, 480);
}

static void ui_tile_rect(int i, int *x, int *y, int *w, int *h)
{
    const int col = i % 2;
    const int row = i / 2;
    *w = UI_LAUNCH_CARD_W;
    *h = UI_LAUNCH_CARD_H;
    *x = UI_LAUNCH_MARGIN_X + col * (UI_LAUNCH_CARD_W + UI_LAUNCH_GAP_X);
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
                    x, y, w, 3, UI_APPS[i].color);
        if (strcmp(UI_APPS[i].id, "ttcounter") == 0) {
            constexpr int ICON_W = 56;
            constexpr int ICON_H = 56;
            unitem_image(ui_launcher_items, &ui_launcher_item_count,
                         x + 8, y + (h - ICON_H) / 2, ICON_W, ICON_H,
                         ttc_icon_bin_start, ICON_W * 2, 1);
        } else if (strcmp(UI_APPS[i].id, "agent") == 0) {
            constexpr int ICON_W = 56;
            constexpr int ICON_H = 56;
            unitem_image(ui_launcher_items, &ui_launcher_item_count,
                         x + 8, y + (h - ICON_H) / 2, ICON_W, ICON_H,
                         hermes_icon_bin_start, ICON_W * 2, 1);
        } else if (strcmp(UI_APPS[i].id, "selector") == 0) {
            constexpr int ICON_W = 56;
            constexpr int ICON_H = 56;
            unitem_image(ui_launcher_items, &ui_launcher_item_count,
                         x + 8, y + (h - ICON_H) / 2, ICON_W, ICON_H,
                         proxy_icon_bin_start, ICON_W * 2, 1);
        } else if (strcmp(UI_APPS[i].id, "wifi") == 0) {
            constexpr int ICON_W = 56;
            constexpr int ICON_H = 56;
            unitem_image(ui_launcher_items, &ui_launcher_item_count,
                         x + 8, y + (h - ICON_H) / 2, ICON_W, ICON_H,
                         wifi_icon_bin_start, ICON_W * 2, 1);
        } else if (strcmp(UI_APPS[i].id, "settings") == 0) {
            constexpr int ICON_W = 56;
            constexpr int ICON_H = 56;
            unitem_image(ui_launcher_items, &ui_launcher_item_count,
                         x + 8, y + (h - ICON_H) / 2, ICON_W, ICON_H,
                         settings_icon_bin_start, ICON_W * 2, 1);
        } else {
            unitem_circle(ui_launcher_items, &ui_launcher_item_count,
                          x + 36, y + h / 2, 24, UI_APPS[i].color);
        }
        unitem_text(ui_launcher_items, &ui_launcher_item_count,
                    x + 70, y + 44, 4, UI_COL_FG, UI_APPS[i].label);
        unitem_text(ui_launcher_items, &ui_launcher_item_count,
                    x + 70, y + 112, 2, UI_COL_DIM, UI_APPS[i].title);
    }
}

static void ui_draw_launcher(ui_canvas_t *c)
{
    ui_canvas_t body = *c;
    if (body.y0 < UI_LAUNCH_TOP) {
        body.y0 = UI_LAUNCH_TOP;
    }

    if (!ui_band_skip_first) {
        unitem_draw(&ui_launcher_items[0], c);
    }
    for (int i = 1; i < ui_launcher_item_count; i++) {
        unitem_draw(&ui_launcher_items[i], &body);
    }
    ui_draw_status_bar(c);
}

static void ui_refresh_app_layout(void)
{
    const ui_app_t *app = ui_app_at(ui_app_index);
    ui_app_item_count = 0;
    ui_app_ctx.index = ui_app_index;
    ui_app_ctx.now_us = ui_now_us();
    ui_app_ctx.scroll_y = ui_scroll_y;
    ui_app_ctx.width = UI_W;
    ui_app_ctx.height = UI_H;
    ui_app_ctx.font_h = UI_FONT_H;
    ui_app_ctx.theme = &UI_THEME;
    ui_app_ctx.ui = &ui_app_builder;
    ui_app_ctx.app = app;
    ui_app_ctx.snapshot = ui_snapshot_mode;
    ui_app_builder.begin();
    if (app && app->layout) {
        app->layout(&ui_app_ctx);
    }
    ui_app_draw_items = ui_app_items;
    ui_app_draw_count = ui_app_item_count;
}

static void ui_refresh_lock_layout(void)
{
    static ui_app_ctx_t lock_ctx = {};
    ui_sys_item_count = 0;
    lock_ctx.index = 0;
    lock_ctx.now_us = ui_now_us();
    lock_ctx.scroll_y = 0;
    lock_ctx.width = UI_W;
    lock_ctx.height = UI_H;
    lock_ctx.font_h = UI_FONT_H;
    lock_ctx.theme = &UI_THEME;
    lock_ctx.ui = &ui_sys_builder;
    lock_ctx.state = NULL;
    lock_ctx.app = NULL;
    lock_ctx.snapshot = ui_snapshot_mode;
    ui_sys_builder.begin();
    ui_payticket_layout(&lock_ctx);
    ui_sys_draw_items = ui_sys_items;
    ui_sys_draw_count = ui_sys_item_count;
}

static void ui_refresh_setup_layout(void)
{
    static ui_app_ctx_t setup_ctx = {};
    ui_sys_item_count = 0;
    setup_ctx.index = 0;
    setup_ctx.now_us = ui_now_us();
    setup_ctx.scroll_y = 0;
    setup_ctx.width = UI_W;
    setup_ctx.height = UI_H;
    setup_ctx.font_h = UI_FONT_H;
    setup_ctx.theme = &UI_THEME;
    setup_ctx.ui = &ui_sys_builder;
    setup_ctx.state = NULL;
    setup_ctx.app = NULL;
    setup_ctx.snapshot = ui_snapshot_mode;
    ui_sys_builder.begin();
    ui_payticket_setup_layout(&setup_ctx);
    ui_sys_draw_items = ui_sys_items;
    ui_sys_draw_count = ui_sys_item_count;
}

static const unitem *ui_build_current(int *count_out)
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
    } else if (ui_screen == UI_SCREEN_APP) {
        ui_refresh_app_layout();
        items = ui_app_draw_items;
        count = ui_app_draw_count;
    } else if (ui_screen == UI_SCREEN_LOCK) {
        ui_refresh_lock_layout();
        items = ui_sys_draw_items;
        count = ui_sys_draw_count;
    } else if (ui_screen == UI_SCREEN_SETUP) {
        ui_refresh_setup_layout();
        items = ui_sys_draw_items;
        count = ui_sys_draw_count;
    }

    ui_galaxy_update_positions();
    ui_cur_draw_items = items;
    ui_cur_draw_count = count;
    *count_out = count;
    return items;
}

static void ui_layout_current(void)
{
    int count = 0;
    const unitem *items = ui_build_current(&count);
    const ui_app_t *app = ui_screen == UI_SCREEN_APP
                              ? ui_app_at(ui_app_index) : nullptr;
    if (!app || !(app->flags & UI_APP_FLAG_SCENE_ONLY)) {
        ui_item_diff(items, count);
    }
}

static void ui_draw_app(ui_canvas_t *c)
{
    if (ui_app_draw_items && ui_app_draw_count > 0) {
        unitem_draw_all(ui_app_draw_items, ui_app_draw_count, c);
    }
    ui_draw_status_bar(c);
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
    case UI_SCREEN_LOCK:
    case UI_SCREEN_SETUP:
        if (ui_sys_draw_items && ui_sys_draw_count > 0) {
            unitem_draw_all(ui_sys_draw_items, ui_sys_draw_count, c);
        }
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
static uint32_t ui_helper_wait_us;

static void ui_helper_task(void *arg)
{
    (void)arg;
    for (;;) {
        xSemaphoreTake(ui_half_go, portMAX_DELAY);
        ui_draw_current(&ui_half_canvas);
        xSemaphoreGive(ui_half_done);
    }
}

static void ui_draw_split(uint16_t *buf, int buf_x0, int x0, int x1, int y0, int y1,
                          int stride, bool skip_first = false)
{
    ui_band_skip_first = skip_first;
    ui_band_filter_build(y0, y1, skip_first);
    const int width = x1 - x0 + 1;
    if (ui_half_go && width >= 160) {
        const int mid = x0 + (width * 55) / 100;
        ui_canvas_t left = {buf, buf_x0, x0, mid - 1, y0, y1, stride};
        ui_half_canvas = (ui_canvas_t){buf, buf_x0, mid, x1, y0, y1, stride};
        xSemaphoreGive(ui_half_go);
        ui_draw_current(&left);
        const uint32_t wait_start = ui_now_us();
        xSemaphoreTake(ui_half_done, portMAX_DELAY);
        ui_helper_wait_us += ui_now_us() - wait_start;
    } else {
        ui_canvas_t all = {buf, buf_x0, x0, x1, y0, y1, stride};
        ui_draw_current(&all);
    }
}

static void ui_draw_snapshot_split(uint16_t *buf, int buf_x0, int x0, int x1,
                                   int y0, int y1, int stride)
{
    int count = 0;
    const bool previous = ui_snapshot_mode;
    ui_snapshot_mode = true;
    ui_build_current(&count);
    ui_snapshot_mode = previous;
    ui_draw_split(buf, buf_x0, x0, x1, y0, y1, stride);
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
    ui_draw_snapshot_split(ui_back_snap, 0, 0, UI_W - 1, 0, UI_H - 1, UI_W);

    ui_watch_face = to_face;
    memset(ui_back_prev, 0, bytes);
    ui_draw_snapshot_split(ui_back_prev, 0, 0, UI_W - 1, 0, UI_H - 1, UI_W);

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
    if (*te_ok && !uni_display_raw_wait_te(plan_te, 60)) {
        *te_ok = false;
    }
    const uint32_t period = uni_display_raw_te_period() ? uni_display_raw_te_period() : 16650;
    const uint32_t blank = uni_display_raw_te_blank();
    const uint32_t te_rise = uni_display_raw_te_rise();
    const float row_us = (float)(period - blank) / (float)UI_H;
    const uint32_t scan_start = te_rise + blank;
    const bool pace = *te_ok;
    const int split = (int)(ui_face_offset + 0.5f);
    const bool from_bottom = (ui_face_from == UI_WATCH_FACE_DIGITS);
    const int line_y = from_bottom ? (UI_H - split) : split;

    for (int b = 0; b < UI_NBANDS; b++) {
        const int y = b * UI_BAND;
        const int rows = (UI_H - y) < UI_BAND ? (UI_H - y) : UI_BAND;
        uint16_t *dst = uni_display_raw_buffer();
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
        uni_display_raw_send(y, rows);
    }
    uni_display_raw_wait_idle();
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
    } else if (ui_screen == UI_SCREEN_APP && ui_live_valid && ui_live_frame) {
        cur = ui_live_frame;
    } else if (ui_screen == UI_SCREEN_APP && ui_app_index >= 0 &&
               ui_app_index < UI_APP_COUNT) {
        cur = ui_cache[1 + ui_app_index];
    }
    if (cur) {
        memcpy(ui_back_snap, cur, bytes);
    } else {
        memset(ui_back_snap, 0, bytes);
        ui_draw_snapshot_split(ui_back_snap, 0, 0, UI_W - 1, 0, UI_H - 1, UI_W);
    }

    const uint16_t *app_underlay = nullptr;
    if (!vertical && ui_screen == UI_SCREEN_APP) {
        const ui_app_t *app = ui_app_at(ui_app_index);
        if (app && app->back_underlay) {
            app_underlay = app->back_underlay(&ui_app_ctx);
        }
    }

    if (ui_back_prev) {
        const int saved_screen = ui_screen;
        const int saved_app = ui_app_index;
        if (vertical) {
            ui_screen = UI_SCREEN_WATCH;
            ui_app_index = 0;
            memset(ui_back_prev, 0, bytes);
            ui_draw_snapshot_split(ui_back_prev, 0, 0, UI_W - 1, 0, UI_H - 1, UI_W);
            ui_screen = saved_screen;
            ui_app_index = saved_app;
        } else if (app_underlay) {
            memcpy(ui_back_prev, app_underlay, bytes);
        } else if (saved_screen == UI_SCREEN_APP && ui_cache_ready[0]) {
            memcpy(ui_back_prev, ui_cache[0], bytes);
        } else {
            ui_screen = saved_screen == UI_SCREEN_APP ? UI_SCREEN_LAUNCHER
                                                      : UI_SCREEN_WATCH;
            ui_app_index = 0;
            memset(ui_back_prev, 0, bytes);
            ui_draw_snapshot_split(ui_back_prev, 0, 0, UI_W - 1, 0, UI_H - 1, UI_W);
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
        const ui_app_t *app = ui_app_at(ui_app_index);
        if (!app) {
            return;
        }
        const uint16_t id = ui_hit_test(ui_app_draw_items, ui_app_draw_count, x, y);
        if (app->on_tap && app->on_tap(&ui_app_ctx, id, x, y)) {
            return;
        }
        /* Tap exits are intentionally disabled; apps use back-swipe/on_back. */
    }
}

static void ui_go_back(void)
{
    if (ui_screen == UI_SCREEN_APP) {
        const ui_app_t *app = ui_app_at(ui_app_index);
        if (app && app->on_back && app->on_back(&ui_app_ctx)) {
            ui_mark_all();
            return;
        }
        ui_set_screen(UI_SCREEN_LAUNCHER, 0);
    } else if (ui_screen == UI_SCREEN_LAUNCHER) {
        ui_set_screen(UI_SCREEN_WATCH, 0);
    }
}

/* ---------------- frame engine ---------------- */

typedef struct {
    uint32_t frames;
    uint32_t dirty_frames;
    uint32_t full_frames;
    uint32_t missed;
    uint32_t late;
    uint32_t bands;
    uint32_t pixels;
    uint32_t sum_us;
    uint32_t max_us;
    uint32_t draw_us;
    uint32_t buf_wait_us;
    uint32_t idle_us;
    uint32_t last_ms;
} ui_stats_t;

static void ui_log_stats(ui_stats_t *st, uint32_t elapsed_ms)
{
    if (st->frames == 0) {
        ESP_LOGD(UNI_UI_TAG, "idle, aod=%d, touch=%s", ui_aod ? 1 : 0, ui_touch_ok ? "ready" : "off");
        st->last_ms = ui_now_ms();
        ui_helper_wait_us = 0;
        return;
    }
    const uint32_t fps10 = elapsed_ms ? (st->frames * 10000u / elapsed_ms) : 0;
    const uint32_t avg = st->frames ? (st->sum_us / st->frames) : 0;
    const uint32_t px = st->frames ? (st->pixels / st->frames) : 0;
    const uint32_t draw = st->frames ? (st->draw_us / st->frames) : 0;
    const uint32_t bwait = st->frames ? (st->buf_wait_us / st->frames) : 0;
    const uint32_t idle = st->frames ? (st->idle_us / st->frames) : 0;
    ESP_LOGD(UNI_UI_TAG,
             "%lu.%lu fps, frame avg %lu us, max %lu us, missed %lu, late %lu, "
             "dirty %lu, full %lu, draw %lu, bwait %lu, idle %lu, "
             "helper %lu us, bands %lu, px %lu, free %d",
             (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10), (unsigned long)avg,
             (unsigned long)st->max_us, (unsigned long)st->missed, (unsigned long)st->late,
             (unsigned long)st->dirty_frames, (unsigned long)st->full_frames,
             (unsigned long)draw, (unsigned long)bwait, (unsigned long)idle,
             (unsigned long)ui_helper_wait_us, (unsigned long)st->bands,
             (unsigned long)px, uni_display_raw_free_buffers());
    st->frames = 0;
    st->dirty_frames = 0;
    st->full_frames = 0;
    st->missed = 0;
    st->late = 0;
    st->bands = 0;
    st->pixels = 0;
    st->sum_us = 0;
    st->max_us = 0;
    st->draw_us = 0;
    st->buf_wait_us = 0;
    st->idle_us = 0;
    ui_helper_wait_us = 0;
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
        uni_display_raw_set_brightness(ui_brightness_level());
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

static void ui_watch_idle_check(void)
{
    if (ui_screen != UI_SCREEN_WATCH) {
        return;
    }
    const uint32_t now = ui_now_ms();
    if (!ui_aod) {
        if ((int32_t)(now - ui_last_interaction_ms) >= (int32_t)UI_WATCH_DIM_MS) {
            ui_aod = true;
            ui_aod_since_ms = now;
            uni_display_raw_set_brightness(60);
            ESP_LOGI(UNI_UI_TAG, "watch idle: AOD dim");
        }
        return;
    }
    if ((int32_t)(now - ui_aod_since_ms) >= (int32_t)UI_WATCH_OFF_MS) {
        ESP_LOGI(UNI_UI_TAG, "AOD idle timeout: PMU shutdown");
        ui_power_off();
    }
}

static void ui_app_idle_check(void)
{
    if (ui_screen != UI_SCREEN_APP) {
        return;
    }
    if (ui_app_touch_capture || ui_touch_active) {
        return;
    }
    const ui_app_t *app = ui_app_at(ui_app_index);
    if (!app) {
        return;
    }
    uint32_t timeout_ms = UI_APP_IDLE_CLOSE_MS;
    if (app->idle_timeout_ms) {
        timeout_ms = app->idle_timeout_ms(&ui_app_ctx);
    }
    if (timeout_ms == 0) {
        return;
    }
    if ((int32_t)(ui_now_ms() - ui_last_interaction_ms) <
        (int32_t)timeout_ms) {
        return;
    }
    if (app->on_idle && app->on_idle(&ui_app_ctx)) {
        ui_last_interaction_ms = ui_now_ms();
        ui_layout_pending = true;
        ui_mark_all();
        return;
    }
    ESP_LOGI(UNI_UI_TAG, "app idle: close to launcher");
    ui_set_screen(UI_SCREEN_LAUNCHER, 0);
}

static void ui_launcher_light_sleep(void)
{
    ESP_LOGI(UNI_UI_TAG, "launcher idle: light sleep (%lu ms)",
             (unsigned long)UI_LAUNCHER_OFF_MS);
    uni_display_raw_set_brightness(0);

    gpio_config_t io_conf = {};
    io_conf.pin_bit_mask = (1ULL << UI_BOOT_GPIO) | (1ULL << UI_POWER_GPIO);
    io_conf.mode = GPIO_MODE_INPUT;
    io_conf.pull_up_en = GPIO_PULLUP_ENABLE;
    io_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io_conf.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&io_conf);

    int wait_ms = 0;
    while ((gpio_get_level(UI_BOOT_GPIO) == 0 ||
            gpio_get_level(UI_POWER_GPIO) != 0) &&
           wait_ms < 5000) {
        vTaskDelay(pdMS_TO_TICKS(10));
        wait_ms += 10;
    }
    if (wait_ms > 0 || gpio_get_level(UI_BOOT_GPIO) == 0 ||
        gpio_get_level(UI_POWER_GPIO) != 0 ||
        (ui_touch_ok && gpio_get_level(GPIO_NUM_38) == 0)) {
        ESP_LOGI(UNI_UI_TAG, "launcher sleep: input during entry, abort");
        uni_display_raw_set_brightness(ui_brightness_level());
        ui_last_interaction_ms = ui_now_ms();
        return;
    }

    if (ui_touch_ok) {
        gpio_intr_disable(GPIO_NUM_38);
    }
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    gpio_wakeup_enable(UI_POWER_GPIO, GPIO_INTR_HIGH_LEVEL);
    gpio_wakeup_enable(UI_BOOT_GPIO, GPIO_INTR_LOW_LEVEL);
    if (ui_touch_ok) {
        gpio_wakeup_enable(GPIO_NUM_38, GPIO_INTR_LOW_LEVEL);
    }
    esp_sleep_enable_gpio_wakeup();
    esp_sleep_enable_timer_wakeup((uint64_t)UI_LAUNCHER_OFF_MS * 1000ULL);

    esp_light_sleep_start();

    const esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    gpio_wakeup_disable(UI_POWER_GPIO);
    gpio_wakeup_disable(UI_BOOT_GPIO);
    if (ui_touch_ok) {
        gpio_wakeup_disable(GPIO_NUM_38);
        gpio_set_intr_type(GPIO_NUM_38, GPIO_INTR_NEGEDGE);
        gpio_intr_enable(GPIO_NUM_38);
    }

    if (cause == ESP_SLEEP_WAKEUP_TIMER) {
        ESP_LOGI(UNI_UI_TAG, "launcher light sleep timeout: PMU shutdown");
        ui_power_off();
        return;
    }

    /* The event that woke us must not be treated as a new tap/press. */
    ui_boot_prev = gpio_get_level(UI_BOOT_GPIO) == 0;
    ui_boot_reported = ui_boot_prev;
    ui_boot_long_reported = false;
    ui_boot_press_ms = ui_now_ms();
    ui_boot_stable = 0;
    ui_power_stable = 0;
    ui_boot_stable_prev = false;
    ui_power_stable_prev = false;
    ui_boot_stable_ms = 0;
    ui_power_stable_ms = 0;
    ui_combo_reported = false;
    ui_touch_prev = false;
    ui_touch_active = false;
    ui_touch_ignore = (ui_touch_ok && gpio_get_level(GPIO_NUM_38) == 0);
    (void)uni_ui_pwr_event();
    ui_last_interaction_ms = ui_now_ms();
    uni_display_raw_set_brightness(ui_brightness_level());
    ui_layout_pending = true;
    ui_mark_all();
    ESP_LOGI(UNI_UI_TAG, "launcher wake, cause=%d", (int)cause);
}

static void ui_launcher_idle_check(void)
{
    if (ui_screen != UI_SCREEN_LAUNCHER) {
        return;
    }
    if (ui_touch_active || ui_scroll_anim) {
        return;
    }
    if ((int32_t)(ui_now_ms() - ui_last_interaction_ms) <
        (int32_t)UI_LAUNCHER_SLEEP_MS) {
        return;
    }
    ui_launcher_light_sleep();
    ui_last_interaction_ms = ui_now_ms();
}

static void ui_frame_task(void *arg)
{
    (void)arg;
    uint32_t plan_te = uni_display_raw_te_count() + 1;
    bool te_ok = true;
    ui_stats_t st = {};
    st.last_ms = ui_now_ms();
    for (;;) {
        ui_combo_poll();
        ui_boot_poll();
        ui_update_time();
        ui_rtc_monitor_tick();
        ui_lock_poll_request();
        ui_touch_poll();
        if (ui_launcher_requested) {
            ui_launcher_requested = false;
            if (ui_screen == UI_SCREEN_APP) {
                ui_set_screen(UI_SCREEN_LAUNCHER, 0);
            }
        }
        if (ui_screen == UI_SCREEN_LOCK) {
            (void)uni_ui_pwr_event();
            if (ui_payticket_tick()) {
                ui_set_screen(ui_lock_return_launcher ? UI_SCREEN_LAUNCHER
                                                      : UI_SCREEN_WATCH,
                              0);
            }
        } else if (ui_screen == UI_SCREEN_SETUP) {
            (void)uni_ui_pwr_event();
            if (ui_payticket_setup_tick()) {
                ui_set_screen(ui_setup_return_launcher ? UI_SCREEN_LAUNCHER
                                                       : UI_SCREEN_WATCH,
                              0);
            }
        }
        ui_watch_idle_check();
        ui_app_idle_check();
        ui_launcher_idle_check();
        if (ui_battery_update(false)) {
            for (int i = 0; i < UI_CACHE_MAX; i++) {
                if (ui_cache_ready[i]) {
                    ui_cache_update_top(ui_cache[i]);
                }
            }
            ui_mark_damage(0, 0, UI_W - 1, 39);
        }
#if CONFIG_UNI_FRAME_BENCH
        ui_bench_step();
#endif
        if (ui_screen == UI_SCREEN_LAUNCHER || ui_current_app_has(UI_APP_FLAG_SCROLL)) {
            ui_scroll_tick();
        }

        if (ui_face_active) {
            ui_face_step();
            if (ui_face_active) {
                ui_face_draw_frame(plan_te, &te_ok);
                plan_te = uni_display_raw_te_count() + 1;
                continue;
            }
        }

        if (ui_fwd_active && ui_back_snap && ui_back_prev) {
            if (te_ok && !uni_display_raw_wait_te(plan_te, 60)) {
                te_ok = false;
            }
            const uint32_t now_us = ui_now_us();
            const uint32_t elapsed = now_us - ui_fwd_start_us;
            float t = ui_fwd_duration_us
                          ? (float)elapsed / (float)ui_fwd_duration_us
                          : 1.0f;
            if (t > 1.0f) t = 1.0f;
            const float ease = t * t * (3.0f - 2.0f * t);
            const int shift = (int)((float)UI_W * ease + 0.5f);
            const int split = UI_W - shift;
            const uint32_t period = uni_display_raw_te_period()
                                        ? uni_display_raw_te_period()
                                        : 16650;
            const uint32_t blank = uni_display_raw_te_blank();
            const uint32_t te_rise = uni_display_raw_te_rise();
            const float row_us =
                (float)(period - blank) / (float)UI_H;
            const uint32_t scan_start = te_rise + blank;
            for (int b = 0; b < UI_NBANDS; b++) {
                const int y = b * UI_BAND;
                const int rows =
                    (UI_H - y) < UI_BAND ? (UI_H - y) : UI_BAND;
                uint16_t *dst = uni_display_raw_buffer();
                for (int r = 0; r < rows; r++) {
                    const int gy = y + r;
                    const uint16_t *from =
                        ui_back_snap + (size_t)gy * UI_W;
                    const uint16_t *to =
                        ui_back_prev + (size_t)gy * UI_W;
                    uint16_t *d = dst + (size_t)r * UI_W;
                    if (split > 0) {
                        memcpy(d, from + shift, (size_t)split * 2);
                    }
                    if (shift > 0) {
                        memcpy(d + split, to, (size_t)shift * 2);
                    }
                }
                if (te_ok) {
                    const uint32_t wait_t =
                        scan_start +
                        (uint32_t)((float)(y + rows) * row_us) + 40u;
                    ui_wait_until(wait_t);
                }
                uni_display_raw_send(y, rows);
            }
            uni_display_raw_wait_idle();
            plan_te = uni_display_raw_te_count() + 1;
            if (elapsed >= ui_fwd_duration_us) {
                ui_fwd_active = false;
                ui_live_valid = false;
                ui_mark_all();
                uni_app_request_redraw();
            }
            continue;
        }

        if (ui_back_active && ui_back_snap) {
            if (te_ok && !uni_display_raw_wait_te(plan_te, 60)) {
                te_ok = false;
            }
            const uint32_t period = uni_display_raw_te_period() ? uni_display_raw_te_period() : 16650;
            const uint32_t blank = uni_display_raw_te_blank();
            const uint32_t te_rise = uni_display_raw_te_rise();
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
                uint16_t *dst = uni_display_raw_buffer();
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
                uni_display_raw_send(y, rows);
            }
            uni_display_raw_wait_idle();
            plan_te = uni_display_raw_te_count() + 1;
            continue;
        }

        const bool relayout_requested = ui_relayout_requested;
        ui_relayout_requested = false;
        const uint32_t layout_now_ms = ui_now_ms();
        bool layout_needed = relayout_requested || ui_layout_pending ||
                             (ui_screen == UI_SCREEN_WATCH && !ui_aod) ||
                             (int32_t)(layout_now_ms - ui_idle_layout_ms) >= 250;
        if (!layout_needed && ui_any_dirty()) {
            layout_needed = true;
        }
        if (layout_needed) {
            ui_layout_pending = false;
            ui_in_layout = true;
            ui_layout_current();
            ui_in_layout = false;
            ui_idle_layout_ms = layout_now_ms;
        }
        if (ui_full_redraw && ui_full_canvas) {
            const uint32_t t0 = ui_now_us();
            const uint16_t *src = ui_full_source;
            if (!src) {
                memset(ui_full_canvas, 0, (size_t)UI_W * UI_H * 2);
                ui_draw_split(ui_full_canvas, 0, 0, UI_W - 1, 0, UI_H - 1, UI_W);
                src = ui_full_canvas;
            }
            if (ui_screen == UI_SCREEN_APP && ui_live_frame) {
                memcpy(ui_live_frame, src, (size_t)UI_W * UI_H * 2);
                ui_live_valid = true;
            }
            const bool watch_bg = (src == ui_watch_bg);
            const uint32_t render_us = ui_now_us() - t0;
            ui_full_source = NULL;
            ui_full_redraw = false;
            ui_clear_damage();

            const uint32_t period = uni_display_raw_te_period() ? uni_display_raw_te_period() : 16650;
            const uint32_t blank = uni_display_raw_te_blank();
            const uint32_t te_rise = uni_display_raw_te_rise();
            const float row_us = (float)(period - blank) / (float)UI_H;
            const uint32_t scan_start = te_rise + blank;
            const bool pace = te_ok && !watch_bg;
            const uint32_t send_start = ui_now_us();

            for (int b = 0; b < UI_NBANDS; b++) {
                const int y = b * UI_BAND;
                const int rows = (UI_H - y) < UI_SEND_ROWS ? (UI_H - y) : UI_SEND_ROWS;
                uint16_t *dst = uni_display_raw_buffer();
                memcpy(dst, src + (size_t)y * UI_W, (size_t)rows * UI_W * 2);
                if (pace) {
                    const uint32_t t = scan_start + (uint32_t)((float)(y + rows) * row_us) + 40u;
                    ui_wait_until(t);
                }
                uni_display_raw_send(y, rows);
            }
            uni_display_raw_wait_idle();
            if (watch_bg) {
                ui_watch_mark_dynamic();
            }
            const uint32_t send_us = ui_now_us() - send_start;

            const uint32_t frame_us = ui_now_us() - t0;
            ESP_LOGD(UNI_UI_TAG, "full: render %lu us, send %lu us, total %lu us, %s",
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
            plan_te = uni_display_raw_te_count() + 1;
            continue;
        }

        const bool watch_anim =
            (ui_screen == UI_SCREEN_WATCH && !ui_aod &&
             (ui_watch_face == UI_WATCH_FACE_CLASSIC || ui_battery_charging));

        if (!ui_any_dirty() && !watch_anim && !relayout_requested) {
            vTaskDelay(pdMS_TO_TICKS(10));
            plan_te = uni_display_raw_te_count() + 1;
            if ((int32_t)(ui_now_ms() - st.last_ms) >= 10000) {
                ui_log_stats(&st, ui_now_ms() - st.last_ms);
            }
            continue;
        }

        if (te_ok) {
            if (!uni_display_raw_wait_te(plan_te, 60)) {
                ESP_LOGW(UNI_UI_TAG, "TE timeout, timer pacing");
                te_ok = false;
            }
        } else {
            vTaskDelay(pdMS_TO_TICKS(16));
        }

        const uint32_t te = uni_display_raw_te_count();
        if (te_ok && (int32_t)(te - plan_te) > 0) {
            st.missed += te - plan_te;
        }
        if (te_ok && te != plan_te) {
            st.late++;
        }

        const uint32_t period = uni_display_raw_te_period() ? uni_display_raw_te_period() : 16650;
        const uint32_t blank = uni_display_raw_te_blank();
        const uint32_t te_rise = uni_display_raw_te_rise();

        if (watch_anim) {
            const uint32_t show_us = te_rise + period;
            int32_t dt = (int32_t)(show_us - ui_last_show_us);
            if (dt <= 0 || dt > 100000) {
                dt = (int32_t)period;
            }
            ui_last_show_us = show_us;
            ui_anim_us += (uint32_t)dt;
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
        const bool system_screen = (ui_screen == UI_SCREEN_LOCK ||
                                    ui_screen == UI_SCREEN_SETUP);
        bool full_damage = true;
        for (int b = 0; b < UI_NBANDS; b++) {
            if (x0s[b] != 0 || x1s[b] != UI_W - 1) {
                full_damage = false;
                break;
            }
        }
        const bool behind =
            te_ok && (system_screen || !sticky_ahead || watch_anim) &&
            (!full_damage || watch_anim);
        const bool bg_black = ui_bg_black();
        uint32_t bands = 0;
        uint32_t pixels = 0;
        uint32_t draw_accum = 0;
        uint32_t bwait_accum = 0;

        for (int b = 0; b < UI_NBANDS; b++) {
            const int x0 = x0s[b];
            const int x1 = x1s[b];
            if (x0 > x1) {
                continue;
            }
            const int w = x1 - x0 + 1;
            const int y = b * UI_BAND;
            const int rows = (UI_H - y) < UI_SEND_ROWS ? (UI_H - y) : UI_SEND_ROWS;
            const uint32_t bwait_start = ui_now_us();
            uint16_t *buf = uni_display_raw_buffer();
            bwait_accum += ui_now_us() - bwait_start;
            if (bg_black || !ui_bg_covers(x0, x1, y, y + rows - 1)) {
                memset(buf, 0, (size_t)w * rows * 2);
            }
            const uint32_t draw_start = ui_now_us();
            ui_draw_split(buf, x0, x0, x1, y, y + rows - 1, w, bg_black);
            draw_accum += ui_now_us() - draw_start;
            if (ui_screen == UI_SCREEN_APP && ui_live_frame) {
                for (int r = 0; r < rows; r++) {
                    memcpy(ui_live_frame + (size_t)(y + r) * UI_W + x0,
                           buf + (size_t)r * w, (size_t)w * 2);
                }
                ui_live_valid = true;
            }
            if (behind) {
                const uint32_t t = scan_start + (uint32_t)((float)(y + rows) * row_us) + 40u;
                ui_wait_until(t);
            }
            uni_display_raw_send_area(x0, y, w, rows);
            bands++;
            pixels += (uint32_t)w * rows;
        }

        const uint32_t idle_start = ui_now_us();
        uni_display_raw_wait_idle();
        const uint32_t idle_us = ui_now_us() - idle_start;
        const uint32_t frame_us = ui_now_us() - t0;
        st.frames++;
        if (bands) {
            st.dirty_frames++;
        }
        if (pixels >= (uint32_t)UI_W * UI_H) {
            st.full_frames++;
        }
        st.bands += bands;
        st.pixels += pixels;
        st.draw_us += draw_accum;
        st.buf_wait_us += bwait_accum;
        st.idle_us += idle_us;
        st.sum_us += frame_us;
        if (frame_us > st.max_us) {
            st.max_us = frame_us;
        }

        if ((int32_t)(ui_now_ms() - st.last_ms) >= 2000) {
            ui_log_stats(&st, ui_now_ms() - st.last_ms);
        }

        uint32_t te_now = 0;
        uni_display_raw_te_snapshot(&te_now, NULL);
        plan_te = (te_now != te) ? te_now : (te_now + 1);
    }
}

bool uni_ui_live_frame_ready(void)
{
    return ui_live_valid && ui_live_frame != NULL && ui_screen == UI_SCREEN_APP;
}

bool uni_ui_copy_current_frame(uint16_t *dst, int stride)
{
    if (!dst || stride < UI_W) {
        return false;
    }
    if (ui_live_valid && ui_live_frame) {
        for (int y = 0; y < UI_H; y++) {
            memcpy(dst + (size_t)y * stride,
                   ui_live_frame + (size_t)y * UI_W,
                   (size_t)UI_W * 2);
        }
        return true;
    }
    memset(dst, 0, (size_t)stride * UI_H * 2);
    ui_draw_snapshot_split(dst, 0, 0, UI_W - 1, 0, UI_H - 1, stride);
    return true;
}

bool uni_ui_swap_forward_start(uint32_t duration_ms)
{
    if (ui_screen != UI_SCREEN_APP || !ui_back_snap || !ui_back_prev ||
        !ui_live_frame || !ui_live_valid || ui_back_active ||
        ui_face_active || ui_fwd_active) {
        return false;
    }
    const size_t bytes = (size_t)UI_W * UI_H * 2;
    /* from = current (parent) screen; to = new state rendered as snapshot. */
    memcpy(ui_back_snap, ui_live_frame, bytes);
    memset(ui_back_prev, 0, bytes);
    ui_draw_snapshot_split(ui_back_prev, 0, 0, UI_W - 1, 0, UI_H - 1,
                           UI_W);
    if (duration_ms == 0) {
        duration_ms = 260;
    }
    ui_fwd_active = true;
    ui_fwd_start_us = ui_now_us();
    ui_fwd_duration_us = duration_ms * 1000u;
    ui_live_valid = false;
    ui_full_redraw = false;
    return true;
}

bool uni_ui_begin(void)
{
    ui_font_count_probe = uni_font_brookesia_count();
    ui_state_init();
    setenv("TZ", "MSK-3", 1);
    tzset();

    uni_display_raw_set_damage_cb(ui_display_damage_cb);
    if (!uni_display_raw_begin(80000000, CONFIG_UNI_DISPLAY_DMA_BUFFERS, 180)) {
        ESP_LOGE(UNI_UI_TAG, "display raw init failed");
        return false;
    }

    if (!ui_item_prev) {
        const size_t prev_bytes = sizeof(unitem) * UNITEM_MAX;
        ui_item_prev = (unitem *)heap_caps_malloc(
            prev_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!ui_item_prev) {
            ui_item_prev = (unitem *)heap_caps_malloc(
                prev_bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        }
        if (!ui_item_prev) {
            ESP_LOGE(UNI_UI_TAG, "item history allocation failed");
            return false;
        }
        memset(ui_item_prev, 0, prev_bytes);
    }

    ui_half_go = xSemaphoreCreateBinary();
    ui_half_done = xSemaphoreCreateBinary();
    if (!ui_half_go || !ui_half_done) {
        ESP_LOGE(UNI_UI_TAG, "half-band semaphores failed");
        return false;
    }
    ui_faces_lock = xSemaphoreCreateMutex();
    if (!ui_faces_lock) {
        ESP_LOGE(UNI_UI_TAG, "face list mutex failed");
        return false;
    }

    ui_i2c_init();
    if (ui_i2c_bus) {
        uni_audio_bind_i2c(ui_i2c_bus, I2C_NUM_1);
        uni_imu_bind_i2c(ui_i2c_bus);
        imu_service_port_bind_i2c(ui_i2c_bus);
    }
    ui_touch_init();
    ui_boot_init();
    ui_battery_init();
    if (!ui_rtc_init()) {
        ui_set_demo_time();
    }
    ui_update_time();
    if (ui_touch_ok) {
        /* Keep touch sampling off core0: Bluedroid/BT controller tasks are
         * pinned to core0 with higher priority and starve touch reads during
         * BLE activity (missed short taps in TTC menu). Core1 runs only the
         * UI frame task (prio 8) and short I2C reads here win scheduling. */
        xTaskCreatePinnedToCore(ui_touch_task, "uni_touch", 3072, NULL, 12,
                                &ui_touch_task_handle, 1);
    }
    ui_screen = UI_SCREEN_WATCH;
    ui_aod = false;
    ui_aod_since_ms = 0;
    ui_last_interaction_ms = ui_now_ms();
    ui_last_show_us = 0;
    ui_anim_us = 0;
    ui_galaxy_init();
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
    ui_live_frame = (uint16_t *)heap_caps_malloc((size_t)UI_W * UI_H * 2,
                                                  MALLOC_CAP_SPIRAM);
    ui_live_valid = false;
    ui_back_prev = (uint16_t *)heap_caps_malloc((size_t)UI_W * UI_H * 2, MALLOC_CAP_SPIRAM);
    if (!ui_back_prev) {
        ESP_LOGW(UNI_UI_TAG, "back-swipe previous allocation failed");
    }

    for (int i = 0; i < UI_CACHE_MAX; i++) {
        if (i > 0) {
            const ui_app_t *app = ui_app_at(i - 1);
            if (!app || !(app->flags & UI_APP_FLAG_CACHE)) {
                continue;
            }
        }
        ui_cache[i] = (uint16_t *)heap_caps_malloc((size_t)UI_W * UI_H * 2, MALLOC_CAP_SPIRAM);
        if (!ui_cache[i]) {
            ESP_LOGW(UNI_UI_TAG, "screen cache %d allocation failed", i);
        }
    }
    ESP_LOGI(UNI_UI_TAG, "PSRAM free after caches: %u KB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));

    xTaskCreatePinnedToCore(ui_helper_task, "uni_helper", 4096, NULL, 10, NULL, 0);
    if (xTaskCreatePinnedToCore(ui_bh_task, "uni_bh", 8192, NULL, 5,
                                &ui_bh_task_handle, 0) != pdPASS) {
        ESP_LOGW(UNI_UI_TAG, "background video task creation failed");
        ui_bh_task_handle = NULL;
    }

    for (int i = 0; i < UI_CACHE_MAX; i++) {
        if (!ui_cache[i]) {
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
        ui_draw_snapshot_split(ui_cache[i], 0, 0, UI_W - 1, 0, UI_H - 1, UI_W);
        ui_cache_ready[i] = true;
    }
    ui_screen = UI_SCREEN_WATCH;
    ui_app_index = 0;
    ui_state_load();
    if (pay_ticket_provisioning_needed()) {
        ui_setup_activate();
    } else {
        ui_lock_boot_check();
    }
    ui_full_source = NULL;
    ui_mark_all();

    xTaskCreatePinnedToCore(ui_frame_task, "uni_ui", 6144, NULL, 8, NULL, 1);
    ESP_LOGI(UNI_UI_TAG, "Uni UI shell started");
    return true;
}
