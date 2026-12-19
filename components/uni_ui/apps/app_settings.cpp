#include "uni_app.h"
#include "uni_settings.h"
#include "uni_imu.h"
#include "uni_wifi.h"
#include "settings_timezones.h"
#include "uni_scene.h"
#include "uni_ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <nvs.h>
#include <new>
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

enum {
    SETTINGS_SYNC = 400,
};

#define WHEEL_H 112
#define WHEEL_BOX_H 52

#define TOP_Y 70
#define BOTTOM_Y 200
#define BUTTON_Y 360
#define BUTTON_H 56

#define DISPLAY_TITLE_Y 20
#define DISPLAY_LABEL_X 24
#define DISPLAY_LABEL_W 240
#define DISPLAY_VALUE_X 264
#define DISPLAY_VALUE_W 122
#define DISPLAY_BRIGHT_LABEL_Y 84
#define DISPLAY_BRIGHT_SLIDER_Y 120
#define DISPLAY_VOL_LABEL_Y 204
#define DISPLAY_VOL_SLIDER_Y 240
#define DISPLAY_SLIDER_H 44
#define PAGE2_TITLE_Y 20
#define PAGE2_TZ_FIELD_Y 70
#define PAGE2_TZ_FIELD_H 56
#define PAGE2_TZ_LIST_Y (PAGE2_TZ_FIELD_Y + PAGE2_TZ_FIELD_H + 6)
#define PAGE2_TZ_LIST_H 342
/* Current date under the timezone dropdown, wallpaper section below it. */
#define PAGE2_DATE_Y 132
#define PAGE2_FACE_TITLE_Y 190
#define PAGE2_FACE_FIELD_Y 244
#define PAGE2_FACE_FIELD_H 56
#define PAGE2_FACE_LIST_Y (PAGE2_FACE_FIELD_Y + PAGE2_FACE_FIELD_H + 6)
#define PAGE2_FACE_LIST_H 192
#define PAGE2_FACE_ROW_H 44
#define SETTINGS_FACES_MAX 25
#define SETTINGS_FACE_NAME_LEN 40

#define POWER_TITLE_Y 18
#define POWER_ROW_X 18
#define POWER_ROW_Y 82
#define POWER_ROW_W 374
#define POWER_ROW_H 44
#define POWER_ROW_GAP 20
#define POWER_VALUE_W 140

#define CALIB_INFO_Y 18
#define CALIB_RESULT_Y 342
#define CALIB_BUTTON_Y 246
#define CALIB_BUTTON_W 280
#define CALIB_BUTTON_H 80
#define CALIB_PAGE_SHIFT 32

static const uint16_t SETTINGS_BOX_YELLOW = ui_color_be(205, 165, 45);
static const uint16_t SETTINGS_BUTTON_RED = ui_color_be(170, 30, 35);
static const uint16_t SETTINGS_TZ_GREEN = ui_color_be(76, 175, 80);
static const uint16_t SETTINGS_TZ_YELLOW = ui_color_be(198, 161, 2);

typedef struct {
    int hour;
    int minute;
    int day;
    int month;
    int year;
    bool ready;
} settings_state_t;

static settings_state_t settings;
static bool settings_dirty;
static uni_scene::Pager pager;
static bool settings_pager_active;

static int tz_index;
static char tz_posix[24] = "MSK-3";

static uni_scene::Scene *page_scene;
static uni_scene::Node page_title;
static uni_scene::Node page_day;
static uni_scene::Node page_month;
static uni_scene::Node page_year;
static uni_scene::Node page_hour;
static uni_scene::Node page_minute;
static uni_scene::Node page_sync_button;
static uni_scene::Node page_ntp_status;
static bool page_scene_built;
static volatile bool settings_ntp_running;
static volatile bool settings_ntp_result_pending;
static volatile bool settings_ntp_result_ok;
static volatile bool settings_exit_pending;
static uni_wifi_time_sync_stage_t settings_ntp_shown_stage =
    UNI_WIFI_TIME_SYNC_IDLE;

enum {
    WHEEL_FOCUS_DAY = 0,
    WHEEL_FOCUS_MONTH,
    WHEEL_FOCUS_YEAR,
    WHEEL_FOCUS_HOUR,
    WHEEL_FOCUS_MINUTE,
    WHEEL_FOCUS_COUNT,
};

static int wheel_focus = WHEEL_FOCUS_HOUR;

static bool settings_commit_datetime(void);
static void page_scene_sync_from_settings(void);
static void settings_ntp_start(void);
static bool page_sync_event(void *user, uni_scene::Node node,
                            uni_scene::EventCode code, int value, int x, int y);

static uni_scene::Scene *tz_scene;
static uni_scene::Dropdown tz_dropdown;
static bool tz_scene_built;

static uni_scene::Scene *display_scene;
static uni_scene::Node display_title;
static uni_scene::Node display_bright_label;
static uni_scene::Node display_bright_value;
static uni_scene::Node display_bright_slider;
static uni_scene::Node display_vol_label;
static uni_scene::Node display_vol_value;
static uni_scene::Node display_vol_slider;
static bool display_scene_built;

/* Page 2 wallpaper section: heading + faces dropdown (own scene because a
 * timezone dropdown with 45 rows plus a 25-row faces list would exceed
 * Scene::MAX_NODES = 64). */
static uni_scene::Scene *faces_scene;
static uni_scene::Node faces_title;
static uni_scene::Dropdown face_dropdown;
static const char *face_items[SETTINGS_FACES_MAX];
static char face_labels[SETTINGS_FACES_MAX][SETTINGS_FACE_NAME_LEN];
static int face_item_count;
static bool face_list_initialized;
static bool faces_scene_built;

static uni_scene::Scene *power_scene;
static uni_scene::Node power_title;
static uni_scene::Node power_names[5];
static uni_scene::Node power_values[5];
static bool power_scene_built;
static char power_last_values[5][48];

static uni_scene::Scene *calib_scene;
static uni_scene::Node calib_info_label;
static uni_scene::Node calib_result_label;
static uni_scene::Node calib_button;
static bool calib_scene_built;
static volatile bool calib_running;
static volatile bool calib_result_pending;
static volatile bool calib_result_ok;
static volatile bool calib_start_failed;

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

static void tz_select_index(int index)
{
    if (index < 0 || index >= SETTINGS_TZ_COUNT) {
        return;
    }
    tz_apply_index(index);
    tz_save_index();
    settings_state_refresh();
    page_scene_sync_from_settings();
}

static void tz_dropdown_changed(void *user, int index)
{
    (void)user;
    tz_select_index(index);
}

