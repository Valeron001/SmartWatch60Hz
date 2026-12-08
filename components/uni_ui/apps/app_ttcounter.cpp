#include "uni_app.h"
#include "uni_font.h"
#include "brookesia_fonts.h"

#include <stdio.h>
#include <string.h>

#include <nvs.h>

#include "esp_heap_caps.h"

namespace {

constexpr int SCREEN_W = 410;
constexpr int SCREEN_H = 502;
constexpr int PAGE2_TOP = SCREEN_H;

constexpr int PANEL_X = 16;
constexpr int PANEL_W = 378;
constexpr int PANEL_R = 14;
constexpr int ROW_H = 76;
constexpr int ROW1_Y = 66;
constexpr int ROW2_Y = 162;
constexpr int ROW3_Y = 258;
constexpr int SWITCH_W = 64;
constexpr int SWITCH_H = 36;
constexpr int SWITCH_PAD = 14;
constexpr int GAME_Y = 354;
constexpr int GAME_H = 70;
constexpr int GAME_W = 250;

constexpr int MODAL_X = 24;
constexpr int MODAL_Y = 50;
constexpr int MODAL_W = 362;
constexpr int MODAL_H = 402;
constexpr int MODAL_SLIDER_X = MODAL_X + 24;
constexpr int MODAL_SLIDER_Y = MODAL_Y + 100;
constexpr int MODAL_SLIDER_W = MODAL_W - 48;
constexpr int MODAL_SLIDER_H = 40;
constexpr int MODAL_BTN_X = MODAL_X + 20;
constexpr int MODAL_BTN_W = MODAL_W - 40;
constexpr int MODAL_BTN_H = 50;
constexpr int MODAL_BAL_Y = MODAL_Y + 158;
constexpr int MODAL_VIB_Y = MODAL_Y + 222;
constexpr int MODAL_BACK_Y = MODAL_Y + 308;
constexpr int MODAL_BACK_W = 180;
constexpr int MODAL_BACK_H = 56;

constexpr int INSTR_LINE_CHARS = 96;
constexpr int INSTR_MAX_LINES = 180;
constexpr int INSTR_X = 18;
constexpr int INSTR_TITLE_Y = 16;
constexpr int INSTR_TEXT_Y = 70;
constexpr int INSTR_STEP = 33;
constexpr int INSTR_PAD_BOTTOM = 28;

constexpr int WINS_MIN = 1;
constexpr int WINS_MAX = 21;

const uint16_t COL_PANEL = UI_COLOR_BAR;
const uint16_t COL_PANEL_PRESSED = ui_color_be(36, 46, 58);
const uint16_t COL_ROW_ACCENT = ui_color_be(34, 78, 122);
const uint16_t COL_ROW_ACCENT_PRESSED = ui_color_be(26, 58, 92);
const uint16_t COL_SWITCH_OFF = ui_color_be(52, 58, 68);
const uint16_t COL_TOGGLE_ON = ui_color_be(36, 122, 86);
const uint16_t COL_TOGGLE_ON_PRESSED = ui_color_be(28, 94, 66);
const uint16_t COL_TOGGLE_OFF = ui_color_be(50, 56, 64);
const uint16_t COL_TOGGLE_OFF_PRESSED = ui_color_be(40, 45, 52);
const uint16_t COL_BUTTON = ui_color_be(64, 200, 130);
const uint16_t COL_BUTTON_PRESSED = ui_color_be(46, 150, 98);
const uint16_t COL_BACK = ui_color_be(52, 96, 150);
const uint16_t COL_BACK_PRESSED = ui_color_be(38, 72, 114);
const uint16_t COL_MODAL = ui_color_be(22, 26, 34);
const uint16_t COL_MODAL_FRAME = ui_color_be(56, 70, 88);

enum class Press : uint8_t {
    None = 0,
    GameStart,
    RowWins,
    ModalBack,
    ModalBalance,
    ModalVibration,
    GameMenu,
};

enum : uint16_t {
    HIT_MODE = 1,
    HIT_OUTPUT,
    HIT_WINS,
    HIT_GAME,
    HIT_SLIDER,
    HIT_BALANCE,
    HIT_VIBRATION,
    HIT_MODAL_BACK,
    HIT_GAME_MENU,
    HIT_MODAL_BLOCK,
};

struct RectI {
    int x;
    int y;
    int w;
    int h;
};

struct State {
    bool intuitive = true;
    bool display_device = false;
    bool balance = true;
    bool vibration = true;
    int max_wins = 5;
    bool modal = false;
    bool game = false;
    bool nvs_loaded = false;
    bool slider_drag = false;
    int last_scroll = -1;
    Press press = Press::None;
};

State state;

char *instr_lines;
int instr_count;

char wins_title[48];
char wins_value[8];
char balance_text[48];
char vibration_text[48];
char mode_line[64];
char rules_line[64];

const char *const INSTR_PARAGRAPHS[] = {
    "Это приложение для ведения счета в настольном теннисе. Нажмите на левую часть экрана (синяя) или кнопку 1 (Boot), очко зачисляется пользователю приложения. Нажмите на правую часть экрана (красная) или кнопку 2 (Power), очко зачисляется противнику.",
    "Одновременное нажатие кнопок 1 и 2 отменяет последнее очко в игре. Удержание кнопки 1 (Boot) 1.5 секунд также отменяет последнее очко в игре. Выход из меню: короткое нажатие кнопки POWER. Выход из игры: удержание кнопки POWER более 2 секунд.",
    "1. Режим игры: интуитивный или кнопочный. Интуитивный режим позволяет менять счет не только кнопками, но и жестами левой руки, на которой находится устройство.",
    "1.1. Победа игрока: поднятая вверх рука, согнутая в локте, с ускоренной остановкой в моменте.",
    "1.2. Проигрыш игрока: если предплечье держится горизонтально, то проигрыш, опущенная вниз рука на 3 и более секунд.",
    "2. Настройте суммарное максимальное количество побед в партии. Например, при сумме побед 5 партия закончится со счетом 3:2, 3:1 или 3:0.",
    "3. Сообщение о смене сторон в решающей партии. При включении на экране появится сообщение и вибросигнал, как только первый игрок наберет 5 очков (счет может быть любым: 5:0, 5:1, 5:2, 5:3 или 5:4). После этого игроки меняются сторонами.",
    "4. Баланс: при счете 10:10 для победы нужно выиграть еще 2 очка.",
    "5. Вибрация помогает лучше контролировать изменения в игре: изменения счета и переход сторон в решающем сете.",
};

uint32_t utf8_next(const char **text)
{
    const unsigned char *p = (const unsigned char *)*text;
    uint32_t cp = 0;
    if (p[0] < 0x80) {
        cp = p[0];
        p += 1;
    } else if ((p[0] & 0xE0) == 0xC0) {
        cp = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
        p += 2;
    } else if ((p[0] & 0xF0) == 0xE0) {
        cp = ((uint32_t)(p[0] & 0x0F) << 12) |
             ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        p += 3;
    } else {
        cp = ((uint32_t)(p[0] & 0x07) << 18) |
             ((uint32_t)(p[1] & 0x3F) << 12) |
             ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
        p += 4;
    }
    *text = (const char *)p;
    return cp;
}

const uni_font_glyph_t *glyph_lookup(const uni_font_t *font, uint32_t cp)
{
    for (int i = 0; i < font->glyph_count; i++) {
        if (font->glyphs[i].codepoint == cp) {
            return &font->glyphs[i];
        }
    }
    return nullptr;
}

int text_width(const uni_font_t *font, const char *text)
{
    int width = 0;
    while (text && *text) {
        const uni_font_glyph_t *g = glyph_lookup(font, utf8_next(&text));
        if (g) {
            width += g->advance;
        }
    }
    return width;
}

void push_instr_line(const char *text)
{
    if (!instr_lines || instr_count >= INSTR_MAX_LINES) {
        return;
    }
    char *dst = instr_lines + (size_t)instr_count * INSTR_LINE_CHARS;
    size_t len = strlen(text);
    if (len >= (size_t)INSTR_LINE_CHARS) {
        len = INSTR_LINE_CHARS - 1;
    }
    memcpy(dst, text, len);
    dst[len] = '\0';
    instr_count++;
}

void wrap_paragraph(const char *text, int max_w)
{
    char line[INSTR_LINE_CHARS] = {};
    size_t len = 0;
    const char *p = text;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\n') {
            p++;
        }
        if (!*p) {
            break;
        }
        const char *word = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n') {
            p++;
        }
        size_t word_len = (size_t)(p - word);

        char candidate[INSTR_LINE_CHARS];
        size_t cand_len = 0;
        if (len > 0) {
            memcpy(candidate, line, len);
            cand_len = len;
            candidate[cand_len++] = ' ';
        }
        size_t copy_len = word_len;
        if (cand_len + copy_len >= sizeof(candidate)) {
            copy_len = sizeof(candidate) - cand_len - 1;
        }
        memcpy(candidate + cand_len, word, copy_len);
        candidate[cand_len + copy_len] = '\0';

        if (len > 0 && text_width(&uni_font_cyr24, candidate) > max_w) {
            push_instr_line(line);
            len = 0;
            line[0] = '\0';
            if (word_len >= (size_t)INSTR_LINE_CHARS) {
                word_len = INSTR_LINE_CHARS - 1;
            }
            memcpy(line, word, word_len);
            len = word_len;
            line[len] = '\0';
        } else {
            memcpy(line, candidate, cand_len + copy_len);
            len = cand_len + copy_len;
            line[len] = '\0';
        }
    }
    if (len > 0) {
        push_instr_line(line);
    }
}

