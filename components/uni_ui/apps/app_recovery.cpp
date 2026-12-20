#include "uni_app.h"
#include "uni_recovery.h"
#include "uni_scene.h"

#include <stdio.h>
#include <string.h>

namespace {

constexpr int SCREEN_W = 410;
constexpr int SCREEN_H = 502;

uni_scene::Scene *scene;
uni_scene::Overlay overlay;
uni_scene::Node status_lbl;
char shown_status[64];

void set_status(const char *text, uint16_t color)
{
    if (strcmp(shown_status, text) != 0) {
        snprintf(shown_status, sizeof(shown_status), "%s", text);
        scene->set_text(status_lbl, shown_status);
    }
    scene->set_text_color(status_lbl, color);
}

void build(void)
{
    if (scene) {
        return;
    }
    scene = uni_scene::create_psram_scene();
    if (!scene) {
        return;
    }
    const uni_scene::Node root = scene->root();

    uni_scene::Node title = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(title, {18, 30, 374, 50});
    scene->set_text(title, "RECOVERY");
    scene->set_font(title, &uni_font_cyr36);
    scene->set_text_color(title, UI_COLOR_PINK);
    scene->set_text_align(title, uni_scene::TextAlign::Center);

    uni_scene::Node subtitle = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(subtitle, {18, 100, 374, 38});
    scene->set_text(subtitle, "АВАРИЙНЫЙ РЕЖИМ");
    scene->set_font(subtitle, &uni_font_cyr24);
    scene->set_text_color(subtitle, UI_COLOR_DIM);
    scene->set_text_align(subtitle, uni_scene::TextAlign::Center);

    uni_scene::Node line1 = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(line1, {18, 170, 374, 38});
    scene->set_text(line1, "ПЕРЕЗАГРУЗКА");
    scene->set_font(line1, &uni_font_cyr24);
    scene->set_text_color(line1, UI_COLOR_FG);
    scene->set_text_align(line1, uni_scene::TextAlign::Center);

    uni_scene::Node line2 = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(line2, {18, 216, 374, 38});
    scene->set_text(line2, "В РЕЖИМ RECOVERY");
    scene->set_font(line2, &uni_font_cyr24);
    scene->set_text_color(line2, UI_COLOR_FG);
    scene->set_text_align(line2, uni_scene::TextAlign::Center);

    uni_scene::Node reboot_btn = scene->create(root, uni_scene::Kind::Button);
    scene->set_rect(reboot_btn, {18, 300, 374, 64});
    const uni_scene::Style btn_style = {ui_color_be(183, 28, 28),
                                        ui_color_be(183, 28, 28),
                                        ui_color_be(255, 255, 255), 12, 0};
    scene->set_style(reboot_btn, btn_style);
    scene->set_font(reboot_btn, &uni_font_cyr24);
    scene->set_text(reboot_btn, "ПЕРЕЗАГРУЗИТЬ");
    scene->set_on_event(reboot_btn, [](void *, uni_scene::Node,
                                       uni_scene::EventCode code, int, int,
                                       int) {
        if (code != uni_scene::EventCode::Pressed) {
            return false;
        }
        if (!uni_recovery_available()) {
            set_status("НЕТ RECOVERY", UI_COLOR_PINK);
        } else {
            overlay.show();
        }
        return true;
    }, nullptr);

    status_lbl = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(status_lbl, {18, 388, 374, 38});
    scene->set_font(status_lbl, &uni_font_cyr24);
    scene->set_text_color(status_lbl, UI_COLOR_ORANGE);
    scene->set_text_align(status_lbl, uni_scene::TextAlign::Center);
    scene->set_text(status_lbl, "WI-FI НАСТРОЕН");

    uni_scene::Node foot = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(foot, {18, 450, 374, 38});
    scene->set_font(foot, &uni_font_cyr24);
    scene->set_text_color(foot, UI_COLOR_DIM);
    scene->set_text_align(foot, uni_scene::TextAlign::Center);
    scene->set_text(foot, "RECOVERY OTA");

    overlay.create(*scene, root, {50, 140, 310, 220}, UI_COLOR_BG,
                   UI_COLOR_BAR);
    uni_scene::Node q = scene->create(overlay.panel_node(),
                                      uni_scene::Kind::Label);
    scene->set_rect(q, {15, 22, 280, 38});
    scene->set_text(q, "ПОДТВЕРДИТЕ");
    scene->set_font(q, &uni_font_cyr24);
    scene->set_text_color(q, UI_COLOR_ORANGE);
    scene->set_text_align(q, uni_scene::TextAlign::Center);

    uni_scene::Node q2 = scene->create(overlay.panel_node(),
                                       uni_scene::Kind::Label);
    scene->set_rect(q2, {15, 58, 280, 38});
    scene->set_text(q2, "ВОЙТИ В RECOVERY?");
    scene->set_font(q2, &uni_font_cyr24);
    scene->set_text_color(q2, UI_COLOR_FG);
    scene->set_text_align(q2, uni_scene::TextAlign::Center);

    uni_scene::Node yes = scene->create(overlay.panel_node(),
                                        uni_scene::Kind::Button);
    scene->set_rect(yes, {15, 108, 280, 52});
    scene->set_style(yes, uni_scene::Style{ui_color_be(183, 28, 28),
                                           ui_color_be(183, 28, 28),
                                           ui_color_be(255, 255, 255), 12, 0});
    scene->set_font(yes, &uni_font_cyr24);
    scene->set_text(yes, "ПЕРЕЗАГРУЗИТЬ");
    scene->set_on_event(yes, [](void *, uni_scene::Node,
                                uni_scene::EventCode code, int, int, int) {
        if (code != uni_scene::EventCode::Pressed) {
            return false;
        }
        overlay.hide();
        const esp_err_t err = uni_recovery_reboot();
        if (err != ESP_OK) {
            set_status("ОШИБКА", UI_COLOR_PINK);
        }
        return true;
    }, nullptr);

    uni_scene::Node no = scene->create(overlay.panel_node(),
                                       uni_scene::Kind::Button);
    scene->set_rect(no, {15, 166, 280, 44});
    scene->set_font(no, &uni_font_cyr24);
    scene->set_text(no, "ОТМЕНА");
    scene->set_on_event(no, [](void *, uni_scene::Node,
                               uni_scene::EventCode code, int, int, int) {
        if (code == uni_scene::EventCode::Pressed) {
            overlay.hide();
            return true;
        }
        return false;
    }, nullptr);
    overlay.hide();
    shown_status[0] = '\0';
}

}  // namespace

