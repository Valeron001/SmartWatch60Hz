#include "uni_app.h"
#include "uni_settings.h"
#include "settings_timezones.h"
#include "uni_scene.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <nvs.h>
#include "esp_timer.h"

enum {
    WHEEL_HOUR = 200,
    WHEEL_MINUTE,
    WHEEL_DAY,
    WHEEL_MONTH,
    WHEEL_YEAR,
    SETTINGS_SYNC = 400,
    SETTINGS_TZ = 500,
};

#define WHEEL_H 112
#define FIELD_H (WHEEL_H + 12)
#define WHEEL_BOX_W 100
#define WHEEL_BOX_H 52

#define TOP_WHEEL_W 104
#define TOP_FIELD_W 124
#define BOTTOM_WHEEL_W 104
#define BOTTOM_FIELD_W 124

#define TOP_Y 70
#define BOTTOM_Y 200
#define BUTTON_Y 360
#define BUTTON_H 56

static const uint16_t SETTINGS_BOX_YELLOW = ui_color_be(205, 165, 45);
static const uint16_t SETTINGS_BUTTON_RED = ui_color_be(170, 30, 35);
static const uint16_t SETTINGS_TZ_GREEN = ui_color_be(76, 175, 80);
static const uint16_t SETTINGS_TZ_YELLOW = ui_color_be(198, 161, 2);

typedef struct {
    ui_wheel_t wheel;
    ui_wheel_field_t field;
    float base;
    float target;
    float velocity;
    bool dragging;
    uint32_t last_move_us;
    int wheel_h;
    uint32_t tag;
} date_wheel_t;

typedef struct {
    int hour;
    int minute;
    int day;
    int month;
    int year;
    bool ready;
} settings_state_t;

static settings_state_t settings;
static date_wheel_t hour_wheel;
static date_wheel_t minute_wheel;
static date_wheel_t day_wheel;
static date_wheel_t month_wheel;
static date_wheel_t year_wheel;
static date_wheel_t *active_wheel;
static uint32_t last_tick_us;
static bool settings_dirty;
static int settings_last_scroll = -1;

static bool tz_open;
static int tz_index;
static int tz_scroll;
static int tz_touch_start_y;
static int tz_touch_start_scroll;
static char tz_posix[24] = "MSK-3";

static uni_scene::Scene tz_scene;
static uni_scene::Node tz_scene_field;
static uni_scene::Node tz_scene_list;
static uni_scene::Node tz_scene_rows[SETTINGS_TZ_COUNT];
static bool tz_scene_built;
static bool tz_scene_open;

#define TZ_LIST_OFFSET 142
#define TZ_ROW_H 48

static char hour_text[24][4];
static char minute_text[60][4];
static char day_text[31][4];
static char month_text[12][4];
static char year_text[100][8];
static const char *hour_items[24];
static const char *minute_items[60];
static const char *day_items[31];
static const char *month_items[12];
static const char *year_items[100];

static int settings_days_in_month(int year, int month)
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

static int wrap_index(int value, int count)
{
    int v = value % count;
    return v < 0 ? v + count : v;
}

static void settings_build_values(void)
{
    for (int i = 0; i < 24; i++) {
        snprintf(hour_text[i], sizeof(hour_text[i]), "%02d", i);
        hour_items[i] = hour_text[i];
    }
    for (int i = 0; i < 60; i++) {
        snprintf(minute_text[i], sizeof(minute_text[i]), "%02d", i);
        minute_items[i] = minute_text[i];
    }
    for (int i = 0; i < 31; i++) {
        snprintf(day_text[i], sizeof(day_text[i]), "%02d", i + 1);
        day_items[i] = day_text[i];
    }
    for (int i = 0; i < 12; i++) {
        snprintf(month_text[i], sizeof(month_text[i]), "%02d", i + 1);
        month_items[i] = month_text[i];
    }
    for (int i = 0; i < 100; i++) {
        snprintf(year_text[i], sizeof(year_text[i]), "%04d", 2000 + i);
        year_items[i] = year_text[i];
    }
}

static void wheel_set(date_wheel_t *w, const char *const *items, int count,
                      int selected, int box_w, uint16_t color, uint32_t *tag)
{
    const ui_wheel_style_t *style = uni_wheel_default_style();
    w->wheel.items = items;
    w->wheel.count = count;
    w->wheel.selected = selected;
    w->wheel.offset = (float)selected;
    w->target = (float)selected;
    w->velocity = 0.0f;
    w->base = (float)selected;
    w->dragging = false;
    w->wheel_h = WHEEL_H;
    w->field.scale = 1.0f;
    w->field.spacing = (float)style->gap_px / (float)WHEEL_H;
    w->field.box_w = box_w;
    w->field.box_h = WHEEL_BOX_H;
    w->field.box_dy = 0;
    w->field.box_color = color;
    w->field.font = &uni_font_cyr36;
    w->field.vertical = true;
    w->tag++;
    (*tag)++;
}