static void tz_scene_build(void)
{
    if (tz_scene_built) {
        return;
    }
    if (!tz_scene) {
        tz_scene = uni_scene::create_psram_scene();
    }
    if (!tz_scene) {
        return;
    }
    tz_dropdown.create(*tz_scene, tz_scene->root(),
                       {18, PAGE2_TZ_FIELD_Y, 374, PAGE2_TZ_FIELD_H},
                       {18, PAGE2_TZ_LIST_Y, 374, PAGE2_TZ_LIST_H},
                       SETTINGS_TZ_LABELS, SETTINGS_TZ_COUNT, tz_index, 44);
    tz_dropdown.set_row_colors(UI_COLOR_BAR, SETTINGS_TZ_YELLOW);
    tz_dropdown.set_field_colors(ui_color_be(30, 30, 30), SETTINGS_TZ_YELLOW,
                                 UI_COLOR_FG);
    tz_dropdown.set_on_change(tz_dropdown_changed, nullptr);
    tz_dropdown.close();
    tz_scene_built = true;
}

static bool face_list_sync(void)
{
    static char names[SETTINGS_FACES_MAX][SETTINGS_FACE_NAME_LEN];
    int count = uni_faces_count();
    if (count < 0) {
        count = 0;
    }
    if (count > SETTINGS_FACES_MAX) {
        count = SETTINGS_FACES_MAX;
    }
    bool changed = !face_list_initialized || count != face_item_count;
    for (int i = 0; i < count; i++) {
        names[i][0] = '\0';
        uni_faces_get_name(i, names[i], SETTINGS_FACE_NAME_LEN);
        if (!changed && strcmp(names[i], face_labels[i]) != 0) {
            changed = true;
        }
    }
    if (changed) {
        for (int i = 0; i < count; i++) {
            memcpy(face_labels[i], names[i], sizeof(face_labels[i]));
            face_labels[i][SETTINGS_FACE_NAME_LEN - 1] = '\0';
            face_items[i] = face_labels[i];
        }
        for (int i = count; i < SETTINGS_FACES_MAX; i++) {
            face_labels[i][0] = '\0';
            face_items[i] = face_labels[i];
        }
        face_item_count = count;
    }
    face_list_initialized = true;
    return changed;
}

static void face_dropdown_changed(void *user, int index)
{
    (void)user;
    if (uni_faces_select(index)) {
        uni_app_request_redraw();
    }
}

static void faces_scene_reset(void)
{
    if (faces_scene) {
        uni_scene::destroy_psram_scene(faces_scene);
        faces_scene = nullptr;
    }
    face_dropdown = uni_scene::Dropdown();
    face_item_count = 0;
    face_list_initialized = false;
    faces_scene_built = false;
}

static void display_scene_sync_values(void)
{
    if (!display_scene_built) {
        return;
    }
    const int bright = uni_settings_brightness_percent();
    const int volume = uni_settings_volume_percent();
    char text[8];
    snprintf(text, sizeof(text), "%d%%", bright);
    display_scene->set_text(display_bright_value, text);
    display_scene->set_slider(display_bright_slider, 20, 100, bright);
    snprintf(text, sizeof(text), "%d%%", volume);
    display_scene->set_text(display_vol_value, text);
    display_scene->set_slider(display_vol_slider, 0, 100, volume);
}

static bool display_brightness_changed(void *user, uni_scene::Node node, int value)
{
    (void)user;
    (void)node;
    uni_settings_set_brightness_percent(value);
    char text[8];
    snprintf(text, sizeof(text), "%d%%", value);
    display_scene->set_text(display_bright_value, text);
    uni_app_request_redraw();
    return true;
}

static bool display_volume_changed(void *user, uni_scene::Node node, int value)
{
    (void)user;
    (void)node;
    uni_settings_set_volume_percent(value);
    char text[8];
    snprintf(text, sizeof(text), "%d%%", value);
    display_scene->set_text(display_vol_value, text);
    uni_app_request_redraw();
    return true;
}

static void display_scene_build(void)
{
    if (display_scene_built) {
        return;
    }
    if (!display_scene) {
        display_scene = uni_scene::create_psram_scene();
    }
    if (!display_scene) {
        return;
    }
    const uni_scene::Node root = display_scene->root();

    display_title = display_scene->create(root, uni_scene::Kind::Label);
    display_scene->set_rect(display_title, {20, DISPLAY_TITLE_Y, 370, 44});
    display_scene->set_text(display_title, "ДИСПЛЕЙ И ЗВУК");
    display_scene->set_font(display_title, &uni_font_cyr36);
    display_scene->set_text_color(display_title, UI_COLOR_GREEN);
    display_scene->set_text_align(display_title, uni_scene::TextAlign::Center);

    display_bright_label = display_scene->create(root, uni_scene::Kind::Label);
    display_scene->set_rect(display_bright_label,
                           {DISPLAY_LABEL_X, DISPLAY_BRIGHT_LABEL_Y,
                            DISPLAY_LABEL_W, 32});
    display_scene->set_text(display_bright_label, "ЯРКОСТЬ");
    display_scene->set_font(display_bright_label, &uni_font_cyr24);
    display_scene->set_text_color(display_bright_label, UI_COLOR_FG);

    display_bright_value = display_scene->create(root, uni_scene::Kind::Label);
    display_scene->set_rect(display_bright_value,
                           {DISPLAY_VALUE_X, DISPLAY_BRIGHT_LABEL_Y,
                            DISPLAY_VALUE_W, 32});
    display_scene->set_font(display_bright_value, &uni_font_cyr24);
    display_scene->set_text_color(display_bright_value, UI_COLOR_BLUE);
    display_scene->set_text_align(display_bright_value, uni_scene::TextAlign::Right);

    display_bright_slider = display_scene->create(root, uni_scene::Kind::Slider);
    display_scene->set_rect(display_bright_slider,
                           {DISPLAY_LABEL_X, DISPLAY_BRIGHT_SLIDER_Y,
                            362, DISPLAY_SLIDER_H});
    display_scene->set_slider_colors(display_bright_slider, UI_COLOR_BAR,
                                    UI_COLOR_BLUE, UI_COLOR_FG);
    display_scene->set_on_value(display_bright_slider, display_brightness_changed,
                               nullptr);

    display_vol_label = display_scene->create(root, uni_scene::Kind::Label);
    display_scene->set_rect(display_vol_label,
                           {DISPLAY_LABEL_X, DISPLAY_VOL_LABEL_Y,
                            DISPLAY_LABEL_W, 32});
    display_scene->set_text(display_vol_label, "ГРОМКОСТЬ");
    display_scene->set_font(display_vol_label, &uni_font_cyr24);
    display_scene->set_text_color(display_vol_label, UI_COLOR_FG);

    display_vol_value = display_scene->create(root, uni_scene::Kind::Label);
    display_scene->set_rect(display_vol_value,
                           {DISPLAY_VALUE_X, DISPLAY_VOL_LABEL_Y,
                            DISPLAY_VALUE_W, 32});
    display_scene->set_font(display_vol_value, &uni_font_cyr24);
    display_scene->set_text_color(display_vol_value, SETTINGS_BOX_YELLOW);
    display_scene->set_text_align(display_vol_value, uni_scene::TextAlign::Right);

    display_vol_slider = display_scene->create(root, uni_scene::Kind::Slider);
    display_scene->set_rect(display_vol_slider,
                           {DISPLAY_LABEL_X, DISPLAY_VOL_SLIDER_Y,
                            362, DISPLAY_SLIDER_H});
    display_scene->set_slider_colors(display_vol_slider, UI_COLOR_BAR,
                                    SETTINGS_BOX_YELLOW, UI_COLOR_FG);
    display_scene->set_on_value(display_vol_slider, display_volume_changed,
                               nullptr);

    display_scene_built = true;
    display_scene_sync_values();
}

