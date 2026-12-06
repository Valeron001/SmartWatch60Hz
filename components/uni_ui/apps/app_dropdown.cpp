#include "uni_app.h"
#include "uni_scene.h"

#include <stdint.h>

namespace {

uni_scene::Scene scene;
uni_scene::Node field;
uni_scene::Node list;
uni_scene::Node rows[12];
uni_scene::Node status;
bool scene_built;
bool list_open;
int selected_row = -1;

const char *const cities[] = {
    "Москва", "Калининград", "Самара", "Екатеринбург", "Омск", "Красноярск",
    "Иркутск", "Якутск", "Владивосток", "Магадан", "Минск", "Алматы",
};

void set_row_colors()
{
    for (int i = 0; i < 12; i++) {
        scene.set_color(rows[i], i == selected_row ? UI_COLOR_ORANGE : UI_COLOR_BAR);
    }
}

bool field_tap(void *user, uni_scene::Node node, int x, int y)
{
    (void)user;
    (void)node;
    (void)x;
    (void)y;
    list_open = !list_open;
    scene.set_visible(list, list_open);
    scene.set_text(status, list_open ? "LIST OPEN" : "LIST CLOSED");
    uni_app_request_redraw();
    return true;
}

bool row_tap(void *user, uni_scene::Node node, int x, int y)
{
    (void)node;
    (void)x;
    (void)y;
    const int index = (int)(intptr_t)user;
    selected_row = index;
    scene.set_text(field, cities[index]);
    scene.set_text(status, cities[index]);
    scene.set_visible(list, false);
    list_open = false;
    set_row_colors();
    uni_app_request_redraw();
    return true;
}

void scene_build()
{
    if (scene_built) {
        return;
    }
    const uni_scene::Node root = scene.root();

    uni_scene::Node title = scene.create(root, uni_scene::Kind::Label);
    scene.set_rect(title, {20, 24, 370, 44});
    scene.set_text(title, "SCENE DROPDOWN");
    scene.set_font(title, &uni_font_cyr36);
    scene.set_text_color(title, UI_COLOR_GREEN);
    scene.set_text_align(title, uni_scene::TextAlign::Center);

    field = scene.create(root, uni_scene::Kind::Button);
    scene.set_rect(field, {18, 100, 374, 56});
    scene.set_radius(field, 10);
    scene.set_color(field, UI_COLOR_BG);
    scene.set_border(field, 2, UI_COLOR_FG);
    scene.set_text_color(field, UI_COLOR_FG);
    scene.set_text(field, "SELECT CITY");
    scene.set_font(field, &uni_font_cyr24);
    scene.set_on_tap(field, field_tap, nullptr);

    list = scene.create(root, uni_scene::Kind::ScrollView);
    scene.set_rect(list, {18, 160, 374, 300});
    scene.set_color(list, UI_COLOR_BG);
    scene.set_layout(list, uni_scene::Layout::Column);
    scene.set_padding(list, 4, 4, 4, 4);
    scene.set_gap(list, 4);
    scene.set_hit_enabled(list, true);
    scene.set_visible(list, false);

    for (int i = 0; i < 12; i++) {
        rows[i] = scene.create(list, uni_scene::Kind::Button);
        scene.set_rect(rows[i], {0, 0, 362, 44});
        scene.set_radius(rows[i], 6);
        scene.set_color(rows[i], UI_COLOR_BAR);
        scene.set_text_color(rows[i], UI_COLOR_FG);
        scene.set_text(rows[i], cities[i]);
        scene.set_font(rows[i], &uni_font_cyr24);
        scene.set_on_tap(rows[i], row_tap, (void *)(intptr_t)i);
    }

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
    scene.update(ctx->now_us);
    if (scene.consume_redraw()) {
        uni_app_request_redraw();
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
    }
    if (scene.consume_redraw()) {
        uni_app_request_redraw();
    }
    return handled;
}