static void settings_sync_wheels(void)
{
    uint32_t tag = 1;
    wheel_set(&hour_wheel, hour_items, 24, settings.hour, WHEEL_BOX_W,
              SETTINGS_BOX_YELLOW, &tag);
    wheel_set(&minute_wheel, minute_items, 60, settings.minute, WHEEL_BOX_W,
              SETTINGS_BOX_YELLOW, &tag);
    wheel_set(&day_wheel, day_items, 31, settings.day - 1, WHEEL_BOX_W,
              UI_COLOR_BLUE, &tag);
    wheel_set(&month_wheel, month_items, 12, settings.month - 1, WHEEL_BOX_W,
              UI_COLOR_BLUE, &tag);
    wheel_set(&year_wheel, year_items, 100, settings.year - 2000, WHEEL_BOX_W,
              UI_COLOR_BLUE, &tag);
}

static void settings_state_refresh(void);

static bool tz_label_to_posix(const char *label, char *out, size_t out_size)
{
    if (!label || !out || out_size == 0) {
        return false;
    }
    if (strstr(label, "MSK")) {
        snprintf(out, out_size, "MSK-3");
        return true;
    }
    const char *utc = strstr(label, "UTC");
    if (!utc || (utc[3] != '+' && utc[3] != '-')) {
        return false;
    }
    int offset = atoi(utc + 4);
    if (offset < 0) {
        offset = -offset;
    }
    snprintf(out, out_size, "UTC%c%d", utc[3] == '+' ? '-' : '+', offset);
    return true;
}

static void tz_apply_index(int index)
{
    if (index < 0 || index >= SETTINGS_TZ_COUNT) {
        index = 0;
    }
    char posix[24] = "MSK-3";
    if (!tz_label_to_posix(SETTINGS_TZ_LABELS[index], posix, sizeof(posix))) {
        snprintf(posix, sizeof(posix), "MSK-3");
    }
    setenv("TZ", posix, 1);
    tzset();
    tz_index = index;
    snprintf(tz_posix, sizeof(tz_posix), "%s", posix);
}

static void tz_load_index(void)
{
    uint16_t saved = 0;
    nvs_handle_t handle;
    if (nvs_open("uni_ui", NVS_READONLY, &handle) == ESP_OK) {
        if (nvs_get_u16(handle, "tz_idx", &saved) != ESP_OK) {
            saved = 0;
        }
        nvs_close(handle);
    }
    tz_apply_index(saved < SETTINGS_TZ_COUNT ? saved : 0);
}

static void tz_save_index(void)
{
    nvs_handle_t handle;
    if (nvs_open("uni_ui", NVS_READWRITE, &handle) == ESP_OK) {
        nvs_set_u16(handle, "tz_idx", (uint16_t)tz_index);
        nvs_commit(handle);
        nvs_close(handle);
    }
}

static int tz_list_top(const ui_app_ctx_t *ctx)
{
    const int page2_y = ctx->height - (int)(ctx->scroll_y + 0.5f);
    return page2_y + TZ_LIST_OFFSET;
}

static int tz_list_height(const ui_app_ctx_t *ctx)
{
    const int h = ctx->height - tz_list_top(ctx) - 12;
    return h > 0 ? h : 0;
}

static int tz_max_scroll(const ui_app_ctx_t *ctx)
{
    const int content = SETTINGS_TZ_COUNT * TZ_ROW_H;
    const int list_h = tz_list_height(ctx);
    const int range = content - list_h;
    return range > 0 ? range : 0;
}

static void tz_select_index(int index)
{
    if (index < 0 || index >= SETTINGS_TZ_COUNT) {
        return;
    }
    tz_apply_index(index);
    tz_save_index();
    settings_state_refresh();
    tz_scroll = index * TZ_ROW_H;
}

static void tz_scene_set_row_colors(void)
{
    for (int i = 0; i < SETTINGS_TZ_COUNT; i++) {
        tz_scene.set_color(tz_scene_rows[i],
                           i == tz_index ? SETTINGS_TZ_YELLOW : UI_COLOR_BAR);
    }
}