void instruction_build()
{
    if (!instr_lines) {
        instr_lines = (char *)heap_caps_malloc(
            (size_t)INSTR_MAX_LINES * INSTR_LINE_CHARS, MALLOC_CAP_SPIRAM);
    }
    if (!instr_lines) {
        instr_count = 0;
        return;
    }
    instr_count = 0;
    const int max_w = SCREEN_W - INSTR_X * 2;
    for (size_t i = 0; i < sizeof(INSTR_PARAGRAPHS) / sizeof(INSTR_PARAGRAPHS[0]);
         i++) {
        wrap_paragraph(INSTR_PARAGRAPHS[i], max_w);
        push_instr_line("");
    }
}

int instruction_height()
{
    if (instr_count <= 0) {
        return 220;
    }
    return INSTR_TEXT_Y + instr_count * INSTR_STEP + INSTR_PAD_BOTTOM;
}

int normalize_wins(int value)
{
    if (value < WINS_MIN) {
        value = WINS_MIN;
    }
    if (value > WINS_MAX) {
        value = WINS_MAX;
    }
    return 1 + (value / 2) * 2;
}

const char *wins_suffix()
{
    return state.max_wins == 1 ? "победы" : "побед";
}

void refresh_wins_text()
{
    snprintf(wins_title, sizeof(wins_title), "Игра до %d %s", state.max_wins,
             wins_suffix());
    snprintf(wins_value, sizeof(wins_value), "%d", state.max_wins);
}

