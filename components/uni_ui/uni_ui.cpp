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

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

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

/* ---------------- apps ---------------- */

#define UI_APP_COUNT 7
#define UI_CACHE_COUNT (1 + UI_APP_COUNT)

static const char *const UI_APP_LABELS[UI_APP_COUNT] = {
    "TT", "PONG", "SET", "PRX", "AI", "WIFI", "PAY",
};
static const char *const UI_APP_TITLES[UI_APP_COUNT] = {
    "TT COUNTER", "STEP PONG", "SETTINGS", "SELECTOR", "AGENT AI", "WIFI OTA", "PAY TICKET",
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

static int16_t ui_dmg_x0[UI_NBANDS];
static int16_t ui_dmg_x1[UI_NBANDS];
static uint16_t *ui_full_canvas;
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
static bool ui_touch_ok;
static bool ui_touch_prev;
static bool ui_touch_ignore;
static uint32_t ui_touch_fail;
static int ui_touch_x;
static int ui_touch_y;
static int ui_touch_start_x;
static int ui_touch_start_y;
static uint32_t ui_touch_start_ms;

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
    ui_full_source = NULL;
    if (screen == UI_SCREEN_LAUNCHER && ui_cache_ready[0]) {
        ui_cache_update_top(ui_cache[0]);
        ui_full_source = ui_cache[0];
    } else if (screen == UI_SCREEN_APP && app >= 0 && app < UI_APP_COUNT &&
               ui_cache_ready[1 + app]) {
        ui_cache_update_top(ui_cache[1 + app]);
        ui_full_source = ui_cache[1 + app];
    }
    if (ui_full_canvas) {
        ui_full_redraw = true;
    } else {
        ui_mark_all();
    }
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
    return true;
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
    return i2c_master_transmit(ui_touch_dev, buf, sizeof(buf), 50) == ESP_OK;
}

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
    vTaskDelay(pdMS_TO_TICKS(10));

    gpio_config_t int_cfg = {};
    int_cfg.pin_bit_mask = 1ull << 38;
    int_cfg.mode = GPIO_MODE_INPUT;
    int_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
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
    ESP_LOGI(UNI_UI_TAG, "touch: FT5x06 ready");
    return true;
}

static void ui_handle_tap(int x, int y);
static void ui_go_back(void);

static void ui_touch_poll(void)
{
    if (!ui_touch_ok) {
        return;
    }

    const uint8_t points_reg = 0x02;
    uint8_t points = 0;
    if (i2c_master_transmit_receive(ui_touch_dev, &points_reg, 1, &points, 1, 50) != ESP_OK) {
        ui_touch_fail++;
        if (ui_touch_fail == 1 || (ui_touch_fail % 100) == 0) {
            ESP_LOGW(UNI_UI_TAG, "touch: read failed %lu times, retrying",
                     (unsigned long)ui_touch_fail);
        }
        return;
    }
    ui_touch_fail = 0;

    const bool down = points > 0 && points <= 5;
    if (down) {
        uint8_t data[6] = {0};
        const uint8_t data_reg = 0x03;
        if (i2c_master_transmit_receive(ui_touch_dev, &data_reg, 1, data, sizeof(data), 50) == ESP_OK) {
            ui_touch_x = (int)((((uint16_t)data[0] & 0x0F) << 8) + data[1]);
            ui_touch_y = (int)((((uint16_t)data[2] & 0x0F) << 8) + data[3]);
        }
    }

    if (down) {
        ui_last_interaction_ms = ui_now_ms();
    }
    if (down && !ui_touch_prev) {
        if (ui_aod) {
            ui_aod = false;
            ui_touch_ignore = true;
            uni_display_v2_set_brightness(180);
            if (ui_full_canvas) {
                ui_clear_damage();
                ui_full_redraw = true;
            } else {
                ui_mark_all();
            }
            ESP_LOGI(UNI_UI_TAG, "AOD wake");
        } else {
            ui_touch_ignore = false;
        }
        ui_touch_start_x = ui_touch_x;
        ui_touch_start_y = ui_touch_y;
        ui_touch_start_ms = ui_now_ms();
    }
    if (!down && ui_touch_prev) {
        if (ui_touch_ignore) {
            ui_touch_ignore = false;
        } else {
            const int dx = ui_touch_x - ui_touch_start_x;
            const int dy = ui_touch_y - ui_touch_start_y;
            const uint32_t dt = ui_now_ms() - ui_touch_start_ms;
            if (dx > 60) {
                ui_go_back();
            } else if (dt < 700 && abs(dx) < 24 && abs(dy) < 24) {
                ui_handle_tap(ui_touch_x, ui_touch_y);
            }
        }
    }
    ui_touch_prev = down;
}

/* ---------------- screen drawing ---------------- */

static void ui_draw_status_bar(ui_canvas_t *c)
{
    if (c->y0 >= 40) {
        return;
    }
    ui_fill_rect(c, 0, 0, UI_W, 36, UI_COL_BAR);
    ui_draw_text(c, 16, 9, 3, UI_COL_FG, "UNI");
    const int tw = ui_text_width(ui_time_str, 2);
    ui_draw_text(c, (UI_W - tw) / 2, 11, 2, UI_COL_FG, ui_time_str);

    const int bx = UI_W - 80;
    const int by = 8;
    ui_fill_rect(c, bx, by, 66, 20, UI_COL_DIM);
    ui_fill_rect(c, bx + 2, by + 2, 62, 16, UI_COL_BG);
    ui_fill_rect(c, bx + 4, by + 4, 44, 12, ui_accent);
    ui_fill_rect(c, bx + 68, by + 6, 3, 8, UI_COL_DIM);

    if (c->y1 >= 36) {
        ui_fill_rect(c, 0, 36, UI_W, 2, UI_COL_DIM);
    }
}