static bool tz_scene_field_tap(void *user, uni_scene::Node node, int x, int y)
{
    (void)user;
    (void)node;
    (void)x;
    (void)y;
    tz_scene_open = !tz_scene_open;
    tz_scene.set_visible(tz_scene_list, tz_scene_open);
    uni_app_request_redraw();
    return true;
}

static bool tz_scene_row_tap(void *user, uni_scene::Node node, int x, int y)
{
    (void)node;
    (void)x;
    (void)y;
    const int index = (int)(intptr_t)user;
    if (index < 0 || index >= SETTINGS_TZ_COUNT) {
        return false;
    }
    tz_select_index(index);
    tz_scene.set_text(tz_scene_field, SETTINGS_TZ_LABELS[index]);
    tz_scene.set_visible(tz_scene_list, false);
    tz_scene_open = false;
    tz_scene_set_row_colors();
    uni_app_request_redraw();
    return true;
}

static void tz_scene_build(void)
{
    if (tz_scene_built) {
        return;
    }
    const uni_scene::Node root = tz_scene.root();

    tz_scene_field = tz_scene.create(root, uni_scene::Kind::Button);
    tz_scene.set_rect(tz_scene_field, {18, 80, 374, 56});
    tz_scene.set_radius(tz_scene_field, 10);
    tz_scene.set_color(tz_scene_field, ui_color_be(30, 30, 30));
    tz_scene.set_border(tz_scene_field, 2, UI_COLOR_FG);
    tz_scene.set_text_color(tz_scene_field, SETTINGS_TZ_YELLOW);
    tz_scene.set_text(tz_scene_field, SETTINGS_TZ_LABELS[tz_index]);
    tz_scene.set_font(tz_scene_field, &uni_font_cyr24);
    tz_scene.set_on_tap(tz_scene_field, tz_scene_field_tap, nullptr);

    tz_scene_list = tz_scene.create(root, uni_scene::Kind::ScrollView);
    tz_scene.set_rect(tz_scene_list, {18, 142, 374, 348});
    tz_scene.set_color(tz_scene_list, UI_COLOR_BG);
    tz_scene.set_layout(tz_scene_list, uni_scene::Layout::Column);
    tz_scene.set_padding(tz_scene_list, 4, 4, 4, 4);
    tz_scene.set_gap(tz_scene_list, 4);
    tz_scene.set_hit_enabled(tz_scene_list, true);
    tz_scene.set_visible(tz_scene_list, false);

    for (int i = 0; i < SETTINGS_TZ_COUNT; i++) {
        tz_scene_rows[i] = tz_scene.create(tz_scene_list, uni_scene::Kind::Button);
        tz_scene.set_rect(tz_scene_rows[i], {0, 0, 366, 44});
        tz_scene.set_radius(tz_scene_rows[i], 6);
        tz_scene.set_color(tz_scene_rows[i], UI_COLOR_BAR);
        tz_scene.set_text_color(tz_scene_rows[i], UI_COLOR_FG);
        tz_scene.set_text(tz_scene_rows[i], SETTINGS_TZ_LABELS[i]);
        tz_scene.set_font(tz_scene_rows[i], &uni_font_cyr24);
        tz_scene.set_on_tap(tz_scene_rows[i], tz_scene_row_tap, (void *)(intptr_t)i);
    }
    tz_scene_set_row_colors();
    tz_scene_built = true;
}

static void settings_state_refresh(void)
{
    time_t now = time(NULL);
    struct tm ti = {};
    localtime_r(&now, &ti);
    settings.hour = ti.tm_hour;
    settings.minute = ti.tm_min;
    settings.day = ti.tm_mday;
    settings.month = ti.tm_mon + 1;
    settings.year = ti.tm_year + 1900;
    settings.ready = true;
    settings_dirty = false;
    settings_build_values();
    settings_sync_wheels();
}

void ui_settings_app_enter(ui_app_ctx_t *ctx)
{
    (void)ctx;
    last_tick_us = 0;
    active_wheel = NULL;
    tz_open = false;
    tz_load_index();
    tz_scene_build();
    tz_scene_open = false;
    tz_scene.set_visible(tz_scene_list, false);
    settings_state_refresh();
}

static date_wheel_t *wheel_for_id(uint16_t id)
{
    if (id == WHEEL_HOUR) return &hour_wheel;
    if (id == WHEEL_MINUTE) return &minute_wheel;
    if (id == WHEEL_DAY) return &day_wheel;
    if (id == WHEEL_MONTH) return &month_wheel;
    if (id == WHEEL_YEAR) return &year_wheel;
    return NULL;
}