void settings_load()
{
    if (state.nvs_loaded) {
        return;
    }
    state.nvs_loaded = true;
    nvs_handle_t handle;
    if (nvs_open("uni_ui", NVS_READONLY, &handle) != ESP_OK) {
        return;
    }
    uint8_t value = 0;
    if (nvs_get_u8(handle, "ttc_int", &value) == ESP_OK) {
        state.intuitive = value != 0;
    }
    if (nvs_get_u8(handle, "ttc_disp", &value) == ESP_OK) {
        state.display_device = value != 0;
    }
    if (nvs_get_u8(handle, "ttc_n", &value) == ESP_OK) {
        state.max_wins = normalize_wins(value);
    }
    if (nvs_get_u8(handle, "ttc_bal", &value) == ESP_OK) {
        state.balance = value != 0;
    }
    if (nvs_get_u8(handle, "ttc_vib", &value) == ESP_OK) {
        state.vibration = value != 0;
    }
    nvs_close(handle);
}

void settings_save()
{
    nvs_handle_t handle;
    if (nvs_open("uni_ui", NVS_READWRITE, &handle) != ESP_OK) {
        return;
    }
    nvs_set_u8(handle, "ttc_int", state.intuitive ? 1 : 0);
    nvs_set_u8(handle, "ttc_disp", state.display_device ? 1 : 0);
    nvs_set_u8(handle, "ttc_n", (uint8_t)state.max_wins);
    nvs_set_u8(handle, "ttc_bal", state.balance ? 1 : 0);
    nvs_set_u8(handle, "ttc_vib", state.vibration ? 1 : 0);
    nvs_commit(handle);
    nvs_close(handle);
}