static void ui_cache_update_top(uint16_t *canvas)
{
    memset(canvas, 0, (size_t)UI_W * 40 * 2);
    ui_canvas_t top = {canvas, 0, 0, UI_W - 1, 0, 39, UI_W};
    ui_draw_status_bar(&top);
}

static void ui_draw_watch(ui_canvas_t *c)
{
    ui_draw_status_bar(c);

    const int tw = ui_text_width(ui_time_str, 10);
    ui_draw_text(c, (UI_W - tw) / 2, 150, 10, UI_COL_FG, ui_time_str);

    const int dw = ui_text_width(ui_date_str, 3);
    ui_draw_text(c, (UI_W - dw) / 2, 260, 3, UI_COL_DIM, ui_date_str);

    const int sw = ui_text_width(ui_sec_str, 4);
    ui_draw_text(c, (UI_W - sw) / 2, 320, 4, ui_accent, ui_sec_str);

    ui_fill_rect(c, 20, 464, UI_W - 40, 2, UI_COL_DIM);
    ui_fill_circle(c, ui_dot_x, 465, 7, ui_accent);
}

static void ui_tile_rect(int i, int *x, int *y, int *w, int *h)
{
    const int col = i % 2;
    const int row = i / 2;
    *w = 180;
    *h = 92;
    *x = 20 + col * 195;
    *y = 80 + row * 100;
}

static void ui_draw_launcher(ui_canvas_t *c)
{
    ui_draw_status_bar(c);

    const int tw = ui_text_width("APPS", 4);
    ui_draw_text(c, (UI_W - tw) / 2, 46, 4, UI_COL_FG, "APPS");

    for (int i = 0; i < UI_APP_COUNT; i++) {
        int x, y, w, h;
        ui_tile_rect(i, &x, &y, &w, &h);
        ui_fill_rect(c, x, y, w, h, UI_COL_BAR);
        ui_fill_rect(c, x, y, w, 3, UI_APP_COLORS[i]);
        ui_fill_circle(c, x + 32, y + h / 2, 18, UI_APP_COLORS[i]);
        ui_draw_text(c, x + 64, y + 18, 3, UI_COL_FG, UI_APP_LABELS[i]);
        ui_draw_text(c, x + 64, y + 56, 2, UI_COL_DIM, "OPEN");
    }
}

static void ui_draw_app(ui_canvas_t *c)
{
    ui_draw_status_bar(c);

    const int index = (ui_app_index >= 0 && ui_app_index < UI_APP_COUNT) ? ui_app_index : 0;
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

        if (ui_full_redraw && ui_full_canvas) {
            const uint32_t t0 = ui_now_us();
            const uint16_t *src = ui_full_source;
            if (!src) {
                memset(ui_full_canvas, 0, (size_t)UI_W * UI_H * 2);
                ui_draw_split(ui_full_canvas, 0, 0, UI_W - 1, 0, UI_H - 1, UI_W);
                src = ui_full_canvas;
            }
            const uint32_t render_us = ui_now_us() - t0;
            ui_full_source = NULL;
            ui_full_redraw = false;
            ui_clear_damage();

            const uint32_t period = uni_display_v2_te_period() ? uni_display_v2_te_period() : 16650;
            const uint32_t blank = uni_display_v2_te_blank();
            const uint32_t te_rise = uni_display_v2_te_rise();
            const float row_us = (float)(period - blank) / (float)UI_H;
            const uint32_t scan_start = te_rise + blank;
            const uint32_t send_start = ui_now_us();

            for (int b = 0; b < UI_NBANDS; b++) {
                const int y = b * UI_BAND;
                const int rows = (UI_H - y) < UI_BAND ? (UI_H - y) : UI_BAND;
                uint16_t *dst = uni_display_v2_buffer();
                memcpy(dst, src + (size_t)y * UI_W, (size_t)rows * UI_W * 2);
                if (te_ok) {
                    const uint32_t t = scan_start + (uint32_t)((float)(y + rows) * row_us) + 40u;
                    ui_wait_until(t);
                }
                uni_display_v2_send(y, rows);
            }
            uni_display_v2_wait_idle();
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
        const bool behind = te_ok;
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
            const int rows = (UI_H - y) < UI_BAND ? (UI_H - y) : UI_BAND;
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
    if (!ui_rtc_init()) {
        ui_set_demo_time();
    }
    ui_update_time();
    ui_screen = UI_SCREEN_WATCH;
    ui_last_interaction_ms = ui_now_ms();
    ui_last_show_us = 0;
    ui_anim_us = 0;
    ui_dot_x = 22;
    ui_clear_damage();

    ui_full_canvas = (uint16_t *)heap_caps_malloc((size_t)UI_W * UI_H * 2, MALLOC_CAP_SPIRAM);
    if (ui_full_canvas) {
        ui_full_redraw = true;
    } else {
        ESP_LOGW(UNI_UI_TAG, "full canvas allocation failed, using partial redraws");
        ui_mark_all();
    }

    for (int i = 0; i < UI_CACHE_COUNT; i++) {
        ui_cache[i] = (uint16_t *)heap_caps_malloc((size_t)UI_W * UI_H * 2, MALLOC_CAP_SPIRAM);
        if (!ui_cache[i]) {
            ESP_LOGW(UNI_UI_TAG, "screen cache %d allocation failed", i);
        }
    }
    ESP_LOGI(UNI_UI_TAG, "PSRAM free after caches: %u KB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));

    xTaskCreatePinnedToCore(ui_helper_task, "uni_helper", 4096, NULL, 10, NULL, 0);

    for (int i = 0; i < UI_CACHE_COUNT; i++) {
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
