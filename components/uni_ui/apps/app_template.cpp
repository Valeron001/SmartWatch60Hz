/*
 * Template for a new app.
 *
 * 1. Copy this file to app_<name>.cpp.
 * 2. Add it to CMakeLists.txt.
 * 3. Add one entry to apps/ui_apps.cpp:
 *
 *    {"name", "NM", "APP NAME", UI_COLOR_BLUE, UI_APP_FLAG_TAP_BACK,
 *     ui_template_app_enter, ui_template_app_exit, ui_template_app_layout,
 *     nullptr, nullptr, nullptr, ui_template_app_touch,
 *     ui_template_app_back, ui_template_app_back_priority},
 *
 * Back behaviour:
 * - on_back is called on tap-back/back-swipe;
 * - back_priority lets a back-swipe start on controls while a modal is open;
 * - UI_TOUCH_CANCEL must clear Scene capture without Clicked events.
 */

#include "uni_app.h"
#include "uni_scene.h"

namespace {

uni_scene::Scene *scene;
uni_scene::Overlay overlay;

void template_build(void)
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
    scene->set_rect(title, {18, 24, 374, 44});
    scene->set_text(title, "APP TEMPLATE");
    scene->set_font(title, &uni_font_cyr36);
    scene->set_text_color(title, UI_COLOR_GREEN);
    scene->set_text_align(title, uni_scene::TextAlign::Center);

    uni_scene::Node open = scene->create(root, uni_scene::Kind::Button);
    scene->set_rect(open, {18, 100, 374, 64});
    scene->set_text(open, "OPEN MODAL");
    scene->set_font(open, &uni_font_cyr24);
    scene->set_on_event(open, [](void *, uni_scene::Node,
                                  uni_scene::EventCode code, int, int, int) {
        if (code == uni_scene::EventCode::Pressed) {
            overlay.show();
            return true;
        }
        return false;
    }, nullptr);

    overlay.create(*scene, root, {65, 140, 280, 200},
                   UI_COLOR_BG, UI_COLOR_BAR);
    uni_scene::Node close = scene->create(overlay.panel_node(),
                                          uni_scene::Kind::Button);
    scene->set_rect(close, {50, 100, 180, 56});
    scene->set_text(close, "CLOSE");
    scene->set_font(close, &uni_font_cyr24);
    scene->set_on_event(close, [](void *, uni_scene::Node,
                                   uni_scene::EventCode code, int, int, int) {
        if (code == uni_scene::EventCode::Pressed) {
            overlay.hide();
            return true;
        }
        return false;
    }, nullptr);
    overlay.hide();
}

bool template_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                    int x, int y, int dx, int dy)
{
    (void)ctx;
    (void)id;
    if (!scene) {
        return false;
    }

    uni_scene::TouchPhase scene_phase;
    if (phase == UI_TOUCH_DOWN) {
        scene_phase = uni_scene::TouchPhase::Down;
    } else if (phase == UI_TOUCH_MOVE) {
        scene_phase = uni_scene::TouchPhase::Move;
    } else if (phase == UI_TOUCH_UP) {
        scene_phase = uni_scene::TouchPhase::Up;
    } else if (phase == UI_TOUCH_CANCEL) {
        scene_phase = uni_scene::TouchPhase::Cancel;
    } else {
        return false;
    }

    const bool handled = scene->dispatch_touch(scene_phase, x, y, dx, dy);
    if (scene->consume_redraw()) {
        uni_app_request_redraw();
    }
    return handled;
}

}  // namespace

void ui_template_app_enter(ui_app_ctx_t *ctx)
{
    (void)ctx;
    template_build();
}

void ui_template_app_exit(ui_app_ctx_t *ctx)
{
    (void)ctx;
    if (scene) {
        uni_scene::destroy_psram_scene(scene);
        scene = nullptr;
    }
}

void ui_template_app_layout(ui_app_ctx_t *ctx)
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

bool ui_template_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                           int x, int y, int dx, int dy)
{
    return template_touch(ctx, phase, id, x, y, dx, dy);
}

bool ui_template_app_back(ui_app_ctx_t *ctx)
{
    (void)ctx;
    if (overlay.visible()) {
        overlay.hide();
        return true;
    }
    return false;
}

bool ui_template_app_back_priority(ui_app_ctx_t *ctx)
{
    (void)ctx;
    return overlay.visible();
}