static void settings_apply_wheel(date_wheel_t *w, int selected)
{
    if (w == &hour_wheel) {
        settings.hour = selected;
    } else if (w == &minute_wheel) {
        settings.minute = selected;
    } else if (w == &day_wheel) {
        settings.day = selected + 1;
        const int max = settings_days_in_month(settings.year, settings.month);
        if (settings.day > max) {
            settings.day = max;
            day_wheel.target = (float)(max - 1);
            day_wheel.wheel.offset = day_wheel.target;
            day_wheel.wheel.selected = max - 1;
            day_wheel.tag++;
        }
    } else if (w == &month_wheel) {
        settings.month = selected + 1;
        const int max = settings_days_in_month(settings.year, settings.month);
        if (settings.day > max) {
            settings.day = max;
            day_wheel.target = (float)(max - 1);
            day_wheel.wheel.offset = day_wheel.target;
            day_wheel.wheel.selected = max - 1;
            day_wheel.tag++;
        }
    } else if (w == &year_wheel) {
        settings.year = selected + 2000;
        const int max = settings_days_in_month(settings.year, settings.month);
        if (settings.day > max) {
            settings.day = max;
            day_wheel.target = (float)(max - 1);
            day_wheel.wheel.offset = day_wheel.target;
            day_wheel.wheel.selected = max - 1;
            day_wheel.tag++;
        }
    }
    settings_dirty = true;
}

bool ui_settings_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                           int x, int y, int dx, int dy)
{
    bool scene_handled = false;
    if (tz_scene_built) {
        if (phase == UI_TOUCH_DOWN) {
            scene_handled = tz_scene.dispatch_touch(uni_scene::TouchPhase::Down, x, y, dx, dy);
        } else if (phase == UI_TOUCH_MOVE) {
            scene_handled = tz_scene.dispatch_touch(uni_scene::TouchPhase::Move, x, y, dx, dy);
        } else if (phase == UI_TOUCH_UP) {
            scene_handled = tz_scene.dispatch_touch(uni_scene::TouchPhase::Up, x, y, dx, dy);
        }
        if (tz_scene.consume_redraw()) {
            uni_app_request_redraw();
        }
        if (scene_handled) {
            return true;
        }
    }

    if (tz_open) {
        const int max_scroll = tz_max_scroll(ctx);
        const int list_top = tz_list_top(ctx);
        if (phase == UI_TOUCH_DOWN) {
            tz_touch_start_y = y;
            tz_touch_start_scroll = tz_scroll;
            return true;
        }
        if (phase == UI_TOUCH_MOVE) {
            int next = tz_touch_start_scroll - (y - tz_touch_start_y);
            if (next < 0) next = 0;
            if (next > max_scroll) next = max_scroll;
            tz_scroll = next;
            uni_app_request_redraw();
            return true;
        }
        if (phase == UI_TOUCH_UP) {
            const int moved = y - tz_touch_start_y;
            if (moved < 10 && moved > -10) {
                const int row_y = y - list_top + tz_scroll;
                const int row = row_y >= 0 ? row_y / TZ_ROW_H : -1;
                if (row >= 0 && row < SETTINGS_TZ_COUNT) {
                    tz_select_index(row);
                }
                tz_open = false;
                uni_app_request_redraw();
            }
            return true;
        }
        return false;
    }

    if (phase == UI_TOUCH_DOWN) {
        date_wheel_t *wheel = wheel_for_id(id);
        if (!wheel) {
            return false;
        }
        active_wheel = wheel;
        wheel->base = wheel->wheel.offset;
        wheel->velocity = 0.0f;
        wheel->last_move_us = (uint32_t)esp_timer_get_time();
        wheel->dragging = true;
        return true;
    }

    if (!active_wheel) {
        return false;
    }

    if (phase == UI_TOUCH_MOVE) {
        const uint32_t now = (uint32_t)esp_timer_get_time();
        float dt = (float)(now - active_wheel->last_move_us) / 1000000.0f;
        if (dt < 0.001f) dt = 0.001f;
        if (dt > 0.10f) dt = 0.10f;
        const float next = active_wheel->base - (float)dy / (float)uni_wheel_default_style()->drag_step_px;
        float inst = (next - active_wheel->wheel.offset) / dt;
        if (inst > 60.0f) inst = 60.0f;
        if (inst < -60.0f) inst = -60.0f;
        active_wheel->velocity = active_wheel->velocity * 0.65f + inst * 0.35f;
        active_wheel->wheel.offset = next;
        active_wheel->last_move_us = now;
        active_wheel->tag++;
        return true;
    }

    if (phase == UI_TOUCH_UP) {
        const float snapped = roundf(active_wheel->wheel.offset);
        const int selected = wrap_index((int)snapped, active_wheel->wheel.count);
        active_wheel->target = snapped;
        active_wheel->wheel.selected = selected;
        active_wheel->dragging = false;
        if (fabsf(active_wheel->velocity) < 1.0f) {
            active_wheel->velocity = 0.0f;
        }
        active_wheel->tag++;
        settings_apply_wheel(active_wheel, selected);
        active_wheel = NULL;
        return true;
    }

    return false;
}

