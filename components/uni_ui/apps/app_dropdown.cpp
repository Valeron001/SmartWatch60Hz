#include "uni_app.h"
#include "uni_scene.h"

#include <stdint.h>

namespace {

uni_scene::Scene scene;
uni_scene::Node title;
uni_scene::Node status;
uni_scene::Dropdown dropdown;
bool scene_built;

const char *const cities[] = {
    "Москва", "Калининград", "Самара", "Екатеринбург", "Омск", "Красноярск",
    "Иркутск", "Якутск", "Владивосток", "Магадан", "Минск", "Алматы",
};

void changed(void *user, int index)
{
    (void)user;
    if (index >= 0 && index < 12) {
        scene.set_text(status, cities[index]);
        uni_app_request_redraw();
    }
}

void scene_build()
{
    if (scene_built) {
        return;
    }
    const uni_scene::Node root = scene.root();

    title = scene.create(root, uni_scene::Kind::Label);
    scene.set_rect(title, {20, 24, 370, 44});
    scene.set_text(title, "SCENE DROPDOWN");
    scene.set_font(title, &uni_font_cyr36);
    scene.set_text_color(title, UI_COLOR_GREEN);
    scene.set_text_align(title, uni_scene::TextAlign::Center);

    dropdown.create(scene, root, {18, 100, 374, 56}, {18, 160, 374, 300},
                    cities, 12, 0, 44);
    dropdown.set_field_colors(UI_COLOR_BG, UI_COLOR_FG, UI_COLOR_FG);
    dropdown.set_row_colors(UI_COLOR_BAR, UI_COLOR_ORANGE);
    dropdown.set_on_change(changed, nullptr);
    dropdown.close();

    status = scene.create(root, uni_scene::Kind::Label);
    scene.set_rect(status, {20, 470, 370, 24});
    scene.set_text(status, "READY");
    scene.set_font(status, &uni_font_cyr24);
    scene.set_text_color(status, UI_COLOR_FG);
    scene.set_text_align(status, uni_scene::TextAlign::Center);

    scene_built = true;
}

}  // namespace

void ui_dropdown_app_enter(ui_app_ctx_t *ctx)
{
    (void)ctx;
    scene_build();
}

void ui_dropdown_app_layout(ui_app_ctx_t *ctx)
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

bool ui_dropdown_app_tap(ui_app_ctx_t *ctx, uint16_t id, int x, int y)
{
    (void)ctx;
    (void)id;
    return scene.dispatch_tap(x, y);
}

bool ui_dropdown_app_back(ui_app_ctx_t *ctx)
{
    (void)ctx;
    if (dropdown.is_open()) {
        dropdown.close();
        return true;
    }
    return false;
}

bool ui_dropdown_app_back_priority(ui_app_ctx_t *ctx)
{
    (void)ctx;
    return dropdown.is_open();
}

bool ui_dropdown_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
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
