/*
 * Hidden first-boot provisioning screen for PAY_TICKET.
 *
 * Shown only when the pay_ticket NVS blob does not exist yet.  Once any valid
 * blob is stored the screen is never reachable again, so the end user cannot
 * change amounts or disable the subscription from the watch.
 */

#include "uni_app.h"
#include "uni_font.h"
#include "brookesia_fonts.h"
#include "pay_ticket.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

constexpr int SW = 410;
constexpr int SH = 502;

constexpr uint16_t ID_ZERO = 10;
constexpr uint16_t ID_CLEAR = 11;
constexpr uint16_t ID_BACKSPACE = 12;

constexpr uint16_t ID_PAID_FULL = 20;
constexpr uint16_t ID_INSTALLMENT = 21;
constexpr uint16_t ID_POSTPONE = 22;
constexpr uint16_t ID_CONFIRM_PAID = 23;
constexpr uint16_t ID_BACK = 24;
constexpr uint16_t ID_FIELD_FULL = 25;
constexpr uint16_t ID_FIELD_FIRST = 26;
constexpr uint16_t ID_FIELD_COUNT = 27;
constexpr uint16_t ID_OK = 28;
constexpr uint16_t ID_SAVE = 29;

const uint16_t COL_WHITE = ui_color_be(255, 255, 255);
const uint16_t COL_GREEN = ui_color_be(0x87, 0xF2, 0x70);
const uint16_t COL_GREEN_PRESSED = ui_color_be(0x6A, 0xD1, 0x56);
const uint16_t COL_ORANGE = ui_color_be(0xE8, 0x8A, 0x30);
const uint16_t COL_ORANGE_PRESSED = ui_color_be(0xC4, 0x70, 0x20);
const uint16_t COL_RED = ui_color_be(0xFF, 0x55, 0x55);
const uint16_t COL_BAR = ui_color_be(14, 16, 20);
const uint16_t COL_BAR_PRESSED = ui_color_be(30, 34, 42);
const uint16_t COL_ROW_SELECTED = ui_color_be(0, 45, 100);
const uint16_t COL_ROW_PRESSED = ui_color_be(24, 30, 40);
const uint16_t COL_KEY = ui_color_be(0x44, 0x44, 0x44);
const uint16_t COL_KEY_PRESSED = ui_color_be(0x6A, 0x6A, 0x6A);
const uint16_t COL_BLACK = ui_color_be(0, 0, 0);
const uint16_t COL_DIM = ui_color_be(0x56, 0x5C, 0x66);

enum class Page {
    Mode,
    ConfirmPaid,
    Form,
};

enum Field {
    FieldFull = 0,
    FieldFirst,
    FieldCount,
};

Page s_page = Page::Mode;
int s_field = FieldFull;
uint32_t s_full = 0;
uint32_t s_first = 0;
uint8_t s_count = 10;
char s_edit[8] = {0};
int s_edit_len = 0;
char s_status[64] = {0};
uint16_t s_pressed = 0;
bool s_finished = false;

char s_value_full[16] = {0};
char s_value_first[16] = {0};
char s_value_count[8] = {0};
char s_monthly[48] = {0};

void request_redraw(void)
{
    uni_app_request_redraw();
}

void set_status(const char *text)
{
    snprintf(s_status, sizeof(s_status), "%s", text ? text : "");
}

void edit_reset(void)
{
    s_edit_len = 0;
    s_edit[0] = '\0';
}

void init_form(void)
{
    pay_ticket_get_defaults(&s_full, &s_first, &s_count);
    s_field = FieldFull;
    edit_reset();
    s_status[0] = '\0';
}

void finish(void)
{
    s_finished = true;
    request_redraw();
}

void select_field(int field)
{
    s_field = field;
    edit_reset();
    s_status[0] = '\0';
    request_redraw();
}

void add_digit(char digit)
{
    if (s_edit_len >= 7) {
        return;
    }
    s_status[0] = '\0';
    s_edit[s_edit_len++] = digit;
    s_edit[s_edit_len] = '\0';
}

