#include "uni_app.h"
#include "uni_scene.h"

#include <stdio.h>

namespace {

uni_scene::Scene scene;
uni_scene::Node wheel_node;
uni_scene::Node status_label;
bool scene_built;
int last_selected = -1;

char hour_text[24][4];
const char *hour_items[24];

void scene_build()
{
    if (scene_built) {
        return;
    }
    for (int i = 0; i < 24; i++) {
        snprintf(hour_text[i], sizeof(hour_text[i]), "%02d", i);
        hour_items[i] = hour_text[i];
    }

    const uni_scene::Node root = scene.root();
    uni_scene::Node title = scene.create(root, uni_scene::Kind::Label);
    scene.set_rect(title, {20, 24, 370, 44});
    scene.set_text(title, "SCENE WHEEL");
    scene.set_font(title, &uni_font_cyr36);
    scene.set_text_color(title, UI_COLOR_GREEN);
    scene.set_text_align(title, uni_scene::TextAlign::Center);

    wheel_node = scene.create(root, uni_scene::Kind::Wheel);
    scene.set_rect(wheel_node, {55, 100, 300, 300});
    scene.set_wheel(wheel_node, hour_items, 24, 0);
    scene.set_wheel_box(wheel_node, 220, 64, UI_COLOR_BLUE, &uni_font_cyr36);
    scene.set_wheel_step(wheel_node, 36);
    scene.set_wheel_gap(wheel_node, 72);

    status_label = scene.create(root, uni_scene::Kind::Label);
    scene.set_rect(status_label, {20, 430, 370, 44});
    scene.set_text(status_label, "HOUR: 00");
    scene.set_font(status_label, &uni_font_cyr24);
    scene.set_text_color(status_label, UI_COLOR_FG);
    scene.set_text_align(status_label, uni_scene::TextAlign::Center);

    scene_built = true;
}

}  // namespace

void ui_wheel_app_enter(ui_app_ctx_t *ctx)
{
    (void)ctx;
    scene_build();
}

void ui_wheel_app_layout(ui_app_ctx_t *ctx)
{
    UiBuilder &ui = *ctx->ui;
    const ui_theme_t *t = ctx->theme;

    scene_build();
    const int selected = scene.wheel_selected(wheel_node);
    if (selected != last_selected) {
        last_selected = selected;
        char text[24];
        snprintf(text, sizeof(text), "HOUR: %02d", selected);
        scene.set_text(status_label, text);
    }
    if (!ctx->snapshot) {
        scene.update(ctx->now_us);
        if (scene.consume_redraw()) {
            uni_app_request_redraw();
        }
    }
    ui.begin();
    ui.screen(t->bg);
    scene.emit(ui);
}

bool ui_wheel_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                        int x, int y, int dx, int dy)
{
    (void)ctx;
    (void)id;
    bool handled = false;
    if (phase == UI_TOUCH_DOWN) {
        handled = scene.dispatch_touch(uni_scene::TouchPhase::Down, x, y, dx, dy);
    } else if (phase == UI_TOUCH_MOVE) {
        handled = scene.dispatch_touch(uni_scene::TouchPhase::Move, x, y, dx, dy);
    } else if (phase == UI_TOUCH_UP) {
        handled = scene.dispatch_touch(uni_scene::TouchPhase::Up, x, y, dx, dy);
    } else if (phase == UI_TOUCH_CANCEL) {
        handled = scene.dispatch_touch(uni_scene::TouchPhase::Cancel, x, y, dx, dy);
    }
    if (scene.consume_redraw()) {
        uni_app_request_redraw();
    }
    return handled;
}