static void faces_scene_build(void)
{
    if (faces_scene_built) {
        return;
    }
    if (!faces_scene) {
        faces_scene = uni_scene::create_psram_scene();
    }
    if (!faces_scene) {
        return;
    }
    const uni_scene::Node root = faces_scene->root();

    faces_title = faces_scene->create(root, uni_scene::Kind::Label);
    faces_scene->set_rect(faces_title,
                          {20, PAGE2_FACE_TITLE_Y, 370, 44});
    faces_scene->set_text(faces_title, "ВИДЕО ОБОИ");
    faces_scene->set_font(faces_title, &uni_font_cyr36);
    faces_scene->set_text_color(faces_title, SETTINGS_TZ_GREEN);
    faces_scene->set_text_align(faces_title, uni_scene::TextAlign::Center);

    if (!face_list_initialized) {
        (void)face_list_sync();
    }
    int active = uni_faces_active();
    if (active < 0 || active >= face_item_count) {
        active = 0;
    }
    if (!face_dropdown.create(*faces_scene, root,
                              {18, PAGE2_FACE_FIELD_Y, 374,
                               PAGE2_FACE_FIELD_H},
                              {18, PAGE2_FACE_LIST_Y, 374,
                               PAGE2_FACE_LIST_H},
                              face_items, face_item_count, active,
                              PAGE2_FACE_ROW_H)) {
        faces_scene->set_text(faces_title, "ВИДЕО ОБОИ: ОШИБКА");
    } else {
        face_dropdown.set_row_colors(UI_COLOR_BAR, SETTINGS_TZ_YELLOW);
        face_dropdown.set_field_colors(ui_color_be(30, 30, 30),
                                       SETTINGS_TZ_YELLOW, UI_COLOR_FG);
        face_dropdown.set_on_change(face_dropdown_changed, nullptr);
        face_dropdown.close();
        if (face_item_count <= 0) {
            faces_scene->set_text(face_dropdown.field_node(), "НЕТ ФАЙЛОВ");
            faces_scene->set_text_color(face_dropdown.field_node(),
                                        UI_COLOR_DIM);
            faces_scene->set_hit_enabled(face_dropdown.field_node(), false);
        }
    }

    faces_scene_built = true;
}


static void power_scene_update(void)
{
    if (!power_scene_built) {
        return;
    }
    uni_power_info_t info = {};
    uni_settings_get_power(&info);

    char text[5][48] = {};
    if (info.battery_pct >= 0) {
        snprintf(text[0], sizeof(text[0]), "%d%%", info.battery_pct);
    } else {
        snprintf(text[0], sizeof(text[0]), "N/A");
    }
    if (info.battery_mv >= 0) {
        snprintf(text[1], sizeof(text[1]), "%d mV", info.battery_mv);
    } else {
        snprintf(text[1], sizeof(text[1]), "N/A");
    }
    snprintf(text[2], sizeof(text[2]), "%s",
             info.charging ? "\u0414\u0410" : "\u041d\u0415\u0422");
    snprintf(text[3], sizeof(text[3]), "%s",
             info.vbus ? "\u0414\u0410" : "\u041d\u0415\u0422");
    if (info.temperature_valid) {
        snprintf(text[4], sizeof(text[4]), "%.1f C",
                 (double)info.temperature_c);
    } else {
        snprintf(text[4], sizeof(text[4]), "N/A");
    }

    bool changed = false;
    for (int i = 0; i < 5; i++) {
        if (strcmp(power_last_values[i], text[i]) != 0) {
            power_scene->set_text(power_values[i], text[i]);
            strncpy(power_last_values[i], text[i],
                    sizeof(power_last_values[i]) - 1);
            power_last_values[i][sizeof(power_last_values[i]) - 1] = '\0';
            changed = true;
        }
    }
    if (changed) {
        uni_app_request_redraw();
    }
}

static void power_scene_build(void)
{
    if (power_scene_built) {
        return;
    }
    if (!power_scene) {
        power_scene = uni_scene::create_psram_scene();
    }
    if (!power_scene) {
        return;
    }
    static const char *const names[5] = {
        "\u0417\u0430\u0440\u044f\u0434 \u0431\u0430\u0442\u0430\u0440\u0435\u0438",
        "\u041d\u0430\u043f\u0440\u044f\u0436\u0435\u043d\u0438\u0435",
        "\u0417\u0430\u0440\u044f\u0434\u043a\u0430",
        "USB \u043f\u0438\u0442\u0430\u043d\u0438\u0435",
        "\u0422\u0435\u043c\u043f\u0435\u0440\u0430\u0442\u0443\u0440\u0430 PMU",
    };
    const uint16_t white = ui_color_be(255, 255, 255);
    const uni_scene::Node root = power_scene->root();

    power_title = power_scene->create(root, uni_scene::Kind::Label);
    power_scene->set_rect(power_title, {POWER_ROW_X, POWER_TITLE_Y,
                                       POWER_ROW_W, POWER_ROW_H});
    power_scene->set_text(power_title, "\u041f\u0438\u0442\u0430\u043d\u0438\u0435");
    power_scene->set_font(power_title, &uni_font_cyr36);
    power_scene->set_text_color(power_title, SETTINGS_TZ_GREEN);
    power_scene->set_text_align(power_title, uni_scene::TextAlign::Center);

    for (int i = 0; i < 5; i++) {
        const int y = POWER_ROW_Y + i * (POWER_ROW_H + POWER_ROW_GAP);

        power_names[i] = power_scene->create(root, uni_scene::Kind::Label);
        power_scene->set_rect(power_names[i],
                             {POWER_ROW_X, y,
                              POWER_ROW_W - POWER_VALUE_W, POWER_ROW_H});
        power_scene->set_text(power_names[i], names[i]);
        power_scene->set_font(power_names[i], &uni_font_cyr24);
        power_scene->set_text_color(power_names[i], white);

        power_values[i] = power_scene->create(root, uni_scene::Kind::Label);
        power_scene->set_rect(power_values[i],
                             {POWER_ROW_X + POWER_ROW_W - POWER_VALUE_W, y,
                              POWER_VALUE_W, POWER_ROW_H});
        power_scene->set_text(power_values[i], "-");
        power_scene->set_font(power_values[i], &uni_font_cyr24);
        power_scene->set_text_color(power_values[i], SETTINGS_TZ_YELLOW);
        power_scene->set_text_align(power_values[i],
                                   uni_scene::TextAlign::Right);
    }

    power_scene_built = true;
    memset(power_last_values, 0, sizeof(power_last_values));
    power_scene_update();
}

