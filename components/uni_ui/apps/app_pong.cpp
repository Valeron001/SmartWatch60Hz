#include "uni_app.h"
#include "uni_scene.h"

#include <stdio.h>

#include "esp_heap_caps.h"

namespace {

constexpr int SCREEN_W = 410;
constexpr int SCREEN_H = 502;
constexpr int PAGE_COUNT = 4;

uni_scene::Scene *scene;
uint16_t *back_underlay;
int page = 1;
int pending_page = -1;

const uint16_t page_colors[PAGE_COUNT] = {
    UI_COLOR_GREEN,
    UI_COLOR_BLUE,
    UI_COLOR_ORANGE,
    UI_COLOR_PINK,
};

const char *const page_titles[PAGE_COUNT] = {
    "PONG PAGE 1",
    "PONG PAGE 2",
    "PONG PAGE 3",
    "PONG PAGE 4",
};

void destroy_scene(void)
{
    if (scene) {
        uni_scene::destroy_psram_scene(scene);
        scene = nullptr;
    }
}

void free_underlay(void)
{
    if (back_underlay) {
        heap_caps_free(back_underlay);
        back_underlay = nullptr;
    }
}

void request_page(int next)
{
    if (next < 1) {
        next = 1;
    }
    if (next > PAGE_COUNT) {
        next = PAGE_COUNT;
    }
    pending_page = next;
}

void build_page(uni_scene::Scene *s, int value)
{
    if (!s || value < 1 || value > PAGE_COUNT) {
        return;
    }
    const uni_scene::Node root = s->root();
    const uint16_t color = page_colors[value - 1];

    uni_scene::Node title = s->create(root, uni_scene::Kind::Label);
    s->set_rect(title, {18, 36, 374, 46});
    s->set_text(title, page_titles[value - 1]);
    s->set_font(title, &uni_font_cyr36);
    s->set_text_color(title, color);
    s->set_text_align(title, uni_scene::TextAlign::Center);

    char number[8];
    snprintf(number, sizeof(number), "%d", value);
    uni_scene::Node index = s->create(root, uni_scene::Kind::Label);
    s->set_rect(index, {18, 140, 374, 120});
    s->set_text(index, number);
    s->set_font(index, &uni_font_cyr36);
    s->set_text_color(index, UI_COLOR_FG);
    s->set_text_align(index, uni_scene::TextAlign::Center);

    uni_scene::Node hint = s->create(root, uni_scene::Kind::Label);
    s->set_rect(hint, {18, 286, 374, 34});
    s->set_text(hint, "SWIPE RIGHT TO GO BACK");
    s->set_font(hint, &uni_font_cyr24);
    s->set_text_color(hint, UI_COLOR_DIM);
    s->set_text_align(hint, uni_scene::TextAlign::Center);

    uni_scene::Node button = s->create(root, uni_scene::Kind::Button);
    s->set_rect(button, {80, 402, 250, 64});
    const uni_scene::Style style = {color, UI_COLOR_BG, UI_COLOR_BG, 12, 0};
    s->set_style(button, style);
    s->set_text(button, value == PAGE_COUNT ? "RESTART" : "NEXT");
    s->set_font(button, &uni_font_cyr24);
    s->set_on_event(button, [](void *, uni_scene::Node,
                               uni_scene::EventCode code, int, int, int) {
        if (code != uni_scene::EventCode::Pressed) {
            return false;
        }
        request_page(page == PAGE_COUNT ? 1 : page + 1);
        return true;
    }, nullptr);
}

void set_page(int next)
{
    pending_page = -1;
    page = next;
    destroy_scene();
    scene = uni_scene::create_psram_scene();
    if (scene) {
        build_page(scene, page);
    }
}

bool capture_current(void)
{
    if (!scene) {
        return false;
    }
    if (!back_underlay) {
        back_underlay = (uint16_t *)heap_caps_malloc(
            (size_t)SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    }
    if (!back_underlay) {
        return false;
    }
    return uni_ui_snapshot_scene(scene, back_underlay, SCREEN_W);
}

void prepare_underlay_for_page(int value)
{
    free_underlay();
    if (value <= 1) {
        return;
    }
    uni_scene::Scene *target = uni_scene::create_psram_scene();
    if (!target) {
        return;
    }
    build_page(target, value - 1);
    if (!back_underlay) {
        back_underlay = (uint16_t *)heap_caps_malloc(
            (size_t)SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    }
    if (back_underlay) {
        uni_ui_snapshot_scene(target, back_underlay, SCREEN_W);
    }
    uni_scene::destroy_psram_scene(target);
}

void apply_pending_page(void)
{
    if (pending_page < 1 || pending_page == page) {
        return;
    }
    const int next = pending_page;
    pending_page = -1;
    if (next == page + 1) {
        capture_current();
    }
    set_page(next);
    if (page <= 1) {
        free_underlay();
    }
    uni_app_request_redraw();
}

}  // namespace

void ui_pong_app_enter(ui_app_ctx_t *ctx)
{
    (void)ctx;
    free_underlay();
    pending_page = -1;
    set_page(1);
}

void ui_pong_app_exit(ui_app_ctx_t *ctx)
{
    (void)ctx;
    free_underlay();
    destroy_scene();
}

void ui_pong_app_layout(ui_app_ctx_t *ctx)
{
    if (!scene) {
        set_page(page);
    }
    if (!scene) {
        return;
    }
    UiBuilder &ui = *ctx->ui;
    const ui_theme_t *t = ctx->theme;
    if (!ctx->snapshot) {
        scene->update(ctx->now_us);
        if (scene->consume_redraw()) {
            uni_app_request_redraw();
        }
    }
    ui.begin();
    ui.screen(t->bg);
    scene->emit(ui);
}

bool ui_pong_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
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
    if (pending_page >= 1) {
        apply_pending_page();
    }
    if (scene && scene->consume_redraw()) {
        uni_app_request_redraw();
    }
    if (!handled && phase == UI_TOUCH_DOWN) {
        return true;
    }
    return handled;
}

bool ui_pong_app_tap(ui_app_ctx_t *ctx, uint16_t id, int x, int y)
{
    (void)ctx;
    (void)id;
    (void)x;
    (void)y;
    return false;
}

bool ui_pong_app_back(ui_app_ctx_t *ctx)
{
    (void)ctx;
    if (page <= 1) {
        return false;
    }
    const int next = page - 1;
    set_page(next);
    prepare_underlay_for_page(next);
    uni_app_request_redraw();
    return true;
}

bool ui_pong_app_back_priority(ui_app_ctx_t *ctx)
{
    (void)ctx;
    return page > 1;
}

const uint16_t *ui_pong_app_back_underlay(ui_app_ctx_t *ctx)
{
    (void)ctx;
    return page > 1 ? back_underlay : nullptr;
}
