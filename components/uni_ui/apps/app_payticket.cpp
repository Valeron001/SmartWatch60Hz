/*
 * Payment lock screen (PAY_TICKET).
 *
 * Visual/behavioural port of components/pay_ticket from the Brookesia
 * firmware.  Rendering is done with the Uni UI immediate-mode canvas, but the
 * layout, texts, colours, grace period, lockout and idle sleep behaviour match
 * the original module.
 */

#include "uni_app.h"
#include "uni_font.h"
#include "uni_ui.h"
#include "brookesia_fonts.h"
#include "pay_ticket.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "driver/gpio.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {

constexpr int PT_W = 410;
constexpr int PT_H = 502;

constexpr int PT_MSG_Y = 10;
constexpr int PT_MSG_LINE = 25;
constexpr int PT_CODE_LINE = 44;
constexpr int PT_INPUT_Y = 186;
constexpr int PT_STATUS_Y = 226;

constexpr int PT_CONTINUE_X = 45;
constexpr int PT_CONTINUE_Y = 262;
constexpr int PT_CONTINUE_W = 320;
constexpr int PT_CONTINUE_H = 40;

constexpr int PT_PAD_X = 45;
constexpr int PT_PAD_Y = 312;
constexpr int PT_PAD_W = 320;
constexpr int PT_PAD_H = 180;
constexpr int PT_KEY_COLS = 3;
constexpr int PT_KEY_ROWS = 4;
constexpr int PT_KEY_W = PT_PAD_W / PT_KEY_COLS;
constexpr int PT_KEY_H = PT_PAD_H / PT_KEY_ROWS;

constexpr uint32_t PT_IDLE_TIMEOUT_MS = 45000;
constexpr uint32_t PT_LIGHT_SLEEP_TIMEOUT_MS = 60000;

constexpr uint16_t PT_ID_ZERO = 10;
constexpr uint16_t PT_ID_CLEAR = 11;
constexpr uint16_t PT_ID_BACK = 12;
constexpr uint16_t PT_ID_CONTINUE = 20;

const uint16_t PT_COL_WHITE = ui_color_be(255, 255, 255);
const uint16_t PT_COL_GREEN = ui_color_be(0x87, 0xF2, 0x70);
const uint16_t PT_COL_RED = ui_color_be(0xDC, 0x35, 0x45);
const uint16_t PT_COL_ERROR = ui_color_be(0xFF, 0x55, 0x55);
const uint16_t PT_COL_KEY = ui_color_be(0x44, 0x44, 0x44);
const uint16_t PT_COL_KEY_PRESSED = ui_color_be(0x6A, 0x6A, 0x6A);
const uint16_t PT_COL_CONTINUE_PRESSED = ui_color_be(0x6A, 0xD1, 0x56);
const uint16_t PT_COL_BLACK = ui_color_be(0, 0, 0);

bool s_grace = false;
char s_input[8] = {0};
int s_input_len = 0;
char s_status[80] = {0};
uint16_t s_status_color = PT_COL_WHITE;
uint16_t s_pressed = 0;
uint32_t s_unlock_at_ms = 0;
bool s_finished = false;
bool s_sleeping = false;
uint32_t s_last_activity_ms = 0;

uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void request_redraw(void)
{
    uni_app_request_redraw();
}

void set_status(const char *text, uint16_t color)
{
    snprintf(s_status, sizeof(s_status), "%s", text ? text : "");
    s_status_color = color;
}

struct pt_piece_t {
    const uni_font_t *font;
    const char *text;
    uint16_t color;
    int dy;

    pt_piece_t(const uni_font_t *font_, const char *text_, uint16_t color_,
               int dy_ = 0)
        : font(font_), text(text_), color(color_), dy(dy_)
    {
    }
};

void draw_centered_line(UiBuilder *ui, int baseline,
                        const pt_piece_t *pieces, int count)
{
    int widths[8] = {0};
    int total = 0;
    if (count > 8) {
        count = 8;
    }
    for (int i = 0; i < count; i++) {
        widths[i] = ui->font_width(pieces[i].font, pieces[i].text);
        total += widths[i];
    }
    int x = (PT_W - total) / 2;
    for (int i = 0; i < count; i++) {
        ui->font(pieces[i].font, x,
                 baseline - pieces[i].font->ascent + pieces[i].dy,
                 pieces[i].color, pieces[i].text);
        x += widths[i];
    }
}