bool apply_edit(void)
{
    if (s_edit_len == 0) {
        return true;
    }
    char *end = nullptr;
    const unsigned long value = strtoul(s_edit, &end, 10);
    if (end == s_edit || value > 1000000UL) {
        set_status("Слишком большое число");
        return false;
    }

    if (s_field == FieldFull) {
        s_full = (uint32_t)value;
    } else if (s_field == FieldFirst) {
        s_first = (uint32_t)value;
    } else {
        if (value < 2 || value > 16) {
            set_status("Периодов: 2..16");
            return false;
        }
        s_count = (uint8_t)value;
    }

    edit_reset();
    s_status[0] = '\0';
    return true;
}

void save_subscription(void)
{
    if (!apply_edit()) {
        return;
    }
    if (s_full == 0 || s_full <= s_first) {
        set_status("Сумма должна быть больше взноса");
        return;
    }
    if (s_count < 2 || s_count > 16) {
        set_status("Периодов: 2..16");
        return;
    }
    if (!pay_ticket_provision_subscription(s_full, s_first, s_count)) {
        set_status("Не удалось сохранить");
        return;
    }
    finish();
}

void confirm_paid(void)
{
    if (!pay_ticket_provision_paid()) {
        set_status("Не удалось сохранить");
        return;
    }
    finish();
}

void draw_centered(UiBuilder *ui, const uni_font_t *font, int y,
                   uint16_t color, const char *text)
{
    const int tw = ui->font_width(font, text);
    ui->font(font, (SW - tw) / 2, y, color, text);
}

void draw_button(UiBuilder *ui, uint16_t id, int x, int y, int w, int h,
                 uint16_t fill, uint16_t fill_pressed, uint16_t text_color,
                 const char *label)
{
    const uint16_t bg = (s_pressed == id) ? fill_pressed : fill;
    ui->rrect(x, y, w, h, 10, bg);
    const int tw = ui->font_width(&uni_font_cyr24, label);
    const int ty = y + (h - uni_font_cyr24.line_height) / 2;
    ui->font(&uni_font_cyr24, x + (w - tw) / 2, ty, text_color, label);
    ui->hit(id, x, y, w, h);
}

void draw_field_row(UiBuilder *ui, uint16_t id, int y, const char *label,
                    const char *value, bool selected)
{
    uint16_t fill = COL_BAR;
    if (selected) {
        fill = COL_ROW_SELECTED;
    } else if (s_pressed == id) {
        fill = COL_ROW_PRESSED;
    }
    ui->rrect(16, y, 378, 42, 8, fill);
    const int label_y = y + (42 - uni_font_cyr24.line_height) / 2;
    ui->font(&uni_font_cyr24, 28, label_y, COL_WHITE, label);
    const int vw = ui->font_width(&uni_font_cyr24, value);
    ui->font(&uni_font_cyr24, 16 + 378 - 12 - vw, label_y,
             selected ? COL_GREEN : COL_WHITE, value);
    ui->hit(id, 16, y, 378, 42);
}

void draw_keypad(UiBuilder *ui)
{
    static const char *const labels[12] = {
        "1", "2", "3",
        "4", "5", "6",
        "7", "8", "9",
        "C", "0", "<",
    };
    static const uint16_t ids[12] = {
        1, 2, 3,
        4, 5, 6,
        7, 8, 9,
        ID_CLEAR, ID_ZERO, ID_BACKSPACE,
    };

    for (int row = 0; row < 4; row++) {
        for (int col = 0; col < 3; col++) {
            const int i = row * 3 + col;
            const int x = 45 + col * 106 + 2;
            const int y = 294 + row * 45 + 2;
            const int w = 102;
            const int h = 41;
            const uint16_t fill =
                (s_pressed == ids[i]) ? COL_KEY_PRESSED : COL_KEY;
            ui->rrect(x, y, w, h, 5, fill);
            const int tw = ui->font_width(&uni_font_montserrat_24, labels[i]);
            const int ty = y + (h - uni_font_montserrat_24.line_height) / 2;
            ui->font(&uni_font_montserrat_24, x + (w - tw) / 2, ty,
                     COL_WHITE, labels[i]);
            ui->hit(ids[i], x, y, w, h);
        }
    }
}

