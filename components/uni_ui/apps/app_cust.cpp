#include "uni_app.h"
#include "uni_agent_log.h"
#include "uni_scene.h"
#include "uni_wifi.h"

#include <stdio.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_timer.h"

namespace {

constexpr int SCREEN_W = 410;
constexpr int SCREEN_H = 502;

enum class Screen {
    Main,
    Ota,
};

uni_scene::Scene *scene;
Screen screen_mode = Screen::Main;
Screen pending_screen = Screen::Main;
bool pending_screen_set;
uni_scene::Node title_lbl;
uni_scene::Node ota_btn;
uni_scene::Node diag_btn;
uni_scene::Node status_lbl;
uni_scene::Node detail_lbl;
uni_scene::Node ota_arc;
uni_scene::Node pct_lbl;
uni_scene::Node hint_lbl;
bool built;
bool pending_ota;

char shown_status[96];
char shown_detail[160];
char shown_pct[16];
char shown_diag_btn[48];
int shown_percent = -1;
bool shown_arc_visible;
bool shown_pct_visible;
uint16_t shown_color;
bool shown_color_valid;
char notice[96];
uint32_t notice_until_ms;

void set_text_if_changed(uni_scene::Node node, char *cache, size_t cache_size,
                         const char *text)
{
    if (strcmp(cache, text) == 0) {
        return;
    }
    snprintf(cache, cache_size, "%s", text);
    scene->set_text(node, cache);
}

void set_visible_if_changed(uni_scene::Node node, bool &cache, bool visible)
{
    if (cache == visible) {
        return;
    }
    cache = visible;
    scene->set_visible(node, visible);
}

void force_notice(const char *text)
{
    snprintf(notice, sizeof(notice), "%s", text);
    notice_until_ms = (uint32_t)(esp_timer_get_time() / 1000) + 4000;
}

bool start_custom_ota(void)
{
    const uni_wifi_state_t state = uni_wifi_get_state();
    if (state != UNI_WIFI_CONNECTED && state != UNI_WIFI_OTA_NO_UPDATE &&
        state != UNI_WIFI_OTA_SUCCESS) {
        return false;
    }
    const esp_err_t err = uni_wifi_start_ota(UNI_WIFI_OTA_TRACK_CUSTOM);
    if (err != ESP_OK) {
        return false;
    }
    pending_ota = false;
    return true;
}

void request_screen(Screen next)
{
    if (screen_mode == next) {
        return;
    }
    pending_screen = next;
    pending_screen_set = true;
}

void reset_caches(void)
{
    shown_status[0] = '\0';
    shown_detail[0] = '\0';
    shown_pct[0] = '\0';
    shown_diag_btn[0] = '\0';
    shown_percent = -1;
    shown_arc_visible = false;
    shown_pct_visible = false;
    shown_color_valid = false;
    notice[0] = '\0';
    notice_until_ms = 0;
}

void build_main(const uni_scene::Node &root)
{
    title_lbl = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(title_lbl, {18, 14, 374, 44});
    scene->set_text(title_lbl, "CUST");
    scene->set_font(title_lbl, &uni_font_cyr36);
    scene->set_text_color(title_lbl, UI_COLOR_GREEN);
    scene->set_text_align(title_lbl, uni_scene::TextAlign::Center);

    ota_btn = scene->create(root, uni_scene::Kind::Button);
    scene->set_rect(ota_btn, {18, 78, 374, 64});
    const uni_scene::Style ota_style = {ui_color_be(21, 101, 192),
                                        ui_color_be(21, 101, 192),
                                        ui_color_be(255, 255, 255), 12, 0};
    scene->set_style(ota_btn, ota_style);
    scene->set_font(ota_btn, &uni_font_cyr24);
    scene->set_text(ota_btn, "КАСТОМНАЯ ПРОШИВКА");
    scene->set_on_event(ota_btn, [](void *, uni_scene::Node,
                                    uni_scene::EventCode code, int, int,
                                    int) {
        if (code != uni_scene::EventCode::Pressed) {
            return false;
        }
        if (!uni_wifi_has_credentials()) {
            force_notice("НЕТ WI-FI: НАСТРОЙТЕ WI-FI OTA");
            uni_app_request_redraw();
            return true;
        }
        if (uni_wifi_init() != ESP_OK) {
            force_notice("ОШИБКА WI-FI");
            uni_app_request_redraw();
            return true;
        }

        const uni_wifi_state_t initial_state = uni_wifi_get_state();
        if (initial_state == UNI_WIFI_OTA_RUNNING) {
            pending_ota = false;
            request_screen(Screen::Ota);
            uni_app_request_redraw();
            return true;
        }
        /* Stop log sessions/HTTP and arm boot capture before OTA starts;
         * no NVS writes are allowed once the OTA task is running. */
        (void)uni_agent_log_suspend(1500);
        (void)uni_agent_log_arm_boot_capture();
        const uni_wifi_state_t state = uni_wifi_get_state();
        if (!start_custom_ota()) {
            if (state != UNI_WIFI_CONNECTING) {
                const esp_err_t err = uni_wifi_connect();
                if (err != ESP_OK) {
                    force_notice(err == ESP_ERR_INVALID_STATE
                                     ? "НЕДОСТУПНО ПРИ BLE"
                                     : "ОШИБКА WI-FI");
                    uni_app_request_redraw();
                    return true;
                }
            }
            pending_ota = true;
        }
        request_screen(Screen::Ota);
        uni_app_request_redraw();
        return true;
    }, nullptr);

    diag_btn = scene->create(root, uni_scene::Kind::Button);
    scene->set_rect(diag_btn, {18, 410, 374, 64});
    const uni_scene::Style diag_style = {ui_color_be(94, 53, 177),
                                         ui_color_be(94, 53, 177),
                                         ui_color_be(255, 255, 255), 12, 0};
    scene->set_style(diag_btn, diag_style);
    scene->set_font(diag_btn, &uni_font_cyr24);
    scene->set_text(diag_btn, "ДИАГНОСТИКА ЛОГОВ");
    scene->set_on_event(diag_btn, [](void *, uni_scene::Node,
                                     uni_scene::EventCode code, int, int,
                                     int) {
        if (code != uni_scene::EventCode::Pressed) {
            return false;
        }
        if (uni_agent_log_diag_active()) {
            uni_agent_log_diag_stop();
        } else if (!uni_wifi_has_credentials()) {
            force_notice("НЕТ WI-FI: НАСТРОЙТЕ WI-FI OTA");
        } else if (!uni_agent_log_available()) {
            force_notice("ЛОГГЕР НЕДОСТУПЕН");
        } else {
            const esp_err_t err = uni_agent_log_diag_start();
            if (err == ESP_ERR_INVALID_STATE) {
                force_notice("НЕДОСТУПНО ПРИ BLE");
            } else if (err != ESP_OK) {
                force_notice("ЛОГГЕР НЕДОСТУПЕН");
            }
        }
        uni_app_request_redraw();
        return true;
    }, nullptr);

    status_lbl = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(status_lbl, {18, 232, 374, 34});
    scene->set_font(status_lbl, &uni_font_cyr24);
    scene->set_text_color(status_lbl, UI_COLOR_BLUE);
    scene->set_text_align(status_lbl, uni_scene::TextAlign::Center);
    scene->set_text(status_lbl, "");

    detail_lbl = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(detail_lbl, {18, 268, 374, 30});
    scene->set_font(detail_lbl, &uni_font_cyr24);
    scene->set_text_color(detail_lbl, UI_COLOR_DIM);
    scene->set_text_align(detail_lbl, uni_scene::TextAlign::Center);
    scene->set_text(detail_lbl, "");
}

void build_ota(const uni_scene::Node &root)
{
    title_lbl = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(title_lbl, {18, 26, 374, 34});
    scene->set_text(title_lbl, "ЗАГРУЗКА ПРОШИВКИ");
    scene->set_font(title_lbl, &uni_font_cyr24);
    scene->set_text_color(title_lbl, UI_COLOR_GREEN);
    scene->set_text_align(title_lbl, uni_scene::TextAlign::Center);

    ota_arc = scene->create(root, uni_scene::Kind::Arc);
    scene->set_rect(ota_arc, {80, 100, 250, 250});
    scene->set_arc(ota_arc, 0, 100, 0, 18);
    scene->set_arc_colors(ota_arc, ui_color_be(30, 42, 50),
                          UI_COLOR_GREEN);
    scene->set_visible(ota_arc, false);

    pct_lbl = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(pct_lbl, {80, 196, 250, 54});
    scene->set_font(pct_lbl, &uni_font_cyr36);
    scene->set_text_color(pct_lbl, UI_COLOR_FG);
    scene->set_text_align(pct_lbl, uni_scene::TextAlign::Center);
    scene->set_text(pct_lbl, "0%");
    scene->set_visible(pct_lbl, false);

    status_lbl = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(status_lbl, {18, 370, 374, 30});
    scene->set_font(status_lbl, &uni_font_cyr24);
    scene->set_text_color(status_lbl, UI_COLOR_BLUE);
    scene->set_text_align(status_lbl, uni_scene::TextAlign::Center);
    scene->set_text(status_lbl, "ПОДГОТОВКА...");

    detail_lbl = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(detail_lbl, {18, 404, 374, 32});
    scene->set_font(detail_lbl, &uni_font_cyr24);
    scene->set_text_color(detail_lbl, UI_COLOR_DIM);
    scene->set_text_align(detail_lbl, uni_scene::TextAlign::Center);
    scene->set_text(detail_lbl, "");

    hint_lbl = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(hint_lbl, {18, 466, 374, 28});
    scene->set_font(hint_lbl, &uni_font_cyr24);
    scene->set_text_color(hint_lbl, UI_COLOR_DIM);
    scene->set_text_align(hint_lbl, uni_scene::TextAlign::Center);
    scene->set_text(hint_lbl, "НЕ ВЫКЛЮЧАЙТЕ ПИТАНИЕ");
}

void build(void)
{
    if (built) {
        return;
    }
    scene = uni_scene::create_psram_scene();
    if (!scene) {
        return;
    }
    const uni_scene::Node root = scene->root();
    if (screen_mode == Screen::Main) {
        build_main(root);
    } else {
        build_ota(root);
    }
    reset_caches();
    built = true;
}

void apply_pending_screen(void)
{
    if (!pending_screen_set) {
        return;
    }
    pending_screen_set = false;
    if (pending_screen == screen_mode) {
        return;
    }
    if (scene) {
        uni_scene::destroy_psram_scene(scene);
        scene = nullptr;
    }
    built = false;
    screen_mode = pending_screen;
    build();
    uni_app_request_redraw();
}

void update_main_view(void)
{
    const uni_wifi_state_t state = uni_wifi_get_state();
    const bool connected = state == UNI_WIFI_CONNECTED ||
                           state == UNI_WIFI_OTA_NO_UPDATE ||
                           state == UNI_WIFI_OTA_SUCCESS;
    const bool diag_active = uni_agent_log_diag_active();
    const char *deferred_text = uni_agent_log_deferred_status();

    char status[96] = "";
    char detail[160] = "";
    uint16_t color = UI_COLOR_BLUE;

    if (deferred_text && deferred_text[0]) {
        snprintf(status, sizeof(status), "%s", deferred_text);
        if (diag_active) {
            const uint32_t left = uni_agent_log_diag_remaining_ms() / 1000;
            const char *err = uni_agent_log_last_error();
            if (err && err[0]) {
                snprintf(detail, sizeof(detail), "%02lu:%02lu  %s",
                         (unsigned long)(left / 60),
                         (unsigned long)(left % 60), err);
            } else {
                snprintf(detail, sizeof(detail), "ОСТАЛОСЬ %02lu:%02lu",
                         (unsigned long)(left / 60),
                         (unsigned long)(left % 60));
            }
        }
        color = UI_COLOR_PURPLE;
    } else if (diag_active) {
        snprintf(status, sizeof(status), "%s", uni_agent_log_diag_status());
        const uint32_t left = uni_agent_log_diag_remaining_ms() / 1000;
        const char *err = uni_agent_log_last_error();
        if (err && err[0]) {
            snprintf(detail, sizeof(detail), "%02lu:%02lu  %s",
                     (unsigned long)(left / 60),
                     (unsigned long)(left % 60), err);
        } else {
            snprintf(detail, sizeof(detail), "ОСТАЛОСЬ %02lu:%02lu",
                     (unsigned long)(left / 60),
                     (unsigned long)(left % 60));
        }
        color = UI_COLOR_PURPLE;
    } else if (state == UNI_WIFI_CONNECTING) {
        snprintf(status, sizeof(status), "ПОДКЛЮЧЕНИЕ...");
        color = UI_COLOR_BLUE;
    } else if (state == UNI_WIFI_ERROR) {
        snprintf(status, sizeof(status), "ОШИБКА WI-FI");
        color = UI_COLOR_PINK;
    } else if (state == UNI_WIFI_OTA_NO_UPDATE) {
        snprintf(status, sizeof(status), "КАСТОМНАЯ АКТУАЛЬНА");
        color = UI_COLOR_ORANGE;
    } else if (connected) {
        char ssid[33] = {};
        char ip[16] = {};
        uni_wifi_get_status(nullptr, ssid, sizeof(ssid), ip, sizeof(ip));
        snprintf(status, sizeof(status), "WI-FI ПОДКЛЮЧЕН");
        snprintf(detail, sizeof(detail), "%s  %s", ssid, ip);
        color = UI_COLOR_GREEN;
    } else {
        const esp_app_desc_t *app = esp_app_get_description();
        const bool is_custom =
            uni_wifi_get_current_track() == UNI_WIFI_OTA_TRACK_CUSTOM;
        snprintf(status, sizeof(status), "ОЖИДАНИЕ");
        snprintf(detail, sizeof(detail), "%s %s",
                 is_custom ? "КАСТОМНАЯ" : "ЗАВОДСКАЯ",
                 app && app->version[0] ? app->version : "?");
        color = UI_COLOR_DIM;
    }
    if (notice[0] && (uint32_t)(esp_timer_get_time() / 1000) < notice_until_ms) {
        snprintf(status, sizeof(status), "%s", notice);
        color = UI_COLOR_ORANGE;
    } else if (notice[0]) {
        notice[0] = '\0';
    }

    if (!shown_color_valid || shown_color != color) {
        shown_color_valid = true;
        shown_color = color;
        scene->set_text_color(status_lbl, color);
    }
    set_text_if_changed(status_lbl, shown_status, sizeof(shown_status), status);
    set_text_if_changed(detail_lbl, shown_detail, sizeof(shown_detail), detail);

    const char *diag_text = diag_active ? "СТОП ДИАГНОСТИКИ"
                                        : "ДИАГНОСТИКА ЛОГОВ";
    if (strcmp(shown_diag_btn, diag_text) != 0) {
        snprintf(shown_diag_btn, sizeof(shown_diag_btn), "%s", diag_text);
        scene->set_text(diag_btn, shown_diag_btn);
    }
}

void update_ota_view(void)
{
    const uni_wifi_state_t state = uni_wifi_get_state();
    const bool connected = state == UNI_WIFI_CONNECTED ||
                           state == UNI_WIFI_OTA_NO_UPDATE ||
                           state == UNI_WIFI_OTA_SUCCESS;
    if (pending_ota && connected) {
        start_custom_ota();
    }

    char status[96] = "";
    char detail[160] = "";
    bool arc_visible = false;
    int percent = 0;
    uint16_t color = UI_COLOR_BLUE;

    if (state == UNI_WIFI_OTA_RUNNING) {
        uni_wifi_ota_progress_t progress = {};
        uni_wifi_get_ota_progress(&progress);
        percent = progress.percent;
        snprintf(status, sizeof(status), "ОБНОВЛЕНИЕ КАСТОМНОЙ...");
        snprintf(detail, sizeof(detail), "%d%%  %d/%d КБ", progress.percent,
                 progress.bytes_read / 1024, progress.bytes_total / 1024);
        arc_visible = true;
        color = UI_COLOR_GREEN;
    } else if (state == UNI_WIFI_OTA_SUCCESS) {
        percent = 100;
        snprintf(status, sizeof(status), "ОБНОВЛЕНИЕ УСПЕШНО");
        snprintf(detail, sizeof(detail), "ПЕРЕЗАГРУЗКА...");
        color = UI_COLOR_GREEN;
    } else if (state == UNI_WIFI_OTA_NO_UPDATE) {
        char current_version[32] = {};
        char server_version[32] = {};
        uni_wifi_get_ota_versions(current_version, sizeof(current_version),
                                  server_version, sizeof(server_version));
        snprintf(status, sizeof(status), "КАСТОМНАЯ АКТУАЛЬНА");
        if (server_version[0]) {
            snprintf(detail, sizeof(detail), "ТЕК: %s  СЕРВ: %s",
                     current_version[0] ? current_version : "?",
                     server_version);
        }
        color = UI_COLOR_ORANGE;
    } else if (state == UNI_WIFI_ERROR) {
        snprintf(status, sizeof(status), "ОШИБКА WI-FI / OTA");
        snprintf(detail, sizeof(detail), "НАЖМИТЕ НАЗАД");
        color = UI_COLOR_PINK;
    } else if (state == UNI_WIFI_CONNECTING) {
        snprintf(status, sizeof(status), "ПОДКЛЮЧЕНИЕ К WI-FI...");
        color = UI_COLOR_BLUE;
    } else {
        snprintf(status, sizeof(status), "ПОДГОТОВКА...");
        color = UI_COLOR_BLUE;
    }

    if (!shown_color_valid || shown_color != color) {
        shown_color_valid = true;
        shown_color = color;
        scene->set_text_color(status_lbl, color);
    }
    set_text_if_changed(status_lbl, shown_status, sizeof(shown_status), status);
    set_text_if_changed(detail_lbl, shown_detail, sizeof(shown_detail), detail);

    set_visible_if_changed(ota_arc, shown_arc_visible, arc_visible);
    set_visible_if_changed(pct_lbl, shown_pct_visible, arc_visible);
    if (arc_visible) {
        if (shown_percent != percent) {
            shown_percent = percent;
            scene->set_arc(ota_arc, 0, 100, percent, 18);
            snprintf(shown_pct, sizeof(shown_pct), "%d%%", percent);
            scene->set_text(pct_lbl, shown_pct);
        }
    } else {
        shown_percent = -1;
    }
}

void update_view(void)
{
    if (!scene) {
        return;
    }
    if (screen_mode == Screen::Main) {
        update_main_view();
    } else {
        update_ota_view();
    }
}

}  // namespace

