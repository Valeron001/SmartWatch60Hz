#include "uni_app.h"

void ui_ttcounter_app_enter(ui_app_ctx_t *ctx);
void ui_ttcounter_app_exit(ui_app_ctx_t *ctx);
void ui_ttcounter_app_layout(ui_app_ctx_t *ctx);
float ui_ttcounter_app_max(ui_app_ctx_t *ctx);
bool ui_ttcounter_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                            int x, int y, int dx, int dy);
bool ui_ttcounter_app_back(ui_app_ctx_t *ctx);
bool ui_ttcounter_app_back_priority(ui_app_ctx_t *ctx);
const uint16_t *ui_ttcounter_app_back_underlay(ui_app_ctx_t *ctx);
uint32_t ui_ttcounter_app_idle_timeout(ui_app_ctx_t *ctx);
bool ui_ttcounter_app_idle(ui_app_ctx_t *ctx);
void ui_generic_app_layout(ui_app_ctx_t *ctx);

void ui_agent_app_enter(ui_app_ctx_t *ctx);
void ui_agent_app_exit(ui_app_ctx_t *ctx);
void ui_agent_app_layout(ui_app_ctx_t *ctx);
bool ui_agent_app_tap(ui_app_ctx_t *ctx, uint16_t id, int x, int y);
bool ui_agent_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                        int x, int y, int dx, int dy);
bool ui_agent_app_back(ui_app_ctx_t *ctx);
bool ui_agent_app_back_priority(ui_app_ctx_t *ctx);
const uint16_t *ui_agent_app_back_underlay(ui_app_ctx_t *ctx);
uint32_t ui_agent_app_idle_timeout(ui_app_ctx_t *ctx);
bool ui_agent_app_idle(ui_app_ctx_t *ctx);

void ui_wifi_app_enter(ui_app_ctx_t *ctx);
void ui_wifi_app_exit(ui_app_ctx_t *ctx);
void ui_wifi_app_layout(ui_app_ctx_t *ctx);
bool ui_wifi_app_back(ui_app_ctx_t *ctx);
bool ui_wifi_app_back_priority(ui_app_ctx_t *ctx);
const uint16_t *ui_wifi_app_back_underlay(ui_app_ctx_t *ctx);
bool ui_wifi_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                       int x, int y, int dx, int dy);
bool ui_wifi_app_idle(ui_app_ctx_t *ctx);

void ui_settings_app_enter(ui_app_ctx_t *ctx);
void ui_settings_app_exit(ui_app_ctx_t *ctx);
void ui_settings_app_layout(ui_app_ctx_t *ctx);
bool ui_settings_app_tap(ui_app_ctx_t *ctx, uint16_t id, int x, int y);
bool ui_settings_app_swipe(ui_app_ctx_t *ctx, uint16_t id, int dx, int dy);
bool ui_settings_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                           int x, int y, int dx, int dy);
bool ui_settings_app_back(ui_app_ctx_t *ctx);
bool ui_settings_app_back_priority(ui_app_ctx_t *ctx);

void ui_imu_app_enter(ui_app_ctx_t *ctx);
void ui_imu_app_exit(ui_app_ctx_t *ctx);
void ui_imu_app_layout(ui_app_ctx_t *ctx);

void ui_recovery_app_enter(ui_app_ctx_t *ctx);
void ui_recovery_app_exit(ui_app_ctx_t *ctx);
void ui_recovery_app_layout(ui_app_ctx_t *ctx);
bool ui_recovery_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                           int x, int y, int dx, int dy);
bool ui_recovery_app_back(ui_app_ctx_t *ctx);
bool ui_recovery_app_back_priority(ui_app_ctx_t *ctx);

void ui_cust_app_enter(ui_app_ctx_t *ctx);
void ui_cust_app_exit(ui_app_ctx_t *ctx);
void ui_cust_app_layout(ui_app_ctx_t *ctx);
bool ui_cust_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                       int x, int y, int dx, int dy);
bool ui_cust_app_back(ui_app_ctx_t *ctx);
uint32_t ui_cust_app_idle_timeout(ui_app_ctx_t *ctx);

const ui_app_t UI_APPS[] = {
    {"ttcounter", "TTC", "TT COUNTER", UI_COLOR_YELLOW,
     UI_APP_FLAG_SCROLL | UI_APP_FLAG_BACK_ANIM | UI_APP_FLAG_BACK_EASY,
     ui_ttcounter_app_enter, ui_ttcounter_app_exit, ui_ttcounter_app_layout,
     nullptr, nullptr, ui_ttcounter_app_max, ui_ttcounter_app_touch,
     ui_ttcounter_app_back, ui_ttcounter_app_back_priority,
     ui_ttcounter_app_back_underlay,
     ui_ttcounter_app_idle_timeout, ui_ttcounter_app_idle},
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
    {"agent", "AI", "AGENT AI", UI_COLOR_CYAN, UI_APP_FLAG_BACK_ANIM,
     ui_agent_app_enter, ui_agent_app_exit, ui_agent_app_layout,
     ui_agent_app_tap, nullptr, nullptr, ui_agent_app_touch,
     ui_agent_app_back, ui_agent_app_back_priority,
     ui_agent_app_back_underlay, ui_agent_app_idle_timeout,
     ui_agent_app_idle},
    {"wifi", "WIFI", "WI-FI OTA", UI_COLOR_YELLOW, UI_APP_FLAG_BACK_ANIM,
     ui_wifi_app_enter, ui_wifi_app_exit, ui_wifi_app_layout, nullptr,
     nullptr, nullptr, ui_wifi_app_touch, ui_wifi_app_back,
     ui_wifi_app_back_priority, ui_wifi_app_back_underlay,
     nullptr, ui_wifi_app_idle},
    {"cust", "CUST", "CUSTOM", UI_COLOR_ORANGE, 0,
     ui_cust_app_enter, ui_cust_app_exit, ui_cust_app_layout, nullptr,
     nullptr, nullptr, ui_cust_app_touch, ui_cust_app_back, nullptr,
     nullptr, ui_cust_app_idle_timeout, nullptr},
    {"recovery", "REC", "RECOVERY", UI_COLOR_PINK, 0,
     ui_recovery_app_enter, ui_recovery_app_exit, ui_recovery_app_layout,
     nullptr, nullptr, nullptr, ui_recovery_app_touch, ui_recovery_app_back,
     ui_recovery_app_back_priority, nullptr},
};

static_assert(sizeof(UI_APPS) / sizeof(UI_APPS[0]) <= UI_APP_MAX,
              "UI_APPS exceeds UI_APP_MAX");

extern const int UI_APP_COUNT = sizeof(UI_APPS) / sizeof(UI_APPS[0]);