static const char *const CALIB_INFO_TEXT =
    "Для проведения калибровки гироскопа положите устройство "
    "на ровную поверхность дисплеем вверх и не трогайте его во время процесса.";
static const char *const CALIB_SUCCESS_TEXT = "Калибровка успешна.";
static const char *const CALIB_FAIL_TEXT = "Калибровка не удалась.";
static const char *const CALIB_START_FAIL_TEXT = "Ошибка запуска калибровки";

static void calib_task(void *arg)
{
    (void)arg;
    bool ok = uni_imu_acquire();
    if (ok) {
        ok = uni_imu_calibrate();
        uni_imu_release();
    }
    calib_result_ok = ok;
    calib_result_pending = true;
    calib_running = false;
    uni_app_request_redraw();
    vTaskDelete(nullptr);
}

static void calib_start(void)
{
    if (!calib_scene_built || calib_running) {
        return;
    }
    calib_running = true;
    calib_result_pending = false;
    calib_start_failed = false;
    calib_scene->set_visible(calib_result_label, false);
    calib_scene->set_text(calib_button, "ИДЕТ...");
    calib_scene->set_color(calib_button, ui_color_be(117, 117, 117));
    uni_app_request_redraw();

    if (xTaskCreatePinnedToCore(calib_task, "IMU_Calib", 4096, nullptr, 3,
                                nullptr, 1) != pdPASS) {
        calib_running = false;
        calib_result_pending = true;
        calib_result_ok = false;
        calib_start_failed = true;
        uni_app_request_redraw();
    }
}

static bool calib_button_event(void *user, uni_scene::Node node,
                               uni_scene::EventCode code, int value,
                               int x, int y)
{
    (void)user;
    (void)node;
    (void)value;
    (void)x;
    (void)y;
    if (code == uni_scene::EventCode::Pressed) {
        calib_start();
        return true;
    }
    return code == uni_scene::EventCode::Released ||
           code == uni_scene::EventCode::Clicked;
}

static void calib_ui_poll(void)
{
    if (!calib_scene_built) {
        return;
    }
    if (calib_result_pending) {
        calib_result_pending = false;
        const char *result = calib_start_failed
                                 ? CALIB_START_FAIL_TEXT
                                 : (calib_result_ok ? CALIB_SUCCESS_TEXT
                                                    : CALIB_FAIL_TEXT);
        calib_scene->set_text(calib_button, "КАЛИБРОВКА");
        calib_scene->set_color(calib_button, ui_color_be(211, 47, 47));
        calib_scene->set_text(calib_result_label, result);
        calib_scene->set_visible(calib_result_label, true);
        uni_app_request_redraw();
    }
    if (calib_running) {
        calib_scene->set_text(calib_button, "ИДЕТ...");
        calib_scene->set_color(calib_button, ui_color_be(117, 117, 117));
    }
}

static void calib_scene_build(void)
{
    if (calib_scene_built) {
        return;
    }
    if (!calib_scene) {
        calib_scene = uni_scene::create_psram_scene();
    }
    if (!calib_scene) {
        return;
    }
    const uni_scene::Node root = calib_scene->root();

    calib_info_label = calib_scene->create(root, uni_scene::Kind::Label);
    calib_scene->set_rect(calib_info_label, {18, CALIB_INFO_Y, 374, 200});
    calib_scene->set_text(calib_info_label, CALIB_INFO_TEXT);
    calib_scene->set_font(calib_info_label, &uni_font_cyr24);
    calib_scene->set_text_color(calib_info_label, ui_color_be(255, 255, 255));
    calib_scene->set_text_align(calib_info_label, uni_scene::TextAlign::Center);
    calib_scene->set_text_wrap(calib_info_label, true);

    calib_result_label = calib_scene->create(root, uni_scene::Kind::Label);
    calib_scene->set_rect(calib_result_label, {18, CALIB_RESULT_Y, 374, 40});
    calib_scene->set_text(calib_result_label, "");
    calib_scene->set_font(calib_result_label, &uni_font_cyr24);
    calib_scene->set_text_color(calib_result_label, SETTINGS_TZ_GREEN);
    calib_scene->set_text_align(calib_result_label, uni_scene::TextAlign::Center);
    calib_scene->set_visible(calib_result_label, false);

    calib_button = calib_scene->create(root, uni_scene::Kind::Button);
    calib_scene->set_rect(calib_button, {(410 - CALIB_BUTTON_W) / 2,
                                        CALIB_BUTTON_Y, CALIB_BUTTON_W,
                                        CALIB_BUTTON_H});
    const uni_scene::Style button_style = {
        ui_color_be(211, 47, 47), ui_color_be(0, 0, 0),
        ui_color_be(255, 255, 255), 16, 0};
    calib_scene->set_style(calib_button, button_style);
    calib_scene->set_text(calib_button, "КАЛИБРОВКА");
    calib_scene->set_font(calib_button, &uni_font_cyr36);
    calib_scene->set_on_event(calib_button, calib_button_event, nullptr);
    calib_scene_built = true;
}

