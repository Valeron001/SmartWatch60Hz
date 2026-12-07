#include "uni_app.h"
#include "uni_scene.h"

namespace {

uni_scene::Scene *scene;
uni_scene::Node test_switch;
uni_scene::Node test_bar;
uni_scene::Node switch_state;
uni_scene::Node bar_state;
uni_scene::Node open_button;
uni_scene::Node modal_title;
uni_scene::Node modal_close;
uni_scene::Overlay overlay;
bool built;

bool switch_changed(void *user, uni_scene::Node node, int value)
{
    (void)user;
    (void)node;
    if (!scene) {
        return false;
    }
    scene->set_bar(test_bar, 0, 100, value ? 100 : 20);
    scene->set_text(switch_state, value ? "ON" : "OFF");
    scene->set_text_color(switch_state, value ? UI_COLOR_GREEN : UI_COLOR_DIM);
    scene->set_text(bar_state, value ? "100%" : "20%");
    scene->set_text_color(bar_state, value ? UI_COLOR_BLUE : UI_COLOR_DIM);
    uni_app_request_redraw();
    return true;
}

void build()
{
    if (built) {
        return;
    }
    scene = uni_scene::create_psram_scene();
    if (!scene) {
        return;
    }
    const uni_scene::Node root = scene->root();

    uni_scene::Node title = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(title, {18, 24, 374, 44});
    scene->set_text(title, "WIDGETS TEST");
    scene->set_font(title, &uni_font_cyr24);
    scene->set_text_color(title, UI_COLOR_GREEN);
    scene->set_text_align(title, uni_scene::TextAlign::Center);

    uni_scene::Node switch_label = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(switch_label, {18, 96, 230, 44});
    scene->set_text(switch_label, "SWITCH");
    scene->set_font(switch_label, &uni_font_cyr24);
    scene->set_text_color(switch_label, UI_COLOR_FG);

    test_switch = scene->create(root, uni_scene::Kind::Switch);
    scene->set_rect(test_switch, {292, 100, 100, 36});
    scene->set_switch_colors(test_switch, UI_COLOR_BAR, UI_COLOR_GREEN,
                             UI_COLOR_FG);
    scene->set_on_value(test_switch, switch_changed, nullptr);

    switch_state = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(switch_state, {18, 148, 374, 36});
    scene->set_text(switch_state, "OFF");
    scene->set_font(switch_state, &uni_font_cyr24);
    scene->set_text_color(switch_state, UI_COLOR_DIM);
    scene->set_text_align(switch_state, uni_scene::TextAlign::Center);

    uni_scene::Node bar_label = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(bar_label, {18, 212, 230, 44});
    scene->set_text(bar_label, "BAR");
    scene->set_font(bar_label, &uni_font_cyr24);
    scene->set_text_color(bar_label, UI_COLOR_FG);

    test_bar = scene->create(root, uni_scene::Kind::Bar);
    scene->set_rect(test_bar, {18, 268, 374, 28});
    scene->set_bar(test_bar, 0, 100, 20);
    scene->set_bar_colors(test_bar, UI_COLOR_BAR, UI_COLOR_BLUE);

    bar_state = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(bar_state, {18, 312, 374, 36});
    scene->set_text(bar_state, "20%");
    scene->set_font(bar_state, &uni_font_cyr24);
    scene->set_text_color(bar_state, UI_COLOR_DIM);
    scene->set_text_align(bar_state, uni_scene::TextAlign::Center);

    open_button = scene->create(root, uni_scene::Kind::Button);
    scene->set_rect(open_button, {18, 380, 374, 56});
    const uni_scene::Style open_style = {
        UI_COLOR_BAR, UI_COLOR_FG, UI_COLOR_FG, 12, 2};
    scene->set_style(open_button, open_style);
    scene->set_text(open_button, "OPEN MODAL");
    scene->set_font(open_button, &uni_font_cyr24);
    scene->set_on_event(open_button, [](void *, uni_scene::Node,
                                        uni_scene::EventCode code, int,
                                        int, int) {
        if (code == uni_scene::EventCode::Clicked) {
            overlay.show();
            return true;
        }
        return false;
    }, nullptr);

    overlay.create(*scene, root, {65, 120, 280, 200},
                   ui_color_be(8, 8, 10), UI_COLOR_BAR);
    modal_title = scene->create(overlay.panel_node(), uni_scene::Kind::Label);
    scene->set_rect(modal_title, {20, 20, 240, 44});
    scene->set_text(modal_title, "MODAL");
    scene->set_font(modal_title, &uni_font_cyr24);
    scene->set_text_color(modal_title, UI_COLOR_GREEN);
    scene->set_text_align(modal_title, uni_scene::TextAlign::Center);
    modal_close = scene->create(overlay.panel_node(), uni_scene::Kind::Button);
    scene->set_rect(modal_close, {50, 120, 180, 52});
    const uni_scene::Style close_style = {
        ui_color_be(211, 47, 47), ui_color_be(0, 0, 0),
        ui_color_be(255, 255, 255), 12, 0};
    scene->set_style(modal_close, close_style);
    scene->set_text(modal_close, "\u0417\u0410\u041a\u0420\u042b\u0422\u042c");
    scene->set_font(modal_close, &uni_font_cyr24);
    scene->set_on_event(modal_close, [](void *, uni_scene::Node,
                                         uni_scene::EventCode code, int,
                                         int, int) {
        if (code == uni_scene::EventCode::Clicked) {
            overlay.hide();
            return true;
        }
        return false;
    }, nullptr);

    built = true;
}

}  // namespace

void ui_layout_app_enter(ui_app_ctx_t *ctx)
{
    (void)ctx;
    build();
}

bool ui_layout_app_back(ui_app_ctx_t *ctx)
{
    (void)ctx;
    if (overlay.visible()) {
        overlay.hide();
        return true;
    }
    return false;
}

bool ui_layout_app_back_priority(ui_app_ctx_t *ctx)
{
    (void)ctx;
    return overlay.visible();
}

void ui_layout_app_layout(ui_app_ctx_t *ctx)
{
    UiBuilder &ui = *ctx->ui;
    if (!scene) {
        return;
    }
    if (!ctx->snapshot) {
        scene->update(ctx->now_us);
        if (scene->consume_redraw()) {
            uni_app_request_redraw();
        }
    }
    ui.begin();
    ui.screen(ctx->theme->bg);
    scene->emit(ui);
}

bool ui_layout_app_tap(ui_app_ctx_t *ctx, uint16_t id, int x, int y)
{
    (void)ctx;
    (void)id;
    return scene && scene->dispatch_tap(x, y);
}

bool ui_layout_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                         int x, int y, int dx, int dy)
{
    (void)ctx;
    (void)id;
    if (!scene) {
        return false;
    }
    bool handled = false;
    if (phase == UI_TOUCH_DOWN) {
        handled = scene->dispatch_touch(uni_scene::TouchPhase::Down, x, y, dx, dy);
    } else if (phase == UI_TOUCH_MOVE) {
        handled = scene->dispatch_touch(uni_scene::TouchPhase::Move, x, y, dx, dy);
    } else if (phase == UI_TOUCH_UP) {
        handled = scene->dispatch_touch(uni_scene::TouchPhase::Up, x, y, dx, dy);
    } else if (phase == UI_TOUCH_CANCEL) {
        handled = scene->dispatch_touch(uni_scene::TouchPhase::Cancel, x, y, dx, dy);
    }
    if (scene->consume_redraw()) {
        uni_app_request_redraw();
    }
    return handled;
}
