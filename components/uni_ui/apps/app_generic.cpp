#include "uni_app.h"

void ui_generic_app_layout(ui_app_ctx_t *ctx)
{
    UiBuilder &ui = *ctx->ui;
    const ui_theme_t *t = ctx->theme;
    const char *title = ctx->app ? ctx->app->title : "APP";
    const uint16_t color = ctx->app ? ctx->app->color : t->cyan;

    ui.begin();
    ui.screen(t->bg);

    const int tw = ui.text_width(title, 5);
    ui.text((ctx->width - tw) / 2, 150, 5, t->fg, title);
    ui.circle(ctx->width / 2, 270, 50, color);
    ui.button(0, (ctx->width - 220) / 2, 380, 220, 56, "TAP TO BACK");
}
