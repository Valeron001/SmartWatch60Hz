#include "uni_app.h"
#include "uni_agent_creds.h"
#include "uni_qr.h"
#include "uni_scene.h"
#include "uni_wifi.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {

constexpr const char *TAG = "AGENT_APP";

constexpr int SCREEN_W = 410;
constexpr int SCREEN_H = 502;
constexpr int HEADER_H = 36;
constexpr uint32_t MAIN_IDLE_MS = 25 * 1000;
constexpr uint32_t QR_IDLE_MS = 45 * 1000;
constexpr const char *CONTACTOR_NOTIFY_APK_URL =
    "https://otattcounter.ru/contactorNotify-release.apk";

constexpr uint16_t COLOR_BG = ui_color_be(10, 31, 68);
constexpr uint16_t COLOR_BUTTON = ui_color_be(32, 150, 186);
constexpr uint16_t COLOR_BUTTON_DISABLED = ui_color_be(125, 128, 136);
constexpr uint16_t COLOR_TEXT = ui_color_be(255, 255, 255);
constexpr uint16_t COLOR_ERROR = ui_color_be(255, 136, 136);
constexpr uint16_t COLOR_RED_BRIGHT = ui_color_be(255, 40, 40);
constexpr uint16_t COLOR_DANGER = ui_color_be(190, 46, 46);

enum class Screen : uint8_t {
    Main = 0,
    Busy,
    Error,
    Menu,
    Qr,
    Confirm,
    Stub,
    Contactor,
};

uni_scene::Scene *scene = nullptr;
Screen screen = Screen::Main;
Screen pending_screen = Screen::Main;
bool pending_screen_set = false;
Screen error_back_screen = Screen::Main;

uni_agent_creds_t creds;
bool wifi_creds_present = false;
char error_text[160];
char stub_text[96];
char qr_data[UNI_AGENT_URL_MAX + 64];
bool qr_dashboard = false;
uint16_t *qr_pixels = nullptr;
uint16_t *back_underlay = nullptr;
uni_scene::Node busy_label = 0;
char busy_label_text[96];

volatile bool s_app_active = false;
volatile bool s_task_running = false;
volatile bool s_task_done = false;
volatile bool s_task_ok = false;
volatile bool s_task_creds_valid = false;
volatile int s_task_phase = 0;
volatile uint32_t s_task_gen = 0;
char s_task_error[128];
uni_agent_creds_t s_task_creds;

struct FetchTaskArg {
    uint32_t gen;
};

void destroy_scene_only()
{
    if (scene) {
        uni_scene::destroy_psram_scene(scene);
        scene = nullptr;
    }
    busy_label = 0;
}

void free_qr_pixels()
{
    if (qr_pixels) {
        heap_caps_free(qr_pixels);
        qr_pixels = nullptr;
    }
}

void free_back_underlay()
{
    if (back_underlay) {
        heap_caps_free(back_underlay);
        back_underlay = nullptr;
    }
}