static void page_scene_build(void)
{
    if (page_scene_built) {
        return;
    }
    if (!page_scene) {
        page_scene = uni_scene::create_psram_scene();
    }
    if (!page_scene) {
        return;
    }
    const uni_scene::Node root = page_scene->root();

    page_title = page_scene->create(root, uni_scene::Kind::Label);
    page_scene->set_rect(page_title, {20, 16, 370, 44});
    page_scene->set_text(page_title, "Settings");
    page_scene->set_font(page_title, &uni_font_cyr24);
    page_scene->set_text_color(page_title, UI_COLOR_GREEN);
    page_scene->set_text_align(page_title, uni_scene::TextAlign::Center);

    page_day = page_scene->create(root, uni_scene::Kind::Wheel);
    page_scene->set_rect(page_day, {29, 70, 104, WHEEL_H});
    page_scene->set_wheel(page_day, day_items, 31, settings.day - 1);
    page_scene->set_wheel_box(page_day, 100, WHEEL_BOX_H, UI_COLOR_BLUE, &uni_font_cyr36);

    page_month = page_scene->create(root, uni_scene::Kind::Wheel);
    page_scene->set_rect(page_month, {153, 70, 104, WHEEL_H});
    page_scene->set_wheel(page_month, month_items, 12, settings.month - 1);
    page_scene->set_wheel_box(page_month, 100, WHEEL_BOX_H, UI_COLOR_BLUE, &uni_font_cyr36);

    page_year = page_scene->create(root, uni_scene::Kind::Wheel);
    page_scene->set_rect(page_year, {277, 70, 104, WHEEL_H});
    page_scene->set_wheel(page_year, year_items, 100, settings.year - 2000);
    page_scene->set_wheel_box(page_year, 100, WHEEL_BOX_H, UI_COLOR_BLUE, &uni_font_cyr36);

    page_hour = page_scene->create(root, uni_scene::Kind::Wheel);
    page_scene->set_rect(page_hour, {91, 200, 104, WHEEL_H});
    page_scene->set_wheel(page_hour, hour_items, 24, settings.hour);
    page_scene->set_wheel_box(page_hour, 100, WHEEL_BOX_H, SETTINGS_BOX_YELLOW, &uni_font_cyr36);

    page_minute = page_scene->create(root, uni_scene::Kind::Wheel);
    page_scene->set_rect(page_minute, {215, 200, 104, WHEEL_H});
    page_scene->set_wheel(page_minute, minute_items, 60, settings.minute);
    page_scene->set_wheel_box(page_minute, 100, WHEEL_BOX_H, SETTINGS_BOX_YELLOW, &uni_font_cyr36);

    page_sync_button = page_scene->create(root, uni_scene::Kind::Button);
    page_scene->set_rect(page_sync_button, {(410 - 300) / 2, BUTTON_Y, 300,
                                            BUTTON_H});
    const uni_scene::Style sync_style = {
        SETTINGS_BUTTON_RED, ui_color_be(0, 0, 0), UI_COLOR_FG, 12, 1};
    page_scene->set_style(page_sync_button, sync_style);
    page_scene->set_text(page_sync_button,
                         "\u0421\u0418\u041d\u0425\u0420\u041e\u041d\u0418\u0417\u0410\u0426\u0418\u042f");
    page_scene->set_font(page_sync_button, &uni_font_cyr24);
    page_scene->set_on_event(page_sync_button, page_sync_event, nullptr);

    page_ntp_status = page_scene->create(root, uni_scene::Kind::Label);
    page_scene->set_rect(page_ntp_status, {18, 424, 374, 40});
    page_scene->set_text(page_ntp_status, "");
    page_scene->set_font(page_ntp_status, &uni_font_cyr24);
    page_scene->set_text_color(page_ntp_status, UI_COLOR_DIM);
    page_scene->set_text_align(page_ntp_status, uni_scene::TextAlign::Center);

    page_scene_built = true;
}

static void page_scene_sync_from_settings(void)
{
    if (!page_scene_built) {
        return;
    }
    page_scene->set_wheel_selected(page_day, settings.day - 1);
    page_scene->set_wheel_selected(page_month, settings.month - 1);
    page_scene->set_wheel_selected(page_year, settings.year - 2000);
    page_scene->set_wheel_selected(page_hour, settings.hour);
    page_scene->set_wheel_selected(page_minute, settings.minute);
}

static void settings_ntp_status_set(const char *text, uint16_t color)
{
    if (!page_scene_built) {
        return;
    }
    page_scene->set_text(page_ntp_status, text);
    page_scene->set_text_color(page_ntp_status, color);
    uni_app_request_redraw();
}

static void settings_ntp_task(void *arg)
{
    (void)arg;
    if (settings_exit_pending) {
        settings_ntp_running = false;
        uni_wifi_stop();
        vTaskDelete(nullptr);
        return;
    }
    const esp_err_t err = uni_wifi_sync_time(15000);
    settings_ntp_result_ok = err == ESP_OK;
    if (err == ESP_OK) {
        uni_settings_sync_rtc_from_system();
    }
    if (settings_exit_pending) {
        uni_wifi_stop();
    }
    settings_ntp_result_pending = true;
    settings_ntp_running = false;
    uni_app_request_redraw();
    vTaskDelete(nullptr);
}

static void settings_ntp_start(void)
{
    if (!page_scene_built || settings_ntp_running) {
        return;
    }
    if (uni_wifi_init() != ESP_OK) {
        settings_ntp_status_set("ОШИБКА WI-FI", SETTINGS_BUTTON_RED);
        return;
    }
    if (!uni_wifi_has_credentials()) {
        settings_ntp_status_set("WI-FI НЕ НАСТРОЕН", SETTINGS_BUTTON_RED);
        return;
    }

    settings_ntp_running = true;
    settings_ntp_result_pending = false;
    settings_ntp_shown_stage = UNI_WIFI_TIME_SYNC_CONNECTING;
    page_scene->set_text(page_sync_button, "СИНХРОНИЗАЦИЯ...");
    page_scene->set_color(page_sync_button, ui_color_be(117, 117, 117));
    settings_ntp_status_set("ПОДКЛЮЧЕНИЕ WI-FI...", UI_COLOR_BLUE);

    if (xTaskCreatePinnedToCore(settings_ntp_task, "NTP_Sync", 8192, nullptr, 3,
                                nullptr, 1) != pdPASS) {
        settings_ntp_running = false;
        page_scene->set_text(page_sync_button, "СИНХРОНИЗАЦИЯ");
        page_scene->set_color(page_sync_button, SETTINGS_BUTTON_RED);
        settings_ntp_status_set("ОШИБКА ЗАПУСКА", SETTINGS_BUTTON_RED);
    }
}

static void settings_ntp_poll(void)
{
    if (!page_scene_built) {
        return;
    }
    if (settings_ntp_running) {
        const uni_wifi_time_sync_stage_t stage = uni_wifi_get_time_sync_stage();
        if (stage != settings_ntp_shown_stage) {
            settings_ntp_shown_stage = stage;
            if (stage == UNI_WIFI_TIME_SYNC_SNTP) {
                settings_ntp_status_set("СИНХРОНИЗАЦИЯ NTP...", UI_COLOR_BLUE);
            }
        }
    }
    if (settings_ntp_result_pending) {
        settings_ntp_result_pending = false;
        page_scene->set_text(page_sync_button, "СИНХРОНИЗАЦИЯ");
        page_scene->set_color(page_sync_button, SETTINGS_BUTTON_RED);
        if (settings_ntp_result_ok) {
            tzset();
            settings_state_refresh();
            page_scene_sync_from_settings();
            settings_dirty = false;
            settings_ntp_status_set("ВРЕМЯ ОБНОВЛЕНО", SETTINGS_TZ_GREEN);
        } else {
            settings_ntp_status_set("ОШИБКА СИНХРОНИЗАЦИИ", SETTINGS_BUTTON_RED);
        }
        uni_app_request_redraw();
    }
}