RectI switch_rect(int row_y)
{
    return {PANEL_X + PANEL_W - SWITCH_PAD - SWITCH_W,
            row_y + (ROW_H - SWITCH_H) / 2, SWITCH_W, SWITCH_H};
}

RectI row_rect(int row_y)
{
    return {PANEL_X, row_y, PANEL_W, ROW_H};
}

RectI game_rect()
{
    return {(SCREEN_W - GAME_W) / 2, GAME_Y, GAME_W, GAME_H};
}

RectI modal_slider_rect()
{
    return {MODAL_SLIDER_X, MODAL_SLIDER_Y, MODAL_SLIDER_W, MODAL_SLIDER_H};
}

RectI modal_balance_rect()
{
    return {MODAL_BTN_X, MODAL_BAL_Y, MODAL_BTN_W, MODAL_BTN_H};
}

RectI modal_vibration_rect()
{
    return {MODAL_BTN_X, MODAL_VIB_Y, MODAL_BTN_W, MODAL_BTN_H};
}

RectI modal_back_rect()
{
    return {MODAL_X + (MODAL_W - MODAL_BACK_W) / 2, MODAL_BACK_Y,
            MODAL_BACK_W, MODAL_BACK_H};
}

bool inside(int x, int y, const RectI &r)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

void request_modal_repaint()
{
    uni_app_request_damage(0, 0, SCREEN_W - 1, SCREEN_H - 1);
    uni_app_request_redraw();
}

void draw_switch(UiBuilder &ui, const RectI &r, bool on)
{
    const int radius = r.h / 2;
    const int knob = radius - 4;
    ui.rrect(r.x, r.y, r.w, r.h, radius,
             on ? UI_COLOR_GREEN : COL_SWITCH_OFF);
    ui.circle(on ? r.x + r.w - radius : r.x + radius, r.y + radius, knob,
              UI_COLOR_FG);
}

void draw_toggle_button(UiBuilder &ui, const RectI &r, bool on, bool pressed,
                        const char *text)
{
    uint16_t color;
    if (on) {
        color = pressed ? COL_TOGGLE_ON_PRESSED : COL_TOGGLE_ON;
    } else {
        color = pressed ? COL_TOGGLE_OFF_PRESSED : COL_TOGGLE_OFF;
    }
    ui.rrect(r.x, r.y, r.w, r.h, 14, color);
    const int text_w = ui.font_width(&uni_font_cyr24, text);
    ui.font(&uni_font_cyr24, r.x + (r.w - text_w) / 2, r.y + (r.h - 31) / 2,
            UI_COLOR_FG, text);
}

void draw_slider(UiBuilder &ui, const RectI &r, int value)
{
    ui.slider(r.x, r.y, r.w, r.h, WINS_MIN, WINS_MAX, value, UI_COLOR_DIM,
              UI_COLOR_GREEN, UI_COLOR_FG);
}

void draw_centered(UiBuilder &ui, const uni_font_t *font, int y,
                   uint16_t color, const char *text)
{
    const int width = ui.font_width(font, text);
    ui.font(font, (SCREEN_W - width) / 2, y, color, text);
}

