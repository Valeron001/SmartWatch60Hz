#include "uni_app.h"

#include <math.h>
#include <stdio.h>
#include <time.h>
#include "esp_timer.h"

enum {
    PONG_DAY = 300,
    PONG_MONTH,
    PONG_YEAR,
};

#define PONG_WHEEL_W 176
#define PONG_WHEEL_H 88
#define PONG_BOX_W 136
#define PONG_BOX_H PONG_WHEEL_H
#define PONG_FIELD_W (PONG_WHEEL_W + 20)
#define PONG_FIELD_H (PONG_WHEEL_H + 12)

typedef struct {
    ui_wheel_t wheel;
    ui_wheel_field_t field;
    uint32_t tag;
} pong_wheel_t;

static pong_wheel_t day_wheel;
static pong_wheel_t month_wheel;
static pong_wheel_t year_wheel;

static const char *pong_blank_items[] = {""};

static void pong_wheel_init(pong_wheel_t *w, const char *const *items, int count,
                            int selected)
{
    w->wheel.items = items;
    w->wheel.count = count;
    w->wheel.selected = selected;
    w->wheel.offset = (float)selected;
    w->tag++;
}

void ui_pong_app_enter(ui_app_ctx_t *ctx)
{
    (void)ctx;
    pong_wheel_init(&day_wheel, pong_blank_items, 1, 0);
    pong_wheel_init(&month_wheel, pong_blank_items, 1, 0);
    pong_wheel_init(&year_wheel, pong_blank_items, 1, 0);
}

static void pong_wheel_field(pong_wheel_t *w, uint16_t id, int x, int y,
                             float spacing, float scale, uint16_t tag)
{
    w->field.x = x;
    w->field.y = y;
    w->field.w = PONG_FIELD_W;
    w->field.h = PONG_FIELD_H;
    w->field.wheel_w = PONG_WHEEL_W;
    w->field.wheel_h = PONG_WHEEL_H;
    w->field.scale = scale;
    w->field.spacing = spacing;
    w->field.box_w = PONG_BOX_W;
    w->field.box_h = PONG_BOX_H;
    w->field.box_dy = 0;
    w->field.label = NULL;
    w->field.wheel = &w->wheel;
    (void)id;
    (void)tag;
}

void ui_pong_app_layout(ui_app_ctx_t *ctx)
{
    UiBuilder &ui = *ctx->ui;
    const ui_theme_t *t = ctx->theme;
    const int gap = 12;
    const int field_x = (ctx->width - PONG_WHEEL_W) / 2;
    const int group_h = PONG_FIELD_H * 3 + gap * 2;
    int y = (ctx->height - group_h) / 2;

    pong_wheel_field(&day_wheel, PONG_DAY, field_x, y, 0.507f, 1.69f, day_wheel.tag);
    pong_wheel_field(&month_wheel, PONG_MONTH, field_x, y + PONG_FIELD_H + gap,
                     0.468f, 1.69f, month_wheel.tag);
    pong_wheel_field(&year_wheel, PONG_YEAR, field_x, y + (PONG_FIELD_H + gap) * 2,
                     0.6552f, 1.30f, year_wheel.tag);

    ui.begin();
    ui.screen(t->bg);

    ui.wheel_field(PONG_DAY, &day_wheel.field, day_wheel.tag);

    ui.wheel_field(PONG_MONTH, &month_wheel.field, month_wheel.tag);

    ui.wheel_field(PONG_YEAR, &year_wheel.field, year_wheel.tag);
}