void ui_recovery_app_enter(ui_app_ctx_t *ctx)
{
    (void)ctx;
    build();
}

void ui_recovery_app_exit(ui_app_ctx_t *ctx)
{
    (void)ctx;
    overlay.hide();
    if (scene) {
        uni_scene::destroy_psram_scene(scene);
        scene = nullptr;
    }
    shown_status[0] = '\0';
}

void ui_recovery_app_layout(ui_app_ctx_t *ctx)
{
    if (!scene) {
        return;
    }
    if (!ctx->snapshot) {
        scene->update(ctx->now_us);
        if (scene->consume_redraw()) {
            uni_app_request_redraw();
        }
    }
    UiBuilder &ui = *ctx->ui;
    ui.begin();
    ui.screen(ctx->theme->bg);
    scene->emit(ui);
}

bool ui_recovery_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                           int x, int y, int dx, int dy)
{
    (void)ctx;
    (void)id;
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
    if (scene && scene->consume_redraw()) {
        uni_app_request_redraw();
    }
    return handled;
}

bool ui_recovery_app_back(ui_app_ctx_t *ctx)
{
    (void)ctx;
    if (overlay.visible()) {
        overlay.hide();
        return true;
    }
    return false;
}

bool ui_recovery_app_back_priority(ui_app_ctx_t *ctx)
{
    (void)ctx;
    return overlay.visible();
}