void draw_message(UiBuilder *ui)
{
    pay_ticket_info_t info = {};
    pay_ticket_get_info(&info);

    uint8_t display_period = (uint8_t)(info.period_index + 2);
    if (display_period > info.period_count) {
        display_period = info.period_count;
    }

    static char period[12];
    static char amount[48];
    static char code[8];
    snprintf(period, sizeof(period), "%u/%u", display_period, info.period_count);
    snprintf(amount, sizeof(amount), "%s", info.amount ? info.amount : "0");
    snprintf(code, sizeof(code), "%04u", info.code4);

    const pt_piece_t line1[] = {
        {&uni_font_cyr24, "Период ", PT_COL_WHITE},
        {&uni_font_cyr24, period, PT_COL_GREEN},
    };
    const pt_piece_t line2[] = {
        {&uni_font_cyr24, "Взнос ", PT_COL_WHITE},
        {&uni_font_cyr24, amount, PT_COL_GREEN},
        {&uni_font_cyr24, " руб.", PT_COL_WHITE},
    };
    const pt_piece_t line3[] = {
        {&uni_font_cyr24, "на карту по телефону", PT_COL_WHITE},
    };
    const pt_piece_t line4[] = {
        {&uni_font_cyr24, info.phone ? info.phone : "", PT_COL_GREEN},
        {&uni_font_cyr24, " ", PT_COL_WHITE},
        {&uni_font_montserrat_40, code, PT_COL_RED,
         uni_font_montserrat_40.size / 2},
    };
    const pt_piece_t line5[] = {
        {&uni_font_cyr24, info.email ? info.email : "", PT_COL_GREEN},
    };
    const pt_piece_t line6[] = {
        {&uni_font_cyr24, "Введите 6-значный код.", PT_COL_WHITE},
    };

    int baseline = PT_MSG_Y + uni_font_cyr24.ascent;
    draw_centered_line(ui, baseline, line1, 2);
    baseline += PT_MSG_LINE;
    draw_centered_line(ui, baseline, line2, 3);
    baseline += PT_MSG_LINE;
    draw_centered_line(ui, baseline, line3, 1);
    baseline += PT_MSG_LINE;
    draw_centered_line(ui, baseline, line4, 3);
    baseline += PT_CODE_LINE;
    draw_centered_line(ui, baseline, line5, 1);
    baseline += PT_MSG_LINE;
    draw_centered_line(ui, baseline, line6, 1);
}

void draw_input(UiBuilder *ui)
{
    const char *text = (s_input_len > 0) ? s_input : "______";
    const int tw = ui->font_width(&uni_font_montserrat_40, text);
    ui->font(&uni_font_montserrat_40, (PT_W - tw) / 2, PT_INPUT_Y,
             PT_COL_WHITE, text);
}

void draw_status(UiBuilder *ui)
{
    if (s_status[0] == '\0') {
        return;
    }
    const int tw = ui->font_width(&uni_font_cyr24, s_status);
    ui->font(&uni_font_cyr24, (PT_W - tw) / 2, PT_STATUS_Y,
             s_status_color, s_status);
}