bool ui_settings_app_swipe(ui_app_ctx_t *ctx, uint16_t id, int dx, int dy)
{
    (void)ctx;
    (void)id;
    (void)dx;
    (void)dy;
    return false;
}

static void settings_wheel_tick(uint32_t now_us, date_wheel_t *w)
{
    if (w->dragging) {
        return;
    }
    float dt = 0.016f;
    if (last_tick_us && now_us > last_tick_us) {
        dt = (float)(now_us - last_tick_us) / 1000000.0f;
        if (dt > 0.05f) dt = 0.05f;
    }

    if (fabsf(w->velocity) > 0.4f) {
        w->wheel.offset += w->velocity * dt;
        w->velocity *= expf(-3.5f * dt);
        w->tag++;
        const int selected = wrap_index((int)roundf(w->wheel.offset),
                                        w->wheel.count);
        if (selected != w->wheel.selected) {
            w->wheel.selected = selected;
            settings_apply_wheel(w, selected);
        }
        if (fabsf(w->velocity) <= 0.4f) {
            w->velocity = 0.0f;
            w->target = roundf(w->wheel.offset);
        }
        return;
    }

    const float diff = w->target - w->wheel.offset;
    if (fabsf(diff) < 0.02f) {
        if (w->wheel.offset != w->target) {
            w->wheel.offset = w->target;
            w->tag++;
        }
        return;
    }
    w->wheel.offset += diff * fminf(1.0f, dt * 12.0f);
    w->tag++;
}

static void settings_wheel_at(UiBuilder &ui, uint16_t id, date_wheel_t *w,
                             int x, int y, int field_w, int wheel_w)
{
    w->field.x = x;
    w->field.y = y;
    w->field.w = field_w;
    w->field.h = FIELD_H;
    w->field.wheel_w = wheel_w;
    w->field.wheel_h = WHEEL_H;
    w->field.label = NULL;
    w->field.wheel = &w->wheel;
    ui.wheel_field(id, &w->field, w->tag);
}

static bool settings_commit_datetime(void)
{
    const int dim = settings_days_in_month(settings.year, settings.month);
    int day = settings.day;
    if (day > dim) {
        day = dim;
    }
    const bool ok = uni_settings_set_datetime(settings.year, settings.month, day,
                                              settings.hour, settings.minute);
    settings_dirty = false;
    return ok;
}

static bool settings_wheels_idle(void)
{
    const date_wheel_t *wheels[] = {&hour_wheel, &minute_wheel, &day_wheel,
                                    &month_wheel, &year_wheel};
    for (int i = 0; i < 5; i++) {
        const date_wheel_t *w = wheels[i];
        if (w->dragging || fabsf(w->velocity) > 0.4f ||
            fabsf(w->wheel.offset - w->target) > 0.02f) {
            return false;
        }
    }
    return true;
}

bool ui_settings_app_tap(ui_app_ctx_t *ctx, uint16_t id, int x, int y)
{
    if (tz_scene_built && tz_scene.dispatch_tap(x, y)) {
        return true;
    }
    if (id != SETTINGS_SYNC) {
        return false;
    }
    return settings_commit_datetime();
}

