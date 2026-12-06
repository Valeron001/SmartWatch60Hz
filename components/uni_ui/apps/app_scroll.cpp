#include "uni_app.h"

#include <stdio.h>

#define SCROLL_ROWS 24
#define SCROLL_ROW_H 56
#define SCROLL_CONTENT_H (SCROLL_ROWS * SCROLL_ROW_H + 16)

static char row_text[SCROLL_ROWS][16];

void ui_scroll_app_layout(ui_app_ctx_t *ctx)
{
    UiBuilder &ui = *ctx->ui;
    const ui_theme_t *t = ctx->theme;
    const int scroll = (int)(ctx->scroll_y + 0.5f);

    ui.begin();
    ui.screen(t->bg);

    for (int i = 0; i < SCROLL_ROWS; i++) {
        const int y = i * SCROLL_ROW_H - scroll;
        const int x = 16;
        const int w = ctx->width - 44;
        const int h = SCROLL_ROW_H - 8;
        const uint16_t col = UI_APPS[i % UI_APP_COUNT].color;

        ui.rect(x, y + 4, w, h, t->bar);
        ui.rect(x, y + 4, 5, h, col);
        snprintf(row_text[i], sizeof(row_text[i]), "ROW %02d", i + 1);
        ui.text(x + 18, y + 12, 3, t->fg, row_text[i]);
        ui.text(x + 18, y + 36, 2, t->dim, "SWIPE / FLING");
    }

    const float range = (float)SCROLL_CONTENT_H - (float)ctx->height;
    if (range <= 0) {
        return;
    }

    const int max = (int)range;
    const int track_x = ctx->width - 10;
    const int track_h = ctx->height - 4;
    const int thumb_h = track_h * ctx->height / SCROLL_CONTENT_H;
    const int thumb_y = (track_h - thumb_h) * (int)(ctx->scroll_y * 100.0f) / (max * 100);

    ui.rect(track_x, 0, 4, track_h, t->dim);
    ui.rect(track_x, thumb_y, 4, thumb_h < 12 ? 12 : thumb_h, t->cyan);
}

float ui_scroll_app_max(ui_app_ctx_t *ctx)
{
    const float range = (float)SCROLL_CONTENT_H - (float)ctx->height;
    return range > 0 ? range : 0;
}