void draw_page1(UiBuilder &ui, int scroll)
{
    const int page_y = -scroll;
    if (page_y + SCREEN_H <= 0 || page_y >= SCREEN_H) {
        return;
    }

    draw_centered(ui, &uni_font_maison_28, page_y + 10, UI_COLOR_GREEN,
                  "ttcounter");
    ui.rect(20, page_y + 50, SCREEN_W - 40, 1, COL_PANEL);

    const RectI row1 = row_rect(page_y + ROW1_Y);
    const RectI row1_switch = switch_rect(page_y + ROW1_Y);
    ui.rrect(row1.x, row1.y, row1.w, row1.h, PANEL_R, COL_PANEL);
    ui.font(&uni_font_cyr24, row1.x + 16, row1.y + 8,
            state.intuitive ? UI_COLOR_GREEN : UI_COLOR_DIM, "Интуитивный");
    ui.font(&uni_font_cyr24, row1.x + 16, row1.y + 40,
            state.intuitive ? UI_COLOR_DIM : UI_COLOR_ORANGE, "Кнопочный");
    draw_switch(ui, row1_switch, state.intuitive);
    ui.hit(HIT_MODE, row1_switch.x, row1_switch.y, row1_switch.w,
           row1_switch.h);

    const RectI row2 = row_rect(page_y + ROW2_Y);
    const RectI row2_switch = switch_rect(page_y + ROW2_Y);
    ui.rrect(row2.x, row2.y, row2.w, row2.h, PANEL_R, COL_PANEL);
    ui.font(&uni_font_cyr24, row2.x + 16, row2.y + 8,
            state.display_device ? UI_COLOR_DIM : UI_COLOR_GREEN, "Телефон");
    ui.font(&uni_font_cyr24, row2.x + 16, row2.y + 40,
            state.display_device ? UI_COLOR_GREEN : UI_COLOR_DIM,
            "Смарт-часы");
    draw_switch(ui, row2_switch, state.display_device);
    ui.hit(HIT_OUTPUT, row2_switch.x, row2_switch.y, row2_switch.w,
           row2_switch.h);

    const RectI row3 = row_rect(page_y + ROW3_Y);
    ui.rrect(row3.x - 2, row3.y - 2, row3.w + 4, row3.h + 4, PANEL_R + 2,
             UI_COLOR_BLUE);
    ui.rrect(row3.x, row3.y, row3.w, row3.h, PANEL_R,
             state.press == Press::RowWins ? COL_ROW_ACCENT_PRESSED
                                            : COL_ROW_ACCENT);
    ui.font(&uni_font_cyr36, row3.x + 16, row3.y + (ROW_H - 45) / 2,
            UI_COLOR_FG, wins_title);
    ui.hit(HIT_WINS, row3.x, row3.y, row3.w, row3.h);

    const RectI game = game_rect();
    ui.rrect(game.x, game.y + page_y, game.w, game.h, 16,
             state.press == Press::GameStart ? COL_BUTTON_PRESSED : COL_BUTTON);
    const int game_text_w = ui.font_width(&uni_font_cyr36, "ИГРА");
    ui.font(&uni_font_cyr36, game.x + (game.w - game_text_w) / 2,
            game.y + page_y + (game.h - 45) / 2, ui_color_be(0, 0, 0), "ИГРА");
    ui.hit(HIT_GAME, game.x, game.y + page_y, game.w, game.h);

    const bool second_page = scroll > SCREEN_H / 2;
    ui.circle(SCREEN_W / 2 - 10, SCREEN_H - 16, 3,
              second_page ? UI_COLOR_DIM : UI_COLOR_GREEN);
    ui.circle(SCREEN_W / 2 + 10, SCREEN_H - 16, 3,
              second_page ? UI_COLOR_GREEN : UI_COLOR_DIM);
}

void draw_page2(UiBuilder &ui, int scroll)
{
    const int page_y = PAGE2_TOP - scroll;
    const int height = instruction_height();
    if (page_y >= SCREEN_H || page_y + height <= 0) {
        return;
    }

    draw_centered(ui, &uni_font_cyr36, page_y + INSTR_TITLE_Y,
                  UI_COLOR_GREEN, "Инструкция");
    ui.rect(20, page_y + INSTR_TITLE_Y + 52, SCREEN_W - 40, 1, COL_PANEL);

    if (!instr_lines || instr_count <= 0) {
        ui.font(&uni_font_cyr24, INSTR_X, page_y + INSTR_TEXT_Y,
                UI_COLOR_DIM, "Текст инструкции недоступен");
        return;
    }

    for (int i = 0; i < instr_count; i++) {
        const int y = page_y + INSTR_TEXT_Y + i * INSTR_STEP;
        if (y <= -INSTR_STEP || y >= SCREEN_H) {
            continue;
        }
        const char *line = instr_lines + (size_t)i * INSTR_LINE_CHARS;
        if (line[0] == '\0') {
            continue;
        }
        ui.font(&uni_font_cyr24, INSTR_X, y, UI_COLOR_FG, line);
    }
}