void ui_settings_app_layout(ui_app_ctx_t *ctx)
{
    if (!settings.ready) {
        settings_state_refresh();
    }

    uint32_t now_us = ctx->now_us;
    if (now_us - last_tick_us >= 16000u) {
        settings_wheel_tick(now_us, &hour_wheel);
        settings_wheel_tick(now_us, &minute_wheel);
        settings_wheel_tick(now_us, &day_wheel);
        settings_wheel_tick(now_us, &month_wheel);
        settings_wheel_tick(now_us, &year_wheel);
        last_tick_us = now_us;
    }
    if (settings_dirty && settings_wheels_idle()) {
        settings_commit_datetime();
    }

    UiBuilder &ui = *ctx->ui;
    const ui_theme_t *t = ctx->theme;
    const int width = ctx->width;
    const int height = ctx->height;
    const int scroll = (int)(ctx->scroll_y + 0.5f);
    if (scroll != settings_last_scroll) {
        settings_last_scroll = scroll;
        uni_app_request_redraw();
    }
    const int page1_y = -scroll;
    const int page2_y = height - scroll;

    tz_scene_build();
    tz_scene.set_rect(tz_scene.root(), {0, page2_y, width, height});
    tz_scene.update(ctx->now_us);
    if (tz_scene.consume_redraw()) {
        uni_app_request_redraw();
    }

    ui.begin();
    ui.screen(t->bg);

    const char *settings_label = "Settings";
    const int settings_w = ui.font_width(&uni_font_cyr24, settings_label);
    ui.font(&uni_font_cyr24, (width - settings_w) / 2, 16 + page1_y, t->green,
            settings_label);

    settings_wheel_at(ui, WHEEL_DAY, &day_wheel,
                      29, TOP_Y + page1_y, TOP_FIELD_W, TOP_WHEEL_W);
    settings_wheel_at(ui, WHEEL_MONTH, &month_wheel,
                      153, TOP_Y + page1_y, TOP_FIELD_W, TOP_WHEEL_W);
    settings_wheel_at(ui, WHEEL_YEAR, &year_wheel,
                      277, TOP_Y + page1_y, TOP_FIELD_W, TOP_WHEEL_W);

    settings_wheel_at(ui, WHEEL_HOUR, &hour_wheel,
                      91, BOTTOM_Y + page1_y, BOTTOM_FIELD_W, BOTTOM_WHEEL_W);
    settings_wheel_at(ui, WHEEL_MINUTE, &minute_wheel,
                      215, BOTTOM_Y + page1_y, BOTTOM_FIELD_W, BOTTOM_WHEEL_W);

    const int top_cy = TOP_Y + 5 + WHEEL_H / 2 + page1_y;
    ui.circle(143, top_cy, 3, t->fg);
    ui.circle(267, top_cy, 3, t->fg);

    const int bottom_cy = BOTTOM_Y + 5 + WHEEL_H / 2 + page1_y;
    ui.circle(205, bottom_cy - 8, 3, t->fg);
    ui.circle(205, bottom_cy + 8, 3, t->fg);

    const int button_x = (width - 300) / 2;
    ui.panel(SETTINGS_SYNC, button_x, BUTTON_Y + page1_y, 300, BUTTON_H, 12,
             SETTINGS_BUTTON_RED, 1);
    const char *sync = "СИНХРОНИЗАЦИЯ";
    const int sync_w = ui.font_width(&uni_font_cyr24, sync);
    ui.font(&uni_font_cyr24, button_x + (300 - sync_w) / 2,
            BUTTON_Y + page1_y + (BUTTON_H - uni_font_cyr24.line_height) / 2,
            t->fg, sync);

    /* Page 2: timezone, copied from Brookesia Settings. */
    const int tz_title_y = page2_y + 20;
    const char *tz_title = "Часовой пояс";
    const int tz_title_w = ui.font_width(&uni_font_cyr36, tz_title);
    ui.font(&uni_font_cyr36, (width - tz_title_w) / 2, tz_title_y,
            SETTINGS_TZ_GREEN, tz_title);

    static char tz_current[64];
    snprintf(tz_current, sizeof(tz_current), "Текущий: %s", tz_posix);
    const int tz_current_w = ui.font_width(&uni_font_cyr24, tz_current);
    ui.font(&uni_font_cyr24, (width - tz_current_w) / 2, page2_y + 142,
            t->fg, tz_current);

    time_t now = time(NULL);
    struct tm ti = {};
    localtime_r(&now, &ti);
    static char tz_time[64];
    snprintf(tz_time, sizeof(tz_time), "%02d.%02d.%04d %02d:%02d",
             ti.tm_mday, ti.tm_mon + 1, ti.tm_year + 1900, ti.tm_hour, ti.tm_min);
    const int tz_time_w = ui.font_width(&uni_font_cyr36, tz_time);
    ui.font(&uni_font_cyr36, (width - tz_time_w) / 2, page2_y + 170,
            t->fg, tz_time);

    tz_scene.emit(ui);
}

float ui_settings_app_max(ui_app_ctx_t *ctx)
{
    return (float)ctx->height;
}