void capture_back_underlay()
{
    if (!scene) {
        return;
    }
    if (!back_underlay) {
        back_underlay = (uint16_t *)heap_caps_malloc(
            (size_t)SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    }
    if (back_underlay) {
        (void)uni_ui_snapshot_scene(scene, back_underlay, SCREEN_W);
    }
}

void set_text_if_changed(uni_scene::Node node, char *cache, size_t cache_size,
                         const char *text)
{
    if (!scene || !node) {
        return;
    }
    if (strcmp(cache, text) == 0) {
        return;
    }
    snprintf(cache, cache_size, "%s", text);
    scene->set_text(node, cache);
}

void request_screen(Screen next)
{
    pending_screen = next;
    pending_screen_set = true;
}

void show_error(Screen back_screen, const char *reason)
{
    error_back_screen = back_screen;
    snprintf(error_text, sizeof(error_text), "%s", reason ? reason : "");
    request_screen(Screen::Error);
}

uni_scene::Node add_header(uni_scene::Node root, const char *text)
{
    uni_scene::Node node = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(node, {0, 6, SCREEN_W, 34});
    scene->set_font(node, &uni_font_cyr24);
    scene->set_text_color(node, COLOR_TEXT);
    scene->set_text_align(node, uni_scene::TextAlign::Center);
    scene->set_text(node, text);
    return node;
}

uni_scene::Node add_label(uni_scene::Node root, uni_scene::Rect rect,
                          const char *text, uint16_t color, bool wrap,
                          uni_scene::TextAlign align = uni_scene::TextAlign::Center)
{
    uni_scene::Node node = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(node, rect);
    scene->set_font(node, &uni_font_cyr24);
    scene->set_text_color(node, color);
    scene->set_text_align(node, align);
    scene->set_text_wrap(node, wrap);
    scene->set_text(node, text);
    return node;
}

using EventCb = uni_scene::EventCallback;

uni_scene::Node add_button(uni_scene::Node root, uni_scene::Rect rect,
                           const char *text, uint16_t bg,
                           EventCb cb, void *user)
{
    uni_scene::Node node = scene->create(root, uni_scene::Kind::Button);
    scene->set_rect(node, rect);
    const uni_scene::Style style = {bg, bg, COLOR_TEXT, 12, 0};
    scene->set_style(node, style);
    scene->set_font(node, &uni_font_cyr24);
    scene->set_text(node, text);
    if (cb) {
        scene->set_on_event(node, cb, user);
    }
    return node;
}

void build_busy_screen(uni_scene::Node root)
{
    add_header(root, "Hermes Agent");
    const char *text = (s_task_phase == 0)
                           ? "Подключение к точке доступа..."
                           : "Загрузка cr_agent.bin...";
    snprintf(busy_label_text, sizeof(busy_label_text), "%s", text);
    busy_label = add_label(root, {16, 170, SCREEN_W - 32, 170},
                           busy_label_text, COLOR_TEXT, true);
}

void build_main_screen(uni_scene::Node root)
{
    add_header(root, "Hermes Agent");
    if (!wifi_creds_present) {
        add_label(root, {16, 68, SCREEN_W - 32, 210},
                  "Создайте подключение Wi-Fi\nк Вашей точке доступа\n"
                  "в приложении Wi-Fi.",
                  COLOR_TEXT, true);
        add_button(root, {20, 312, SCREEN_W - 40, 76}, "Создать Hermes",
                   COLOR_BUTTON_DISABLED, nullptr, nullptr);
        add_label(root, {16, 414, SCREEN_W - 32, 32},
                  "Кнопка неактивна без Wi-Fi", COLOR_TEXT, false);
        return;
    }

    add_label(root, {16, 58, SCREEN_W - 32, 220},
              "Для развертывания на удаленном сервере\n"
              "Вашего персонального\nAI агента Hermes\nнажмите кнопку.",
              COLOR_TEXT, true);
    add_button(root, {20, 312, SCREEN_W - 40, 80}, "Создать Hermes",
               COLOR_BUTTON,
               [](void *, uni_scene::Node, uni_scene::EventCode code,
                  int, int, int) {
                   if (code == uni_scene::EventCode::Clicked) {
                       request_screen(Screen::Busy);
                       uni_app_request_redraw();
                   }
                   return true;
               },
               nullptr);
}

void build_error_screen(uni_scene::Node root)
{
    add_header(root, "Hermes Agent");
    char text[sizeof(error_text) + 96];
    snprintf(text, sizeof(text),
             "Не удалось создать агента.\n\nПроверьте настройки.\n\n%s",
             error_text);
    add_label(root, {16, 52, SCREEN_W - 32, 320}, text, COLOR_ERROR, true);
    add_button(root, {20, 400, SCREEN_W - 40, 72}, "Назад", COLOR_BUTTON,
               [](void *, uni_scene::Node, uni_scene::EventCode code,
                  int, int, int) {
                   if (code == uni_scene::EventCode::Clicked) {
                       request_screen(error_back_screen);
                       uni_app_request_redraw();
                   }
                   return true;
               },
               nullptr);
}

void on_menu_refresh_action()
{
    request_screen(Screen::Confirm);
    uni_app_request_redraw();
}

bool build_contactor_token_qr()
{
    if (!creds.panel_url[0] || !creds.agent_id[0]) {
        return false;
    }
    char base_url[UNI_AGENT_URL_MAX] = {};
    snprintf(base_url, sizeof(base_url), "%s", creds.panel_url);
    char *ui = strstr(base_url, "/ui/");
    if (ui) {
        *ui = '\0';
    }
    char token[UNI_AGENT_TOKEN_MAX] = {};
    const char *q = strchr(creds.panel_url, '?');
    bool found = false;
    while (q) {
        q++;
        if (strncmp(q, "token=", 6) == 0) {
            q += 6;
            const char *end = strchr(q, '&');
            const size_t n = end ? (size_t)(end - q) : strlen(q);
            if (n > 0 && n < sizeof(token)) {
                memcpy(token, q, n);
                token[n] = '\0';
                found = true;
            }
            break;
        }
        q = strchr(q, '&');
    }
    if (!found || !base_url[0]) {
        return false;
    }
    snprintf(qr_data, sizeof(qr_data),
             "{\"base_url\":\"%s\",\"agent_id\":\"%s\",\"agent_id_token\":\"%s\"}",
             base_url, creds.agent_id, token);
    return true;
}

void build_menu_screen(uni_scene::Node root)
{
    add_header(root, "Hermes Agent");
    static const char *const labels[5] = {
        "App Contactor Android",
        "Панель Управления",
        "Дашборд",
        "Обновить",
        "Назад",
    };
    for (int i = 0; i < 5; ++i) {
        const int y = 44 + i * 84;
        add_button(root, {20, y, SCREEN_W - 40, 74}, labels[i],
                   i == 4 ? COLOR_DANGER : COLOR_BUTTON,
                   [](void *user, uni_scene::Node, uni_scene::EventCode code,
                      int, int, int) {
                       if (code != uni_scene::EventCode::Clicked) {
                           return true;
                       }
                       const int idx = (int)(intptr_t)user;
                       if (idx == 0) {
                           request_screen(Screen::Contactor);
                           uni_app_request_redraw();
                       } else if (idx == 1) {
                           if (!creds.panel_url[0]) {
                               show_error(Screen::Menu, "URL панели не найден");
                               uni_app_request_redraw();
                               return true;
                           }
                           snprintf(qr_data, sizeof(qr_data), "%s",
                                    creds.panel_url);
                           qr_dashboard = false;
                           request_screen(Screen::Qr);
                           uni_app_request_redraw();
                       } else if (idx == 2) {
                           char url[UNI_AGENT_URL_MAX] = {};
                           if (creds.agent_url[0]) {
                               snprintf(url, sizeof(url), "%s", creds.agent_url);
                           } else if (creds.agent_id[0]) {
                               snprintf(url, sizeof(url),
                                        "https://%s.otattcounter.ru",
                                        creds.agent_id);
                           }
                           if (!url[0]) {
                               show_error(Screen::Menu, "ID агента не найден");
                               uni_app_request_redraw();
                               return true;
                           }
                           snprintf(qr_data, sizeof(qr_data), "%s", url);
                           qr_dashboard = true;
                           request_screen(Screen::Qr);
                           uni_app_request_redraw();
                       } else if (idx == 3) {
                           on_menu_refresh_action();
                       } else if (idx == 4) {
                           uni_app_request_launcher();
                       }
                       return true;
                   },
                   (void *)(intptr_t)i);
    }
}

void build_contactor_screen(uni_scene::Node root)
{
    add_header(root, "App Contactor Android");
    add_button(root, {20, 78, SCREEN_W - 40, 78},
               "Скачать Contactor_Notify", COLOR_BUTTON,
               [](void *, uni_scene::Node, uni_scene::EventCode code,
                  int, int, int) {
                   if (code == uni_scene::EventCode::Clicked) {
                       snprintf(qr_data, sizeof(qr_data), "%s",
                                CONTACTOR_NOTIFY_APK_URL);
                       qr_dashboard = false;
                       request_screen(Screen::Qr);
                       uni_app_request_redraw();
                   }
                   return true;
               },
               nullptr);
    add_button(root, {20, 174, SCREEN_W - 40, 78}, "Contactor Token",
               COLOR_BUTTON,
               [](void *, uni_scene::Node, uni_scene::EventCode code,
                  int, int, int) {
                   if (code == uni_scene::EventCode::Clicked) {
                       if (!build_contactor_token_qr()) {
                           show_error(Screen::Contactor,
                                      "Contactor credentials не найдены");
                           uni_app_request_redraw();
                           return true;
                       }
                       qr_dashboard = false;
                       request_screen(Screen::Qr);
                       uni_app_request_redraw();
                   }
                   return true;
               },
               nullptr);
    add_button(root, {20, 390, SCREEN_W - 40, 72}, "Назад", COLOR_DANGER,
               [](void *, uni_scene::Node, uni_scene::EventCode code,
                  int, int, int) {
                   if (code == uni_scene::EventCode::Clicked) {
                       request_screen(Screen::Menu);
                       uni_app_request_redraw();
                   }
                   return true;
               },
               nullptr);
}

bool prepare_qr_image(const char *text, bool dashboard)
{
    free_qr_pixels();
    if (!uni_qr_init()) {
        return false;
    }
    const size_t bytes = (size_t)SCREEN_W * SCREEN_H * 2;
    qr_pixels = (uint16_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
    if (!qr_pixels) {
        return false;
    }
    memset(qr_pixels, 0, bytes);

    const int box = dashboard ? 360 : 390;
    const int quiet = dashboard ? 20 : 15;
    const int box_x = (SCREEN_W - box) / 2;
    const int box_y = dashboard ? 12 : 56;
    const int qr_size = box - 2 * quiet;

    /* White backing square including the quiet zone around the QR code. */
    for (int y = 0; y < box; ++y) {
        uint16_t *row = qr_pixels + (size_t)(box_y + y) * SCREEN_W + box_x;
        for (int x = 0; x < box; ++x) {
            row[x] = 0xFFFF;
        }
    }
    uint16_t *dst = qr_pixels + (size_t)(box_y + quiet) * SCREEN_W +
                    (box_x + quiet);
    if (!uni_qr_render_rgb565(text, qr_size, dst, SCREEN_W)) {
        free_qr_pixels();
        return false;
    }
    return true;
}

void build_qr_screen(uni_scene::Node root)
{
    if (!qr_pixels) {
        add_header(root, "Hermes Agent");
        add_label(root, {16, 150, SCREEN_W - 32, 120},
                  "Ошибка QR-кода", COLOR_ERROR, true);
        return;
    }
    uni_scene::Node img = scene->create(root, uni_scene::Kind::Image);
    scene->set_rect(img, {0, 0, SCREEN_W, SCREEN_H});
    scene->set_image(img, (const uint8_t *)qr_pixels, SCREEN_W * 2, 0);

    if (qr_dashboard) {
        char line[96];
        snprintf(line, sizeof(line), "Логин: %s",
                 creds.dash_user[0] ? creds.dash_user : "-");
        add_label(root, {0, 382, SCREEN_W, 32}, line, COLOR_RED_BRIGHT, false);
        snprintf(line, sizeof(line), "Пароль: %s",
                 creds.dash_pass[0] ? creds.dash_pass : "-");
        add_label(root, {0, 420, SCREEN_W, 32}, line, COLOR_RED_BRIGHT, false);
    }
}

void build_confirm_screen(uni_scene::Node root)
{
    add_header(root, "Hermes Agent");
    add_label(root, {16, 76, SCREEN_W - 32, 190},
              "Обновить данные сервера?\n\n"
              "Текущие данные агента\nбудут удалены.",
              COLOR_TEXT, true);
    add_button(root, {24, 342, 170, 70}, "Да", COLOR_DANGER,
               [](void *user, uni_scene::Node, uni_scene::EventCode code,
                  int, int, int) {
                   if (code != uni_scene::EventCode::Clicked) {
                       return true;
                   }
                   const int choice = (int)(intptr_t)user;
                   if (choice == 0) {
                       const esp_err_t err = uni_agent_creds_clear();
                       if (err != ESP_OK) {
                           show_error(Screen::Menu,
                                      "Не удалось удалить данные агента");
                       } else {
                           uni_agent_creds_clear_struct(&creds);
                           (void)uni_agent_creds_load(&creds);
                           wifi_creds_present = uni_wifi_has_credentials();
                           request_screen(Screen::Main);
                       }
                   } else {
                       request_screen(Screen::Menu);
                   }
                   uni_app_request_redraw();
                   return true;
               },
               (void *)(intptr_t)0);
    add_button(root, {SCREEN_W - 24 - 170, 342, 170, 70}, "Нет", COLOR_BUTTON,
               [](void *user, uni_scene::Node, uni_scene::EventCode code,
                  int, int, int) {
                   if (code != uni_scene::EventCode::Clicked) {
                       return true;
                   }
                   const int choice = (int)(intptr_t)user;
                   if (choice == 1) {
                       request_screen(Screen::Menu);
                       uni_app_request_redraw();
                   }
                   return true;
               },
               (void *)(intptr_t)1);
}

void build_stub_screen(uni_scene::Node root)
{
    add_header(root, "Hermes Agent");
    add_label(root, {16, 120, SCREEN_W - 32, 190}, stub_text, COLOR_TEXT, true);
    add_button(root, {20, 360, SCREEN_W - 40, 72}, "Назад", COLOR_BUTTON,
               [](void *, uni_scene::Node, uni_scene::EventCode code,
                  int, int, int) {
                   if (code == uni_scene::EventCode::Clicked) {
                       request_screen(Screen::Menu);
                       uni_app_request_redraw();
                   }
                   return true;
               },
               nullptr);
}

void build_screen()
{
    scene = uni_scene::create_psram_scene();
    if (!scene) {
        return;
    }
    busy_label = 0;
    const uni_scene::Node root = scene->root();
    switch (screen) {
    case Screen::Main: build_main_screen(root); break;
    case Screen::Busy: build_busy_screen(root); break;
    case Screen::Error: build_error_screen(root); break;
    case Screen::Menu: build_menu_screen(root); break;
    case Screen::Qr: build_qr_screen(root); break;
    case Screen::Confirm: build_confirm_screen(root); break;
    case Screen::Stub: build_stub_screen(root); break;
    case Screen::Contactor: build_contactor_screen(root); break;
    }
}

void reset_busy_flags()
{
    s_task_done = false;
    s_task_ok = false;
    s_task_creds_valid = false;
    s_task_phase = 0;
    uni_agent_creds_clear_struct(&s_task_creds);
    s_task_error[0] = '\0';
    s_task_gen = s_task_gen + 1;
}

void fetch_task(void *arg)
{
    FetchTaskArg *task_arg = static_cast<FetchTaskArg *>(arg);
    const uint32_t gen = task_arg ? task_arg->gen : 0;
    delete task_arg;
    if (gen != s_task_gen) {
        vTaskDelete(nullptr);
        return;
    }

    char error[128] = {};
    uni_agent_creds_t result;
    uni_agent_creds_clear_struct(&result);
    bool ok = false;
    bool keepalive_held = false;

    auto fail = [&](const char *text) {
        snprintf(error, sizeof(error), "%s", text ? text : "");
        ok = false;
    };

    if (!uni_wifi_has_credentials()) {
        fail("Нет сохранённых данных Wi-Fi");
    } else if (uni_wifi_is_ble_locked()) {
        fail("Радио занято BLE");
    } else if (uni_wifi_init() != ESP_OK) {
        fail("Ошибка инициализации Wi-Fi");
    }

    if (ok || error[0] == '\0') {
        uni_wifi_keepalive_acquire();
        keepalive_held = true;
        if (!uni_wifi_is_connected()) {
            if (uni_wifi_is_ble_locked()) {
                fail("Радио занято BLE");
            } else if (uni_wifi_get_state() != UNI_WIFI_CONNECTING) {
                const esp_err_t err = uni_wifi_connect_background();
                if (err != ESP_OK) {
                    fail("Не удалось запустить Wi-Fi");
                }
            }
            bool connected = false;
            if (error[0] == '\0') {
                for (int i = 0; i < 100 && !connected; ++i) {
                    if (uni_wifi_is_connected()) {
                        connected = true;
                        break;
                    }
                    const uni_wifi_state_t st = uni_wifi_get_state();
                    if (st == UNI_WIFI_ERROR && !uni_wifi_is_busy()) {
                        break;
                    }
                    vTaskDelay(pdMS_TO_TICKS(150));
                }
            }
            if (error[0] == '\0' && !connected) {
                fail("Не удалось подключиться к Wi-Fi");
            }
        }
    }

    if (error[0] == '\0') {
        if (gen == s_task_gen) {
            s_task_phase = 1;
            uni_app_request_redraw();
        }
        char base[UNI_AGENT_URL_MAX] = {};
        uni_agent_creds_base_url(base, sizeof(base));
        char dl_error[96] = {};
        const esp_err_t err =
            uni_agent_creds_download(base, &result, dl_error, sizeof(dl_error));
        if (err == ESP_OK) {
            ok = true;
        } else {
            fail(dl_error[0] ? dl_error : "Ошибка загрузки данных агента");
        }
    }

    uni_agent_creds_clear_struct(&result);
    if (keepalive_held) {
        uni_wifi_keepalive_release();
    }
    const bool still_active = s_app_active;
    if (!still_active) {
        uni_wifi_stop();
    }
    const bool current = (gen == s_task_gen);
    if (current) {
        if (ok) {
            /* download function saved creds; reload from NVS into task result */
            if (uni_agent_creds_load(&result)) {
                s_task_creds = result;
                s_task_creds_valid = true;
                s_task_ok = true;
            } else {
                s_task_ok = false;
                snprintf(s_task_error, sizeof(s_task_error),
                         "Не удалось сохранить данные агента");
            }
            uni_agent_creds_clear_struct(&result);
        } else {
            s_task_ok = false;
            snprintf(s_task_error, sizeof(s_task_error), "%s",
                     error[0] ? error : "Неизвестная ошибка");
        }
        s_task_done = true;
        uni_app_request_redraw();
    }
    vTaskDelete(nullptr);
}

void start_fetch_task()
{
    reset_busy_flags();
    s_task_running = true;
    FetchTaskArg *arg = new FetchTaskArg();
    if (!arg) {
        s_task_running = false;
        show_error(Screen::Main, "Недостаточно памяти");
        return;
    }
    arg->gen = s_task_gen;
    if (xTaskCreatePinnedToCore(fetch_task, "agent_fetch", 8192, arg, 4, nullptr,
                                1) != pdPASS) {
        delete arg;
        s_task_running = false;
        show_error(Screen::Main, "Не удалось запустить задачу");
        return;
    }
}

void poll_fetch_task()
{
    if (!s_task_done) {
        return;
    }
    s_task_done = false;
    s_task_running = false;
    if (s_task_ok && s_task_creds_valid) {
        creds = s_task_creds;
        s_task_creds_valid = false;
        uni_agent_creds_clear_struct(&s_task_creds);
        wifi_creds_present = uni_wifi_has_credentials();
        screen = Screen::Menu;
        destroy_scene_only();
        build_screen();
    } else {
        uni_agent_creds_clear_struct(&s_task_creds);
        s_task_creds_valid = false;
        show_error(Screen::Main, s_task_error);
        pending_screen_set = false;
        screen = Screen::Error;
        destroy_scene_only();
        build_screen();
    }
    uni_app_request_redraw();
}

void update_busy_screen()
{
    if (screen != Screen::Busy || !scene || !busy_label) {
        return;
    }
    const char *text = (s_task_phase == 0)
                           ? "Подключение к точке доступа..."
                           : "Загрузка cr_agent.bin...";
    set_text_if_changed(busy_label, busy_label_text, sizeof(busy_label_text),
                        text);
}

void apply_pending_screen()
{
    if (!pending_screen_set) {
        return;
    }
    pending_screen_set = false;
    const Screen target = pending_screen;
    const bool menu_parent_target =
        target == Screen::Qr || target == Screen::Confirm ||
        target == Screen::Stub || target == Screen::Contactor;
    if (menu_parent_target && screen == Screen::Menu) {
        /* Remember the menu frame so the back-swipe animation reveals it
         * instead of the launcher. */
        capture_back_underlay();
    } else if (target == Screen::Main || target == Screen::Busy ||
               target == Screen::Menu) {
        free_back_underlay();
    }
    destroy_scene_only();

    if (target == Screen::Qr) {
        free_qr_pixels();
        if (!prepare_qr_image(qr_data, qr_dashboard)) {
            show_error(Screen::Menu, "Не удалось сформировать QR-код");
            pending_screen_set = false;
            screen = Screen::Error;
            destroy_scene_only();
            build_screen();
            return;
        }
    } else {
        free_qr_pixels();
    }

    screen = target;
    build_screen();

    if (screen == Screen::Busy && !s_task_running) {
        start_fetch_task();
        if (pending_screen_set) {
            screen = pending_screen;
            pending_screen_set = false;
            destroy_scene_only();
            build_screen();
        }
    }
    uni_app_request_redraw();
}

}  // namespace

void ui_agent_app_enter(ui_app_ctx_t *ctx)
{
    (void)ctx;
    free_qr_pixels();
    free_back_underlay();
    destroy_scene_only();
    uni_agent_creds_clear_struct(&creds);
    uni_agent_creds_clear_struct(&s_task_creds);
    s_app_active = true;
    s_task_running = false;
    s_task_done = false;
    s_task_creds_valid = false;
    pending_screen_set = false;
    error_text[0] = '\0';
    stub_text[0] = '\0';
    qr_data[0] = '\0';
    qr_dashboard = false;
    error_back_screen = Screen::Main;

    (void)uni_wifi_init();
    wifi_creds_present = uni_wifi_has_credentials();
    const bool has_agent = uni_agent_creds_load(&creds);
    (void)uni_qr_init();

    screen = has_agent ? Screen::Menu : Screen::Main;
    build_screen();
    uni_app_request_redraw();
}

void ui_agent_app_exit(ui_app_ctx_t *ctx)
{
    (void)ctx;
    s_app_active = false;
    s_task_gen = s_task_gen + 1;
    s_task_done = false;
    s_task_creds_valid = false;
    uni_agent_creds_clear_struct(&s_task_creds);
    if (s_task_running) {
        /* Let a running fetch finish in the background; it checks
         * s_app_active and stops Wi-Fi itself. */
        s_task_running = false;
    }
    free_qr_pixels();
    free_back_underlay();
    destroy_scene_only();
    uni_qr_deinit();
    uni_wifi_stop();
}

bool ui_agent_app_tap(ui_app_ctx_t *ctx, uint16_t id, int x, int y)
{
    (void)ctx;
    (void)id;
    (void)x;
    (void)y;
    if (screen == Screen::Qr) {
        request_screen(Screen::Menu);
        apply_pending_screen();
        uni_app_request_redraw();
        return true;
    }
    return false;
}

bool ui_agent_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                        int x, int y, int dx, int dy)
{
    (void)ctx;
    if (screen == Screen::Qr) {
        return false;
    }
    /* Allow right-swipe back even when the gesture starts on a button. */
    if (phase == UI_TOUCH_MOVE && dx > 60 && abs(dx) > abs(dy)) {
        if (screen == Screen::Menu) {
            uni_app_request_launcher();
            return true;
        }
        if (screen == Screen::Contactor || screen == Screen::Stub ||
            screen == Screen::Confirm) {
            request_screen(Screen::Menu);
            apply_pending_screen();
            return true;
        }
        if (screen == Screen::Error) {
            request_screen(error_back_screen);
            apply_pending_screen();
            return true;
        }
    }
    if (!scene) {
        return false;
    }
    uni_scene::TouchPhase p;
    if (phase == UI_TOUCH_DOWN) {
        p = uni_scene::TouchPhase::Down;
    } else if (phase == UI_TOUCH_MOVE) {
        p = uni_scene::TouchPhase::Move;
    } else if (phase == UI_TOUCH_UP) {
        p = uni_scene::TouchPhase::Up;
    } else if (phase == UI_TOUCH_CANCEL) {
        p = uni_scene::TouchPhase::Cancel;
    } else {
        return false;
    }
    const bool handled = scene->dispatch_touch(p, x, y, dx, dy);
    if (pending_screen_set) {
        apply_pending_screen();
    }
    if (scene && scene->consume_redraw()) {
        uni_app_request_redraw();
    }
    return handled;
}