void draw_modal(UiBuilder &ui)
{
    ui.hit(HIT_MODAL_BLOCK, 0, 0, SCREEN_W, SCREEN_H);
    ui.rrect_alpha(0, 0, SCREEN_W, SCREEN_H, 0, ui_color_be(0, 0, 0), 160);
    ui.rrect(MODAL_X - 2, MODAL_Y - 2, MODAL_W + 4, MODAL_H + 4, 20,
             COL_MODAL_FRAME);
    ui.rrect(MODAL_X, MODAL_Y, MODAL_W, MODAL_H, 18, COL_MODAL);

    const uni_font_t *word_font = &uni_font_cyr36;
    const uni_font_t *digit_font = &uni_font_maison_48;
    const char *suffix = wins_suffix();
    const int gap = 8;
    const int pre_w = ui.font_width(word_font, "Игра до");
    const int digit_w = ui.font_width(digit_font, wins_value);
    const int suffix_w = ui.font_width(word_font, suffix);
    const int title_w = pre_w + digit_w + suffix_w + gap * 2;
    int title_x = MODAL_X + (MODAL_W - title_w) / 2;
    const int title_y = MODAL_Y + 14;
    ui.font(word_font, title_x, title_y + 4, UI_COLOR_GREEN, "Игра до");
    title_x += pre_w + gap;
    ui.font(digit_font, title_x, title_y, UI_COLOR_YELLOW, wins_value);
    title_x += digit_w + gap;
    ui.font(word_font, title_x, title_y + 4, UI_COLOR_GREEN, suffix);

    const RectI slider = modal_slider_rect();
    draw_slider(ui, slider, state.max_wins);
    ui.hit(HIT_SLIDER, slider.x, slider.y, slider.w, slider.h);

    const RectI balance = modal_balance_rect();
    draw_toggle_button(ui, balance, state.balance,
                       state.press == Press::ModalBalance, balance_text);
    ui.hit(HIT_BALANCE, balance.x, balance.y, balance.w, balance.h);

    const RectI vibration = modal_vibration_rect();
    draw_toggle_button(ui, vibration, state.vibration,
                       state.press == Press::ModalVibration, vibration_text);
    ui.hit(HIT_VIBRATION, vibration.x, vibration.y, vibration.w,
           vibration.h);

    const RectI back = modal_back_rect();
    ui.rrect(back.x, back.y, back.w, back.h, 14,
             state.press == Press::ModalBack ? COL_BACK_PRESSED : COL_BACK);
    const int back_w = ui.font_width(&uni_font_cyr24, "НАЗАД");
    ui.font(&uni_font_cyr24, back.x + (back.w - back_w) / 2,
            back.y + (back.h - 31) / 2, UI_COLOR_FG, "НАЗАД");
    ui.hit(HIT_MODAL_BACK, back.x, back.y, back.w, back.h);
}

void draw_game(UiBuilder &ui)
{
    draw_centered(ui, &uni_font_cyr36, 40, UI_COLOR_GREEN, "ИГРА");
    draw_centered(ui, &uni_font_cyr36, 140, UI_COLOR_FG, "0 : 0");

    snprintf(mode_line, sizeof(mode_line), "%s, до %d",
             state.intuitive ? "Интуитивный" : "Кнопочный", state.max_wins);
    snprintf(rules_line, sizeof(rules_line), "%s, %s",
             state.balance ? "С балансом" : "Без баланса",
             state.vibration ? "Вибрация вкл." : "Вибрация выкл.");
    draw_centered(ui, &uni_font_cyr24, 250, UI_COLOR_DIM, mode_line);
    draw_centered(ui, &uni_font_cyr24, 286, UI_COLOR_DIM, rules_line);

    const int w = 200;
    const int x = (SCREEN_W - w) / 2;
    const int y = 400;
    ui.rrect(x, y, w, 60, 14,
             state.press == Press::GameMenu ? COL_BACK_PRESSED : COL_BACK);
    const int text_w = ui.font_width(&uni_font_cyr24, "МЕНЮ");
    ui.font(&uni_font_cyr24, x + (w - text_w) / 2, y + (60 - 31) / 2,
            UI_COLOR_FG, "МЕНЮ");
    ui.hit(HIT_GAME_MENU, x, y, w, 60);
}

