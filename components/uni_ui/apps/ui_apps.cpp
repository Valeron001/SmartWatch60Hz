#include "uni_app.h"

void ui_scroll_app_layout(ui_app_ctx_t *ctx);
float ui_scroll_app_max(ui_app_ctx_t *ctx);

void ui_pong_app_enter(ui_app_ctx_t *ctx);
void ui_pong_app_layout(ui_app_ctx_t *ctx);
bool ui_pong_app_tap(ui_app_ctx_t *ctx, uint16_t id, int x, int y);
bool ui_pong_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                       int x, int y, int dx, int dy);
void ui_wheel_app_enter(ui_app_ctx_t *ctx);
void ui_wheel_app_layout(ui_app_ctx_t *ctx);
bool ui_wheel_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                        int x, int y, int dx, int dy);
void ui_dropdown_app_enter(ui_app_ctx_t *ctx);
void ui_dropdown_app_layout(ui_app_ctx_t *ctx);
bool ui_dropdown_app_tap(ui_app_ctx_t *ctx, uint16_t id, int x, int y);
bool ui_dropdown_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                           int x, int y, int dx, int dy);

void ui_generic_app_layout(ui_app_ctx_t *ctx);

void ui_settings_app_enter(ui_app_ctx_t *ctx);
void ui_settings_app_layout(ui_app_ctx_t *ctx);
bool ui_settings_app_tap(ui_app_ctx_t *ctx, uint16_t id, int x, int y);
bool ui_settings_app_swipe(ui_app_ctx_t *ctx, uint16_t id, int dx, int dy);
bool ui_settings_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                           int x, int y, int dx, int dy);

void ui_layout_app_enter(ui_app_ctx_t *ctx);
void ui_layout_app_layout(ui_app_ctx_t *ctx);
bool ui_layout_app_tap(ui_app_ctx_t *ctx, uint16_t id, int x, int y);
bool ui_layout_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                         int x, int y, int dx, int dy);
void ui_image_app_enter(ui_app_ctx_t *ctx);
void ui_image_app_layout(ui_app_ctx_t *ctx);
void ui_arc_app_enter(ui_app_ctx_t *ctx);
void ui_arc_app_layout(ui_app_ctx_t *ctx);
bool ui_arc_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                      int x, int y, int dx, int dy);

const ui_app_t UI_APPS[] = {
    {"scroll", "SCRL", "SCROLL TEST", UI_COLOR_BLUE, UI_APP_FLAG_SCROLL,
     ui_scroll_app_enter, nullptr, ui_scroll_app_layout, nullptr, nullptr, ui_scroll_app_max, nullptr},
    {"pong", "PONG", "SCENE TEST", UI_COLOR_GREEN, 0,
     ui_pong_app_enter, nullptr, ui_pong_app_layout, ui_pong_app_tap,
     nullptr, nullptr, ui_pong_app_touch},
    {"wheel", "WHL", "SCENE WHEEL", UI_COLOR_PURPLE, UI_APP_FLAG_TAP_BACK,
     ui_wheel_app_enter, nullptr, ui_wheel_app_layout, nullptr,
     nullptr, nullptr, ui_wheel_app_touch},
    {"dropdown", "DRP", "SCENE DROPDOWN", UI_COLOR_CYAN, 0,
     ui_dropdown_app_enter, nullptr, ui_dropdown_app_layout, ui_dropdown_app_tap,
     nullptr, nullptr, ui_dropdown_app_touch},
    {"layout", "LAY", "LAYOUT TEST", UI_COLOR_PINK, UI_APP_FLAG_TAP_BACK,
     ui_layout_app_enter, nullptr, ui_layout_app_layout, ui_layout_app_tap,
     nullptr, nullptr, ui_layout_app_touch},
    {"arc", "ARC", "ARC TEST", UI_COLOR_BLUE, UI_APP_FLAG_TAP_BACK,
     ui_arc_app_enter, nullptr, ui_arc_app_layout, nullptr,
     nullptr, nullptr, ui_arc_app_touch},
    {"image", "IMG", "IMAGE TEST", UI_COLOR_YELLOW, UI_APP_FLAG_TAP_BACK,
     ui_image_app_enter, nullptr, ui_image_app_layout, nullptr,
     nullptr, nullptr, nullptr},
    {"settings", "SET", "SETTINGS", UI_COLOR_ORANGE, 0,
     ui_settings_app_enter, nullptr, ui_settings_app_layout, ui_settings_app_tap,
     ui_settings_app_swipe, nullptr, ui_settings_app_touch},
    {"selector", "PRX", "SELECTOR", UI_COLOR_PURPLE, UI_APP_FLAG_TAP_BACK | UI_APP_FLAG_CACHE,
     nullptr, nullptr, ui_generic_app_layout, nullptr, nullptr, nullptr, nullptr},
    {"agent", "AI", "AGENT AI", UI_COLOR_CYAN, UI_APP_FLAG_TAP_BACK | UI_APP_FLAG_CACHE,
     nullptr, nullptr, ui_generic_app_layout, nullptr, nullptr, nullptr, nullptr},
    {"wifi", "WIFI", "WIFI OTA", UI_COLOR_YELLOW, UI_APP_FLAG_TAP_BACK | UI_APP_FLAG_CACHE,
     nullptr, nullptr, ui_generic_app_layout, nullptr, nullptr, nullptr, nullptr},
    {"pay", "PAY", "PAY TICKET", UI_COLOR_PINK, UI_APP_FLAG_TAP_BACK | UI_APP_FLAG_CACHE,
     nullptr, nullptr, ui_generic_app_layout, nullptr, nullptr, nullptr, nullptr},
};

static_assert(sizeof(UI_APPS) / sizeof(UI_APPS[0]) <= UI_APP_MAX,
              "UI_APPS exceeds UI_APP_MAX");

extern const int UI_APP_COUNT = sizeof(UI_APPS) / sizeof(UI_APPS[0]);