static bool page_sync_event(void *user, uni_scene::Node node,
                            uni_scene::EventCode code, int value, int x, int y)
{
    (void)user;
    (void)node;
    (void)value;
    (void)x;
    (void)y;
    if (code == uni_scene::EventCode::Pressed) {
        settings_ntp_start();
        return true;
    }
    return code == uni_scene::EventCode::Released ||
           code == uni_scene::EventCode::Clicked;
}

static void page_scene_sync_to_settings(void)
{
    if (!page_scene_built) {
        return;
    }
    const int hour = page_scene->wheel_selected(page_hour);
    const int minute = page_scene->wheel_selected(page_minute);
    const int day = page_scene->wheel_selected(page_day) + 1;
    const int month = page_scene->wheel_selected(page_month) + 1;
    const int year = page_scene->wheel_selected(page_year) + 2000;
    if (hour != settings.hour || minute != settings.minute || day != settings.day ||
        month != settings.month || year != settings.year) {
        settings.hour = hour;
        settings.minute = minute;
        settings.day = day;
        settings.month = month;
        settings.year = year;
        settings_dirty = true;
    }
    const int dim = settings_days_in_month(settings.year, settings.month);
    if (settings.day > dim) {
        settings.day = dim;
        page_scene->set_wheel_selected(page_day, dim - 1);
    }
}

static bool page_scene_wheels_idle(void)
{
    if (!page_scene_built) {
        return true;
    }
    return !page_scene->wheel_busy(page_day) && !page_scene->wheel_busy(page_month) &&
           !page_scene->wheel_busy(page_year) && !page_scene->wheel_busy(page_hour) &&
           !page_scene->wheel_busy(page_minute);
}

static void settings_scene_commit_if_idle(void)
{
    page_scene_sync_to_settings();
    if (settings_dirty && page_scene_wheels_idle()) {
        settings_commit_datetime();
    }
}

static uni_scene::Node wheel_focus_node(int focus)
{
    switch (focus) {
    case WHEEL_FOCUS_DAY:
        return page_day;
    case WHEEL_FOCUS_MONTH:
        return page_month;
    case WHEEL_FOCUS_YEAR:
        return page_year;
    case WHEEL_FOCUS_HOUR:
        return page_hour;
    case WHEEL_FOCUS_MINUTE:
        return page_minute;
    default:
        return 0;
    }
}

static void wheel_focus_apply(void)
{
    if (!page_scene_built || !page_scene) {
        return;
    }
    for (int i = 0; i < WHEEL_FOCUS_COUNT; i++) {
        const uni_scene::Node node = wheel_focus_node(i);
        if (i == wheel_focus) {
            page_scene->set_border(node, 3, UI_COLOR_PINK);
        } else {
            page_scene->set_border(node, 0, 0);
        }
    }
}

static void wheel_focus_set(int focus)
{
    if (focus < 0 || focus >= WHEEL_FOCUS_COUNT || focus == wheel_focus) {
        return;
    }
    wheel_focus = focus;
    wheel_focus_apply();
    uni_app_request_redraw();
}

static void wheel_focus_at(int x, int y)
{
    if (!page_scene_built || !page_scene) {
        return;
    }
    const uni_scene::Node hit = page_scene->hit_test(x, y);
    for (int i = 0; i < WHEEL_FOCUS_COUNT; i++) {
        if (hit == wheel_focus_node(i)) {
            wheel_focus_set(i);
            return;
        }
    }
}

static void settings_adjust_focused(int delta)
{
    if (!page_scene_built || !page_scene) {
        return;
    }
    const uni_scene::Node node = wheel_focus_node(wheel_focus);
    if (!node) {
        return;
    }
    page_scene->set_wheel_selected(node,
                                   page_scene->wheel_selected(node) + delta);
    settings_scene_commit_if_idle();
    uni_app_request_redraw();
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
}

void ui_settings_app_enter(ui_app_ctx_t *ctx)
{
    settings_exit_pending = false;
    pager.configure(5, ctx->height);
    pager.reset();
    settings_pager_active = false;
    tz_load_index();
    tz_scene_build();
    tz_dropdown.set_selected(tz_index);
    tz_dropdown.close();
    settings_state_refresh();
    page_scene_build();
    page_scene_sync_from_settings();
    if (page_scene_built && !settings_ntp_running) {
        page_scene->set_text(page_sync_button, "СИНХРОНИЗАЦИЯ");
        page_scene->set_color(page_sync_button, SETTINGS_BUTTON_RED);
        page_scene->set_text(page_ntp_status, "");
    }
    wheel_focus = WHEEL_FOCUS_HOUR;
    wheel_focus_apply();
    (void)uni_faces_refresh();
    const bool faces_changed = face_list_sync();
    if (faces_changed) {
        faces_scene_reset();
    }
    faces_scene_build();
    if (face_item_count > 0) {
        int active = uni_faces_active();
        if (active < 0 || active >= face_item_count) {
            active = 0;
        }
        face_dropdown.set_selected(active);
    }
    face_dropdown.close();
    display_scene_build();
    display_scene_sync_values();
    power_scene_build();
    power_scene_update();
    calib_scene_build();
    settings_dirty = false;
    (void)uni_ui_boot_event();
    (void)uni_ui_pwr_event();
}

void ui_settings_app_exit(ui_app_ctx_t *ctx)
{
    (void)ctx;
    settings_exit_pending = true;
    uni_wifi_stop();
}