int wins_from_x(int x)
{
    return ui_slider_value_at(x, MODAL_SLIDER_X, MODAL_SLIDER_W, WINS_MIN,
                              WINS_MAX, 2);
}

bool game_touch(int phase, int x, int y, int dx, int dy)
{
    (void)dx;
    (void)dy;
    const RectI menu = {(SCREEN_W - 200) / 2, 400, 200, 60};
    if (phase == UI_TOUCH_DOWN) {
        state.press = inside(x, y, menu) ? Press::GameMenu : Press::None;
        if (state.press != Press::None) {
            uni_app_request_redraw();
        }
        return true;
    }
    if (phase == UI_TOUCH_MOVE) {
        if (state.press == Press::GameMenu && !inside(x, y, menu)) {
            state.press = Press::None;
            uni_app_request_redraw();
        }
        return true;
    }
    if (phase == UI_TOUCH_UP) {
        if (state.press == Press::GameMenu && inside(x, y, menu)) {
            state.game = false;
        }
        state.press = Press::None;
        uni_app_request_redraw();
        return true;
    }
    state.press = Press::None;
    state.slider_drag = false;
    return true;
}

bool modal_touch(int phase, int x, int y, int dx, int dy)
{
    const RectI slider = modal_slider_rect();
    const RectI balance = modal_balance_rect();
    const RectI vibration = modal_vibration_rect();
    const RectI back = modal_back_rect();

    if (phase == UI_TOUCH_DOWN) {
        if (inside(x, y, slider)) {
            state.slider_drag = true;
            state.max_wins = wins_from_x(x);
            refresh_wins_text();
            request_modal_repaint();
            return true;
        }
        if (inside(x, y, balance)) {
            state.balance = !state.balance;
            state.press = Press::ModalBalance;
            snprintf(balance_text, sizeof(balance_text), "%s",
                     state.balance ? "Игра с балансом" : "Игра без баланса");
            settings_save();
            uni_app_request_redraw();
            return true;
        }
        if (inside(x, y, vibration)) {
            state.vibration = !state.vibration;
            state.press = Press::ModalVibration;
            snprintf(vibration_text, sizeof(vibration_text), "%s",
                     state.vibration ? "Вибрация включена"
                                     : "Вибрация выключена");
            settings_save();
            uni_app_request_redraw();
            return true;
        }
        if (inside(x, y, back)) {
            state.press = Press::ModalBack;
            uni_app_request_redraw();
        }
        return true;
    }

    if (phase == UI_TOUCH_MOVE) {
        if (state.slider_drag) {
            const int wins = wins_from_x(x);
            if (wins != state.max_wins) {
                state.max_wins = wins;
                refresh_wins_text();
                request_modal_repaint();
            }
            return true;
        }
        if (state.press != Press::None &&
            (dx > 30 || dx < -30 || dy > 30 || dy < -30)) {
            state.press = Press::None;
            uni_app_request_redraw();
        }
        return true;
    }

    if (phase == UI_TOUCH_UP) {
        if (state.slider_drag) {
            state.slider_drag = false;
            settings_save();
            request_modal_repaint();
            return true;
        }
        if (state.press == Press::ModalBack && inside(x, y, back)) {
            state.modal = false;
            settings_save();
        }
        state.press = Press::None;
        uni_app_request_redraw();
        return true;
    }

    state.press = Press::None;
    state.slider_drag = false;
    return true;
}