void ui_cust_app_enter(ui_app_ctx_t *ctx)
{
    (void)ctx;
    uni_agent_log_init();
    (void)uni_wifi_init();
    pending_ota = false;
    pending_screen_set = false;
    if (scene) {
        uni_scene::destroy_psram_scene(scene);
        scene = nullptr;
    }
    built = false;
    const uni_wifi_state_t state = uni_wifi_get_state();
    screen_mode = (state == UNI_WIFI_OTA_RUNNING ||
                   state == UNI_WIFI_OTA_SUCCESS)
                      ? Screen::Ota
                      : Screen::Main;
    build();
    uni_app_request_redraw();
}

void ui_cust_app_exit(ui_app_ctx_t *ctx)
{
    (void)ctx;
    pending_screen_set = false;
    if (scene) {
        uni_scene::destroy_psram_scene(scene);
        scene = nullptr;
        built = false;
    }
    if (!uni_agent_log_diag_active() && !uni_wifi_is_busy()) {
        uni_wifi_stop();
    }
}

void ui_cust_app_layout(ui_app_ctx_t *ctx)
{
    if (!scene) {
        return;
    }
    if (!ctx->snapshot) {
        update_view();
        scene->update(ctx->now_us);
        const uni_wifi_state_t state = uni_wifi_get_state();
        if (screen_mode == Screen::Ota ||
            state == UNI_WIFI_OTA_RUNNING ||
            state == UNI_WIFI_CONNECTING || uni_wifi_is_busy() ||
            uni_agent_log_diag_active() ||
            uni_agent_log_deferred_status()[0] != '\0') {
            uni_app_request_redraw();
        }
        if (scene->consume_redraw()) {
            uni_app_request_redraw();
        }
    }
    UiBuilder &ui = *ctx->ui;
    ui.begin();
    ui.screen(ctx->theme->bg);
    scene->emit(ui);
}

