#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "uni_font.h"

#define UI_APP_MAX 16

#define UI_APP_FLAG_SCROLL 0x01u
#define UI_APP_FLAG_CACHE 0x04u
#define UI_APP_FLAG_SCENE_ONLY 0x08u
#define UI_APP_FLAG_BACK_ANIM 0x10u
#define UI_APP_FLAG_BACK_EASY 0x20u

constexpr uint16_t ui_color_be(uint8_t r, uint8_t g, uint8_t b)
{
    const uint16_t v = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    return (uint16_t)((v >> 8) | (v << 8));
}

constexpr uint16_t UI_COLOR_BG = ui_color_be(0, 0, 0);
constexpr uint16_t UI_COLOR_BAR = ui_color_be(14, 16, 20);
constexpr uint16_t UI_COLOR_FG = ui_color_be(240, 240, 235);
constexpr uint16_t UI_COLOR_DIM = ui_color_be(86, 92, 102);
constexpr uint16_t UI_COLOR_BLUE = ui_color_be(80, 170, 255);
constexpr uint16_t UI_COLOR_GREEN = ui_color_be(80, 240, 160);
constexpr uint16_t UI_COLOR_ORANGE = ui_color_be(255, 150, 60);
constexpr uint16_t UI_COLOR_PURPLE = ui_color_be(190, 120, 255);
constexpr uint16_t UI_COLOR_CYAN = ui_color_be(80, 220, 240);
constexpr uint16_t UI_COLOR_YELLOW = ui_color_be(250, 215, 90);
constexpr uint16_t UI_COLOR_PINK = ui_color_be(255, 120, 180);

class UiBuilder;
namespace uni_scene { class Scene; }

typedef struct {
    int width;
    int height;
    int font_h;
    uint16_t bg;
    uint16_t bar;
    uint16_t fg;
    uint16_t dim;
    uint16_t blue;
    uint16_t green;
    uint16_t orange;
    uint16_t purple;
    uint16_t cyan;
    uint16_t yellow;
    uint16_t pink;
} ui_theme_t;

typedef struct ui_app ui_app_t;

typedef enum {
    UI_TOUCH_DOWN = 0,
    UI_TOUCH_MOVE,
    UI_TOUCH_UP,
    UI_TOUCH_CANCEL,
} ui_touch_phase_t;

typedef struct {
    const char *const *items;
    int count;
    int selected;
    float offset;
} ui_wheel_t;

typedef struct {
    int gap_px;
    int drag_step_px;
} ui_wheel_style_t;

const ui_wheel_style_t *uni_wheel_default_style(void);

typedef struct {
    int x;
    int y;
    int w;
    int h;
    int wheel_w;
    int wheel_h;
    float scale;
    float spacing;
    int box_w;
    int box_h;
    int box_dy;
    uint16_t box_color;
    int frame_w;
    uint16_t frame_color;
    const uni_font_t *font;
    bool vertical;
    const char *label;
    ui_wheel_t *wheel;
} ui_wheel_field_t;

typedef struct ui_app_ctx {
    int index;
    uint32_t now_us;
    float scroll_y;
    int width;
    int height;
    int font_h;
    const ui_theme_t *theme;
    UiBuilder *ui;
    void *state;
    const ui_app_t *app;
    bool snapshot;
} ui_app_ctx_t;

struct ui_app {
    const char *id;
    const char *label;
    const char *title;
    uint16_t color;
    uint32_t flags;
    void (*enter)(ui_app_ctx_t *ctx);
    void (*exit)(ui_app_ctx_t *ctx);
    void (*layout)(ui_app_ctx_t *ctx);
    bool (*on_tap)(ui_app_ctx_t *ctx, uint16_t id, int x, int y);
    bool (*on_swipe)(ui_app_ctx_t *ctx, uint16_t id, int dx, int dy);
    float (*scroll_max)(ui_app_ctx_t *ctx);
    bool (*on_touch)(ui_app_ctx_t *ctx, int phase, uint16_t id,
                     int x, int y, int dx, int dy);
    bool (*on_back)(ui_app_ctx_t *ctx) = nullptr;
    bool (*back_priority)(ui_app_ctx_t *ctx) = nullptr;
    const uint16_t *(*back_underlay)(ui_app_ctx_t *ctx) = nullptr;
    uint32_t (*idle_timeout_ms)(ui_app_ctx_t *ctx) = nullptr;
    bool (*on_idle)(ui_app_ctx_t *ctx) = nullptr;
};

class UiBuilder {
public:
    UiBuilder(void *items, int *count);

    void begin();
    void screen(uint16_t color);
    void rect(int x, int y, int w, int h, uint16_t color);
    void rrect(int x, int y, int w, int h, int r, uint16_t color);
    void rrect_alpha(int x, int y, int w, int h, int r, uint16_t color,
                     uint8_t alpha);
    void circle(int x, int y, int r, uint16_t color);
    void arc(int x, int y, int w, int h, int thickness, uint16_t track,
             uint16_t fill, int percent);
    void slider(int x, int y, int w, int h, int min_value, int max_value,
                int value, uint16_t track, uint16_t fill, uint16_t knob);
    void image(int x, int y, int w, int h, const uint8_t *data, int stride,
               uint8_t format);
    void text(int x, int y, int scale, uint16_t color, const char *text);
    void font(const uni_font_t *font, int x, int y, uint16_t color, const char *text);
    int font_width(const uni_font_t *font, const char *text) const;
    void button(uint16_t id, int x, int y, int w, int h, const char *label);
    void panel(uint16_t id, int x, int y, int w, int h, int r, uint16_t color, uint32_t tag);
    void hit(uint16_t id, int x, int y, int w, int h);
    void wheel_field(uint16_t id, const ui_wheel_field_t *field, uint32_t tag);
    int text_width(const char *text, int scale) const;

    void push_clip(int x0, int y0, int x1, int y1);
    void pop_clip();

private:
    void *items_;
    int *count_;
    int clip_depth_;
    int16_t clip_[8][4];
    void apply_clip(void *item);
};

extern const ui_app_t UI_APPS[];
extern const int UI_APP_COUNT;

void uni_app_request_redraw(void);
void uni_app_request_damage(int x0, int y0, int x1, int y1);
/* Deferred request to return from the current app to the launcher. */
void uni_app_request_launcher(void);
int ui_slider_value_at(int x, int x0, int w, int min_value, int max_value,
                       int step);
bool uni_ui_snapshot_scene(uni_scene::Scene *scene, uint16_t *dst, int stride);
bool uni_ui_copy_current_frame(uint16_t *dst, int stride);
bool uni_ui_swap_forward_start(uint32_t duration_ms);

void ui_scroll_app_enter(ui_app_ctx_t *ctx);
