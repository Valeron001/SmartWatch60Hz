#include "uni_app.h"
#include "uni_scene.h"

namespace {

constexpr int IMAGE_W = 64;
constexpr int IMAGE_H = 64;

uni_scene::Scene *scene;
uint16_t pixels[IMAGE_W * IMAGE_H];
bool built;

void build()
{
    if (built) {
        return;
    }
    for (int y = 0; y < IMAGE_H; y++) {
        for (int x = 0; x < IMAGE_W; x++) {
            const int r = x * 4;
            const int g = y * 4;
            const int b = 255 - (x + y) * 2;
            pixels[y * IMAGE_W + x] =
                (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
        }
    }

    scene = uni_scene::create_psram_scene();
    if (!scene) {
        return;
    }
    const uni_scene::Node root = scene->root();

    uni_scene::Node title = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(title, {18, 24, 374, 44});
    scene->set_text(title, "IMAGE TEST");
    scene->set_font(title, &uni_font_cyr24);
    scene->set_text_color(title, UI_COLOR_GREEN);
    scene->set_text_align(title, uni_scene::TextAlign::Center);

    uni_scene::Node image = scene->create(root, uni_scene::Kind::Image);
    scene->set_rect(image, {(410 - IMAGE_W) / 2, 120, IMAGE_W, IMAGE_H});
    scene->set_image(image, (const uint8_t *)pixels, IMAGE_W * 2, 0);

    uni_scene::Node label = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(label, {18, 220, 374, 44});
    scene->set_text(label, "64x64 RGB565");
    scene->set_font(label, &uni_font_cyr24);
    scene->set_text_color(label, UI_COLOR_FG);
    scene->set_text_align(label, uni_scene::TextAlign::Center);

    built = true;
}

}  // namespace

void ui_image_app_enter(ui_app_ctx_t *ctx)
{
    (void)ctx;
    build();
}

void ui_image_app_layout(ui_app_ctx_t *ctx)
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
