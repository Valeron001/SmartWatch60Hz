#include "uni_app.h"

void ui_scroll_app_layout(ui_app_ctx_t *ctx);
float ui_scroll_app_max(ui_app_ctx_t *ctx);

void ui_pong_app_enter(ui_app_ctx_t *ctx);
void ui_pong_app_exit(ui_app_ctx_t *ctx);
void ui_pong_app_layout(ui_app_ctx_t *ctx);
bool ui_pong_app_tap(ui_app_ctx_t *ctx, uint16_t id, int x, int y);
bool ui_pong_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                       int x, int y, int dx, int dy);
bool ui_pong_app_back(ui_app_ctx_t *ctx);
bool ui_pong_app_back_priority(ui_app_ctx_t *ctx);
const uint16_t *ui_pong_app_back_underlay(ui_app_ctx_t *ctx);
void ui_ttcounter_app_enter(ui_app_ctx_t *ctx);
void ui_ttcounter_app_exit(ui_app_ctx_t *ctx);
void ui_ttcounter_app_layout(ui_app_ctx_t *ctx);
float ui_ttcounter_app_max(ui_app_ctx_t *ctx);
bool ui_ttcounter_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                            int x, int y, int dx, int dy);
bool ui_ttcounter_app_back(ui_app_ctx_t *ctx);
bool ui_ttcounter_app_back_priority(ui_app_ctx_t *ctx);
const uint16_t *ui_ttcounter_app_back_underlay(ui_app_ctx_t *ctx);
void ui_wheel_app_enter(ui_app_ctx_t *ctx);
void ui_wheel_app_layout(ui_app_ctx_t *ctx);
bool ui_wheel_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                        int x, int y, int dx, int dy);
void ui_dropdown_app_enter(ui_app_ctx_t *ctx);
void ui_dropdown_app_layout(ui_app_ctx_t *ctx);
bool ui_dropdown_app_tap(ui_app_ctx_t *ctx, uint16_t id, int x, int y);
bool ui_dropdown_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                           int x, int y, int dx, int dy);
bool ui_dropdown_app_back(ui_app_ctx_t *ctx);
bool ui_dropdown_app_back_priority(ui_app_ctx_t *ctx);

void ui_generic_app_layout(ui_app_ctx_t *ctx);

void ui_wifi_app_enter(ui_app_ctx_t *ctx);
void ui_wifi_app_exit(ui_app_ctx_t *ctx);
void ui_wifi_app_layout(ui_app_ctx_t *ctx);
bool ui_wifi_app_back(ui_app_ctx_t *ctx);
bool ui_wifi_app_back_priority(ui_app_ctx_t *ctx);
const uint16_t *ui_wifi_app_back_underlay(ui_app_ctx_t *ctx);
bool ui_wifi_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                       int x, int y, int dx, int dy);

void ui_settings_app_enter(ui_app_ctx_t *ctx);
void ui_settings_app_exit(ui_app_ctx_t *ctx);
void ui_settings_app_layout(ui_app_ctx_t *ctx);
bool ui_settings_app_tap(ui_app_ctx_t *ctx, uint16_t id, int x, int y);
bool ui_settings_app_swipe(ui_app_ctx_t *ctx, uint16_t id, int dx, int dy);
bool ui_settings_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                           int x, int y, int dx, int dy);
bool ui_settings_app_back(ui_app_ctx_t *ctx);
bool ui_settings_app_back_priority(ui_app_ctx_t *ctx);

void ui_layout_app_enter(ui_app_ctx_t *ctx);
void ui_layout_app_layout(ui_app_ctx_t *ctx);
bool ui_layout_app_tap(ui_app_ctx_t *ctx, uint16_t id, int x, int y);
bool ui_layout_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                         int x, int y, int dx, int dy);
bool ui_layout_app_back(ui_app_ctx_t *ctx);
bool ui_layout_app_back_priority(ui_app_ctx_t *ctx);
void ui_image_app_enter(ui_app_ctx_t *ctx);
void ui_image_app_layout(ui_app_ctx_t *ctx);
void ui_arc_app_enter(ui_app_ctx_t *ctx);
void ui_imu_app_enter(ui_app_ctx_t *ctx);
void ui_imu_app_exit(ui_app_ctx_t *ctx);
void ui_imu_app_layout(ui_app_ctx_t *ctx);
void ui_arc_app_layout(ui_app_ctx_t *ctx);
bool ui_arc_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                      int x, int y, int dx, int dy);