void draw_continue(UiBuilder *ui)
{
    const uint16_t fill = (s_pressed == PT_ID_CONTINUE)
                              ? PT_COL_CONTINUE_PRESSED
                              : PT_COL_GREEN;
    ui->rrect(PT_CONTINUE_X, PT_CONTINUE_Y, PT_CONTINUE_W, PT_CONTINUE_H,
              10, fill);
    const char *label = "Продолжить";
    const int tw = ui->font_width(&uni_font_cyr24, label);
    const int ty = PT_CONTINUE_Y +
                   (PT_CONTINUE_H - uni_font_cyr24.line_height) / 2;
    ui->font(&uni_font_cyr24, PT_CONTINUE_X + (PT_CONTINUE_W - tw) / 2, ty,
             PT_COL_BLACK, label);
    ui->hit(PT_ID_CONTINUE, PT_CONTINUE_X, PT_CONTINUE_Y,
            PT_CONTINUE_W, PT_CONTINUE_H);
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
        PT_ID_CLEAR, PT_ID_ZERO, PT_ID_BACK,
    };

    for (int row = 0; row < PT_KEY_ROWS; row++) {
        for (int col = 0; col < PT_KEY_COLS; col++) {
            const int i = row * PT_KEY_COLS + col;
            const int x = PT_PAD_X + col * PT_KEY_W + 2;
            const int y = PT_PAD_Y + row * PT_KEY_H + 2;
            const int w = PT_KEY_W - 4;
            const int h = PT_KEY_H - 4;

            const uint16_t fill = (s_pressed == ids[i])
                                      ? PT_COL_KEY_PRESSED
                                      : PT_COL_KEY;
            ui->rrect(x, y, w, h, 5, fill);
            const int tw = ui->font_width(&uni_font_montserrat_24, labels[i]);
            const int ty = y +
                           (h - uni_font_montserrat_24.line_height) / 2;
            ui->font(&uni_font_montserrat_24, x + (w - tw) / 2, ty,
                     PT_COL_WHITE, labels[i]);
            ui->hit(ids[i], x, y, w, h);
        }
    }
}

void finish_lock_screen(uint32_t delay_ms)
{
    s_finished = true;
    s_unlock_at_ms = now_ms() + delay_ms;
    uni_app_request_damage(0, 0, PT_W - 1, PT_H - 1);
    request_redraw();
}

void clear_input(void)
{
    s_input_len = 0;
    s_input[0] = '\0';
}

void add_digit(char digit)
{
    if (s_input_len >= 6) {
        return;
    }
    s_input[s_input_len++] = digit;
    s_input[s_input_len] = '\0';
}

void handle_continue(void)
{
    if (s_input_len == 0) {
        if (s_grace) {
            finish_lock_screen(0);
        } else {
            set_status("Введите 6-значный код", PT_COL_ERROR);
        }
        return;
    }

    if (s_input_len != 6) {
        set_status("Введите 6 цифр", PT_COL_ERROR);
        return;
    }

    const uint32_t entered = (uint32_t)strtoul(s_input, nullptr, 10);
    const pay_ticket_code_result_t result = pay_ticket_try_code(entered);
    if (result == PAY_TICKET_CODE_SUPER) {
        set_status("Полная разблокировка. Продолжаем работу...", PT_COL_GREEN);
        finish_lock_screen(500);
    } else if (result == PAY_TICKET_CODE_OK) {
        set_status("Код принят. Продолжаем работу...", PT_COL_GREEN);
        finish_lock_screen(500);
    } else {
        uint32_t remaining = 0;
        if (pay_ticket_lockout_remaining(&remaining)) {
            static char buf[80];
            snprintf(buf, sizeof(buf), "Неверно. Подождите %lu мин %lu сек",
                     (unsigned long)(remaining / 60),
                     (unsigned long)(remaining % 60));
            set_status(buf, PT_COL_ERROR);
        } else {
            static char buf[80];
            snprintf(buf, sizeof(buf), "Неверный код (осталось %u)",
                     (unsigned)pay_ticket_attempts_left());
            set_status(buf, PT_COL_ERROR);
        }
        clear_input();
    }
}