bool ui_agent_app_back_priority(ui_app_ctx_t *ctx)
{
    (void)ctx;
    return screen == Screen::Contactor || screen == Screen::Confirm ||
           screen == Screen::Stub;
}

const uint16_t *ui_agent_app_back_underlay(ui_app_ctx_t *ctx)
{
    (void)ctx;
    return back_underlay;
}

bool ui_agent_app_back(ui_app_ctx_t *ctx)
{
    (void)ctx;
    switch (screen) {
    case Screen::Busy:
        return true;
    case Screen::Qr:
    case Screen::Confirm:
    case Screen::Stub:
    case Screen::Contactor:
        request_screen(Screen::Menu);
        apply_pending_screen();
        return true;
    case Screen::Error:
        request_screen(error_back_screen);
        apply_pending_screen();
        return true;
    case Screen::Main:
    case Screen::Menu:
    default:
        return false;
    }
}

uint32_t ui_agent_app_idle_timeout(ui_app_ctx_t *ctx)
{
    (void)ctx;
    if (screen == Screen::Busy) {
        return 0;
    }
    if (screen == Screen::Qr) {
        return QR_IDLE_MS;
    }
    return MAIN_IDLE_MS;
}

bool ui_agent_app_idle(ui_app_ctx_t *ctx)
{
    (void)ctx;
    if (screen == Screen::Qr) {
        request_screen(Screen::Menu);
        apply_pending_screen();
        return true;
    }
    return false;
}

void ui_agent_app_layout(ui_app_ctx_t *ctx)
{
    if (!scene) {
        build_screen();
    }
    if (!ctx->snapshot) {
        if (pending_screen_set) {
            apply_pending_screen();
        }
        if (screen == Screen::Busy) {
            poll_fetch_task();
            if (screen == Screen::Busy) {
                update_busy_screen();
                uni_app_request_redraw();
            }
        }
        if (scene) {
            scene->update(ctx->now_us);
            if (scene->consume_redraw()) {
                uni_app_request_redraw();
            }
        }
    }

    UiBuilder &ui = *ctx->ui;
    ui.begin();
    ui.screen(COLOR_BG);
    if (scene) {
        scene->emit(ui);
    }
}
