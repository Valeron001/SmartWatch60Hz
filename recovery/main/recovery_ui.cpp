#include "recovery_ui.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "uni_display_raw.h"

namespace {

constexpr const char *TAG = "REC_UI";
constexpr int W = UNI_DISPLAY_RAW_WIDTH;
constexpr int H = UNI_DISPLAY_RAW_HEIGHT;
constexpr int FONT_W = 5;
constexpr int FONT_H = 7;

bool s_ready;
char s_title[48];
char s_status[64];
char s_detail[64];
int s_percent = -1;

i2c_master_bus_handle_t s_i2c_bus;
i2c_master_dev_handle_t s_pmu;

uint16_t rgb565be(uint8_t r, uint8_t g, uint8_t b)
{
    const uint16_t v =
        (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    return __builtin_bswap16(v);
}

const uint16_t COL_BG = rgb565be(5, 8, 14);
const uint16_t COL_PANEL = rgb565be(18, 24, 36);
const uint16_t COL_FG = rgb565be(240, 240, 235);
const uint16_t COL_DIM = rgb565be(105, 115, 130);
const uint16_t COL_PINK = rgb565be(255, 110, 170);
const uint16_t COL_GREEN = rgb565be(80, 240, 160);
const uint16_t COL_TRACK = rgb565be(32, 42, 56);

bool pmu_write(uint8_t reg, uint8_t val)
{
    if (!s_pmu) {
        return false;
    }
    const uint8_t w[2] = {reg, val};
    return i2c_master_transmit(s_pmu, w, 2, 50) == ESP_OK;
}

bool pmu_read(uint8_t reg, uint8_t *val)
{
    if (!s_pmu) {
        return false;
    }
    return i2c_master_transmit_receive(s_pmu, &reg, 1, val, 1, 50) == ESP_OK;
}

void pmu_set_bits(uint8_t reg, uint8_t bits)
{
    uint8_t v = 0;
    if (pmu_read(reg, &v)) {
        pmu_write(reg, (uint8_t)(v | bits));
    }
}

void pmu_init(void)
{
    if (s_pmu) {
        return;
    }
    i2c_master_bus_config_t bus_cfg = {};
    bus_cfg.i2c_port = I2C_NUM_1;
    bus_cfg.sda_io_num = GPIO_NUM_15;
    bus_cfg.scl_io_num = GPIO_NUM_14;
    bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    bus_cfg.glitch_ignore_cnt = 7;
    bus_cfg.flags.enable_internal_pullup = true;
    if (i2c_new_master_bus(&bus_cfg, &s_i2c_bus) != ESP_OK) {
        ESP_LOGW(TAG, "I2C init failed");
        s_i2c_bus = nullptr;
        return;
    }
    i2c_device_config_t dev = {};
    dev.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dev.device_address = 0x34;
    dev.scl_speed_hz = 100000;
    if (i2c_master_bus_add_device(s_i2c_bus, &dev, &s_pmu) != ESP_OK) {
        ESP_LOGW(TAG, "AXP2101 add failed");
        s_pmu = nullptr;
        return;
    }
    uint8_t status = 0;
    if (!pmu_read(0x00, &status)) {
        ESP_LOGW(TAG, "AXP2101 not responding");
        return;
    }
    pmu_set_bits(0x41, 0x0C);
    pmu_write(0x49, 0x0C);
    pmu_set_bits(0x30, 0x15);
    pmu_set_bits(0x18, 0x08);
    pmu_set_bits(0x68, 0x01);
    ESP_LOGI(TAG, "AXP2101 ready");
}

// Standard 5x7 ASCII glyphs (columns, bit0 = top row).
const uint8_t G_SPACE[5] = {0, 0, 0, 0, 0};
const uint8_t G_0[5] = {0x3E, 0x51, 0x49, 0x45, 0x3E};
const uint8_t G_1[5] = {0x00, 0x42, 0x7F, 0x40, 0x00};
const uint8_t G_2[5] = {0x42, 0x61, 0x51, 0x49, 0x46};
const uint8_t G_3[5] = {0x21, 0x41, 0x45, 0x4B, 0x31};
const uint8_t G_4[5] = {0x18, 0x14, 0x12, 0x7F, 0x10};
const uint8_t G_5[5] = {0x27, 0x45, 0x45, 0x45, 0x39};
const uint8_t G_6[5] = {0x3C, 0x4A, 0x49, 0x49, 0x30};
const uint8_t G_7[5] = {0x01, 0x71, 0x09, 0x05, 0x03};
const uint8_t G_8[5] = {0x36, 0x49, 0x49, 0x49, 0x36};
const uint8_t G_9[5] = {0x06, 0x49, 0x49, 0x29, 0x1E};
const uint8_t G_COLON[5] = {0x00, 0x36, 0x36, 0x00, 0x00};
const uint8_t G_DOT[5] = {0x00, 0x60, 0x60, 0x00, 0x00};
const uint8_t G_DASH[5] = {0x08, 0x08, 0x08, 0x08, 0x08};
const uint8_t G_SLASH[5] = {0x20, 0x10, 0x08, 0x04, 0x02};
const uint8_t G_PERCENT[5] = {0x23, 0x13, 0x08, 0x64, 0x62};
const uint8_t G_A[5] = {0x7E, 0x11, 0x11, 0x11, 0x7E};
const uint8_t G_B[5] = {0x7F, 0x49, 0x49, 0x49, 0x36};
const uint8_t G_C[5] = {0x3E, 0x41, 0x41, 0x41, 0x22};
const uint8_t G_D[5] = {0x7F, 0x41, 0x41, 0x22, 0x1C};
const uint8_t G_E[5] = {0x7F, 0x49, 0x49, 0x49, 0x41};
const uint8_t G_F[5] = {0x7F, 0x09, 0x09, 0x09, 0x01};
const uint8_t G_G[5] = {0x3E, 0x41, 0x49, 0x49, 0x7A};
const uint8_t G_H[5] = {0x7F, 0x08, 0x08, 0x08, 0x7F};
const uint8_t G_I[5] = {0x00, 0x41, 0x7F, 0x41, 0x00};
const uint8_t G_J[5] = {0x20, 0x40, 0x41, 0x3F, 0x01};
const uint8_t G_K[5] = {0x7F, 0x08, 0x14, 0x22, 0x41};
const uint8_t G_L[5] = {0x7F, 0x40, 0x40, 0x40, 0x40};
const uint8_t G_M[5] = {0x7F, 0x02, 0x0C, 0x02, 0x7F};
const uint8_t G_N[5] = {0x7F, 0x04, 0x08, 0x10, 0x7F};
const uint8_t G_O[5] = {0x3E, 0x41, 0x41, 0x41, 0x3E};
const uint8_t G_P[5] = {0x7F, 0x09, 0x09, 0x09, 0x06};
const uint8_t G_Q[5] = {0x3E, 0x41, 0x51, 0x21, 0x5E};
const uint8_t G_R[5] = {0x7F, 0x09, 0x19, 0x29, 0x46};
const uint8_t G_S[5] = {0x46, 0x49, 0x49, 0x49, 0x31};
const uint8_t G_T[5] = {0x01, 0x01, 0x7F, 0x01, 0x01};
const uint8_t G_U[5] = {0x3F, 0x40, 0x40, 0x40, 0x3F};
const uint8_t G_V[5] = {0x1F, 0x20, 0x40, 0x20, 0x1F};
const uint8_t G_W[5] = {0x7F, 0x20, 0x18, 0x20, 0x7F};
const uint8_t G_X[5] = {0x63, 0x14, 0x08, 0x14, 0x63};
const uint8_t G_Y[5] = {0x07, 0x08, 0x70, 0x08, 0x07};
const uint8_t G_Z[5] = {0x61, 0x51, 0x49, 0x45, 0x43};

// Cyrillic glyphs used by recovery statuses (5x7, columns).
const uint8_t C_B[5] = {0x7F, 0x49, 0x49, 0x49, 0x36};
const uint8_t C_G[5] = {0x7F, 0x01, 0x01, 0x01, 0x01};
const uint8_t C_D[5] = {0x7F, 0x49, 0x49, 0x49, 0x7F};
const uint8_t C_ZE[5] = {0x21, 0x41, 0x45, 0x4B, 0x31};
const uint8_t C_I[5] = {0x7F, 0x04, 0x08, 0x10, 0x7F};
const uint8_t C_L[5] = {0x3F, 0x40, 0x40, 0x40, 0x7F};
const uint8_t C_P[5] = {0x7F, 0x01, 0x01, 0x01, 0x7F};
const uint8_t C_U[5] = {0x07, 0x08, 0x70, 0x08, 0x07};
const uint8_t C_CH[5] = {0x0E, 0x08, 0x08, 0x08, 0x7F};
const uint8_t C_SH[5] = {0x7F, 0x40, 0x7F, 0x40, 0x7F};
const uint8_t C_BO[5] = {0x7F, 0x01, 0x0D, 0x0D, 0x7D};
const uint8_t C_YU[5] = {0x7F, 0x08, 0x3E, 0x41, 0x3E};

const uint8_t *glyph_for_cp(uint32_t cp)
{
    if (cp >= 'a' && cp <= 'z') {
        cp = cp - 'a' + 'A';
    }
    switch (cp) {
    case '0': return G_0;
    case '1': return G_1;
    case '2': return G_2;
    case '3': return G_3;
    case '4': return G_4;
    case '5': return G_5;
    case '6': return G_6;
    case '7': return G_7;
    case '8': return G_8;
    case '9': return G_9;
    case ':': return G_COLON;
    case '.': return G_DOT;
    case '-': return G_DASH;
    case '/': return G_SLASH;
    case '%': return G_PERCENT;
    case 'A': return G_A;
    case 'B': return G_B;
    case 'C': return G_C;
    case 'D': return G_D;
    case 'E': return G_E;
    case 'F': return G_F;
    case 'G': return G_G;
    case 'H': return G_H;
    case 'I': return G_I;
    case 'J': return G_J;
    case 'K': return G_K;
    case 'L': return G_L;
    case 'M': return G_M;
    case 'N': return G_N;
    case 'O': return G_O;
    case 'P': return G_P;
    case 'Q': return G_Q;
    case 'R': return G_R;
    case 'S': return G_S;
    case 'T': return G_T;
    case 'U': return G_U;
    case 'V': return G_V;
    case 'W': return G_W;
    case 'X': return G_X;
    case 'Y': return G_Y;
    case 'Z': return G_Z;
    // Cyrillic uppercase common shapes / custom letters.
    case 0x410: return G_A;  // А
    case 0x411: return C_BO; // Б
    case 0x412: return C_B;  // В
    case 0x413: return C_G;  // Г
    case 0x414: return C_D;  // Д
    case 0x415: return G_E;  // Е
    case 0x416: return G_W;  // Ж (approx)
    case 0x417: return C_ZE; // З
    case 0x418: return C_I;  // И
    case 0x419: return C_I;  // Й
    case 0x41A: return G_K;  // К
    case 0x41B: return C_L;  // Л
    case 0x41C: return G_M;  // М
    case 0x41D: return G_H;  // Н
    case 0x41E: return G_O;  // О
    case 0x41F: return C_P;  // П
    case 0x420: return G_P;  // Р
    case 0x421: return G_C;  // С
    case 0x422: return G_T;  // Т
    case 0x423: return C_U;  // У
    case 0x424: return G_X;  // Ф (approx)
    case 0x425: return G_X;  // Х
    case 0x426: return G_X;  // Ц (approx)
    case 0x427: return C_CH; // Ч
    case 0x428: return C_SH; // Ш
    case 0x429: return C_SH; // Щ (approx)
    case 0x42A: return C_BO; // Ъ (approx)
    case 0x42B: return G_Y;  // Ы (approx)
    case 0x42C: return C_L;  // Ь (approx)
    case 0x42D: return G_E;  // Э (approx)
    case 0x42E: return C_YU; // Ю
    case 0x42F: return G_R;  // Я (approx)
    case 0x401: return G_E;  // Ё
    default: return G_SPACE;
    }
}

uint32_t next_codepoint(const char **p)
{
    const uint8_t *s = (const uint8_t *)(*p);
    if (s[0] == 0) {
        return 0;
    }
    if (s[0] < 0x80) {
        *p += 1;
        return s[0];
    }
    if ((s[0] & 0xE0) == 0xC0 && s[1]) {
        *p += 2;
        return (uint32_t)((s[0] & 0x1F) << 6) | (uint32_t)(s[1] & 0x3F);
    }
    *p += 1;
    return '?';
}

void fill_rect_band(uint16_t *buf, int y0, int rows, int x, int y, int w, int h,
                    uint16_t color)
{
    int top = y > y0 ? y : y0;
    int bottom = y + h < y0 + rows ? y + h : y0 + rows;
    if (top >= bottom || w <= 0) {
        return;
    }
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (x + w > W) {
        w = W - x;
    }
    if (w <= 0) {
        return;
    }
    for (int yy = top; yy < bottom; yy++) {
        uint16_t *row = buf + (yy - y0) * W + x;
        for (int i = 0; i < w; i++) {
            row[i] = color;
        }
    }
}

int text_width(const char *s, int scale)
{
    int count = 0;
    const char *p = s;
    while (next_codepoint(&p)) {
        count++;
    }
    return count > 0 ? count * (FONT_W + 1) * scale - scale : 0;
}

int fit_scale(const char *s, int max_scale, int max_width)
{
    int scale = max_scale;
    while (scale > 1 && text_width(s, scale) > max_width) {
        scale--;
    }
    return scale;
}

void draw_text_band(uint16_t *buf, int y0, int rows, int x, int y, int scale,
                    uint16_t color, const char *s)
{
    const char *p = s;
    while (true) {
        const uint32_t cp = next_codepoint(&p);
        if (cp == 0) {
            break;
        }
        const uint8_t *glyph = glyph_for_cp(cp);
        for (int col = 0; col < FONT_W; col++) {
            const uint8_t bits = glyph[col];
            for (int row = 0; row < FONT_H; row++) {
                if (bits & (1u << row)) {
                    fill_rect_band(buf, y0, rows, x + col * scale,
                                   y + row * scale, scale, scale, color);
                }
            }
        }
        x += (FONT_W + 1) * scale;
    }
}

void draw_centered_band(uint16_t *buf, int y0, int rows, int y, int scale,
                        uint16_t color, const char *s)
{
    int x = (W - text_width(s, scale)) / 2;
    if (x < 0) {
        x = 0;
    }
    draw_text_band(buf, y0, rows, x, y, scale, color, s);
}

void render_screen(void)
{
    if (!s_ready) {
        return;
    }
    const int band = UNI_DISPLAY_RAW_BAND_ROWS;
    for (int y0 = 0; y0 < H; y0 += band) {
        int rows = H - y0;
        if (rows > band) {
            rows = band;
        }
        uint16_t *buf = uni_display_raw_buffer();

        fill_rect_band(buf, y0, rows, 0, 0, W, H, COL_BG);
        fill_rect_band(buf, y0, rows, 0, 0, W, 4, COL_PINK);

        const int ts = fit_scale(s_title, 4, W - 36);
        draw_centered_band(buf, y0, rows, 72, ts, COL_PINK, s_title);
        fill_rect_band(buf, y0, rows, 70, 132, W - 140, 2, COL_TRACK);

        const int ss = fit_scale(s_status, 3, W - 24);
        draw_centered_band(buf, y0, rows, 172, ss, COL_FG, s_status);

        if (s_detail[0]) {
            const int ds = fit_scale(s_detail, 2, W - 24);
            draw_centered_band(buf, y0, rows, 230, ds, COL_DIM, s_detail);
        }

        if (s_percent >= 0) {
            int pct = s_percent;
            if (pct < 0) {
                pct = 0;
            }
            if (pct > 100) {
                pct = 100;
            }
            const int bx = 45;
            const int bw = W - 90;
            fill_rect_band(buf, y0, rows, bx, 300, bw, 28, COL_TRACK);
            const int fill = bw * pct / 100;
            if (fill > 0) {
                fill_rect_band(buf, y0, rows, bx, 300, fill, 28, COL_GREEN);
            }
            char pct_text[8];
            snprintf(pct_text, sizeof(pct_text), "%d%%", pct);
            draw_centered_band(buf, y0, rows, 350, 4, COL_FG, pct_text);
        }

        draw_centered_band(buf, y0, rows, 456, 2, COL_DIM, "RECOVERY 1.0.0");
        uni_display_raw_send(y0, rows);
    }
    uni_display_raw_wait_idle();
}

}  // namespace

void recovery_ui_init(void)
{
    pmu_init();
    if (!uni_display_raw_begin(80000000, 2, 200)) {
        ESP_LOGE(TAG, "display init failed");
        s_ready = false;
        return;
    }
    s_ready = true;
}

void recovery_ui_render(const char *title, const char *status,
                        const char *detail, int percent)
{
    snprintf(s_title, sizeof(s_title), "%s", title ? title : "");
    snprintf(s_status, sizeof(s_status), "%s", status ? status : "");
    snprintf(s_detail, sizeof(s_detail), "%s", detail ? detail : "");
    s_percent = percent;
    render_screen();
}