bool ui_settings_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                           int x, int y, int dx, int dy)
{
    (void)ctx;
    (void)id;
    bool handled = false;

    if (phase == UI_TOUCH_CANCEL) {
        if (settings_pager_active) {
            pager.dispatch_touch(uni_scene::TouchPhase::Cancel, x, y, dx, dy);
        }
        if (tz_scene_built && tz_scene) {
            tz_scene->dispatch_touch(uni_scene::TouchPhase::Cancel, x, y, dx, dy);
        }
        if (faces_scene_built && faces_scene) {
            faces_scene->dispatch_touch(uni_scene::TouchPhase::Cancel, x, y, dx, dy);
        }
        if (calib_scene_built && calib_scene) {
            calib_scene->dispatch_touch(uni_scene::TouchPhase::Cancel, x, y, dx, dy);
        }
        if (display_scene_built && display_scene) {
            display_scene->dispatch_touch(uni_scene::TouchPhase::Cancel, x, y, dx, dy);
        }
        if (page_scene_built && page_scene) {
            page_scene->dispatch_touch(uni_scene::TouchPhase::Cancel, x, y, dx, dy);
        }
        settings_pager_active = false;
        return true;
    }

    if (settings_pager_active) {
        handled = pager.dispatch_touch(
            phase == UI_TOUCH_DOWN ? uni_scene::TouchPhase::Down
            : phase == UI_TOUCH_MOVE ? uni_scene::TouchPhase::Move
                                     : uni_scene::TouchPhase::Up,
            x, y, dx, dy);
        if (phase == UI_TOUCH_UP) {
            settings_pager_active = false;
        }
        if (handled && pager.consume_redraw()) {
            uni_app_request_redraw();
        }
        return handled;
    }

    if (tz_scene_built) {
        if (phase == UI_TOUCH_DOWN) {
            handled = tz_scene->dispatch_touch(uni_scene::TouchPhase::Down, x, y, dx, dy);
        } else if (phase == UI_TOUCH_MOVE) {
            handled = tz_scene->dispatch_touch(uni_scene::TouchPhase::Move, x, y, dx, dy);
        } else if (phase == UI_TOUCH_UP) {
            handled = tz_scene->dispatch_touch(uni_scene::TouchPhase::Up, x, y, dx, dy);
        }
        if (tz_scene->consume_redraw()) {
            uni_app_request_redraw();
        }
        if (handled) {
            return true;
        }
    }
    if (faces_scene_built && faces_scene) {
        bool faces_handled = false;
        if (phase == UI_TOUCH_DOWN) {
            faces_handled = faces_scene->dispatch_touch(uni_scene::TouchPhase::Down, x, y, dx, dy);
        } else if (phase == UI_TOUCH_MOVE) {
            faces_handled = faces_scene->dispatch_touch(uni_scene::TouchPhase::Move, x, y, dx, dy);
        } else if (phase == UI_TOUCH_UP) {
            faces_handled = faces_scene->dispatch_touch(uni_scene::TouchPhase::Up, x, y, dx, dy);
        }
        if (faces_scene->consume_redraw()) {
            uni_app_request_redraw();
        }
        if (faces_handled) {
            return true;
        }
    }
    if (calib_scene_built && calib_scene) {
        bool calib_handled = false;
        if (phase == UI_TOUCH_DOWN) {
            calib_handled = calib_scene->dispatch_touch(uni_scene::TouchPhase::Down, x, y, dx, dy);
        } else if (phase == UI_TOUCH_MOVE) {
            calib_handled = calib_scene->dispatch_touch(uni_scene::TouchPhase::Move, x, y, dx, dy);
        } else if (phase == UI_TOUCH_UP) {
            calib_handled = calib_scene->dispatch_touch(uni_scene::TouchPhase::Up, x, y, dx, dy);
        }
        if (calib_scene->consume_redraw()) {
            uni_app_request_redraw();
        }
        if (calib_handled) {
            return true;
        }
    }

    if (display_scene_built) {
        bool display_handled = false;
        if (phase == UI_TOUCH_DOWN) {
            display_handled = display_scene->dispatch_touch(uni_scene::TouchPhase::Down, x, y, dx, dy);
        } else if (phase == UI_TOUCH_MOVE) {
            display_handled = display_scene->dispatch_touch(uni_scene::TouchPhase::Move, x, y, dx, dy);
        } else if (phase == UI_TOUCH_UP) {
            display_handled = display_scene->dispatch_touch(uni_scene::TouchPhase::Up, x, y, dx, dy);
        }
        if (display_scene->consume_redraw()) {
            uni_app_request_redraw();
        }
        if (display_handled) {
            return true;
        }
    }

    if (page_scene_built) {
        bool page_handled = false;
        if (phase == UI_TOUCH_DOWN) {
            page_handled = page_scene->dispatch_touch(uni_scene::TouchPhase::Down, x, y, dx, dy);
        } else if (phase == UI_TOUCH_MOVE) {
            page_handled = page_scene->dispatch_touch(uni_scene::TouchPhase::Move, x, y, dx, dy);
        } else if (phase == UI_TOUCH_UP) {
            page_handled = page_scene->dispatch_touch(uni_scene::TouchPhase::Up, x, y, dx, dy);
        }
        if (page_scene->consume_redraw()) {
            uni_app_request_redraw();
        }
        if (page_handled) {
            if (phase == UI_TOUCH_UP && abs(dx) < 10 && abs(dy) < 10) {
                wheel_focus_at(x, y);
            }
            settings_scene_commit_if_idle();
            return true;
        }
    }

    if (phase == UI_TOUCH_DOWN) {
        const int page_h = ctx->height;
        const int scroll = (int)(pager.offset() + 0.5f);
        const bool on_page2 = scroll > page_h / 2 &&
                              scroll < page_h + page_h / 2;
        if (on_page2) {
            if (tz_scene && tz_dropdown.field_node() &&
                tz_scene->hit_test(x, y) == tz_dropdown.field_node()) {
                return false;
            }
            if (faces_scene) {
                const uni_scene::Node hit = faces_scene->hit_test(x, y);
                if (face_dropdown.field_node() &&
                    hit == face_dropdown.field_node()) {
                    return false;
                }
            }
            if (face_dropdown.is_open()) {
                const int list_y = page_h - scroll + PAGE2_FACE_LIST_Y;
                if (x >= 18 && x < 18 + 374 && y >= list_y &&
                    y < list_y + PAGE2_FACE_LIST_H) {
                    return false;
                }
            }
        }
        if (face_dropdown.is_open()) {
            face_dropdown.close();
            uni_app_request_redraw();
        }
    }
    handled = pager.dispatch_touch(
        phase == UI_TOUCH_DOWN ? uni_scene::TouchPhase::Down
        : phase == UI_TOUCH_MOVE ? uni_scene::TouchPhase::Move
                                 : uni_scene::TouchPhase::Up,
        x, y, dx, dy);
    if (phase == UI_TOUCH_DOWN && handled) {
        settings_pager_active = true;
    }
    if (phase == UI_TOUCH_UP) {
        settings_pager_active = false;
    }
    if (handled && pager.consume_redraw()) {
        uni_app_request_redraw();
    }
    return handled;
}

bool ui_settings_app_back(ui_app_ctx_t *ctx)
{
    (void)ctx;
    if (tz_scene_built && tz_dropdown.is_open()) {
        tz_dropdown.close();
        uni_app_request_redraw();
        return true;
    }
    if (faces_scene_built && face_dropdown.is_open()) {
        face_dropdown.close();
        uni_app_request_redraw();
        return true;
    }
    return false;
}

bool ui_settings_app_back_priority(ui_app_ctx_t *ctx)
{
    (void)ctx;
    return (tz_scene_built && tz_dropdown.is_open()) ||
           (faces_scene_built && face_dropdown.is_open());
}