void draw_mode(UiBuilder *ui)
{
    draw_centered(ui, &uni_font_cyr36, 26, COL_GREEN, "PAY TICKET");
    draw_centered(ui, &uni_font_cyr24, 84, COL_WHITE, "Первичная настройка");

    draw_button(ui, ID_PAID_FULL, 30, 140, 350, 64, COL_ORANGE,
                COL_ORANGE_PRESSED, COL_BLACK, "Оплачено полностью");
    draw_button(ui, ID_INSTALLMENT, 30, 224, 350, 64, COL_GREEN,
                COL_GREEN_PRESSED, COL_BLACK, "Рассрочка");
    draw_button(ui, ID_POSTPONE, 30, 308, 350, 64, COL_BAR,
                COL_BAR_PRESSED, COL_WHITE, "Отложить");

    draw_centered(ui, &uni_font_cyr24, 396, COL_DIM,
                  "Отложить - до перезагрузки");
}

void draw_confirm_paid(UiBuilder *ui)
{
    draw_centered(ui, &uni_font_cyr36, 24, COL_GREEN, "Оплачено полностью");
    draw_centered(ui, &uni_font_cyr24, 104, COL_WHITE, "Устройство будет");
    draw_centered(ui, &uni_font_cyr24, 136, COL_WHITE,
                  "разблокировано навсегда.");
    draw_centered(ui, &uni_font_cyr24, 178, COL_RED, "Продолжить?");
    if (s_status[0]) {
        draw_centered(ui, &uni_font_cyr24, 204, COL_RED, s_status);
    }

    draw_button(ui, ID_CONFIRM_PAID, 45, 244, 320, 54, COL_GREEN,
                COL_GREEN_PRESSED, COL_BLACK, "Да, оплачено");
    draw_button(ui, ID_BACK, 45, 312, 320, 48, COL_BAR, COL_BAR_PRESSED,
                COL_WHITE, "Назад");
}

void draw_form(UiBuilder *ui)
{
    draw_centered(ui, &uni_font_cyr36, 2, COL_GREEN, "Рассрочка");
    draw_button(ui, ID_BACK, 302, 6, 100, 32, COL_BAR, COL_BAR_PRESSED,
                COL_WHITE, "Назад");

    if (s_field == FieldFull && s_edit_len > 0) {
        snprintf(s_value_full, sizeof(s_value_full), "%s", s_edit);
    } else {
        snprintf(s_value_full, sizeof(s_value_full), "%lu",
                 (unsigned long)s_full);
    }
    if (s_field == FieldFirst && s_edit_len > 0) {
        snprintf(s_value_first, sizeof(s_value_first), "%s", s_edit);
    } else {
        snprintf(s_value_first, sizeof(s_value_first), "%lu",
                 (unsigned long)s_first);
    }
    if (s_field == FieldCount && s_edit_len > 0) {
        snprintf(s_value_count, sizeof(s_value_count), "%s", s_edit);
    } else {
        snprintf(s_value_count, sizeof(s_value_count), "%u",
                 (unsigned)s_count);
    }

    draw_field_row(ui, ID_FIELD_FULL, 50, "Общая сумма", s_value_full,
                   s_field == FieldFull);
    draw_field_row(ui, ID_FIELD_FIRST, 96, "Первый взнос", s_value_first,
                   s_field == FieldFirst);
    draw_field_row(ui, ID_FIELD_COUNT, 142, "Периодов (30 дн.)", s_value_count,
                   s_field == FieldCount);

    if (s_count >= 2 && s_full > s_first) {
        const uint32_t monthly = (s_full - s_first) / (s_count - 1);
        snprintf(s_monthly, sizeof(s_monthly), "Взнос/мес: %lu",
                 (unsigned long)monthly);
    } else {
        snprintf(s_monthly, sizeof(s_monthly), "Взнос/мес: -");
    }
    draw_centered(ui, &uni_font_cyr24, 188, COL_WHITE, s_monthly);

    if (s_status[0]) {
        draw_centered(ui, &uni_font_cyr24, 212, COL_RED, s_status);
    }

    draw_button(ui, ID_OK, 16, 238, 180, 38, COL_BAR, COL_BAR_PRESSED,
                COL_WHITE, "OK");
    draw_button(ui, ID_SAVE, 208, 238, 186, 38, COL_GREEN,
                COL_GREEN_PRESSED, COL_BLACK, "Сохранить");
    draw_keypad(ui);
}

