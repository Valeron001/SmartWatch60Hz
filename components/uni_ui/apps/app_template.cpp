/*
 * Template for a new app.
 *
 * 1. Copy this file to app_<name>.cpp.
 * 2. Add it to CMakeLists.txt.
 * 3. Add one entry to apps/ui_apps.cpp:
 *
 *    {"name", "NM", "APP NAME", UI_COLOR_BLUE,
 *     UI_APP_FLAG_TAP_BACK | UI_APP_FLAG_CACHE,
 *     nullptr, nullptr, ui_template_app_layout, nullptr, nullptr},
 */

#include "uni_app.h"

void ui_template_app_layout(ui_app_ctx_t *ctx)
{
    UiBuilder &ui = *ctx->ui;
    const ui_theme_t *t = ctx->theme;

    ui.begin();
    ui.screen(t->bg);

    const char *title = "TEMPLATE";
    const int tw = ui.text_width(title, 5);
    ui.text((ctx->width - tw) / 2, 150, 5, t->fg, title);
    ui.circle(ctx->width / 2, 270, 50, t->blue);
    ui.button(0, (ctx->width - 220) / 2, 380, 220, 56, "TAP TO BACK");
}