bool ui_settings_app_swipe(ui_app_ctx_t *ctx, uint16_t id, int dx, int dy)
{
    (void)ctx;
    (void)id;
    (void)dx;
    (void)dy;
    return false;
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

bool ui_settings_app_tap(ui_app_ctx_t *ctx, uint16_t id, int x, int y)
{
    (void)ctx;
    (void)id;
    if (tz_scene && tz_scene->dispatch_tap(x, y)) {
        return true;
    }
    if (faces_scene && faces_scene->dispatch_tap(x, y)) {
        return true;
    }
    return display_scene && display_scene->dispatch_tap(x, y);
}

static bool settings_page_visible(int y, int height)
{
    return y < height && y + height > 0;
}

void ui_settings_app_layout(ui_app_ctx_t *ctx)
{
    if (!settings.ready) {
        settings_state_refresh();
    }


    UiBuilder &ui = *ctx->ui;
    const ui_theme_t *t = ctx->theme;
    const int width = ctx->width;
    const int height = ctx->height;
    if (!ctx->snapshot) {
        pager.update(ctx->now_us);
        if (pager.consume_redraw()) {
            uni_app_request_redraw();
        }
    }
    const int scroll = (int)(pager.offset() + 0.5f);
    const int page1_y = -scroll;
    const int page2_y = height - scroll;
    const int page3_y = height * 2 - scroll;
    const int page4_y = height * 3 - scroll;
    const int page5_y = height * 4 - scroll;
    const bool page1_visible = settings_page_visible(page1_y, height);
    const bool page2_visible = settings_page_visible(page2_y, height);
    const bool page3_visible = settings_page_visible(page3_y, height);
    const bool page4_visible = settings_page_visible(page4_y, height);
    const bool page5_visible =
        settings_page_visible(page5_y + CALIB_PAGE_SHIFT, height);

    page_scene_build();
    if (!ctx->snapshot) {
        settings_ntp_poll();
    }
    if (page_scene && page1_visible) {
        page_scene->set_rect(page_scene->root(), {0, page1_y, width, height});
        if (!ctx->snapshot) {
            page_scene->update(ctx->now_us);
            if (page_scene->consume_redraw()) {
                uni_app_request_redraw();
            }
            settings_scene_commit_if_idle();
        }
    }

    if (!ctx->snapshot) {
        const uint8_t boot_events = uni_ui_boot_event();
        const uint8_t pwr_events = uni_ui_pwr_event();
        if (page1_visible && pager.offset() < 1.0f) {
            if (boot_events & UNI_BOOT_CLICK) {
                settings_adjust_focused(1);
            }
            if (pwr_events & UNI_PWR_CLICK) {
                settings_adjust_focused(-1);
            }
        }
    }

    tz_scene_build();
    if (tz_scene && page2_visible) {
        tz_scene->set_rect(tz_scene->root(), {0, page2_y, width, height});
        if (!ctx->snapshot) {
            tz_scene->update(ctx->now_us);
            if (tz_scene->consume_redraw()) {
                uni_app_request_redraw();
            }
        }
    }

    faces_scene_build();
    if (faces_scene && page2_visible) {
        faces_scene->set_rect(faces_scene->root(), {0, page2_y, width, height});
        if (!ctx->snapshot) {
            faces_scene->update(ctx->now_us);
            if (faces_scene->consume_redraw()) {
                uni_app_request_redraw();
            }
        }
    }

    display_scene_build();
    if (display_scene && page3_visible) {
        display_scene->set_rect(display_scene->root(), {0, page3_y, width, height});
        if (!ctx->snapshot) {
            display_scene->update(ctx->now_us);
            if (display_scene->consume_redraw()) {
                uni_app_request_redraw();
            }
        }
    }

    power_scene_build();
    if (power_scene && page4_visible) {
        power_scene->set_rect(power_scene->root(), {0, page4_y, width, height});
        if (!ctx->snapshot) {
            power_scene_update();
            power_scene->update(ctx->now_us);
            if (power_scene->consume_redraw()) {
                uni_app_request_redraw();
            }
        }
    }

    calib_scene_build();
    if (calib_scene && page5_visible) {
        calib_scene->set_rect(calib_scene->root(),
                              {0, page5_y + CALIB_PAGE_SHIFT, width, height});
    }
    if (calib_scene && page5_visible && !ctx->snapshot) {
        calib_ui_poll();
        calib_scene->update(ctx->now_us);
        if (calib_scene->consume_redraw()) {
            uni_app_request_redraw();
        }
    }

    ui.begin();
    ui.screen(t->bg);

    if (page_scene && page1_visible) {
        page_scene->emit(ui);
    }



    const int top_cy = TOP_Y + 5 + WHEEL_H / 2 + page1_y;
    ui.circle(143, top_cy, 3, t->fg);
    ui.circle(267, top_cy, 3, t->fg);

    const int bottom_cy = BOTTOM_Y + 5 + WHEEL_H / 2 + page1_y;
    ui.circle(205, bottom_cy - 8, 3, t->fg);
    ui.circle(205, bottom_cy + 8, 3, t->fg);

    if (page1_visible) {
        const int key_x = 344;
        const int key_y = BOTTOM_Y + 6 + page1_y;
        ui.font(&uni_font_cyr36, key_x, key_y, UI_COLOR_BLUE, "+");
        ui.font(&uni_font_cyr36, key_x, key_y + 48, UI_COLOR_BLUE, "-");
    }

    /* Page 2: timezone section, with the wallpaper dropdown under it. */
    const int tz_title_y = page2_y + PAGE2_TITLE_Y;
    const char *tz_title = "Часовой пояс";
    const int tz_title_w = ui.font_width(&uni_font_cyr36, tz_title);
    ui.font(&uni_font_cyr36, (width - tz_title_w) / 2, tz_title_y,
            SETTINGS_TZ_GREEN, tz_title);

    static char page2_date[64];
    time_t now = time(NULL);
    struct tm ti = {};
    localtime_r(&now, &ti);
    snprintf(page2_date, sizeof(page2_date), "%02d.%02d.%04d %02d:%02d",
             ti.tm_mday, ti.tm_mon + 1, ti.tm_year + 1900, ti.tm_hour,
             ti.tm_min);
    const int date_w = ui.font_width(&uni_font_cyr36, page2_date);
    ui.font(&uni_font_cyr36, (width - date_w) / 2, page2_y + PAGE2_DATE_Y,
            t->fg, page2_date);

    if (page2_visible) {
        /* Keep the open timezone list above the wallpaper section; otherwise
         * the wallpaper heading and dropdown draw over the timezone area. */
        const bool tz_open = (tz_scene && tz_dropdown.is_open());
        if (tz_open && faces_scene) {
            faces_scene->emit(ui);
        }
        if (tz_scene) {
            tz_scene->emit(ui);
        }
        if (!tz_open && faces_scene) {
            faces_scene->emit(ui);
        }
    }
    if (display_scene && page3_visible) {
        display_scene->emit(ui);
    }
    if (power_scene && page4_visible) {
        power_scene->emit(ui);
    }
    if (calib_scene && page5_visible) {
        calib_scene->emit(ui);
    }
}