void dispatch(uint16_t id)
{
    if (s_finished) {
        return;
    }

    if (s_page == Page::Mode) {
        if (id == ID_PAID_FULL) {
            s_status[0] = '\0';
            s_page = Page::ConfirmPaid;
        } else if (id == ID_INSTALLMENT) {
            init_form();
            s_page = Page::Form;
        } else if (id == ID_POSTPONE) {
            finish();
            return;
        }
    } else if (s_page == Page::ConfirmPaid) {
        if (id == ID_CONFIRM_PAID) {
            confirm_paid();
            return;
        }
        if (id == ID_BACK) {
            s_status[0] = '\0';
            s_page = Page::Mode;
        }
    } else if (s_page == Page::Form) {
        if (id == ID_BACK) {
            s_status[0] = '\0';
            s_page = Page::Mode;
        } else if (id == ID_FIELD_FULL) {
            if (apply_edit()) {
                select_field(FieldFull);
            }
        } else if (id == ID_FIELD_FIRST) {
            if (apply_edit()) {
                select_field(FieldFirst);
            }
        } else if (id == ID_FIELD_COUNT) {
            if (apply_edit()) {
                select_field(FieldCount);
            }
        } else if (id == ID_CLEAR) {
            edit_reset();
            request_redraw();
        } else if (id == ID_BACKSPACE) {
            if (s_edit_len > 0) {
                s_edit[--s_edit_len] = '\0';
            }
            request_redraw();
        } else if (id == ID_ZERO) {
            add_digit('0');
            request_redraw();
        } else if (id == ID_OK) {
            if (apply_edit()) {
                s_field = (s_field + 1) % 3;
                edit_reset();
            }
            request_redraw();
        } else if (id == ID_SAVE) {
            save_subscription();
        } else if (id >= 1 && id <= 9) {
            add_digit((char)('0' + id));
            request_redraw();
        }
        uni_app_request_damage(0, 0, SW - 1, SH - 1);
    }
}

} // namespace

/* ============================================================
 *  Uni UI entry points
 * ============================================================ */
void ui_payticket_setup_begin(void)
{
    pay_ticket_get_defaults(&s_full, &s_first, &s_count);
    s_page = Page::Mode;
    s_field = FieldFull;
    edit_reset();
    s_status[0] = '\0';
    s_pressed = 0;
    s_finished = false;
    request_redraw();
}

void ui_payticket_setup_press(uint16_t id)
{
    if (s_finished || id == 0) {
        return;
    }
    s_pressed = id;
    request_redraw();
}

void ui_payticket_setup_release(uint16_t id)
{
    const uint16_t pressed = s_pressed;
    s_pressed = 0;
    request_redraw();
    if (pressed != 0 && pressed == id) {
        dispatch(pressed);
    }
}

void ui_payticket_setup_layout(ui_app_ctx_t *ctx)
{
    UiBuilder &ui = *ctx->ui;
    ui.begin();
    ui.screen(ui_color_be(0, 0, 0));

    if (s_page == Page::Mode) {
        draw_mode(&ui);
    } else if (s_page == Page::ConfirmPaid) {
        draw_confirm_paid(&ui);
    } else {
        draw_form(&ui);
    }
}

bool ui_payticket_setup_tick(void)
{
    if (s_finished) {
        s_finished = false;
        return true;
    }
    return false;
}
