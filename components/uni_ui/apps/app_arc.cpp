#include "uni_app.h"
#include "uni_scene.h"

namespace {

uni_scene::Scene *scene;
uni_scene::Node arc_node;
uni_scene::Node arc_label;
uni_scene::Node toggle;
bool built;

bool switch_changed(void *user, uni_scene::Node node, int value)
{
    (void)user;
    (void)node;
    if (!scene) {
        return false;
    }
    const int percent = value ? 100 : 30;
    scene->set_arc(arc_node, 0, 100, percent, 14);
    scene->set_text(arc_label, value ? "100%" : "30%");
    scene->set_text_color(arc_label, UI_COLOR_GREEN);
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
    scene->set_text(title, "ARC TEST");
    scene->set_font(title, &uni_font_cyr24);
    scene->set_text_color(title, UI_COLOR_GREEN);
    scene->set_text_align(title, uni_scene::TextAlign::Center);

    arc_node = scene->create(root, uni_scene::Kind::Arc);
    scene->set_rect(arc_node, {105, 96, 200, 200});
    scene->set_arc(arc_node, 0, 100, 30, 14);
    scene->set_arc_colors(arc_node, UI_COLOR_BAR, UI_COLOR_BLUE);

    arc_label = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(arc_label, {105, 196, 200, 44});
    scene->set_text(arc_label, "30%");
    scene->set_font(arc_label, &uni_font_cyr36);
    scene->set_text_color(arc_label, UI_COLOR_GREEN);
    scene->set_text_align(arc_label, uni_scene::TextAlign::Center);

    uni_scene::Node toggle_label = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(toggle_label, {18, 340, 220, 44});
    scene->set_text(toggle_label, "SET 100%");
    scene->set_font(toggle_label, &uni_font_cyr24);
    scene->set_text_color(toggle_label, UI_COLOR_FG);

    toggle = scene->create(root, uni_scene::Kind::Switch);
    scene->set_rect(toggle, {292, 344, 100, 36});
    scene->set_switch_colors(toggle, UI_COLOR_BAR, UI_COLOR_GREEN,
                             UI_COLOR_FG);
    scene->set_on_value(toggle, switch_changed, nullptr);

    built = true;
}

}  // namespace

void ui_arc_app_enter(ui_app_ctx_t *ctx)
{
    (void)ctx;
    build();
}

void ui_arc_app_layout(ui_app_ctx_t *ctx)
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

bool ui_arc_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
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