void enter_light_sleep_and_shutdown(void)
{
    if (s_sleeping) {
        return;
    }
    s_sleeping = true;

    uni_ui_display_on(false);

    gpio_config_t io_conf = {};
    io_conf.pin_bit_mask = (1ULL << GPIO_NUM_0) | (1ULL << GPIO_NUM_10);
    io_conf.mode = GPIO_MODE_INPUT;
    io_conf.pull_up_en = GPIO_PULLUP_ENABLE;
    io_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io_conf.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&io_conf);

    int wait_ms = 0;
    while ((gpio_get_level(GPIO_NUM_0) == 0 ||
            gpio_get_level(GPIO_NUM_10) != 0) &&
           wait_ms < 5000) {
        vTaskDelay(pdMS_TO_TICKS(10));
        wait_ms += 10;
    }

    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    gpio_wakeup_enable(GPIO_NUM_10, GPIO_INTR_HIGH_LEVEL);
    gpio_wakeup_enable(GPIO_NUM_0, GPIO_INTR_LOW_LEVEL);
    gpio_wakeup_enable(GPIO_NUM_38, GPIO_INTR_LOW_LEVEL);
    esp_sleep_enable_gpio_wakeup();
    esp_sleep_enable_timer_wakeup((uint64_t)PT_LIGHT_SLEEP_TIMEOUT_MS * 1000ULL);

    esp_light_sleep_start();

    const esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    const bool boot_pressed = gpio_get_level(GPIO_NUM_0) == 0;

    gpio_wakeup_disable(GPIO_NUM_10);
    gpio_wakeup_disable(GPIO_NUM_0);
    gpio_wakeup_disable(GPIO_NUM_38);

    if (cause == ESP_SLEEP_WAKEUP_TIMER || boot_pressed) {
        uni_ui_shutdown();
        return;
    }

    s_sleeping = false;
    s_last_activity_ms = now_ms();
    uni_ui_display_on(true);
    request_redraw();
}

} // namespace

/* ============================================================
 *  Uni UI entry points
 * ============================================================ */
void ui_payticket_tap(uint16_t id);

void ui_payticket_begin(bool in_grace_period)
{
    s_grace = in_grace_period;
    s_input_len = 0;
    s_input[0] = '\0';
    s_status[0] = '\0';
    s_status_color = PT_COL_WHITE;
    s_pressed = 0;
    s_unlock_at_ms = 0;
    s_finished = false;
    s_last_activity_ms = now_ms();
    request_redraw();
}

void ui_payticket_kick(void)
{
    s_last_activity_ms = now_ms();
}

void ui_payticket_press(uint16_t id)
{
    if (s_finished || id == 0) {
        return;
    }
    s_pressed = id;
    request_redraw();
}

void ui_payticket_release(uint16_t id)
{
    const uint16_t pressed = s_pressed;
    s_pressed = 0;
    request_redraw();
    if (pressed != 0 && pressed == id) {
        ui_payticket_tap(pressed);
    }
}

void ui_payticket_layout(ui_app_ctx_t *ctx)
{
    UiBuilder &ui = *ctx->ui;
    ui.begin();
    ui.screen(PT_COL_BLACK);
    draw_message(&ui);
    draw_input(&ui);
    draw_status(&ui);
    draw_keypad(&ui);
    draw_continue(&ui);
}

void ui_payticket_tap(uint16_t id)
{
    if (id == 0 || s_finished) {
        return;
    }

    s_last_activity_ms = now_ms();

    uint32_t remaining = 0;
    if (pay_ticket_lockout_remaining(&remaining)) {
        static char buf[80];
        snprintf(buf, sizeof(buf), "Подождите %lu мин %lu сек",
                 (unsigned long)(remaining / 60),
                 (unsigned long)(remaining % 60));
        set_status(buf, PT_COL_ERROR);
        uni_app_request_damage(0, 0, PT_W - 1, PT_H - 1);
        request_redraw();
        return;
    }

    if (id >= 1 && id <= 9) {
        add_digit((char)('0' + id));
    } else if (id == PT_ID_ZERO) {
        add_digit('0');
    } else if (id == PT_ID_CLEAR) {
        clear_input();
        set_status("", PT_COL_WHITE);
    } else if (id == PT_ID_BACK) {
        if (s_input_len > 0) {
            s_input[--s_input_len] = '\0';
        }
        set_status("", PT_COL_WHITE);
    } else if (id == PT_ID_CONTINUE) {
        handle_continue();
    }

    uni_app_request_damage(0, 0, PT_W - 1, PT_H - 1);
    request_redraw();
}

bool ui_payticket_tick(void)
{
    if (s_sleeping) {
        return false;
    }

    const uint32_t now = now_ms();
    if (s_finished) {
        if ((int32_t)(now - s_unlock_at_ms) >= 0) {
            s_finished = false;
            s_unlock_at_ms = 0;
            return true;
        }
        return false;
    }

    if ((int32_t)(now - s_last_activity_ms) >= (int32_t)PT_IDLE_TIMEOUT_MS) {
        enter_light_sleep_and_shutdown();
        s_last_activity_ms = now_ms();
    }
    return false;
}
