#include "uni_app.h"
#include "uni_scene.h"

#include <stdio.h>

namespace {

uni_scene::Scene scene;
bool scene_built;

void scene_build()
{
    if (scene_built) {
        return;
    }
    const uni_scene::Node root = scene.root();
    uni_scene::Node scroll_view = scene.create(root, uni_scene::Kind::ScrollView);
    scene.set_rect(scroll_view, {0, 0, 410, 502});
    scene.set_color(scroll_view, UI_COLOR_BG);
    scene.set_layout(scroll_view, uni_scene::Layout::Column);
    scene.set_padding(scroll_view, 8, 8, 8, 8);
    scene.set_gap(scroll_view, 8);
    scene.set_hit_enabled(scroll_view, true);

    for (int i = 0; i < 24; i++) {
        uni_scene::Node row = scene.create(scroll_view, uni_scene::Kind::Panel);
        scene.set_rect(row, {0, 0, 394, 48});
        scene.set_radius(row, 8);
        scene.set_color(row, UI_COLOR_BAR);

        uni_scene::Node label = scene.create(row, uni_scene::Kind::Label);
        scene.set_rect(label, {14, 0, 366, 48});
        char text[24];
        snprintf(text, sizeof(text), "SCROLL ROW %02d", i + 1);
        scene.set_text(label, text);
        scene.set_font(label, &uni_font_cyr24);
        scene.set_text_color(label, UI_COLOR_FG);
    }

    scene_built = true;
}

}  // namespace

void ui_pong_app_enter(ui_app_ctx_t *ctx)
{
    (void)ctx;
    scene_build();
}

void ui_pong_app_layout(ui_app_ctx_t *ctx)
{
    UiBuilder &ui = *ctx->ui;
    const ui_theme_t *t = ctx->theme;

    scene_build();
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

bool ui_pong_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                       int x, int y, int dx, int dy)
{
    (void)ctx;
    (void)id;
    if (phase == UI_TOUCH_DOWN) {
        scene.dispatch_touch(uni_scene::TouchPhase::Down, x, y, dx, dy);
    } else if (phase == UI_TOUCH_MOVE) {
        scene.dispatch_touch(uni_scene::TouchPhase::Move, x, y, dx, dy);
    } else if (phase == UI_TOUCH_UP) {
        scene.dispatch_touch(uni_scene::TouchPhase::Up, x, y, dx, dy);
    } else if (phase == UI_TOUCH_CANCEL) {
        scene.dispatch_touch(uni_scene::TouchPhase::Cancel, x, y, dx, dy);
    }
    if (scene.consume_redraw()) {
        uni_app_request_redraw();
    }
    return true;
}

bool ui_pong_app_tap(ui_app_ctx_t *ctx, uint16_t id, int x, int y)
{
    (void)ctx;
    (void)id;
    (void)x;
    (void)y;
    return false;
}
