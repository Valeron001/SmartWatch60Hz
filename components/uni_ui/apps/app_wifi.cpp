#include "uni_app.h"
#include "uni_agent_log.h"
#include "uni_scene.h"
#include "uni_wifi.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_timer.h"

namespace {

constexpr int SCREEN_W = 410;
constexpr int SCREEN_H = 502;
constexpr int SCAN_ROWS = 4;
constexpr int KEY_MAX = 33;
constexpr int NETWORK_SLOTS = 2;
constexpr int KEY_W = 52;
constexpr int KEY_H = 68;
constexpr int KEY_GAP = 6;
constexpr int KEY_Y = 126;
constexpr uint32_t SCAN_DOT_PERIOD_US = 1600000;
constexpr uint32_t SCAN_DOT_FADE_IN_US = 300000;
constexpr int SCAN_DOT_COUNT = 5;
constexpr int SCAN_DOT_SIZE = 7;
constexpr int SCAN_DOT_RING = 15;
constexpr int SCAN_DOT_SPACING = 16;
constexpr int SCAN_STATUS_Y = 64;
constexpr int SCAN_STATUS_H = 28;
constexpr int MAIN_IP_Y = 236;
constexpr int MAIN_IP_H = 32;

const char *const kbd_lower[] = {
    "q", "w", "e", "r", "t", "y", "u",
    "i", "o", "p", "a", "s", "d", "f",
    "g", "h", "j", "k", "l", "z", "x",
    "c", "v", "b", "n", "m",
    "ABC", "123", "   ", "Del", "<-",
};
const char *const kbd_upper[] = {
    "Q", "W", "E", "R", "T", "Y", "U",
    "I", "O", "P", "A", "S", "D", "F",
    "G", "H", "J", "K", "L", "Z", "X",
    "C", "V", "B", "N", "M",
    "abc", "123", "   ", "Del", "<-",
};
const char *const kbd_num[] = {
    "1", "2", "3", "4", "5", "6", "7",
    "8", "9", "0", "!", "@", "#", "$",
    "%", "^", "&", "*", "(", ")", "-",
    "+", "=", "_", "?", ".", ",", ":",
    "abc", "ABC", "   ", "Del", "<-",
};
const uint8_t kbd_rows_31[] = {7, 7, 7, 5, 5};
const uint8_t kbd_rows_33[] = {7, 7, 7, 7, 5};

enum class Mode { MAIN, SCAN, KEYBOARD, OTA };
enum class KbdMode { LOWER, UPPER, NUM };

uni_scene::Scene *scene;
Mode mode = Mode::MAIN;
KbdMode kbd_mode = KbdMode::LOWER;
bool creds_present;
bool pending_mode;
Mode pending_target;
char selected_ssid[33];
char password[65];
char scan_ssid[SCAN_ROWS][33];
int8_t scan_rssi[SCAN_ROWS];
int scan_count;
uint32_t scan_anim_start_us;
bool scan_anim_active;
uint32_t main_anim_start_us;
bool main_anim_active;
char shown_main_net[NETWORK_SLOTS][48];
char shown_main_state[64];
char shown_main_ip[32];
uni_scene::Node main_net[NETWORK_SLOTS];
int shown_main_saved_mask = -1;
int shown_main_selected = -1;
uni_scene::Node main_state;
uni_scene::Node main_ip;
uni_scene::Node main_connect;
uni_scene::Node main_scan;
uni_scene::Node main_disconnect;
uni_scene::Node main_ota_factory;
uni_scene::Node main_ver_panel;
uni_scene::Node main_ver_current;
uni_scene::Node main_ver_server;
uni_scene::Node main_ver_status;
char shown_main_ver_current[64];
char shown_main_ver_server[64];
char shown_main_ver_status[96];
uint16_t shown_main_ver_color;
bool shown_main_ver_color_valid;
int shown_main_connected = -1;
char main_notice_title[48];
char main_notice_detail[48];
uint32_t main_notice_until_ms;
bool shown_main_colors_valid;
uint16_t shown_main_state_color;
uint16_t shown_main_ip_color;
uni_scene::Node scan_status;
uni_scene::Node scan_rows[SCAN_ROWS];
uni_scene::Node kbd_pwd;
uni_scene::Node kbd_keys[KEY_MAX];
int kbd_key_count;
uni_scene::Node ota_arc;
uni_scene::Node ota_percent;
uni_scene::Node ota_status;
uni_scene::Node ota_bytes;
uni_scene::Node ota_current;
uni_scene::Node ota_server;
char shown_ota_percent[8];
char shown_ota_status[96];
char shown_ota_bytes[64];
char shown_ota_current[128];
char shown_ota_server[128];
int shown_ota_arc = -1;
bool ota_boot_success;
int ota_layout_mode = -1;
uint16_t ota_shown_color;
uint16_t *ota_back_underlay;

void free_ota_underlay(void)
{
    if (ota_back_underlay) {
        heap_caps_free(ota_back_underlay);
        ota_back_underlay = nullptr;
    }
}

bool capture_ota_underlay_from_current(void)
{
    if (!scene) {
        return false;
    }
    if (!ota_back_underlay) {
        ota_back_underlay = (uint16_t *)heap_caps_malloc(
            (size_t)SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    }
    if (!ota_back_underlay) {
        return false;
    }
    return uni_ui_snapshot_scene(scene, ota_back_underlay, SCREEN_W);
}

void set_text_if_changed(uni_scene::Node node, char *cache, size_t cache_size,
                         const char *text)
{
    if (strcmp(cache, text) == 0) {
        return;
    }
    const size_t len = strlen(text);
    const size_t copy = len < cache_size - 1 ? len : cache_size - 1;
    memcpy(cache, text, copy);
    cache[copy] = '\0';
    scene->set_text(node, text);
}

bool main_notice_active(void)
{
    if (!main_notice_title[0]) {
        return false;
    }
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    return (int32_t)(main_notice_until_ms - now_ms) > 0;
}

void show_main_notice(const char *title, const char *detail)
{
    snprintf(main_notice_title, sizeof(main_notice_title), "%s",
             title ? title : "");
    snprintf(main_notice_detail, sizeof(main_notice_detail), "%s",
             detail ? detail : "");
    main_notice_until_ms = (uint32_t)(esp_timer_get_time() / 1000) + 4000;
}

void clear_main_notice(void)
{
    main_notice_title[0] = '\0';
    main_notice_detail[0] = '\0';
    main_notice_until_ms = 0;
}

uni_scene::Style normal_key_style(void)
{
    return {ui_color_be(38, 50, 56), ui_color_be(69, 90, 100),
            ui_color_be(255, 255, 255), 8, 1};
}

uni_scene::Style action_key_style(void)
{
    return {ui_color_be(27, 94, 32), ui_color_be(27, 94, 32),
            ui_color_be(255, 255, 255), 8, 0};
}

uni_scene::Style back_key_style(void)
{
    return {ui_color_be(183, 28, 28), ui_color_be(183, 28, 28),
            ui_color_be(255, 255, 255), 8, 0};
}

const char *const *kbd_labels(KbdMode m)
{
    if (m == KbdMode::UPPER) return kbd_upper;
    if (m == KbdMode::NUM) return kbd_num;
    return kbd_lower;
}

const uint8_t *kbd_rows(KbdMode m)
{
    return m == KbdMode::NUM ? kbd_rows_33 : kbd_rows_31;
}

int kbd_count(KbdMode m)
{
    return m == KbdMode::NUM ? 33 : 31;
}

void apply_kbd_layout(void)
{
    if (!scene) return;
    const char *const *labels = kbd_labels(kbd_mode);
    const uint8_t *rows = kbd_rows(kbd_mode);
    const int count = kbd_count(kbd_mode);
    kbd_key_count = count;

    int row = 0;
    int col = 0;
    int x = 0;
    int y = KEY_Y;
    for (int i = 0; i < KEY_MAX; i++) {
        if (i >= count) {
            scene->set_visible(kbd_keys[i], false);
            continue;
        }
        if (col == 0) {
            const int n = rows[row];
            x = (SCREEN_W - (n * KEY_W + (n - 1) * KEY_GAP)) / 2;
            y = KEY_Y + row * (KEY_H + KEY_GAP);
        }
        const char *label = labels[i];
        scene->set_rect(kbd_keys[i], {x, y, KEY_W, KEY_H});
        scene->set_text(kbd_keys[i], label);
        const bool back = strcmp(label, "<-") == 0;
        const bool action = strcmp(label, "ABC") == 0 ||
                            strcmp(label, "abc") == 0 ||
                            strcmp(label, "123") == 0 ||
                            strcmp(label, "   ") == 0 ||
                            strcmp(label, "Del") == 0;
        scene->set_style(kbd_keys[i], back ? back_key_style()
                                            : (action ? action_key_style()
                                                      : normal_key_style()));
        scene->set_visible(kbd_keys[i], true);
        x += KEY_W + KEY_GAP;
        col++;
        if (col >= rows[row]) {
            col = 0;
            row++;
        }
    }
    if (kbd_pwd) {
        if (password[0]) {
            scene->set_text(kbd_pwd, password);
            scene->set_text_color(kbd_pwd, ui_color_be(0, 0, 0));
        } else {
            char hint[40];
            snprintf(hint, sizeof(hint), "%.22s", selected_ssid);
            scene->set_text(kbd_pwd, hint);
            scene->set_text_color(kbd_pwd, ui_color_be(165, 165, 165));
        }
    }
}

void destroy_scene(void)
{
    if (scene) {
        uni_scene::destroy_psram_scene(scene);
        scene = nullptr;
    }
}

/* Подключено: вместо кнопок выбора точек доступа показываем блок версий.
 * Не подключено: кнопки сетей видны, блок версий скрыт. */
void apply_main_connected_visibility(bool connected)
{
    if (!scene) {
        return;
    }
    scene->set_visible(main_connect, !connected);
    scene->set_visible(main_scan, !connected);
    scene->set_visible(main_net[0], !connected);
    scene->set_visible(main_net[1], !connected);
    scene->set_visible(main_disconnect, connected);
    scene->set_visible(main_ota_factory, connected);
    scene->set_visible(main_ver_panel, connected);
    scene->set_visible(main_ver_current, connected);
    scene->set_visible(main_ver_server, connected);
    scene->set_visible(main_ver_status, connected);
}

void set_mode(Mode next)
{
    destroy_scene();
    mode = next;
    pending_mode = false;

    scene = uni_scene::create_psram_scene();
    if (!scene) {
        return;
    }
    const uni_scene::Node root = scene->root();

    if (mode == Mode::MAIN) {
        if (!creds_present) {
            uni_scene::Node title = scene->create(root, uni_scene::Kind::Label);
            scene->set_rect(title, {18, 18, 374, 44});
            scene->set_text(title, "WI-FI OTA");
            scene->set_font(title, &uni_font_cyr36);
            scene->set_text_color(title, UI_COLOR_GREEN);
            scene->set_text_align(title, uni_scene::TextAlign::Center);

            uni_scene::Node scan = scene->create(root, uni_scene::Kind::Button);
            scene->set_rect(scan, {18, 420, 374, 64});
            const uni_scene::Style style = {UI_COLOR_BLUE, UI_COLOR_BG,
                                            UI_COLOR_BG, 12, 0};
            scene->set_style(scan, style);
            scene->set_text(scan, "SCAN");
            scene->set_font(scan, &uni_font_cyr36);
            scene->set_on_event(scan, [](void *, uni_scene::Node,
                                          uni_scene::EventCode code, int,
                                          int, int) {
                if (code == uni_scene::EventCode::Pressed) {
                    uni_wifi_scan_start();
                    pending_target = Mode::SCAN;
                    pending_mode = true;
                    return true;
                }
                return false;
            }, nullptr);
            return;
        }

        uni_scene::Node title = scene->create(root, uni_scene::Kind::Label);
        scene->set_rect(title, {18, 18, 374, 44});
        scene->set_text(title, "WI-FI OTA");
        scene->set_font(title, &uni_font_cyr36);
        scene->set_text_color(title, UI_COLOR_GREEN);
        scene->set_text_align(title, uni_scene::TextAlign::Center);

        for (int i = 0; i < NETWORK_SLOTS; i++) {
            main_net[i] = scene->create(root, uni_scene::Kind::Button);
            scene->set_rect(main_net[i], {18, 78 + i * 62, 374, 54});
            const uni_scene::Style style = {UI_COLOR_BAR, UI_COLOR_DIM,
                                            UI_COLOR_FG, 10, 1};
            scene->set_style(main_net[i], style);
            scene->set_font(main_net[i], &uni_font_cyr24);
            scene->set_text_align(main_net[i], uni_scene::TextAlign::Center);
            scene->set_on_event(main_net[i],
                                [](void *user, uni_scene::Node,
                                   uni_scene::EventCode code, int, int,
                                   int) {
                if (code != uni_scene::EventCode::Pressed) {
                    return false;
                }
                const int slot = (int)(uintptr_t)user;
                char ssid[33] = {};
                if (!uni_wifi_get_saved_ssid(slot, ssid, sizeof(ssid))) {
                    return true;
                }
                uni_wifi_select_slot(slot);
                uni_app_request_redraw();
                return true;
            }, (void *)(uintptr_t)i);
        }

        main_state = scene->create(root, uni_scene::Kind::Label);
        scene->set_rect(main_state, {18, 204, 374, 30});
        scene->set_font(main_state, &uni_font_cyr24);
        scene->set_text_color(main_state, UI_COLOR_BLUE);
        scene->set_text_align(main_state, uni_scene::TextAlign::Center);

        main_ip = scene->create(root, uni_scene::Kind::Label);
        scene->set_rect(main_ip, {18, MAIN_IP_Y, 374, MAIN_IP_H});
        scene->set_font(main_ip, &uni_font_cyr24);
        scene->set_text_color(main_ip, UI_COLOR_DIM);
        scene->set_text_align(main_ip, uni_scene::TextAlign::Center);

        main_ver_panel = scene->create(root, uni_scene::Kind::Panel);
        scene->set_rect(main_ver_panel, {18, 78, 374, 114});
        const uni_scene::Style ver_panel_style = {UI_COLOR_BAR, UI_COLOR_DIM,
                                                  UI_COLOR_FG, 10, 1};
        scene->set_style(main_ver_panel, ver_panel_style);

        main_ver_current = scene->create(root, uni_scene::Kind::Label);
        scene->set_rect(main_ver_current, {26, 86, 358, 30});
        scene->set_font(main_ver_current, &uni_font_cyr24);
        scene->set_text_color(main_ver_current, UI_COLOR_FG);
        scene->set_text_align(main_ver_current, uni_scene::TextAlign::Center);

        main_ver_server = scene->create(root, uni_scene::Kind::Label);
        scene->set_rect(main_ver_server, {26, 118, 358, 30});
        scene->set_font(main_ver_server, &uni_font_cyr24);
        scene->set_text_color(main_ver_server, UI_COLOR_FG);
        scene->set_text_align(main_ver_server, uni_scene::TextAlign::Center);

        main_ver_status = scene->create(root, uni_scene::Kind::Label);
        scene->set_rect(main_ver_status, {26, 150, 358, 30});
        scene->set_font(main_ver_status, &uni_font_cyr24);
        scene->set_text_color(main_ver_status, UI_COLOR_BLUE);
        scene->set_text_align(main_ver_status, uni_scene::TextAlign::Center);

        main_connect = scene->create(root, uni_scene::Kind::Button);
        scene->set_rect(main_connect, {18, 280, 374, 64});
        const uni_scene::Style cstyle = {UI_COLOR_GREEN, UI_COLOR_BG,
                                         UI_COLOR_BG, 12, 0};
        scene->set_style(main_connect, cstyle);
        scene->set_text(main_connect, "CONNECT");
        scene->set_font(main_connect, &uni_font_cyr36);
        scene->set_on_event(main_connect, [](void *, uni_scene::Node,
                                             uni_scene::EventCode code, int,
                                             int, int) {
            if (code == uni_scene::EventCode::Pressed) {
                uni_wifi_connect();
                uni_app_request_redraw();
                return true;
            }
            return false;
        }, nullptr);

        main_scan = scene->create(root, uni_scene::Kind::Button);
        scene->set_rect(main_scan, {18, 366, 374, 64});
        const uni_scene::Style sstyle = {UI_COLOR_BLUE, UI_COLOR_BG,
                                         UI_COLOR_BG, 12, 0};
        scene->set_style(main_scan, sstyle);
        scene->set_text(main_scan, "SCAN");
        scene->set_font(main_scan, &uni_font_cyr36);
        scene->set_on_event(main_scan, [](void *, uni_scene::Node,
                                          uni_scene::EventCode code, int,
                                          int, int) {
            if (code == uni_scene::EventCode::Pressed) {
                uni_wifi_scan_start();
                pending_target = Mode::SCAN;
                pending_mode = true;
                return true;
            }
            return false;
        }, nullptr);

        main_disconnect = scene->create(root, uni_scene::Kind::Button);
        scene->set_rect(main_disconnect, {18, 280, 374, 64});
        const uni_scene::Style dstyle = {UI_COLOR_BLUE, UI_COLOR_BG,
                                         UI_COLOR_BG, 12, 0};
        scene->set_style(main_disconnect, dstyle);
        scene->set_text(main_disconnect, "DISCONNECT");
        scene->set_font(main_disconnect, &uni_font_cyr36);
        scene->set_on_event(main_disconnect, [](void *, uni_scene::Node,
                                                uni_scene::EventCode code,
                                                int, int, int) {
            if (code == uni_scene::EventCode::Pressed) {
                const esp_err_t err = uni_wifi_disconnect();
                if (err == ESP_ERR_INVALID_STATE) {
                    if (uni_wifi_get_version_state() ==
                        UNI_WIFI_VERSION_CHECKING) {
                        show_main_notice("ИДЁТ ПРОВЕРКА ВЕРСИИ",
                                         "DISCONNECT ПОЗЖЕ");
                    } else if (uni_agent_log_diag_active() ||
                               uni_wifi_keepalive_count() > 0) {
                        show_main_notice("ДИАГНОСТИКА ВКЛЮЧЕНА",
                                         "DISCONNECT UNAVAILABLE");
                    } else {
                        show_main_notice("ОТКЛЮЧЕНИЕ НЕДОСТУПНО", "");
                    }
                } else if (err == ESP_OK) {
                    clear_main_notice();
                }
                uni_app_request_redraw();
                return true;
            }
            return false;
        }, nullptr);

        main_ota_factory = scene->create(root, uni_scene::Kind::Button);
        scene->set_rect(main_ota_factory, {18, 350, 374, 64});
        const uni_scene::Style factory_style = {
            ui_color_be(27, 94, 32), ui_color_be(27, 94, 32),
            ui_color_be(255, 255, 255), 12, 0};
        scene->set_style(main_ota_factory, factory_style);
        scene->set_text(main_ota_factory, "Origin firmware");
        scene->set_font(main_ota_factory, &uni_font_cyr36);
        scene->set_on_event(main_ota_factory, [](void *, uni_scene::Node,
                                                  uni_scene::EventCode code,
                                                  int, int, int) {
            if (code == uni_scene::EventCode::Pressed) {
                if (uni_wifi_get_version_state() ==
                    UNI_WIFI_VERSION_CHECKING) {
                    show_main_notice("ИДЁТ ПРОВЕРКА ВЕРСИИ", "");
                    uni_app_request_redraw();
                    return true;
                }
                capture_ota_underlay_from_current();
                const esp_err_t err =
                    uni_wifi_start_ota(UNI_WIFI_OTA_TRACK_FACTORY);
                if (err != ESP_OK) {
                    free_ota_underlay();
                    show_main_notice("OTA НЕДОСТУПНО", "");
                    uni_app_request_redraw();
                    return true;
                }
                pending_target = Mode::OTA;
                pending_mode = true;
                return true;
            }
            return false;
        }, nullptr);

        const uni_wifi_state_t initial_state = uni_wifi_get_state();
        const bool connected = initial_state == UNI_WIFI_CONNECTED ||
                               initial_state == UNI_WIFI_OTA_NO_UPDATE;
        shown_main_connected = connected ? 1 : 0;
        apply_main_connected_visibility(connected);

        for (int i = 0; i < NETWORK_SLOTS; i++) {
            shown_main_net[i][0] = '\0';
        }
        shown_main_saved_mask = -1;
        shown_main_selected = -1;
        shown_main_state[0] = '\0';
        shown_main_ip[0] = '\0';
        shown_main_ver_current[0] = '\0';
        shown_main_ver_server[0] = '\0';
        shown_main_ver_status[0] = '\0';
        shown_main_ver_color_valid = false;
        clear_main_notice();
        shown_main_colors_valid = false;
    } else if (mode == Mode::SCAN) {
        scan_count = 0;
        uni_scene::Node title = scene->create(root, uni_scene::Kind::Label);
        scene->set_rect(title, {18, 16, 374, 40});
        scene->set_text(title, "СЕТИ WI-FI");
        scene->set_font(title, &uni_font_cyr24);
        scene->set_text_color(title, UI_COLOR_GREEN);
        scene->set_text_align(title, uni_scene::TextAlign::Center);

        scan_status = scene->create(root, uni_scene::Kind::Label);
        scene->set_rect(scan_status, {18, 64, 374, 28});
        scene->set_font(scan_status, &uni_font_cyr24);
        scene->set_text_color(scan_status, UI_COLOR_DIM);
        scene->set_text_align(scan_status, uni_scene::TextAlign::Center);
        scene->set_text(scan_status, "ПОИСК...");

        for (int i = 0; i < SCAN_ROWS; i++) {
            scan_rows[i] = scene->create(root, uni_scene::Kind::Button);
            scene->set_rect(scan_rows[i], {18, 100 + i * 66, 374, 58});
            const uni_scene::Style style = {UI_COLOR_BAR, UI_COLOR_DIM,
                                            UI_COLOR_FG, 10, 1};
            scene->set_style(scan_rows[i], style);
            scene->set_font(scan_rows[i], &uni_font_cyr24);
            scene->set_visible(scan_rows[i], false);
            scene->set_on_event(scan_rows[i],
                                [](void *, uni_scene::Node node,
                                   uni_scene::EventCode code, int, int,
                                   int) {
                if (code != uni_scene::EventCode::Pressed) {
                    return false;
                }
                for (int i = 0; i < scan_count; i++) {
                    if (scan_rows[i] == node) {
                        snprintf(selected_ssid, sizeof(selected_ssid), "%s",
                                 scan_ssid[i]);
                        password[0] = '\0';
                        pending_target = Mode::KEYBOARD;
                        pending_mode = true;
                        return true;
                    }
                }
                return false;
            }, nullptr);
        }

        uni_scene::Node scan = scene->create(root, uni_scene::Kind::Button);
        scene->set_rect(scan, {18, 366, 374, 58});
        const uni_scene::Style style = {UI_COLOR_BLUE, UI_COLOR_BG,
                                        UI_COLOR_BG, 12, 0};
        scene->set_style(scan, style);
        scene->set_text(scan, "СКАНИРОВАТЬ");
        scene->set_font(scan, &uni_font_cyr24);
        scene->set_on_event(scan, [](void *, uni_scene::Node,
                                      uni_scene::EventCode code, int,
                                      int, int) {
            if (code == uni_scene::EventCode::Pressed) {
                uni_wifi_scan_start();
                uni_app_request_redraw();
                return true;
            }
            return false;
        }, nullptr);

        uni_scene::Node back = scene->create(root, uni_scene::Kind::Button);
        scene->set_rect(back, {18, 432, 374, 58});
        const uni_scene::Style back_style = {UI_COLOR_BAR, UI_COLOR_DIM,
                                             UI_COLOR_FG, 12, 1};
        scene->set_style(back, back_style);
        scene->set_text(back, "НАЗАД");
        scene->set_font(back, &uni_font_cyr24);
        scene->set_on_event(back, [](void *, uni_scene::Node,
                                     uni_scene::EventCode code, int, int,
                                     int) {
            if (code == uni_scene::EventCode::Pressed) {
                pending_target = Mode::MAIN;
                pending_mode = true;
                return true;
            }
            return false;
        }, nullptr);
    } else if (mode == Mode::OTA) {
        uni_scene::Node title = scene->create(root, uni_scene::Kind::Label);
        scene->set_rect(title, {18, 26, 374, 34});
        scene->set_text(title, "ОБНОВЛЕНИЕ ПРОШИВКИ");
        scene->set_font(title, &uni_font_cyr24);
        scene->set_text_color(title, UI_COLOR_GREEN);
        scene->set_text_align(title, uni_scene::TextAlign::Center);

        ota_arc = scene->create(root, uni_scene::Kind::Arc);
        scene->set_rect(ota_arc, {80, 100, 250, 250});
        scene->set_arc(ota_arc, 0, 100, 0, 18);
        scene->set_arc_colors(ota_arc, ui_color_be(30, 42, 50),
                              UI_COLOR_GREEN);

        ota_percent = scene->create(root, uni_scene::Kind::Label);
        scene->set_rect(ota_percent, {80, 196, 250, 54});
        scene->set_font(ota_percent, &uni_font_cyr36);
        scene->set_text_color(ota_percent, UI_COLOR_FG);
        scene->set_text_align(ota_percent, uni_scene::TextAlign::Center);
        scene->set_text(ota_percent, "0%");

        ota_status = scene->create(root, uni_scene::Kind::Label);
        scene->set_rect(ota_status, {18, 370, 374, 30});
        scene->set_font(ota_status, &uni_font_cyr24);
        scene->set_text_color(ota_status, UI_COLOR_BLUE);
        scene->set_text_align(ota_status, uni_scene::TextAlign::Center);
        scene->set_text(ota_status, "ПОДГОТОВКА...");

        ota_bytes = scene->create(root, uni_scene::Kind::Label);
        scene->set_rect(ota_bytes, {18, 404, 374, 32});
        scene->set_font(ota_bytes, &uni_font_cyr24);
        scene->set_text_color(ota_bytes, UI_COLOR_DIM);
        scene->set_text_align(ota_bytes, uni_scene::TextAlign::Center);

        ota_current = scene->create(root, uni_scene::Kind::Label);
        scene->set_rect(ota_current, {18, 260, 374, 32});
        scene->set_font(ota_current, &uni_font_cyr24);
        scene->set_text_color(ota_current, UI_COLOR_FG);
        scene->set_text_align(ota_current, uni_scene::TextAlign::Center);
        scene->set_visible(ota_current, false);

        ota_server = scene->create(root, uni_scene::Kind::Label);
        scene->set_rect(ota_server, {18, 292, 374, 32});
        scene->set_font(ota_server, &uni_font_cyr24);
        scene->set_text_color(ota_server, UI_COLOR_DIM);
        scene->set_text_align(ota_server, uni_scene::TextAlign::Center);
        scene->set_visible(ota_server, false);

        shown_ota_percent[0] = '\0';
        shown_ota_status[0] = '\0';
        shown_ota_bytes[0] = '\0';
        shown_ota_current[0] = '\0';
        shown_ota_server[0] = '\0';
        shown_ota_arc = -1;
        ota_layout_mode = -1;
        ota_shown_color = UI_COLOR_BLUE;
    } else {
        uni_scene::Node field = scene->create(root, uni_scene::Kind::Panel);
        scene->set_rect(field, {8, 34, 280, 76});
        const uni_scene::Style fstyle = {ui_color_be(255, 255, 255),
                                         ui_color_be(190, 190, 190),
                                         ui_color_be(0, 0, 0), 10, 1};
        scene->set_style(field, fstyle);

        kbd_pwd = scene->create(root, uni_scene::Kind::Label);
        scene->set_rect(kbd_pwd, {16, 54, 264, 36});
        scene->set_font(kbd_pwd, &uni_font_cyr24);

        uni_scene::Node ok = scene->create(root, uni_scene::Kind::Button);
        scene->set_rect(ok, {304, 42, 90, 60});
        const uni_scene::Style ostyle = {ui_color_be(21, 101, 192),
                                         ui_color_be(21, 101, 192),
                                         ui_color_be(255, 255, 255), 8, 0};
        scene->set_style(ok, ostyle);
        scene->set_text(ok, "OK");
        scene->set_font(ok, &uni_font_cyr24);
        scene->set_on_event(ok, [](void *, uni_scene::Node,
                                    uni_scene::EventCode code, int, int,
                                    int) {
            if (code == uni_scene::EventCode::Pressed) {
                if (password[0]) {
                    creds_present = true;
                    uni_wifi_connect_ap(selected_ssid, password);
                    pending_target = Mode::MAIN;
                    pending_mode = true;
                }
                return true;
            }
            return false;
        }, nullptr);

        for (int i = 0; i < KEY_MAX; i++) {
            kbd_keys[i] = scene->create(root, uni_scene::Kind::Button);
            scene->set_font(kbd_keys[i], &uni_font_cyr24);
            scene->set_visible(kbd_keys[i], false);
            scene->set_on_event(kbd_keys[i],
                                [](void *, uni_scene::Node node,
                                   uni_scene::EventCode code, int, int,
                                   int) {
                if (code != uni_scene::EventCode::Pressed) {
                    return false;
                }
                const char *label = nullptr;
                const char *const *labels = kbd_labels(kbd_mode);
                for (int i = 0; i < kbd_key_count; i++) {
                    if (kbd_keys[i] == node) {
                        label = labels[i];
                        break;
                    }
                }
                if (!label) {
                    return false;
                }
                if (strcmp(label, "Del") == 0) {
                    const size_t len = strlen(password);
                    if (len) password[len - 1] = '\0';
                } else if (strcmp(label, "   ") == 0) {
                    const size_t len = strlen(password);
                    if (len < sizeof(password) - 1) {
                        password[len] = ' ';
                        password[len + 1] = '\0';
                    }
                } else if (strcmp(label, "ABC") == 0) {
                    kbd_mode = KbdMode::UPPER;
                    apply_kbd_layout();
                } else if (strcmp(label, "abc") == 0) {
                    kbd_mode = KbdMode::LOWER;
                    apply_kbd_layout();
                } else if (strcmp(label, "123") == 0) {
                    kbd_mode = KbdMode::NUM;
                    apply_kbd_layout();
                } else if (strcmp(label, "<-") == 0) {
                    pending_target = Mode::SCAN;
                    pending_mode = true;
                } else if (strlen(label) == 1) {
                    const size_t len = strlen(password);
                    if (len < sizeof(password) - 1) {
                        password[len] = label[0];
                        password[len + 1] = '\0';
                    }
                }
                apply_kbd_layout();
                return true;
            }, nullptr);
        }
        apply_kbd_layout();
    }
}

void update_main(void)
{
    if (!scene || mode != Mode::MAIN || !creds_present) {
        return;
    }
    char ip[16] = {};
    uni_wifi_state_t state = UNI_WIFI_IDLE;
    uni_wifi_get_status(&state, nullptr, 0, ip, sizeof(ip));
    const bool connected = state == UNI_WIFI_CONNECTED ||
                           state == UNI_WIFI_OTA_NO_UPDATE;
    const int connected_value = connected ? 1 : 0;
    if (shown_main_connected != connected_value) {
        shown_main_connected = connected_value;
        apply_main_connected_visibility(connected);
    }

    const int selected = uni_wifi_get_selected_slot();
    int saved_mask = 0;
    char text[64];
    for (int i = 0; i < NETWORK_SLOTS; i++) {
        char ssid[33] = {};
        const bool saved = uni_wifi_get_saved_ssid(i, ssid, sizeof(ssid));
        if (saved) {
            saved_mask |= 1 << i;
            snprintf(text, sizeof(text), "%d. %s", i + 1, ssid);
        } else {
            snprintf(text, sizeof(text), "%d. НЕТ СЕТИ", i + 1);
        }
        set_text_if_changed(main_net[i], shown_main_net[i],
                            sizeof(shown_main_net[i]), text);
    }

    if (shown_main_saved_mask != saved_mask ||
        shown_main_selected != selected) {
        shown_main_saved_mask = saved_mask;
        shown_main_selected = selected;
        const uni_scene::Style normal = {UI_COLOR_BAR, UI_COLOR_DIM,
                                         UI_COLOR_FG, 10, 1};
        const uni_scene::Style selected_style = {
            ui_color_be(21, 101, 192), ui_color_be(21, 101, 192),
            ui_color_be(255, 255, 255), 10, 0};
        const uni_scene::Style empty = {UI_COLOR_BG, UI_COLOR_DIM,
                                        UI_COLOR_DIM, 10, 1};
        for (int i = 0; i < NETWORK_SLOTS; i++) {
            const bool saved = (saved_mask & (1 << i)) != 0;
            const bool is_selected = saved && i == selected;
            scene->set_style(main_net[i],
                             !saved ? empty
                                    : (is_selected ? selected_style : normal));
        }
    }

    const char *state_text = uni_wifi_state_text(state);
    if (state == UNI_WIFI_IDLE) {
        state_text = "НАСТРОЕНО";
    }
    char ip_text[32] = "";
    if (state == UNI_WIFI_CONNECTING) {
        if (!main_anim_active) {
            main_anim_active = true;
            main_anim_start_us = (uint32_t)esp_timer_get_time();
        }
    } else {
        main_anim_active = false;
        if (ip[0]) {
            snprintf(ip_text, sizeof(ip_text), "IP: %s", ip);
        } else {
            snprintf(ip_text, sizeof(ip_text), "IP: --");
        }
    }

    const bool notice_active = main_notice_active();
    if (notice_active) {
        set_text_if_changed(main_state, shown_main_state,
                            sizeof(shown_main_state), main_notice_title);
        set_text_if_changed(main_ip, shown_main_ip, sizeof(shown_main_ip),
                            main_notice_detail);
    } else {
        if (main_notice_title[0]) {
            clear_main_notice();
        }
        set_text_if_changed(main_state, shown_main_state,
                            sizeof(shown_main_state), state_text);
        set_text_if_changed(main_ip, shown_main_ip, sizeof(shown_main_ip),
                            ip_text);
    }
    const uint16_t state_color = notice_active ? UI_COLOR_ORANGE : UI_COLOR_BLUE;
    const uint16_t ip_color = notice_active ? UI_COLOR_ORANGE : UI_COLOR_DIM;
    if (!shown_main_colors_valid ||
        shown_main_state_color != state_color ||
        shown_main_ip_color != ip_color) {
        shown_main_colors_valid = true;
        shown_main_state_color = state_color;
        shown_main_ip_color = ip_color;
        scene->set_text_color(main_state, state_color);
        scene->set_text_color(main_ip, ip_color);
    }

    if (connected) {
        const uni_wifi_version_state_t vstate = uni_wifi_get_version_state();
        char current_version[32] = {};
        char server_version[32] = {};
        uni_wifi_get_version_info(current_version, sizeof(current_version),
                                  server_version, sizeof(server_version));
        char cur_text[64];
        char srv_text[64];
        char status_text[96];
        snprintf(cur_text, sizeof(cur_text), "Текущая версия: %s",
                 current_version[0] ? current_version : "—");
        if (vstate == UNI_WIFI_VERSION_CHECKING) {
            snprintf(srv_text, sizeof(srv_text), "Версия сервера: ...");
        } else {
            snprintf(srv_text, sizeof(srv_text), "Версия сервера: %s",
                     server_version[0] ? server_version : "—");
        }
        uint16_t status_color = UI_COLOR_BLUE;
        switch (vstate) {
        case UNI_WIFI_VERSION_CHECKING:
            snprintf(status_text, sizeof(status_text), "Проверка версии...");
            status_color = UI_COLOR_BLUE;
            break;
        case UNI_WIFI_VERSION_ACTUAL:
            snprintf(status_text, sizeof(status_text), "Актуальная версия");
            status_color = UI_COLOR_GREEN;
            break;
        case UNI_WIFI_VERSION_UPDATE:
            snprintf(status_text, sizeof(status_text), "Доступно обновление");
            status_color = UI_COLOR_ORANGE;
            break;
        case UNI_WIFI_VERSION_OTHER_TRACK:
            if (server_version[0]) {
                snprintf(status_text, sizeof(status_text),
                         "Доступна заводская %s", server_version);
            } else {
                snprintf(status_text, sizeof(status_text),
                         "Доступна другая версия");
            }
            status_color = UI_COLOR_ORANGE;
            break;
        case UNI_WIFI_VERSION_ERROR:
            snprintf(status_text, sizeof(status_text),
                     "Ошибка проверки версии");
            status_color = UI_COLOR_PINK;
            break;
        case UNI_WIFI_VERSION_IDLE:
        default:
            snprintf(status_text, sizeof(status_text),
                     "Версия не проверялась");
            status_color = UI_COLOR_DIM;
            break;
        }
        set_text_if_changed(main_ver_current, shown_main_ver_current,
                            sizeof(shown_main_ver_current), cur_text);
        set_text_if_changed(main_ver_server, shown_main_ver_server,
                            sizeof(shown_main_ver_server), srv_text);
        set_text_if_changed(main_ver_status, shown_main_ver_status,
                            sizeof(shown_main_ver_status), status_text);
        if (!shown_main_ver_color_valid ||
            shown_main_ver_color != status_color) {
            shown_main_ver_color_valid = true;
            shown_main_ver_color = status_color;
            scene->set_text_color(main_ver_status, status_color);
        }
    }
}

void update_scan(void)
{
    if (!scene || mode != Mode::SCAN) {
        return;
    }
    const uni_wifi_state_t state = uni_wifi_get_state();
    if (state == UNI_WIFI_SCANNING) {
        if (!scan_anim_active) {
            scan_anim_active = true;
            scan_anim_start_us = (uint32_t)esp_timer_get_time();
        }
        scene->set_text(scan_status, "");
        for (int i = 0; i < SCAN_ROWS; i++) scene->set_visible(scan_rows[i], false);
        scan_count = 0;
        return;
    }
    scan_anim_active = false;
    if (state == UNI_WIFI_ERROR) {
        scene->set_text(scan_status, "ОШИБКА ПОИСКА");
        for (int i = 0; i < SCAN_ROWS; i++) scene->set_visible(scan_rows[i], false);
        scan_count = 0;
        return;
    }
    if (state == UNI_WIFI_SCAN_DONE && scan_count == 0) {
        uni_wifi_ap_t aps[SCAN_ROWS] = {};
        scan_count = uni_wifi_scan_copy(aps, SCAN_ROWS);
        for (int i = 0; i < SCAN_ROWS; i++) {
            if (i < scan_count) {
                snprintf(scan_ssid[i], sizeof(scan_ssid[i]), "%.32s", aps[i].ssid);
                scan_rssi[i] = aps[i].rssi;
                char text[64];
                snprintf(text, sizeof(text), "%.31s  %d dBm", aps[i].ssid,
                         aps[i].rssi);
                scene->set_text(scan_rows[i], text);
                scene->set_visible(scan_rows[i], true);
            } else {
                scene->set_visible(scan_rows[i], false);
            }
        }
        scene->set_text(scan_status, scan_count ? "ВЫБЕРИТЕ СЕТЬ" : "НЕТ СЕТЕЙ");
    }
}

void draw_wave_dots(UiBuilder &ui, uint32_t start_us, int cy)
{
    const uint32_t now = (uint32_t)esp_timer_get_time();
    const uint32_t elapsed = now - start_us;
    const int fade =
        elapsed >= SCAN_DOT_FADE_IN_US
            ? 255
            : (int)(255u * elapsed / SCAN_DOT_FADE_IN_US);
    const float t = (float)(elapsed % SCAN_DOT_PERIOD_US) /
                    (float)SCAN_DOT_PERIOD_US;
    constexpr float TWO_PI = 6.28318530718f;
    const int cx = SCREEN_W / 2;
    const int first_cx =
        cx - (SCAN_DOT_COUNT - 1) * SCAN_DOT_SPACING / 2;
    const int dot_y = cy - SCAN_DOT_SIZE / 2;

    for (int i = 0; i < SCAN_DOT_COUNT; i++) {
        float p = t - i * 0.14f;
        p -= floorf(p);
        float wave = 0.5f + 0.5f * cosf(p * TWO_PI);
        wave *= wave;
        const int alpha =
            (int)((25.0f + 205.0f * wave) * fade / 255.0f);
        const int ring_alpha = (int)(60.0f * wave * fade / 255.0f);
        const int dcx = first_cx + i * SCAN_DOT_SPACING;
        ui.rrect_alpha(dcx - SCAN_DOT_RING / 2,
                       dot_y - (SCAN_DOT_RING - SCAN_DOT_SIZE) / 2,
                       SCAN_DOT_RING, SCAN_DOT_RING,
                       SCAN_DOT_RING / 2, UI_COLOR_GREEN,
                       (uint8_t)ring_alpha);
        ui.rrect_alpha(dcx - SCAN_DOT_SIZE / 2, dot_y, SCAN_DOT_SIZE,
                       SCAN_DOT_SIZE, SCAN_DOT_SIZE / 2, UI_COLOR_GREEN,
                       (uint8_t)alpha);
    }
}

void update_ota(void)
{
    if (!scene || mode != Mode::OTA) {
        return;
    }
    const uni_wifi_state_t state = uni_wifi_get_state();
    const bool message = ota_boot_success ||
                         state == UNI_WIFI_OTA_NO_UPDATE ||
                         state == UNI_WIFI_ERROR;
    const int desired_layout = message ? 1 : 0;
    if (ota_layout_mode != desired_layout) {
        ota_layout_mode = desired_layout;
        scene->set_visible(ota_arc, !message);
        scene->set_visible(ota_percent, !message);
        scene->set_visible(ota_bytes, !message);
        scene->set_visible(ota_current, message);
        scene->set_visible(ota_server, message);
        if (message) {
            scene->set_rect(ota_status, {18, 210, 374, 44});
            scene->set_rect(ota_current, {18, 260, 374, 32});
            scene->set_rect(ota_server, {18, 292, 374, 32});
        } else {
            scene->set_rect(ota_status, {18, 370, 374, 30});
            scene->set_rect(ota_bytes, {18, 404, 374, 32});
        }
    }

    uni_wifi_ota_progress_t progress = {};
    uni_wifi_get_ota_progress(&progress);
    int percent = progress.percent;
    if (state == UNI_WIFI_OTA_SUCCESS) {
        percent = 100;
    }
    if (!message && percent != shown_ota_arc) {
        shown_ota_arc = percent;
        scene->set_arc(ota_arc, 0, 100, percent, 18);
        char text[8];
        snprintf(text, sizeof(text), "%d%%", percent);
        set_text_if_changed(ota_percent, shown_ota_percent,
                            sizeof(shown_ota_percent), text);
        uni_app_request_damage(0, 0, SCREEN_W - 1, SCREEN_H - 1);
    }

    const uni_wifi_ota_track_t ota_track = uni_wifi_get_ota_track();
    const bool track_is_factory = ota_track == UNI_WIFI_OTA_TRACK_FACTORY;
    const char *status = "ПОДГОТОВКА...";
    uint16_t status_color = UI_COLOR_BLUE;
    if (ota_boot_success) {
        status = "ОБНОВЛЕНИЕ УСПЕШНО";
        status_color = UI_COLOR_GREEN;
    } else if (state == UNI_WIFI_OTA_RUNNING) {
        status = track_is_factory ? "ОБНОВЛЕНИЕ ЗАВОДСКОЙ..."
                                  : "ОБНОВЛЕНИЕ КАСТОМНОЙ...";
    } else if (state == UNI_WIFI_OTA_SUCCESS) {
        status = "ОБНОВЛЕНИЕ УСПЕШНО";
        status_color = UI_COLOR_GREEN;
    } else if (state == UNI_WIFI_OTA_NO_UPDATE) {
        status = track_is_factory ? "ЗАВОДСКАЯ АКТУАЛЬНА"
                                  : "КАСТОМНАЯ АКТУАЛЬНА";
        status_color = UI_COLOR_ORANGE;
    } else if (state == UNI_WIFI_ERROR) {
        status = "ОШИБКА ОБНОВЛЕНИЯ";
        status_color = UI_COLOR_PINK;
    }
    if (ota_shown_color != status_color) {
        ota_shown_color = status_color;
        scene->set_text_color(ota_status, status_color);
    }
    if (strcmp(shown_ota_status, status) != 0) {
        uni_app_request_damage(0, 0, SCREEN_W - 1, SCREEN_H - 1);
    }
    set_text_if_changed(ota_status, shown_ota_status,
                        sizeof(shown_ota_status), status);

    char current_version[32] = {};
    char remote_version[32] = {};
    uni_wifi_get_ota_versions(current_version, sizeof(current_version),
                              remote_version, sizeof(remote_version));

    if (message) {
        char current_text[64];
        char server_text[64];
        const char *display_server = remote_version[0] ? remote_version : "—";
        if (ota_boot_success && remote_version[0] == '\0') {
            display_server = current_version;
        }
        snprintf(current_text, sizeof(current_text), "Текущая прошивка: %s",
                 current_version[0] ? current_version : "—");
        snprintf(server_text, sizeof(server_text), "Прошивка сервера: %s",
                 display_server);
        if (strcmp(shown_ota_current, current_text) != 0 ||
            strcmp(shown_ota_server, server_text) != 0) {
            uni_app_request_damage(0, 0, SCREEN_W - 1, SCREEN_H - 1);
        }
        set_text_if_changed(ota_current, shown_ota_current,
                            sizeof(shown_ota_current), current_text);
        set_text_if_changed(ota_server, shown_ota_server,
                            sizeof(shown_ota_server), server_text);
    } else {
        char bytes[48];
        if (progress.bytes_total > 0) {
            snprintf(bytes, sizeof(bytes), "%d / %d КБ",
                     progress.bytes_read / 1024, progress.bytes_total / 1024);
        } else {
            snprintf(bytes, sizeof(bytes), "-- / -- КБ");
        }
        set_text_if_changed(ota_bytes, shown_ota_bytes,
                            sizeof(shown_ota_bytes), bytes);
    }
}

void apply_pending(void)
{
    if (!pending_mode) return;
    const Mode target = pending_target;
    pending_mode = false;
    if (target == Mode::KEYBOARD) {
        kbd_mode = KbdMode::LOWER;
        password[0] = '\0';
    }
    set_mode(target);
    uni_app_request_redraw();
}

}  // namespace

bool ui_wifi_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                       int x, int y, int dx, int dy)
{
    (void)ctx;
    (void)id;
    if (!scene) return false;
    uni_scene::TouchPhase p;
    if (phase == UI_TOUCH_DOWN) p = uni_scene::TouchPhase::Down;
    else if (phase == UI_TOUCH_MOVE) p = uni_scene::TouchPhase::Move;
    else if (phase == UI_TOUCH_UP) p = uni_scene::TouchPhase::Up;
    else if (phase == UI_TOUCH_CANCEL) p = uni_scene::TouchPhase::Cancel;
    else return false;
    const bool handled = scene->dispatch_touch(p, x, y, dx, dy);
    if (pending_mode) apply_pending();
    if (scene && scene->consume_redraw()) uni_app_request_redraw();
    if (!handled && phase == UI_TOUCH_DOWN && mode == Mode::OTA) {
        return true;
    }
    return handled;
}