bool ui_cust_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id, int x, int y,
                       int dx, int dy)
{
    (void)ctx;
    (void)id;
    if (!scene) {
        return false;
    }
    uni_scene::TouchPhase p;
    if (phase == UI_TOUCH_DOWN) p = uni_scene::TouchPhase::Down;
    else if (phase == UI_TOUCH_MOVE) p = uni_scene::TouchPhase::Move;
    else if (phase == UI_TOUCH_UP) p = uni_scene::TouchPhase::Up;
    else if (phase == UI_TOUCH_CANCEL) p = uni_scene::TouchPhase::Cancel;
    else return false;
    const bool handled = scene->dispatch_touch(p, x, y, dx, dy);
    if (pending_screen_set) {
        apply_pending_screen();
    }
    if (scene && scene->consume_redraw()) {
        uni_app_request_redraw();
    }
    return handled;
}

bool ui_cust_app_back(ui_app_ctx_t *ctx)
{
    (void)ctx;
    if (uni_wifi_is_busy()) {
        return true;
    }
    const uni_wifi_state_t state = uni_wifi_get_state();
    if (state == UNI_WIFI_OTA_RUNNING) {
        return true;
    }
    if (screen_mode == Screen::Ota) {
        pending_ota = false;
        request_screen(Screen::Main);
        apply_pending_screen();
        uni_app_request_redraw();
        return true;
    }
    return false;
}

uint32_t ui_cust_app_idle_timeout(ui_app_ctx_t *ctx)
{
    (void)ctx;
    if (uni_agent_log_diag_active() || uni_wifi_is_busy() ||
        screen_mode == Screen::Ota) {
        return 0;
    }
    return 45 * 1000;
}