bool menu_touch(ui_app_ctx_t *ctx, int phase, int x, int y, int dx, int dy)
{
    const int scroll = (int)(ctx->scroll_y + 0.5f);
    const RectI row1_switch = switch_rect(ROW1_Y - scroll);
    const RectI row2_switch = switch_rect(ROW2_Y - scroll);
    const RectI row3 = row_rect(ROW3_Y - scroll);
    RectI game = game_rect();
    game.y -= scroll;

    if (phase == UI_TOUCH_DOWN) {
        if (inside(x, y, row1_switch)) {
            state.intuitive = !state.intuitive;
            settings_save();
            uni_app_request_redraw();
            return true;
        }
        if (inside(x, y, row2_switch)) {
            state.display_device = !state.display_device;
            settings_save();
            uni_app_request_redraw();
            return true;
        }
        if (inside(x, y, row3)) {
            state.press = Press::RowWins;
            uni_app_request_redraw();
            return true;
        }
        if (inside(x, y, game)) {
            state.press = Press::GameStart;
            uni_app_request_redraw();
            return true;
        }
        return false;
    }

    if (phase == UI_TOUCH_MOVE) {
        const bool moved = dx > 30 || dx < -30 || dy > 30 || dy < -30;
        if (state.press != Press::None && moved) {
            state.press = Press::None;
            uni_app_request_redraw();
        }
        return state.press != Press::None;
    }

    if (phase == UI_TOUCH_UP) {
        if (state.press == Press::RowWins && inside(x, y, row3)) {
            state.modal = true;
            refresh_wins_text();
            snprintf(balance_text, sizeof(balance_text), "%s",
                     state.balance ? "Игра с балансом" : "Игра без баланса");
            snprintf(vibration_text, sizeof(vibration_text), "%s",
                     state.vibration ? "Вибрация включена"
                                     : "Вибрация выключена");
            settings_save();
        } else if (state.press == Press::GameStart && inside(x, y, game)) {
            state.game = true;
        }
        state.press = Press::None;
        uni_app_request_redraw();
        return true;
    }

    state.press = Press::None;
    state.slider_drag = false;
    return true;
}

}  // namespace

void ui_ttcounter_app_enter(ui_app_ctx_t *ctx)
{
    (void)ctx;
    settings_load();
    instruction_build();
    state.modal = false;
    state.game = false;
    state.press = Press::None;
    state.slider_drag = false;
    state.last_scroll = -1;
    refresh_wins_text();
    snprintf(balance_text, sizeof(balance_text), "%s",
             state.balance ? "Игра с балансом" : "Игра без баланса");
    snprintf(vibration_text, sizeof(vibration_text), "%s",
             state.vibration ? "Вибрация включена" : "Вибрация выключена");
}

void ui_ttcounter_app_exit(ui_app_ctx_t *ctx)
{
    (void)ctx;
    state.modal = false;
    state.game = false;
    state.press = Press::None;
    state.slider_drag = false;
    if (instr_lines) {
        heap_caps_free(instr_lines);
        instr_lines = nullptr;
    }
    instr_count = 0;
}

void ui_ttcounter_app_layout(ui_app_ctx_t *ctx)
{
    UiBuilder &ui = *ctx->ui;
    const ui_theme_t *t = ctx->theme;
    const int scroll = (int)(ctx->scroll_y + 0.5f);

    if (!ctx->snapshot && state.last_scroll != scroll) {
        state.last_scroll = scroll;
        uni_app_request_damage(0, 0, SCREEN_W - 1, SCREEN_H - 1);
        uni_app_request_redraw();
    }

    ui.begin();
    ui.screen(t->bg);

    if (state.game) {
        draw_game(ui);
        return;
    }

    draw_page1(ui, scroll);
    draw_page2(ui, scroll);

    if (state.modal) {
        draw_modal(ui);
        if (!ctx->snapshot && state.slider_drag) {
            request_modal_repaint();
        }
    }
}

float ui_ttcounter_app_max(ui_app_ctx_t *ctx)
{
    (void)ctx;
    const float content = (float)(PAGE2_TOP + instruction_height());
    const float range = content - (float)SCREEN_H;
    return range > 0 ? range : 0;
}

bool ui_ttcounter_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                            int x, int y, int dx, int dy)
{
    (void)id;
    if (state.game) {
        return game_touch(phase, x, y, dx, dy);
    }
    if (state.modal) {
        return modal_touch(phase, x, y, dx, dy);
    }
    return menu_touch(ctx, phase, x, y, dx, dy);
}

bool ui_ttcounter_app_back(ui_app_ctx_t *ctx)
{
    (void)ctx;
    if (state.game) {
        state.game = false;
        state.press = Press::None;
        uni_app_request_redraw();
        return true;
    }
    if (state.modal) {
        state.press = Press::None;
        state.slider_drag = false;
        return true;
    }
    return false;
}

bool ui_ttcounter_app_back_priority(ui_app_ctx_t *ctx)
{
    (void)ctx;
    return state.game;
}