void ui_wifi_app_enter(ui_app_ctx_t *ctx)
{
    (void)ctx;
    uni_wifi_init();
    creds_present = uni_wifi_has_credentials();
    ota_boot_success = uni_wifi_consume_ota_success();
    if (ota_boot_success) {
        char current_version[32] = {};
        char server_version[32] = {};
        uni_wifi_get_ota_versions(current_version, sizeof(current_version),
                                  server_version, sizeof(server_version));
        if (server_version[0] != '\0' &&
            strcmp(current_version, server_version) != 0) {
            ota_boot_success = false;
        }
    }
    kbd_mode = KbdMode::LOWER;
    pending_mode = false;
    password[0] = '\0';
    scan_count = 0;
    scan_anim_active = false;
    main_anim_active = false;
    free_ota_underlay();
    if (ota_boot_success) {
        mode = Mode::MAIN;
        set_mode(Mode::MAIN);
        capture_ota_underlay_from_current();
        mode = Mode::OTA;
        set_mode(Mode::OTA);
    } else {
        mode = Mode::MAIN;
        set_mode(Mode::MAIN);
    }
    uni_app_request_redraw();
}

bool ui_wifi_app_back_priority(ui_app_ctx_t *ctx)
{
    (void)ctx;
    return mode == Mode::OTA;
}