const ui_app_t UI_APPS[] = {
    {"scroll", "SCRL", "SCROLL TEST", UI_COLOR_BLUE, UI_APP_FLAG_SCROLL,
     ui_scroll_app_enter, nullptr, ui_scroll_app_layout, nullptr, nullptr, ui_scroll_app_max, nullptr},
    {"pong", "PONG", "SCENE TEST", UI_COLOR_GREEN,
     UI_APP_FLAG_SCENE_ONLY | UI_APP_FLAG_BACK_ANIM,
      ui_pong_app_enter, ui_pong_app_exit, ui_pong_app_layout, ui_pong_app_tap,
      nullptr, nullptr, ui_pong_app_touch, ui_pong_app_back,
      ui_pong_app_back_priority, ui_pong_app_back_underlay},
    {"ttcounter", "TTC", "TT COUNTER", UI_COLOR_YELLOW,
     UI_APP_FLAG_SCROLL | UI_APP_FLAG_BACK_ANIM | UI_APP_FLAG_BACK_EASY,
     ui_ttcounter_app_enter, ui_ttcounter_app_exit, ui_ttcounter_app_layout,
     nullptr, nullptr, ui_ttcounter_app_max, ui_ttcounter_app_touch,
     ui_ttcounter_app_back, ui_ttcounter_app_back_priority,
     ui_ttcounter_app_back_underlay},
    {"wheel", "WHL", "SCENE WHEEL", UI_COLOR_PURPLE,
     UI_APP_FLAG_SCENE_ONLY,
     ui_wheel_app_enter, nullptr, ui_wheel_app_layout, nullptr,
     nullptr, nullptr, ui_wheel_app_touch},
    {"dropdown", "DRP", "SCENE DROPDOWN", UI_COLOR_CYAN, UI_APP_FLAG_SCENE_ONLY,
     ui_dropdown_app_enter, nullptr, ui_dropdown_app_layout, ui_dropdown_app_tap,
     nullptr, nullptr, ui_dropdown_app_touch, ui_dropdown_app_back,
     ui_dropdown_app_back_priority},
    {"layout", "LAY", "LAYOUT TEST", UI_COLOR_PINK,
     UI_APP_FLAG_SCENE_ONLY,
     ui_layout_app_enter, nullptr, ui_layout_app_layout, ui_layout_app_tap,
     nullptr, nullptr, ui_layout_app_touch, ui_layout_app_back,
     ui_layout_app_back_priority},
    {"arc", "ARC", "ARC TEST", UI_COLOR_BLUE,
     UI_APP_FLAG_SCENE_ONLY,
     ui_arc_app_enter, nullptr, ui_arc_app_layout, nullptr,
     nullptr, nullptr, ui_arc_app_touch},
    {"image", "IMG", "IMAGE TEST", UI_COLOR_YELLOW,
     UI_APP_FLAG_SCENE_ONLY,
     ui_image_app_enter, nullptr, ui_image_app_layout, nullptr,
     nullptr, nullptr, nullptr},
    {"imu", "BALL", "IMU BALL", UI_COLOR_CYAN, 0,
     ui_imu_app_enter, ui_imu_app_exit, ui_imu_app_layout, nullptr,
     nullptr, nullptr, nullptr},
    {"settings", "SET", "SETTINGS", UI_COLOR_ORANGE, 0,
     ui_settings_app_enter, ui_settings_app_exit, ui_settings_app_layout,
     ui_settings_app_tap,
     ui_settings_app_swipe, nullptr, ui_settings_app_touch, ui_settings_app_back,
     ui_settings_app_back_priority},
    {"selector", "PRX", "SELECTOR", UI_COLOR_PURPLE, UI_APP_FLAG_CACHE,
     nullptr, nullptr, ui_generic_app_layout, nullptr, nullptr, nullptr, nullptr},
    {"agent", "AI", "AGENT AI", UI_COLOR_CYAN, UI_APP_FLAG_CACHE,
     nullptr, nullptr, ui_generic_app_layout, nullptr, nullptr, nullptr, nullptr},
    {"wifi", "WIFI", "WI-FI OTA", UI_COLOR_YELLOW, UI_APP_FLAG_BACK_ANIM,
     ui_wifi_app_enter, ui_wifi_app_exit, ui_wifi_app_layout, nullptr,
     nullptr, nullptr, ui_wifi_app_touch, ui_wifi_app_back,
     ui_wifi_app_back_priority, ui_wifi_app_back_underlay},
    {"pay", "PAY", "PAY TICKET", UI_COLOR_PINK, UI_APP_FLAG_CACHE,
     nullptr, nullptr, ui_generic_app_layout, nullptr, nullptr, nullptr, nullptr},
};

static_assert(sizeof(UI_APPS) / sizeof(UI_APPS[0]) <= UI_APP_MAX,
              "UI_APPS exceeds UI_APP_MAX");

extern const int UI_APP_COUNT = sizeof(UI_APPS) / sizeof(UI_APPS[0]);