const uint16_t *ui_wifi_app_back_underlay(ui_app_ctx_t *ctx)
{
    (void)ctx;
    return mode == Mode::OTA ? ota_back_underlay : nullptr;
}

void ui_wifi_app_exit(ui_app_ctx_t *ctx)
{
    (void)ctx;
    free_ota_underlay();
    destroy_scene();
    uni_wifi_stop();
}

bool ui_wifi_app_idle(ui_app_ctx_t *ctx)
{
    (void)ctx;
    /* Never auto-close while Wi-Fi scan/connect/OTA is running. */
    return uni_wifi_is_busy();
}

bool ui_wifi_app_back(ui_app_ctx_t *ctx)
{
    (void)ctx;
    if (uni_wifi_is_busy()) return true;
    if (mode == Mode::OTA) {
        ota_boot_success = false;
        free_ota_underlay();
        set_mode(Mode::MAIN);
        uni_app_request_redraw();
        return true;
    }
    if (mode == Mode::KEYBOARD) {
        set_mode(Mode::SCAN);
        uni_app_request_redraw();
        return true;
    }
    if (mode == Mode::SCAN) {
        set_mode(Mode::MAIN);
        uni_app_request_redraw();
        return true;
    }
    return false;
}

void ui_wifi_app_layout(ui_app_ctx_t *ctx)
{
    if (!scene) return;
    if (!ctx->snapshot) {
        if (mode == Mode::MAIN) update_main();
        if (mode == Mode::SCAN) update_scan();
        if (mode == Mode::OTA) update_ota();
        scene->update(ctx->now_us);
        if (scene->consume_redraw()) uni_app_request_redraw();
        const uni_wifi_state_t state = uni_wifi_get_state();
        if (state == UNI_WIFI_SCANNING || state == UNI_WIFI_CONNECTING ||
            state == UNI_WIFI_OTA_RUNNING || uni_wifi_is_busy() ||
            main_notice_active()) {
            uni_app_request_redraw();
        }
    }
    UiBuilder &ui = *ctx->ui;
    ui.begin();
    ui.screen(ctx->theme->bg);
    scene->emit(ui);
    const uni_wifi_state_t state = uni_wifi_get_state();
    if (mode == Mode::SCAN && scan_anim_active &&
        state == UNI_WIFI_SCANNING) {
        draw_wave_dots(ui, scan_anim_start_us,
                       SCAN_STATUS_Y + SCAN_STATUS_H / 2);
    }
    if (mode == Mode::MAIN && main_anim_active &&
        state == UNI_WIFI_CONNECTING) {
        draw_wave_dots(ui, main_anim_start_us, MAIN_IP_Y + MAIN_IP_H / 2);
    }
}
