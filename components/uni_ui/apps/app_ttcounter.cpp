#include "uni_app.h"
#include "uni_font.h"
#include "brookesia_fonts.h"
#include "uni_ui.h"
#include "uni_settings.h"
#include "uni_wifi.h"
#include "imu_port.h"
#include "uni_ttcounter_ble.h"
#include "uni_hid_host.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <nvs.h>

#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern "C" const uint8_t tt_serve1_bin_start[]
    asm("_binary_tt_serve1_bin_start");
extern "C" const uint8_t tt_serve2_bin_start[]
    asm("_binary_tt_serve2_bin_start");

namespace {

constexpr int SCREEN_W = 410;
constexpr int SCREEN_H = 502;
constexpr int PAGE2_TOP = SCREEN_H;

constexpr int PANEL_X = 16;
constexpr int PANEL_W = 378;
constexpr int PANEL_R = 14;
constexpr int ROW_H = 76;
constexpr int ROW_HID_Y = 44;
constexpr int ROW_HID_H = 92;
constexpr int HID_SEG_TOP = 44;
constexpr int HID_SEG_H = 44;
constexpr int HID_SEG_GAP = 2;
constexpr int HID_SEG_X = PANEL_X + 2;
constexpr int HID_SEG_W = PANEL_W - 4;
constexpr int ROW1_Y = 144;
constexpr int ROW2_Y = 228;
constexpr int ROW_TOUCH_Y = 312;
constexpr int ROW3_Y = 396;
constexpr int SWITCH_W = 64;
constexpr int SWITCH_H = 36;
constexpr int SWITCH_PAD = 14;
constexpr uint32_t ROW_WINS_HOLD_US = 1500000;

constexpr int MODAL_X = 24;
constexpr int MODAL_Y = 36;
constexpr int MODAL_W = 362;
constexpr int MODAL_H = 430;
constexpr int MODAL_SLIDER_X = MODAL_X + 24;
constexpr int MODAL_SLIDER_Y = MODAL_Y + 100;
constexpr int MODAL_SLIDER_W = MODAL_W - 48;
constexpr int MODAL_SLIDER_H = 40;
constexpr int MODAL_BTN_X = MODAL_X + 20;
constexpr int MODAL_BTN_W = MODAL_W - 40;
constexpr int MODAL_BTN_H = 50;
constexpr int MODAL_BAL_Y = MODAL_Y + 158;
constexpr int MODAL_VIB_Y = MODAL_Y + 222;
constexpr int MODAL_SIDE_Y = MODAL_Y + 286;
constexpr int MODAL_BACK_Y = MODAL_Y + 350;
constexpr int MODAL_BACK_H = 56;
constexpr int MODAL_ACTION_GAP = 12;
constexpr int MODAL_ACTION_W = (MODAL_BTN_W - MODAL_ACTION_GAP) / 2;

constexpr int INSTR_LINE_CHARS = 96;
constexpr int INSTR_MAX_LINES = 180;
constexpr int INSTR_X = 18;
constexpr int INSTR_TITLE_Y = 16;
constexpr int INSTR_TEXT_Y = 70;
constexpr int INSTR_STEP = 33;
constexpr int INSTR_PAD_BOTTOM = 28;

constexpr int WINS_MIN = 1;
constexpr int WINS_MAX = 21;

constexpr int GAME_HALF_W = SCREEN_W / 2;
constexpr int GAME_SETS_Y = 74;
constexpr int GAME_SCORE_Y = 200;
constexpr int GAME_NAME_Y = 411;
constexpr int SERVE_W = 58;
constexpr int SERVE_H = 66;
constexpr int SERVE_Y = 313;
constexpr int SERVE_X_LEFT = 46;
constexpr int SERVE_X_RIGHT = 306;
constexpr int GAME_SET_WIN_MS = 7000;
constexpr uint32_t GAME_SET_UNDO_MS = 6000;
constexpr uint32_t GAME_INTER_SET_PAUSE_MS = 60 * 1000;
constexpr int GAME_RESULT_MS = 10000;
constexpr int GAME_SIDE_ALERT_MS = 25000;
constexpr uint32_t TTC_MENU_IDLE_MS = 45 * 1000;
constexpr uint32_t TTC_GAME_IDLE_MS = 10 * 60 * 1000;
constexpr int GAME_HISTORY_SIZE = 64;
constexpr int VIBRO_GPIO = 18;
constexpr uint32_t PHONE_BUTTON_GATE_US = 0;
constexpr uint32_t BATTERY_NOTIFY_US = 60000000;
constexpr uint32_t UNDO_MSG_US = 2000000;
constexpr int GAME_TAP_MOVE_PX = 20;
constexpr uint32_t GAME_TAP_MAX_US = 700000;
constexpr uint32_t ADV_ANIM_PERIOD_US = 1600000;
constexpr uint32_t ADV_ANIM_TICK_US = 40000;
constexpr uint32_t ADV_ANIM_FADE_IN_US = 300000;
constexpr int ADV_DOT_COUNT = 5;
constexpr int ADV_DOT_SIZE = 7;
constexpr int ADV_DOT_RING = 15;
constexpr int ADV_DOT_SPACING = 16;
constexpr int UNDO_MSG_W = 300;
constexpr int UNDO_MSG_H = 64;

/* Два пульта S01: экран привязки. */
constexpr int TWO_CARD_X = 16;
constexpr int TWO_CARD_W = 378;
constexpr int TWO_CARD_H = 104;
/* Заголовок «Два пульта» убран, весь экран поднят вверх на 56 px. */
constexpr int TWO_CARD1_Y = 6;
constexpr int TWO_CARD2_Y = 114;
constexpr int TWO_SEG_Y = 224;
constexpr int TWO_SEG_H = 42;
constexpr int TWO_SEG_W = 183;
constexpr int TWO_CAP_Y = 268;
constexpr int TWO_INFO_Y = 302;
constexpr int TWO_INFO_H = 80;
constexpr int TWO_BTN_Y = 388;
constexpr int TWO_BTN_H = 50;
constexpr int TWO_RESET_W = TWO_CARD_W;
constexpr int TWO_COLOR_PROMPT_Y = 302;
constexpr int TWO_COLOR_X = 16;
constexpr int TWO_COLOR_Y = 338;
constexpr int TWO_COLOR_W = 183;
constexpr int TWO_COLOR_H = 54;
constexpr int TWO_COLOR_GAP_X = 12;
constexpr int TWO_COLOR_GAP_Y = 6;
constexpr int TWO_CONFIRM_X = 35;
constexpr int TWO_CONFIRM_Y = 130;
constexpr int TWO_CONFIRM_W = 340;
constexpr int TWO_CONFIRM_H = 172;
constexpr int TWO_SWIPE_MIN_PX = 60;
constexpr uint32_t TWO_SWAP_ANIM_MS = 260;
constexpr uint32_t FOB_PAUSE_US = 5u * 1000u * 1000u;
constexpr uint32_t FOB_WON_WINDOW_US = 400u * 1000u;
constexpr uint32_t FOB_HINT_US = 2000000u;
constexpr uint32_t FOB_ERROR_MSG_US = 2000000u;
/* Низкий заряд пульта: предупреждение в нижней части экрана. */
constexpr uint8_t FOB_LOW_THRESHOLD = 15;  // ниже 15% — предупреждение
constexpr uint32_t FOB_LOW_SHOW_US = 8u * 1000u * 1000u;
constexpr uint32_t FOB_LOW_REPEAT_US = 5u * 60u * 1000u * 1000u;
constexpr int FOB_LOW_BANNER_X = 16;
constexpr int FOB_LOW_BANNER_W = 378;
constexpr int FOB_LOW_BANNER_H = 64;
constexpr int FOB_LOW_BANNER_GAP = 8;
constexpr int FOB_LOW_BANNER_BOTTOM = 12;

const uint16_t COL_GAME_BLUE = ui_color_be(11, 26, 46);
const uint16_t COL_GAME_RED = ui_color_be(46, 11, 11);
const uint16_t COL_ADV_DISCONNECT = ui_color_be(255, 80, 80);
const uint16_t COL_ADV_CONNECT = ui_color_be(90, 230, 150);
const uint16_t COL_SCORE = ui_color_be(224, 255, 224);
const uint16_t COL_SETS = ui_color_be(255, 255, 255);
const uint16_t COL_NAME = ui_color_be(176, 196, 222);
const uint16_t COL_PLAYER1 = ui_color_be(100, 190, 255);
const uint16_t COL_PLAYER2 = ui_color_be(255, 120, 100);
const uint16_t COL_WINNER = ui_color_be(255, 215, 0);
const uint16_t COL_PANEL = UI_COLOR_BAR;
const uint16_t COL_PANEL_PRESSED = ui_color_be(36, 46, 58);
const uint16_t COL_ROW_ACCENT = ui_color_be(34, 78, 122);
const uint16_t COL_ROW_ACCENT_PRESSED = ui_color_be(26, 58, 92);
const uint16_t COL_SWITCH_OFF = ui_color_be(52, 58, 68);
const uint16_t COL_TOGGLE_ON = ui_color_be(36, 122, 86);
const uint16_t COL_TOGGLE_ON_PRESSED = ui_color_be(28, 94, 66);
const uint16_t COL_TOGGLE_OFF = ui_color_be(50, 56, 64);
const uint16_t COL_TOGGLE_OFF_PRESSED = ui_color_be(40, 45, 52);
const uint16_t COL_BACK = ui_color_be(52, 96, 150);
const uint16_t COL_BACK_PRESSED = ui_color_be(38, 72, 114);
const uint16_t COL_MODAL = ui_color_be(22, 26, 34);
const uint16_t COL_MODAL_FRAME = ui_color_be(56, 70, 88);
const uint16_t COL_MODAL_GAME = ui_color_be(211, 47, 47);
const uint16_t COL_MODAL_GAME_PRESSED = ui_color_be(160, 30, 30);
const uint16_t COL_SLIDER_OFF = ui_color_be(70, 76, 84);
const uint16_t COL_SLIDER_OFF_THUMB = ui_color_be(120, 126, 134);
const uint16_t COL_FOB_WHITE = ui_color_be(240, 240, 228);
const uint16_t COL_FOB_ORANGE = ui_color_be(255, 138, 36);
const uint16_t COL_FOB_BLACK = ui_color_be(22, 22, 26);
const uint16_t COL_FOB_PINK = ui_color_be(246, 118, 178);
const uint16_t COL_FOB_DARK_TEXT = ui_color_be(16, 20, 24);
const uint16_t COL_TWO_CARD = ui_color_be(28, 36, 48);
const uint16_t COL_TWO_CARD_FRAME = ui_color_be(62, 78, 96);

enum class Press : uint8_t {
    None = 0,
    RowWins,
    ModalGame,
    ModalBack,
    ModalBalance,
    ModalVibration,
    ModalSide,
    GameMenu,
};

/* Цвета корпуса пультов S01 (выбор пользователя при первой привязке). */
enum {
    HID_COLOR_WHITE = 0,
    HID_COLOR_ORANGE = 1,
    HID_COLOR_BLACK = 2,
    HID_COLOR_PINK = 3,
    HID_COLOR_COUNT = 4,
};

/* Роли (слоты) двух пультов: порядок выбора цвета и привязки MAC. */
enum {
    HID_FOB_SLOT1 = 0,
    HID_FOB_SLOT2 = 1,
};

/* Этапы первого определения пультов на экране «Два пульта». */
enum {
    HID_PAIR_COLOR1 = 0,  // шаг 1: цвет первого пульта
    HID_PAIR_PRESS1 = 1,  // нажатие кнопки на первом пульте
    HID_PAIR_COLOR2 = 2,  // шаг 2: цвет второго пульта
    HID_PAIR_PRESS2 = 3,  // нажатие кнопки на втором пульте
};

enum : uint16_t {
    HIT_MODE = 1,
    HIT_OUTPUT,
    HIT_TOUCH,
    HIT_WINS,
    HIT_SLIDER,
    HIT_BALANCE,
    HIT_VIBRATION,
    HIT_SIDE,
    HIT_MODAL_BACK,
    HIT_MODAL_GAME,
    HIT_GAME_MENU,
    HIT_MODAL_BLOCK,
    HIT_GAME_BLOCK,
    HIT_HID_SEG0,
    HIT_HID_SEG1,
    HIT_HID_SEG2,
    HIT_TWO_MODE_A,
    HIT_TWO_MODE_B,
    HIT_TWO_RESET,
    HIT_TWO_CONFIRM_YES,
    HIT_TWO_CONFIRM_NO,
    HIT_TWO_CONFIRM_BLOCK,
    HIT_TWO_COLOR0,
    HIT_TWO_COLOR1,
    HIT_TWO_COLOR2,
    HIT_TWO_COLOR3,
};

struct RectI {
    int x;
    int y;
    int w;
    int h;
};

struct State {
    bool intuitive = false;
    bool display_device = false;
    bool balance = true;
    bool vibration = true;
    bool side_switch = true;
    bool touch = false;
    int max_wins = 5;
    int max_point = 11;
    int max_serve = 2;
    bool modal = false;
    bool game = false;
    bool nvs_loaded = false;
    bool slider_drag = false;
    int last_scroll = -1;
    uint8_t hid_mode = 0;      // 0 off, 1 one fob, 2 two fobs
    uint8_t hid_ab_mode = 0;   // 0 = A (WON/LOST по ролям), 1 = B (кнопка = владелец)
    bool two_screen = false;   // открыт экран «Два пульта»
    bool two_reset_confirm = false;
    bool hid_map_valid = false;
    uint8_t hid_pair_stage = HID_PAIR_COLOR1;
    uint8_t hid_pair_color1 = HID_COLOR_WHITE;
    uint8_t hid_pair_color2 = HID_COLOR_ORANGE;
    uint8_t hid_pair_mac1[6] = {};
    uint8_t hid_color1 = HID_COLOR_WHITE;
    uint8_t hid_color2 = HID_COLOR_ORANGE;
    uint8_t hid_map_fob1[6] = {};
    uint8_t hid_map_fob2[6] = {};
    uint32_t row_wins_press_us = 0;
    Press press = Press::None;
};

struct GameHistory {
    uint8_t score_p1;
    uint8_t score_p2;
    uint8_t sets_p1;
    uint8_t sets_p2;
    uint8_t serving;
    uint8_t initial_server;
    bool match_over;
};

struct GameState {
    uint8_t score_p1;
    uint8_t score_p2;
    uint8_t sets_p1;
    uint8_t sets_p2;
    uint8_t serving;
    uint8_t initial_server;
    uint8_t total_points;
    bool match_over;
    uint8_t pending_winner;
    uint32_t pending_us;
    bool inter_set_pause;
    uint32_t inter_set_pause_us;
    uint8_t pause_last_sec;
    uint32_t match_over_us;
    uint32_t side_alert_us;
    bool side_alert_active;
    uint8_t history_idx;
    uint8_t history_count;
    GameHistory history[GAME_HISTORY_SIZE];
};

State state;
GameState game;
uint32_t game_now_us;
uint32_t game_tap_start_us;
int game_tap_start_x;
bool game_tap_active;
uint16_t sync_seq;
esp_timer_handle_t vibro_timer;
esp_timer_handle_t vibro_gap_timer;
esp_timer_handle_t adv_anim_timer;
bool vibro_configured;
bool vibro_second_armed;
uint32_t adv_anim_start_us;
bool adv_anim_active;
int adv_dots_state;
uint16_t *game_back_underlay;
uint16_t *two_back_underlay;
bool game_parent_two_screen;
bool two_reset_down;

uint32_t phone_last_us;
bool ble_was_connected;
uint32_t battery_last_us;
uint32_t undo_msg_us;
uint32_t sync_last_us;
bool ble_vibro_enabled = true;
uint32_t fob_pause_us;
uint32_t fob_error_until_us;
uint32_t fob_input_error_seq;
uint8_t fob_input_error_code;
bool two_pending_won;
uint8_t two_pending_owner;
uint8_t two_pending_fob;
uint32_t two_pending_us;
volatile bool cfg_pending;
volatile uint8_t cfg_max_point = 11;
volatile uint8_t cfg_max_serve = 2;
volatile uint8_t cfg_max_wins = 5;
volatile bool cfg_balance = true;

const char *const TTC_TAG = "TTC";

void settings_save();
void game_exit_to_menu();
void game_publish_state();
void ble_config_apply_pending();
void ttc_hid_apply();
void ttc_hid_poll(uint32_t now_us);
void ttc_hid_release();
void ttc_hid_shutdown();
void ttc_hid_publish_state();
void ttc_hid_cancel_pending();
void ttc_hid_update_low_battery(uint32_t now_us);
void hid_pair_reset();
bool ttc_hid_two_ready();
bool ttc_hid_two_connected();
extern bool fob_pub_valid;

char *instr_lines;
int instr_count;

char wins_title[48];
char wins_value[8];
char balance_text[48];
char vibration_text[48];
char side_text[48];

const char *const INSTR_PARAGRAPHS[] = {
    "Это приложение для ведения счета в настольном теннисе. Короткое нажатие кнопки 1 (Boot) засчитывает очко игроку 1 (синяя половина экрана). Короткое нажатие кнопки 2 (Power) засчитывает очко игроку 2 (красная половина). Первое нажатие в начале матча выбирает подающего и очко не начисляет.",
    "Одновременное нажатие кнопок 1 и 2 отменяет последнее очко в игре. Удержание кнопки 1 (Boot) 1.5 секунд также отменяет последнее очко в игре. Выход из меню: короткое нажатие кнопки POWER. Выход из игры: удержание кнопки POWER более 2 секунд (после завершения матча — свайпом; затем автоматически начинается новый матч 0:0 0:0 без подачи).",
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

void refresh_side_text()
{
    if (state.side_switch && state.max_wins > 1) {
        const int half = state.max_wins / 2;
        snprintf(side_text, sizeof(side_text), "Смена сторон %d:%d", half,
                 half);
    } else {
        snprintf(side_text, sizeof(side_text), "Без смены сторон");
    }
}

void refresh_wins_text()
{
    snprintf(wins_title, sizeof(wins_title), "Игра до %d %s", state.max_wins,
             wins_suffix());
    snprintf(wins_value, sizeof(wins_value), "%d", state.max_wins);
    refresh_side_text();
}

bool mac_is_zero(const uint8_t *mac)
{
    for (int i = 0; i < 6; i++) {
        if (mac[i] != 0) {
            return false;
        }
    }
    return true;
}

bool mac_equal(const uint8_t *a, const uint8_t *b)
{
    return memcmp(a, b, 6) == 0;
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
    uint8_t mode_ver = 0;
    const bool has_mode_ver =
        nvs_get_u8(handle, "ttc_cfg", &mode_ver) == ESP_OK;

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
    if (nvs_get_u8(handle, "ttc_pmax", &value) == ESP_OK) {
        if (value >= 3 && value <= 41) {
            state.max_point = value;
        }
    }
    if (nvs_get_u8(handle, "ttc_srv", &value) == ESP_OK) {
        if (value >= 1 && value <= 10) {
            state.max_serve = value;
        }
    }
    if (nvs_get_u8(handle, "ttc_bal", &value) == ESP_OK) {
        state.balance = value != 0;
    }
    if (nvs_get_u8(handle, "ttc_vib", &value) == ESP_OK) {
        state.vibration = value != 0;
    }
    if (nvs_get_u8(handle, "ttc_side", &value) == ESP_OK) {
        state.side_switch = value != 0;
    }
    if (nvs_get_u8(handle, "ttc_touch", &value) == ESP_OK) {
        state.touch = value != 0;
    }
    if (nvs_get_u8(handle, "ttc_hid", &value) == ESP_OK && value <= 2) {
        state.hid_mode = value;
    }
    if (nvs_get_u8(handle, "ttc_hid_ab", &value) == ESP_OK && value <= 1) {
        state.hid_ab_mode = value;
    }
    uint8_t map_flag = 0;
    uint8_t wmac[6] = {};
    uint8_t ymac[6] = {};
    size_t wlen = sizeof(wmac);
    size_t ylen = sizeof(ymac);
    if (nvs_get_u8(handle, "ttc_hid_map", &map_flag) == ESP_OK &&
        map_flag == 1 &&
        nvs_get_blob(handle, "ttc_wmac", wmac, &wlen) == ESP_OK &&
        wlen == sizeof(wmac) &&
        nvs_get_blob(handle, "ttc_ymac", ymac, &ylen) == ESP_OK &&
        ylen == sizeof(ymac) && !mac_is_zero(wmac) &&
        !mac_is_zero(ymac) && !mac_equal(wmac, ymac)) {
        state.hid_map_valid = true;
        memcpy(state.hid_map_fob1, wmac, 6);
        memcpy(state.hid_map_fob2, ymac, 6);
        /* Старые привязки без сохранённых цветов: белый + оранжевый. */
        uint8_t color = 0;
        if (nvs_get_u8(handle, "ttc_col1", &color) == ESP_OK &&
            color < HID_COLOR_COUNT) {
            state.hid_color1 = color;
        }
        if (nvs_get_u8(handle, "ttc_col2", &color) == ESP_OK &&
            color < HID_COLOR_COUNT) {
            state.hid_color2 = color;
        }
    } else {
        state.hid_map_valid = false;
    }
    nvs_close(handle);

    if (!has_mode_ver) {
        state.intuitive = false;
        state.display_device = false;
        settings_save();
    }
}

void settings_save()
{
    nvs_handle_t handle;
    if (nvs_open("uni_ui", NVS_READWRITE, &handle) != ESP_OK) {
        return;
    }
    nvs_set_u8(handle, "ttc_cfg", 1);
    nvs_set_u8(handle, "ttc_int", state.intuitive ? 1 : 0);
    nvs_set_u8(handle, "ttc_disp", state.display_device ? 1 : 0);
    nvs_set_u8(handle, "ttc_n", (uint8_t)state.max_wins);
    nvs_set_u8(handle, "ttc_pmax", (uint8_t)state.max_point);
    nvs_set_u8(handle, "ttc_srv", (uint8_t)state.max_serve);
    nvs_set_u8(handle, "ttc_bal", state.balance ? 1 : 0);
    nvs_set_u8(handle, "ttc_vib", state.vibration ? 1 : 0);
    nvs_set_u8(handle, "ttc_side", state.side_switch ? 1 : 0);
    nvs_set_u8(handle, "ttc_touch", state.touch ? 1 : 0);
    nvs_set_u8(handle, "ttc_hid", state.hid_mode);
    nvs_set_u8(handle, "ttc_hid_ab", state.hid_ab_mode);
    nvs_commit(handle);
    nvs_close(handle);
}

void hid_mapping_save(const uint8_t *wmac, const uint8_t *ymac, uint8_t c1,
                      uint8_t c2)
{
    nvs_handle_t handle;
    if (nvs_open("uni_ui", NVS_READWRITE, &handle) != ESP_OK) {
        return;
    }
    nvs_set_blob(handle, "ttc_wmac", wmac, 6);
    nvs_set_blob(handle, "ttc_ymac", ymac, 6);
    nvs_set_u8(handle, "ttc_col1", c1);
    nvs_set_u8(handle, "ttc_col2", c2);
    nvs_set_u8(handle, "ttc_hid_map", 1);
    nvs_commit(handle);
    nvs_close(handle);
}

void hid_mapping_clear_nvs()
{
    nvs_handle_t handle;
    if (nvs_open("uni_ui", NVS_READWRITE, &handle) != ESP_OK) {
        return;
    }
    nvs_set_u8(handle, "ttc_hid_map", 0);
    nvs_commit(handle);
    nvs_close(handle);
}

void game_full_redraw()
{
    uni_app_request_damage(0, 0, SCREEN_W - 1, SCREEN_H - 1);
    uni_app_request_redraw();
}

void two_screen_capture_underlay()
{
    if (!two_back_underlay) {
        two_back_underlay = (uint16_t *)heap_caps_malloc(
            (size_t)SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    }
    if (two_back_underlay) {
        (void)uni_ui_copy_current_frame(two_back_underlay, SCREEN_W);
    }
}

bool game_advertising()
{
    return !state.display_device && uni_ttc_ble_is_active() &&
           !uni_ttc_ble_is_connected();
}

bool game_ble_connected()
{
    return !state.display_device && uni_ttc_ble_is_active() &&
           uni_ttc_ble_is_connected();
}

void adv_anim_timer_cb(void *)
{
    uni_app_request_redraw();
}

void adv_anim_update(bool animate)
{
    if (animate && !adv_anim_active) {
        adv_anim_start_us = (uint32_t)esp_timer_get_time();
        adv_anim_active = true;
    } else if (!animate) {
        adv_anim_active = false;
    }

    if (animate) {
        if (!adv_anim_timer) {
            esp_timer_create_args_t args = {};
            args.callback = adv_anim_timer_cb;
            args.name = "ttc_adv_anim";
            if (esp_timer_create(&args, &adv_anim_timer) != ESP_OK) {
                adv_anim_timer = nullptr;
                return;
            }
        }
        if (!esp_timer_is_active(adv_anim_timer)) {
            esp_timer_start_periodic(adv_anim_timer, ADV_ANIM_TICK_US);
        }
    } else {
        if (adv_anim_timer && esp_timer_is_active(adv_anim_timer)) {
            esp_timer_stop(adv_anim_timer);
        }
    }
}

void adv_anim_reset()
{
    if (adv_anim_timer && esp_timer_is_active(adv_anim_timer)) {
        esp_timer_stop(adv_anim_timer);
    }
    adv_anim_start_us = 0;
    adv_anim_active = false;
    adv_dots_state = 0;
}

void adv_dots_rect(int *x0, int *y0, int *x1, int *y1)
{
    const int dot_y =
        GAME_SCORE_Y +
        (uni_font_tt_score_140.line_height - ADV_DOT_SIZE) / 2;
    const int cx = SCREEN_W / 2;
    const int half_span = (ADV_DOT_COUNT - 1) * ADV_DOT_SPACING / 2;
    const int half_ring = ADV_DOT_RING / 2;
    *x0 = cx - half_span - half_ring;
    *y0 = dot_y - (ADV_DOT_RING - ADV_DOT_SIZE) / 2;
    *x1 = cx + half_span + half_ring - 1;
    *y1 = dot_y + ADV_DOT_SIZE +
          (ADV_DOT_RING - ADV_DOT_SIZE) / 2 - 1;
}

void vibro_timer_cb(void *)
{
    gpio_set_level((gpio_num_t)VIBRO_GPIO, 0);
    if (vibro_second_armed && vibro_gap_timer) {
        vibro_second_armed = false;
        esp_timer_start_once(vibro_gap_timer, 100000);
    }
}

void vibro_gap_timer_cb(void *)
{
    gpio_set_level((gpio_num_t)VIBRO_GPIO, 1);
    if (vibro_timer) {
        esp_timer_start_once(vibro_timer, 120000);
    }
}

void vibro_init()
{
    if (vibro_timer) {
        return;
    }
    gpio_config_t cfg = {};
    cfg.pin_bit_mask = 1ULL << VIBRO_GPIO;
    cfg.mode = GPIO_MODE_OUTPUT;
    cfg.pull_up_en = GPIO_PULLUP_DISABLE;
    cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    cfg.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&cfg);
    gpio_set_level((gpio_num_t)VIBRO_GPIO, 0);
    vibro_configured = true;

    esp_timer_create_args_t args = {};
    args.callback = vibro_timer_cb;
    args.name = "ttc_vibro";
    if (esp_timer_create(&args, &vibro_timer) != ESP_OK) {
        vibro_timer = nullptr;
    }
    esp_timer_create_args_t gap_args = {};
    gap_args.callback = vibro_gap_timer_cb;
    gap_args.name = "ttc_vibro_gap";
    if (esp_timer_create(&gap_args, &vibro_gap_timer) != ESP_OK) {
        vibro_gap_timer = nullptr;
    }
}

void vibro_pulse_force(uint32_t duration_ms)
{
    tt_counter_imu_vibro_suppress(duration_ms);
    vibro_init();
    if (!vibro_timer) {
        return;
    }
    vibro_second_armed = false;
    if (vibro_gap_timer) {
        esp_timer_stop(vibro_gap_timer);
    }
    gpio_set_level((gpio_num_t)VIBRO_GPIO, 1);
    esp_timer_stop(vibro_timer);
    esp_timer_start_once(vibro_timer, (uint64_t)duration_ms * 1000);
}

void vibro_double_pulse()
{
    if (!state.vibration || !ble_vibro_enabled) {
        return;
    }
    tt_counter_imu_vibro_suppress(400);
    vibro_init();
    if (!vibro_timer || !vibro_gap_timer) {
        return;
    }
    esp_timer_stop(vibro_timer);
    esp_timer_stop(vibro_gap_timer);
    vibro_second_armed = true;
    gpio_set_level((gpio_num_t)VIBRO_GPIO, 1);
    esp_timer_start_once(vibro_timer, 120000);
}

void vibro_pulse(uint32_t duration_ms)
{
    if (!state.vibration || !ble_vibro_enabled) {
        return;
    }
    vibro_pulse_force(duration_ms);
}

void vibro_off()
{
    vibro_second_armed = false;
    if (vibro_timer) {
        esp_timer_stop(vibro_timer);
    }
    if (vibro_gap_timer) {
        esp_timer_stop(vibro_gap_timer);
    }
    if (vibro_configured) {
        gpio_set_level((gpio_num_t)VIBRO_GPIO, 0);
    }
}

uint16_t ble_battery_mv_cb()
{
    uni_power_info_t power = {};
    uni_settings_get_power(&power);
    if (power.battery_mv > 0) {
        return (uint16_t)power.battery_mv;
    }
    if (power.battery_pct >= 0) {
        return (uint16_t)(3000 + power.battery_pct * 1200 / 100);
    }
    return 3700;
}

void ble_vibro_cb(uint8_t value)
{
    switch (value) {
    case 0:
        ble_vibro_enabled = false;
        tt_counter_imu_set_vibration(false);
        vibro_off();
        break;
    case 1:
        ble_vibro_enabled = true;
        tt_counter_imu_set_vibration(true);
        break;
    case 2:
        if (ble_vibro_enabled) {
            vibro_pulse_force(200);
        }
        break;
    case 3:
        if (ble_vibro_enabled) {
            vibro_pulse_force(500);
        }
        break;
    case 4:
        if (ble_vibro_enabled) {
            vibro_pulse_force(300);
        }
        break;
    default:
        break;
    }
}

void ble_conn_cb(bool connected)
{
    tt_counter_imu_set_connected(connected);
    sync_last_us = 0;
    fob_pub_valid = false;
    ttc_hid_publish_state();
    uni_app_request_redraw();
}

void ble_config_cb(uint8_t max_point, uint8_t max_serve, uint8_t max_wins,
                   bool balance)
{
    cfg_max_point = max_point;
    cfg_max_serve = max_serve;
    cfg_max_wins = max_wins;
    cfg_balance = balance;
    cfg_pending = true;
}

uint8_t game_other(uint8_t player)
{
    return player == 1 ? 2 : 1;
}

uint8_t game_inter_set_pause_remaining_sec();

void game_publish_state()
{
    if (!uni_ttc_ble_is_active()) {
        return;
    }
    uint8_t buf[16] = {};
    uint8_t flags = 0;
    if (game.match_over) {
        flags |= 0x01;
    }
    if (state.balance) {
        flags |= 0x02;
    }
    if (state.side_switch) {
        flags |= 0x04;
    }
    if (game.pending_winner != 0) {
        flags |= 0x08;
    }
    if (game.serving != 0) {
        flags |= 0x10;
    }
    if (game.inter_set_pause) {
        flags |= 0x20;
    }
    buf[0] = 1;
    buf[1] = flags;
    buf[2] = game.score_p1;
    buf[3] = game.score_p2;
    buf[4] = game.sets_p1;
    buf[5] = game.sets_p2;
    buf[6] = game.serving;
    buf[7] = (uint8_t)state.max_wins;
    buf[8] = game.initial_server;
    buf[9] = game.pending_winner;
    buf[10] = game.total_points;
    buf[11] = (uint8_t)state.max_point;
    buf[12] = (uint8_t)(sync_seq & 0xFF);
    buf[13] = (uint8_t)(sync_seq >> 8);
    buf[14] = (uint8_t)state.max_serve;
    buf[15] = game_inter_set_pause_remaining_sec();
    sync_seq++;
    uni_ttc_ble_publish_game_state(buf, sizeof(buf));
}

void ble_config_apply_pending()
{
    if (!cfg_pending) {
        return;
    }
    cfg_pending = false;
    uni_ui_note_activity();

    const uint8_t cfg_point = cfg_max_point;
    const uint8_t cfg_serve = cfg_max_serve;
    const uint8_t cfg_wins = cfg_max_wins;
    const bool cfg_bal = cfg_balance;

    bool changed = false;
    if (game.total_points == 0 && game.sets_p1 == 0 && game.sets_p2 == 0) {
        if (cfg_point >= 3 && cfg_point <= 41 &&
            state.max_point != cfg_point) {
            state.max_point = cfg_point;
            changed = true;
        }
        if (cfg_serve >= 1 && cfg_serve <= 10 &&
            state.max_serve != cfg_serve) {
            state.max_serve = cfg_serve;
            changed = true;
        }
    }
    const int wins = normalize_wins(cfg_wins);
    if (wins != state.max_wins) {
        state.max_wins = wins;
        changed = true;
    }
    if (cfg_bal != state.balance) {
        state.balance = cfg_bal;
        changed = true;
    }

    if (!changed) {
        return;
    }

    settings_save();
    refresh_wins_text();
    ESP_LOGI(TTC_TAG, "phone config: point=%d serve=%d wins=%d balance=%d",
             state.max_point, state.max_serve, state.max_wins,
             state.balance ? 1 : 0);
    if (state.game) {
        game_full_redraw();
    } else {
        uni_app_request_redraw();
    }
    game_publish_state();
}

void game_save_history()
{
    GameHistory &h = game.history[game.history_idx];
    h.score_p1 = game.score_p1;
    h.score_p2 = game.score_p2;
    h.sets_p1 = game.sets_p1;
    h.sets_p2 = game.sets_p2;
    h.serving = game.serving;
    h.initial_server = game.initial_server;
    h.match_over = game.match_over;
    game.history_idx = (uint8_t)((game.history_idx + 1) % GAME_HISTORY_SIZE);
    if (game.history_count < GAME_HISTORY_SIZE) {
        game.history_count++;
    }
}

bool game_restore_history()
{
    if (game.history_count == 0) {
        return false;
    }
    game.history_idx =
        (uint8_t)((game.history_idx + GAME_HISTORY_SIZE - 1) % GAME_HISTORY_SIZE);
    game.history_count--;
    const GameHistory &h = game.history[game.history_idx];
    game.score_p1 = h.score_p1;
    game.score_p2 = h.score_p2;
    game.sets_p1 = h.sets_p1;
    game.sets_p2 = h.sets_p2;
    game.serving = h.serving;
    game.initial_server = h.initial_server;
    game.match_over = h.match_over;
    game.total_points = (uint8_t)(game.score_p1 + game.score_p2);
    return true;
}

void game_update_serving()
{
    if (game.serving == 0) {
        return;
    }
    const int max_serve = state.max_serve > 0 ? state.max_serve : 2;
    const int deuce_start = state.max_point > 1 ? state.max_point - 1 : 1;
    if (state.balance && game.score_p1 >= deuce_start &&
        game.score_p2 >= deuce_start) {
        const uint8_t total = (uint8_t)(game.score_p1 + game.score_p2);
        game.serving = (total % 2 == 0) ? game.initial_server
                                        : game_other(game.initial_server);
    } else {
        const uint8_t pair =
            (uint8_t)((game.score_p1 + game.score_p2) / max_serve);
        game.serving = (pair % 2 == 0) ? game.initial_server
                                       : game_other(game.initial_server);
    }
}

bool game_set_won(uint8_t score, uint8_t opponent)
{
    const int max_point = state.max_point > 0 ? state.max_point : 11;
    if (score < max_point) {
        return false;
    }
    if (!state.balance) {
        return true;
    }
    if (opponent < max_point - 1) {
        return true;
    }
    if (score <= opponent) {
        return false;
    }
    return (uint8_t)(score - opponent) >= 2;
}

bool game_side_switch_due()
{
    if (state.max_wins <= 1) {
        return false;
    }
    if (!state.side_switch || !state.display_device) {
        return false;
    }
    const uint8_t half = (uint8_t)(state.max_wins / 2);
    if (game.sets_p1 != half || game.sets_p2 != half) {
        return false;
    }
    return (game.score_p1 == 5 && game.score_p2 <= 4) ||
           (game.score_p2 == 5 && game.score_p1 <= 4);
}

void game_start_new_set()
{
    game.score_p1 = 0;
    game.score_p2 = 0;
    game.total_points = 0;
    game.match_over = false;
    fob_pause_us = 0;
    two_pending_won = false;
    if (game.initial_server != 0) {
        game.initial_server = game_other(game.initial_server);
    }
    game.serving = game.initial_server;
}

bool game_pending_match_win()
{
    if (game.pending_winner != 1 && game.pending_winner != 2) {
        return false;
    }
    const uint8_t wins_needed = (uint8_t)((state.max_wins + 1) / 2);
    const uint8_t next_sets = game.pending_winner == 1
                                  ? game.sets_p1 + 1
                                  : game.sets_p2 + 1;
    return next_sets >= wins_needed;
}

bool game_should_pause_after_set_win(uint8_t winner)
{
    if (state.display_device || !state.intuitive) {
        return false;
    }
    if (winner != 1 && winner != 2) {
        return false;
    }
    const uint8_t wins_needed = (uint8_t)((state.max_wins + 1) / 2);
    const uint8_t next_sets = winner == 1 ? game.sets_p1 + 1 : game.sets_p2 + 1;
    return next_sets < wins_needed;
}

void game_begin_inter_set_pause()
{
    game.inter_set_pause = true;
    game.inter_set_pause_us = game_now_us;
    game.pause_last_sec = 60;
    tt_counter_imu_clear_points();
    game_full_redraw();
}

uint8_t game_inter_set_pause_remaining_sec()
{
    if (!game.inter_set_pause) {
        return 0;
    }
    const uint32_t elapsed_ms =
        (uint32_t)((game_now_us - game.inter_set_pause_us) / 1000u);
    if (elapsed_ms >= GAME_INTER_SET_PAUSE_MS) {
        return 0;
    }
    return (uint8_t)((GAME_INTER_SET_PAUSE_MS - elapsed_ms + 999u) / 1000u);
}

void game_handle_set_win(uint8_t winner)
{
    if (winner == 1) {
        game.sets_p1++;
    } else {
        game.sets_p2++;
    }
    const uint8_t wins_needed = (uint8_t)((state.max_wins + 1) / 2);
    if (game.sets_p1 >= wins_needed || game.sets_p2 >= wins_needed) {
        game.match_over = true;
        game.match_over_us = game_now_us;
        game.inter_set_pause = false;
    } else if (!game.inter_set_pause) {
        game_start_new_set();
    }
}

void game_finalize_pending_set()
{
    const uint8_t winner = game.pending_winner;
    if (winner == 0) {
        return;
    }
    game.pending_winner = 0;
    game.pending_us = 0;
    game_handle_set_win(winner);
    game.history_idx = 0;
    game.history_count = 0;
    game_publish_state();
    game_full_redraw();
}

void game_add_point(uint8_t player)
{
    if (game.match_over || game.serving == 0 || game.pending_winner != 0 ||
        game.inter_set_pause) {
        return;
    }
    game_save_history();
    if (player == 1) {
        game.score_p1++;
    } else {
        game.score_p2++;
    }
    game.total_points++;
    /* Пауза 5 с между очками: блокирует только начисление с пультов. */
    fob_pause_us = game_now_us ? game_now_us : 1;
    two_pending_won = false;
    game_update_serving();

    if (game_set_won(game.score_p1, game.score_p2)) {
        game.pending_winner = 1;
    } else if (game_set_won(game.score_p2, game.score_p1)) {
        game.pending_winner = 2;
    }
    if (game.pending_winner != 0) {
        game.pending_us = game_now_us;
    }
    game_publish_state();
    game_full_redraw();
}

void game_start_intuitive_imu()
{
    if (state.display_device || !state.intuitive) {
        return;
    }
    if (tt_counter_imu_start()) {
        tt_counter_imu_set_vibration(state.vibration);
        tt_counter_imu_set_connected(uni_ttc_ble_is_connected());
    } else {
        ESP_LOGW(TTC_TAG, "intuitive IMU start failed");
    }
}

void game_resume_after_inter_set_pause()
{
    if (!game.inter_set_pause) {
        return;
    }
    if (game.pending_winner != 0) {
        game_finalize_pending_set();
    }
    game.inter_set_pause = false;
    game.inter_set_pause_us = 0;
    game.pause_last_sec = 0;
    if (!game.match_over) {
        game_start_new_set();
        if (!tt_counter_imu_is_running()) {
            game_start_intuitive_imu();
        }
        tt_counter_imu_clear_points();
    }
    game_publish_state();
    game_full_redraw();
}

void game_select_serve(uint8_t player)
{
    if (game.serving != 0 || (player != 1 && player != 2)) {
        return;
    }
    uni_ui_note_activity();
    game_save_history();
    game.serving = player;
    game.initial_server = player;
    game_start_intuitive_imu();
    vibro_pulse(100);
    game_publish_state();
    game_full_redraw();
}

void game_input(uint8_t player, bool feedback)
{
    uni_ui_note_activity();
    if (game.inter_set_pause) {
        return;
    }
    if (game.serving == 0) {
        game_select_serve(player);
    } else if (!game.match_over && game.pending_winner == 0) {
        game_add_point(player);
        if (feedback) {
            vibro_pulse(player == 1 ? 300 : 100);
        }
    }
}

void game_input_phone(uint8_t player)
{
    if (game.match_over || game.pending_winner != 0 || game.inter_set_pause) {
        return;
    }
    if (phone_last_us != 0 &&
        (uint32_t)(game_now_us - phone_last_us) < PHONE_BUTTON_GATE_US) {
        return;
    }
    const uint8_t ble_player = player == 1 ? 2 : 1;
    const bool select_serve = game.serving == 0;
    const bool local_feedback =
        uni_ttc_ble_is_game_state_sync_enabled() ||
        !uni_ttc_ble_is_connected();
    phone_last_us = game_now_us;
    game_input(player, local_feedback);
    uni_ttc_ble_notify_button(ble_player);
    if (select_serve) {
        ESP_LOGI(TTC_TAG, "phone serve selected: p%u (BLE button%u)",
                 player, ble_player);
    } else {
        ESP_LOGI(TTC_TAG, "phone point p%u (BLE button%u): %u:%u sets %u:%u",
                 player, ble_player, game.score_p1, game.score_p2,
                 game.sets_p1, game.sets_p2);
    }
}

/* Локальный ввод (кнопки часов, тач, телефон, IMU) имеет приоритет над
 * ожидающим 400-мс WON с пульта: ожидание отменяется без ошибки. */
void game_local_input(uint8_t player, bool feedback)
{
    ttc_hid_cancel_pending();
    game_input(player, feedback);
}

void game_local_input_phone(uint8_t player)
{
    ttc_hid_cancel_pending();
    game_input_phone(player);
}

void game_undo()
{
    uni_ui_note_activity();
    two_pending_won = false;
    if (game.inter_set_pause) {
        return;
    }
    bool undone = false;
    if (game.pending_winner != 0) {
        game.pending_winner = 0;
        game.pending_us = 0;
        if (game_restore_history()) {
            vibro_pulse(100);
            undone = true;
        }
    } else if (game_restore_history()) {
        vibro_pulse(100);
        undone = true;
    }
    if (undone && game.serving == 0 && !state.display_device &&
        state.intuitive) {
        tt_counter_imu_stop();
    }
    if (undone) {
        fob_pause_us = 0;
        undo_msg_us = game_now_us ? game_now_us : 1;
        game_publish_state();
        game_full_redraw();
    }
}

void game_undo_phone()
{
    phone_last_us = 0;
    game_undo();
    uni_ttc_ble_notify_both();
}

void game_reset()
{
    memset(&game, 0, sizeof(game));
    fob_pause_us = 0;
    fob_error_until_us = 0;
    two_pending_won = false;
    two_pending_owner = 0;
    two_pending_fob = 0;
    two_pending_us = 0;
}

void game_start_new_match()
{
    tt_counter_imu_stop();
    undo_msg_us = 0;
    phone_last_us = 0;
    game_reset();
    uni_ui_note_activity();
    ESP_LOGI(TTC_TAG, "new match 0:0 0:0, serve unselected");
    game_publish_state();
    game_full_redraw();
}

void game_update_timers(uint32_t now_us)
{
    game_now_us = now_us;
    if (!state.game) {
        return;
    }
    if (undo_msg_us != 0 &&
        (uint32_t)(now_us - undo_msg_us) >= UNDO_MSG_US) {
        undo_msg_us = 0;
        game_full_redraw();
    }
    if (fob_error_until_us != 0 &&
        (uint32_t)(now_us - fob_error_until_us) >= FOB_ERROR_MSG_US) {
        fob_error_until_us = 0;
        game_full_redraw();
    }
    const bool side_due = game_side_switch_due();
    if (side_due && game.side_alert_us == 0) {
        game.side_alert_us = now_us;
        vibro_pulse(500);
    } else if (!side_due) {
        game.side_alert_us = 0;
    }
    const bool side_active =
        game.side_alert_us != 0 &&
        (uint32_t)(now_us - game.side_alert_us) <
            (uint32_t)GAME_SIDE_ALERT_MS * 1000u;
    if (side_active != game.side_alert_active) {
        game.side_alert_active = side_active;
        game_full_redraw();
    }

    if (game.pending_winner != 0 && !game.inter_set_pause &&
        (uint32_t)(now_us - game.pending_us) >= GAME_SET_UNDO_MS * 1000u &&
        game_should_pause_after_set_win(game.pending_winner)) {
        game_begin_inter_set_pause();
    }
    if (game.pending_winner != 0 &&
        (uint32_t)(now_us - game.pending_us) >=
            (uint32_t)GAME_SET_WIN_MS * 1000u) {
        game_finalize_pending_set();
    }
    if (game.inter_set_pause) {
        const uint8_t sec = game_inter_set_pause_remaining_sec();
        if (sec != game.pause_last_sec) {
            game.pause_last_sec = sec;
            game_full_redraw();
        }
    }
    if (game.match_over && game.match_over_us != 0 &&
        (uint32_t)(now_us - game.match_over_us) >=
            (uint32_t)GAME_RESULT_MS * 1000u) {
        game_start_new_match();
    }
}

bool game_start()
{
    const bool from_two_screen = state.two_screen;
    if (!ttc_hid_two_ready()) {
        /* В режиме «2 пульта» игра доступна только с сохранённой привязкой
         * и двумя подключёнными пультами. */
        two_screen_capture_underlay();
        state.modal = false;
        state.two_screen = true;
        state.two_reset_confirm = false;
        state.press = Press::None;
        game_parent_two_screen = false;
        two_reset_down = false;
        ESP_LOGW(TTC_TAG, "game start blocked: two fobs are not ready");
        uni_app_request_redraw();
        return false;
    }
    if (!game_back_underlay) {
        game_back_underlay = (uint16_t *)heap_caps_malloc(
            (size_t)SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    }
    if (game_back_underlay) {
        (void)uni_ui_copy_current_frame(game_back_underlay, SCREEN_W);
    }
    state.two_screen = false;
    state.two_reset_confirm = false;
    two_reset_down = false;
    game_parent_two_screen = from_two_screen;
    vibro_init();
    game_reset();
    adv_anim_reset();
    sync_seq = 0;
    phone_last_us = 0;
    ble_was_connected = false;
    battery_last_us = 0;
    sync_last_us = 0;
    undo_msg_us = 0;
    cfg_pending = false;
    ble_vibro_enabled = state.vibration;
    tt_counter_imu_stop();

    if (!state.display_device) {
        uni_ttc_ble_set_vibro_cb(ble_vibro_cb);
        uni_ttc_ble_set_battery_cb(ble_battery_mv_cb);
        uni_ttc_ble_set_conn_cb(ble_conn_cb);
        uni_ttc_ble_set_mpu_auto_cb(tt_counter_imu_apply_mpu_auto);
        uni_ttc_ble_set_config_cb(ble_config_cb);
        if (!uni_ttc_ble_acquire()) {
            ESP_LOGW(TTC_TAG, "BLE acquire failed");
        }
    }

    (void)uni_ui_boot_event();
    (void)uni_ui_pwr_event();
    state.game = true;
    state.press = Press::None;
    state.modal = false;
    game_publish_state();
    game_full_redraw();
    return true;
}

/* Свайп справа налево на экране «Два пульта»: запуск игры с анимацией
 * swap справа налево (новый игровой экран входит с правой стороны). */
bool game_start_from_two_swap()
{
    if (!state.two_screen || !ttc_hid_two_ready()) {
        return false;
    }
    if (!game_start()) {
        return false;
    }
    if (!uni_ui_swap_forward_start(TWO_SWAP_ANIM_MS)) {
        game_full_redraw();
    }
    return true;
}

/* Возврат из игры (back-свайп), если игра была запущена с экрана 2 пульта:
 * остаёмся в режиме 2 пульта и показываем родительский экран настройки. */
void game_return_to_two_screen()
{
    tt_counter_imu_stop();
    adv_anim_reset();
    uni_ttc_ble_set_conn_cb(nullptr);
    uni_ttc_ble_set_mpu_auto_cb(nullptr);
    uni_ttc_ble_set_config_cb(nullptr);
    uni_ttc_ble_release();
    ble_was_connected = false;
    undo_msg_us = 0;
    fob_error_until_us = 0;
    cfg_pending = false;
    vibro_off();
    two_pending_won = false;
    fob_pause_us = 0;
    state.game = false;
    state.press = Press::None;
    state.two_reset_confirm = false;
    state.two_screen = true;
    game_parent_two_screen = false;
    two_reset_down = false;
    game_full_redraw();
}

void game_exit_to_menu()
{
    tt_counter_imu_stop();
    adv_anim_reset();
    uni_ttc_ble_set_conn_cb(nullptr);
    uni_ttc_ble_set_mpu_auto_cb(nullptr);
    uni_ttc_ble_set_config_cb(nullptr);
    uni_ttc_ble_release();
    ble_was_connected = false;
    undo_msg_us = 0;
    fob_error_until_us = 0;
    cfg_pending = false;
    vibro_off();
    two_pending_won = false;
    fob_pause_us = 0;
    state.game = false;
    state.press = Press::None;
    state.two_reset_confirm = false;
    state.two_screen = false;
    game_parent_two_screen = false;
    two_reset_down = false;
    /* При выходе из игрового экрана режим «2 пульта» снимается на ВЫКЛ.
     * Сохранённая привязка MAC при этом остаётся. */
    if (state.hid_mode == 2) {
        state.hid_mode = 0;
        hid_pair_reset();
        settings_save();
        ttc_hid_apply();
        ESP_LOGI(TTC_TAG, "exit game: two-fob mode -> OFF");
    }
    game_full_redraw();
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

RectI hid_row_rect(int row_y)
{
    return {PANEL_X, row_y, PANEL_W, ROW_HID_H};
}

RectI hid_seg_rect(int idx, int row_y)
{
    const int seg_w = (HID_SEG_W - 2 * HID_SEG_GAP) / 3;
    return {HID_SEG_X + idx * (seg_w + HID_SEG_GAP), row_y + HID_SEG_TOP,
            seg_w, HID_SEG_H};
}

RectI grow_rect(RectI r, int pad_x, int pad_y)
{
    r.x -= pad_x;
    r.y -= pad_y;
    r.w += 2 * pad_x;
    r.h += 2 * pad_y;
    return r;
}

/* Enlarged tap zone for the 3-position HID switch: full third of the row
 * width below the status line, gaps included. */
RectI hid_seg_tap_rect(int idx, int row_y)
{
    const int cell_w = HID_SEG_W / 3;
    return {HID_SEG_X + idx * cell_w, row_y + 36, cell_w,
            ROW_HID_H - 36};
}

// ---------------------------------------------------------------------------
// Внешние HID-пульты для TTC (BLE HID клавиатура «S01», до двух подключений)
// ---------------------------------------------------------------------------

constexpr const char *HID_FOB_NAME = "S01";
constexpr size_t HID_FOB_NAME_LEN = 3;
constexpr int HID_FOB_REPORT_BYTES = 4;
constexpr int HID_RT_MAX = 2;
// Отчёты, снятые в HID TEST:
//   проигрыш        -> 00 64 40 1F
//   WON             -> 00 84 43 1F
//   отмена ввода    -> 08 F4 41 1F
const uint8_t HID_FOB_LOSE[HID_FOB_REPORT_BYTES] = {0x00, 0x64, 0x40, 0x1F};
const uint8_t HID_FOB_WON[HID_FOB_REPORT_BYTES] = {0x00, 0x84, 0x43, 0x1F};
const uint8_t HID_FOB_UNDO[HID_FOB_REPORT_BYTES] = {0x08, 0xF4, 0x41, 0x1F};
/* Дублирующие коды тех же кнопок (другая рассылка S01): */
const uint8_t HID_FOB_LOSE_ALT[HID_FOB_REPORT_BYTES] = {0x08, 0xF9, 0x01, 0x00};
const uint8_t HID_FOB_WON_ALT[HID_FOB_REPORT_BYTES] = {0x08, 0xF9, 0x71, 0x3E};
constexpr uint32_t HID_FOB_RADIO_RETRY_US = 3 * 1000 * 1000;
/* Same 4-byte report repeated with no other report in between: if the gap is
 * short it is key repeat/hold; if longer it is a fresh press (undo button
 * sends a single report per press and has no release/intermediate). */
constexpr uint32_t HID_FOB_REPEAT_US = 150000;

enum {
    HID_FOB_WON_BTN = 0,
    HID_FOB_LOSE_BTN = 1,
    HID_FOB_UNDO_BTN = 2,
    HID_FOB_UNKNOWN_BTN = 3,
};

struct HidRuntime {
    bool used;
    uint8_t bda[6];
    uint32_t report_count;
    uint8_t last_bytes[HID_FOB_REPORT_BYTES];
    bool last_valid;
    uint32_t last_us;
};

struct HidCache {
    int link_count;
    uint8_t links[HID_RT_MAX][6];
    uint8_t batteries[HID_RT_MAX];
    bool connecting;
    uint8_t connecting_bda[6];
};

struct FobLowState {
    bool low;
    bool active;
    uint8_t percent;
    uint8_t color;
    bool red;
    uint8_t warned_percent;
    uint32_t shown_us;
};

HidRuntime hid_rt[HID_RT_MAX];
HidCache hid_cache;
FobLowState fob_low[2];

bool hid_host_active;
bool hid_host_error;
uint32_t hid_radio_retry_us;
uint8_t hid_link_state;  // 0 — выкл, 1 — поиск/подключение, 2 — готово (1) / S01 (2)

char hid_two_hint[48];
uint32_t hid_two_hint_us;
bool fob_pub_valid;
uint8_t fob_last_pub[22];
uint32_t two_view_sig_last;
bool two_view_sig_valid;
uint32_t menu_view_sig_last;
bool menu_view_sig_valid;

const char *const HID_COLOR_NAMES[HID_COLOR_COUNT] = {
    "Белый", "Оранжевый", "Чёрный", "Розовый"};
const char *const HID_COLOR_ON_FOB[HID_COLOR_COUNT] = {
    "на белом пульте", "на оранжевом пульте", "на чёрном пульте",
    "на розовом пульте"};

const char *hid_color_name(uint8_t color)
{
    return color < HID_COLOR_COUNT ? HID_COLOR_NAMES[color]
                                   : HID_COLOR_NAMES[HID_COLOR_WHITE];
}

uint16_t hid_color_swatch(uint8_t color)
{
    switch (color) {
    case HID_COLOR_ORANGE:
        return COL_FOB_ORANGE;
    case HID_COLOR_BLACK:
        return COL_FOB_BLACK;
    case HID_COLOR_PINK:
        return COL_FOB_PINK;
    default:
        return COL_FOB_WHITE;
    }
}

uint16_t hid_color_fg(uint8_t color)
{
    return color == HID_COLOR_BLACK ? UI_COLOR_FG : COL_FOB_DARK_TEXT;
}

void hid_pair_reset()
{
    state.hid_pair_stage = HID_PAIR_COLOR1;
    state.hid_pair_color1 = HID_COLOR_WHITE;
    state.hid_pair_color2 = HID_COLOR_ORANGE;
    memset(state.hid_pair_mac1, 0, 6);
    hid_two_hint_us = 0;
}

bool hid_fob_name(const char *name)
{
    return name && strncmp(name, HID_FOB_NAME, HID_FOB_NAME_LEN) == 0;
}

void hid_rt_clear()
{
    memset(hid_rt, 0, sizeof(hid_rt));
}

HidRuntime *hid_rt_find(const uint8_t *bda, bool create)
{
    for (int i = 0; i < HID_RT_MAX; i++) {
        if (hid_rt[i].used && mac_equal(hid_rt[i].bda, bda)) {
            return &hid_rt[i];
        }
    }
    if (!create) {
        return nullptr;
    }
    for (int i = 0; i < HID_RT_MAX; i++) {
        if (!hid_rt[i].used) {
            memset(&hid_rt[i], 0, sizeof(hid_rt[i]));
            hid_rt[i].used = true;
            memcpy(hid_rt[i].bda, bda, 6);
            hid_rt[i].report_count = 0;
            return &hid_rt[i];
        }
    }
    return nullptr;
}

void hid_cache_clear()
{
    memset(&hid_cache, 0, sizeof(hid_cache));
    for (int i = 0; i < HID_RT_MAX; i++) {
        hid_cache.batteries[i] = 0xFF;
    }
}

bool hid_cache_has(const uint8_t *bda);
bool hid_cache_connecting(const uint8_t *bda);

uint8_t hid_cache_battery(const uint8_t *bda)
{
    for (int i = 0; i < hid_cache.link_count && i < HID_RT_MAX; i++) {
        if (mac_equal(hid_cache.links[i], bda)) {
            return hid_cache.batteries[i];
        }
    }
    return 0xFF;
}

uint8_t hid_cache_battery_any()
{
    for (int i = 0; i < hid_cache.link_count && i < HID_RT_MAX; i++) {
        if (hid_cache.batteries[i] != 0xFF) {
            return hid_cache.batteries[i];
        }
    }
    return 0xFF;
}

void fob_low_apply_slot(int slot, bool low, uint8_t pct, uint8_t color,
                        bool red, uint32_t now_us)
{
    FobLowState &s = fob_low[slot];
    bool redraw = false;
    if (!low) {
        if (s.low || s.active) {
            redraw = true;
        }
        s.low = false;
        s.active = false;
        s.warned_percent = 0xFF;
        if (redraw) {
            game_full_redraw();
        }
        return;
    }
    const bool changed = !s.low || s.warned_percent != pct;
    s.low = true;
    s.percent = pct;
    s.color = color;
    s.red = red;
    if (now_us == 0) {
        now_us = 1;
    }
    if (changed) {
        redraw = true;
        s.active = true;
        s.warned_percent = pct;
        s.shown_us = now_us;
    } else if (s.active) {
        if ((uint32_t)(now_us - s.shown_us) >= FOB_LOW_SHOW_US) {
            s.active = false;
            redraw = true;
        }
    } else if ((uint32_t)(now_us - s.shown_us) >= FOB_LOW_REPEAT_US) {
        s.active = true;
        s.shown_us = now_us;
        redraw = true;
    }
    if (redraw) {
        game_full_redraw();
    }
}

void ttc_hid_update_low_battery(uint32_t now_us)
{
    bool low0 = false;
    bool low1 = false;
    uint8_t p0 = 0;
    uint8_t p1 = 0;
    uint8_t c0 = 0;
    uint8_t c1 = 0;
    bool red0 = false;
    if (state.hid_mode == 1) {
        const uint8_t b = hid_cache_battery_any();
        if (b != 0xFF && b < FOB_LOW_THRESHOLD) {
            low0 = true;
            p0 = b;
            red0 = true;
        }
    } else if (state.hid_mode == 2 && state.hid_map_valid) {
        const uint8_t b1 = hid_cache_battery(state.hid_map_fob1);
        if (hid_cache_has(state.hid_map_fob1) && b1 != 0xFF &&
            b1 < FOB_LOW_THRESHOLD) {
            low0 = true;
            p0 = b1;
            c0 = state.hid_color1;
        }
        const uint8_t b2 = hid_cache_battery(state.hid_map_fob2);
        if (hid_cache_has(state.hid_map_fob2) && b2 != 0xFF &&
            b2 < FOB_LOW_THRESHOLD) {
            low1 = true;
            p1 = b2;
            c1 = state.hid_color2;
        }
    }
    fob_low_apply_slot(0, low0, p0, c0, red0, now_us);
    fob_low_apply_slot(1, low1, p1, c1, false, now_us);
}

bool hid_cache_has(const uint8_t *bda);
bool hid_cache_connecting(const uint8_t *bda);

uint32_t view_hash_mix(uint32_t h, uint32_t v)
{
    h ^= v;
    h *= 16777619u;
    return h;
}

/* Динамический текст экрана «Два пульта» и строки HID в меню рисуется
 * напрямую через ui.font(), поэтому при любом изменении состояния делаем
 * полный redraw: иначе остаются хвосты старых глифов (ghost-артефакты). */
void ttc_hid_check_view_redraw(uint32_t now_us)
{
    if (state.game) {
        two_view_sig_valid = false;
        menu_view_sig_valid = false;
        return;
    }
    if (state.two_screen) {
        uint32_t h = 2166136261u;
        h = view_hash_mix(h, state.hid_ab_mode);
        h = view_hash_mix(h, state.hid_map_valid ? 1u : 0u);
        h = view_hash_mix(h, state.hid_pair_stage);
        h = view_hash_mix(h, state.hid_pair_color1);
        h = view_hash_mix(h, state.hid_pair_color2);
        h = view_hash_mix(h, state.hid_color1);
        h = view_hash_mix(h, state.hid_color2);
        const bool pair_mac_set = !mac_is_zero(state.hid_pair_mac1);
        h = view_hash_mix(h, pair_mac_set ? 1u : 0u);
        h = view_hash_mix(h, (uint32_t)hid_cache.link_count);
        h = view_hash_mix(h, hid_cache.connecting ? 1u : 0u);
        for (int i = 0; i < hid_cache.link_count && i < HID_RT_MAX; i++) {
            h = view_hash_mix(h, (uint32_t)hid_cache.links[i][0] |
                                     ((uint32_t)hid_cache.links[i][1] << 8) |
                                     ((uint32_t)hid_cache.links[i][5] << 16));
        }
        h = view_hash_mix(h,
                          pair_mac_set && hid_cache_has(state.hid_pair_mac1)
                              ? 1u
                              : 0u);
        h = view_hash_mix(
            h,
            pair_mac_set && hid_cache_connecting(state.hid_pair_mac1) ? 1u
                                                                    : 0u);
        h = view_hash_mix(
            h, state.hid_map_valid && hid_cache_has(state.hid_map_fob1) ? 1u
                                                                        : 0u);
        h = view_hash_mix(
            h, state.hid_map_valid && hid_cache_has(state.hid_map_fob2) ? 1u
                                                                        : 0u);
        const bool hint_active =
            hid_two_hint_us != 0 &&
            (uint32_t)(now_us - hid_two_hint_us) < FOB_HINT_US;
        h = view_hash_mix(h, hint_active ? 1u : 0u);
        h = view_hash_mix(h, state.two_reset_confirm ? 1u : 0u);
        if (!two_view_sig_valid || h != two_view_sig_last) {
            two_view_sig_last = h;
            two_view_sig_valid = true;
            game_full_redraw();
        }
        menu_view_sig_valid = false;
        return;
    }
    two_view_sig_valid = false;
    uint32_t mh = 2166136261u;
    mh = view_hash_mix(mh, state.hid_mode);
    mh = view_hash_mix(mh, hid_link_state);
    mh = view_hash_mix(mh, state.hid_map_valid ? 1u : 0u);
    mh = view_hash_mix(mh, ttc_hid_two_connected() ? 1u : 0u);
    if (!menu_view_sig_valid || mh != menu_view_sig_last) {
        menu_view_sig_last = mh;
        menu_view_sig_valid = true;
        game_full_redraw();
    }
}

bool hid_cache_has(const uint8_t *bda)
{
    for (int i = 0; i < hid_cache.link_count && i < HID_RT_MAX; i++) {
        if (mac_equal(hid_cache.links[i], bda)) {
            return true;
        }
    }
    return false;
}

bool hid_cache_connecting(const uint8_t *bda)
{
    return hid_cache.connecting && mac_equal(hid_cache.connecting_bda, bda);
}

void hid_format_mac(char *out, size_t out_size, const uint8_t *bda)
{
    snprintf(out, out_size, "%02X:%02X:%02X:%02X:%02X:%02X", bda[0], bda[1],
             bda[2], bda[3], bda[4], bda[5]);
}

void ttc_hid_configure_targets()
{
    if (state.hid_mode == 1) {
        uni_hid_host_set_targets(nullptr, 0, 1);
        return;
    }
    if (state.hid_mode != 2) {
        return;
    }
    if (state.hid_map_valid) {
        uni_hid_target_t targets[2] = {};
        memcpy(targets[0].bda, state.hid_map_fob1, 6);
        memcpy(targets[1].bda, state.hid_map_fob2, 6);
        uni_hid_host_set_targets(targets, 2, 0);
    } else if (!mac_is_zero(state.hid_pair_mac1)) {
        uni_hid_target_t target = {};
        memcpy(target.bda, state.hid_pair_mac1, 6);
        uni_hid_host_set_targets(&target, 1, 1);
    } else {
        uni_hid_host_set_targets(nullptr, 0, 2);
    }
}

void ttc_hid_release()
{
    if (hid_host_active) {
        uni_hid_host_set_notify_cb(nullptr);
        uni_hid_host_release_async();
    }
    hid_host_active = false;
    hid_host_error = false;
    hid_rt_clear();
    hid_cache_clear();
    hid_radio_retry_us = 0;
    hid_link_state = 0;
    two_pending_won = false;
    hid_two_hint_us = 0;
    fob_pub_valid = false;
}

void ttc_hid_apply()
{
    // HID-хост (central) и uni_ttcounter_ble (peripheral) работают на общем
    // BLE-стеке (uni_ble_core), поэтому режимы 1/2 доступны и в
    // «Смарт-часы», и в «Телефон».
    const bool want = state.hid_mode == 1 || state.hid_mode == 2;
    if (want && !state.display_device) {
        // Телефон + пульт(и): HID-хост поднимет общий стек и заберёт
        // внутреннюю память, после чего стек задачи ttc_ble может не найтись —
        // создаём задачу заранее, до старта BLE.
        if (!uni_ttc_ble_prepare()) {
            ESP_LOGW(TTC_TAG, "TTC BLE task prepare failed");
        }
    }
    if (want) {
        ttc_hid_configure_targets();
        if (!hid_host_active) {
            hid_rt_clear();
            hid_cache_clear();
            hid_radio_retry_us = 0;
            hid_host_error = false;
            hid_link_state = 1;
            if (uni_hid_host_try_acquire()) {
                hid_host_active = true;
                ttc_hid_configure_targets();
                ESP_LOGI(TTC_TAG, "HID mode %u: host acquired",
                         (unsigned)state.hid_mode);
            } else {
                ESP_LOGI(TTC_TAG, "HID host busy, retry in poll");
            }
        }
    } else if (hid_host_active) {
        ttc_hid_release();
        ESP_LOGI(TTC_TAG, "HID mode off: host release requested");
    } else {
        hid_link_state = 0;
        hid_host_error = false;
        hid_cache_clear();
        two_pending_won = false;
    }
}

void ttc_hid_shutdown()
{
    ttc_hid_release();
    hid_pair_reset();
    state.two_reset_confirm = false;
    hid_link_state = 0;
}

void ttc_hid_publish_state()
{
    if (!uni_ttc_ble_is_active()) {
        fob_pub_valid = false;
        return;
    }
    uint8_t buf[22] = {};
    uint8_t ws = 0;
    uint8_t ys = 0;
    buf[0] = 1;
    buf[1] = (uint8_t)((state.hid_mode & 0x03) |
                       ((state.hid_ab_mode & 0x01) << 2) |
                       (state.hid_map_valid ? (1u << 3) : 0u));
    if (state.hid_mode == 2 && state.hid_map_valid) {
        if (hid_cache_has(state.hid_map_fob1)) {
            ws = 3;
        } else if (hid_cache_connecting(state.hid_map_fob1)) {
            ws = 2;
        } else {
            ws = 1;
        }
        if (hid_cache_has(state.hid_map_fob2)) {
            ys = 3;
        } else if (hid_cache_connecting(state.hid_map_fob2)) {
            ys = 2;
        } else {
            ys = 1;
        }
    } else if (state.hid_mode == 1) {
        ws = hid_cache.link_count > 0 ? 3 : (hid_host_active ? 1 : 0);
    }
    buf[2] = ws;
    buf[3] = ys;
    buf[16] = fob_input_error_code;
    buf[17] = (uint8_t)(fob_input_error_seq & 0xFF);
    buf[18] = (uint8_t)((fob_input_error_seq >> 8) & 0xFF);
    buf[19] = 0;
    buf[20] = 0xFF;
    buf[21] = 0xFF;
    if (state.hid_mode == 2 && state.hid_map_valid) {
        memcpy(&buf[4], state.hid_map_fob1, 6);
        memcpy(&buf[10], state.hid_map_fob2, 6);
        buf[19] = (uint8_t)((state.hid_color1 & 0x03) |
                            ((state.hid_color2 & 0x03) << 2));
        buf[20] = hid_cache_battery(state.hid_map_fob1);
        buf[21] = hid_cache_battery(state.hid_map_fob2);
    } else if (state.hid_mode == 1) {
        buf[20] = hid_cache_battery_any();
    }
    if (fob_pub_valid && memcmp(buf, fob_last_pub, sizeof(buf)) == 0) {
        return;
    }
    if (uni_ttc_ble_publish_fob_state(buf, sizeof(buf))) {
        memcpy(fob_last_pub, buf, sizeof(buf));
        fob_pub_valid = true;
    }
}

void ttc_hid_player_input(uint8_t player)
{
    if (state.display_device) {
        game_input(player, true);
    } else {
        game_input_phone(player);
    }
}

void ttc_hid_undo_input()
{
    if (state.display_device) {
        game_undo();
    } else {
        game_undo_phone();
    }
}

void ttc_hid_cancel_pending()
{
    if (two_pending_won) {
        two_pending_won = false;
        two_pending_owner = 0;
        two_pending_fob = 0;
        two_pending_us = 0;
    }
}

bool ttc_hid_two_ready()
{
    if (state.hid_mode != 2) {
        return true;
    }
    if (!state.hid_map_valid || !hid_host_active) {
        return false;
    }
    return hid_cache_has(state.hid_map_fob1) &&
           hid_cache_has(state.hid_map_fob2);
}

bool ttc_hid_two_connected()
{
    return state.hid_map_valid && hid_cache_has(state.hid_map_fob1) &&
           hid_cache_has(state.hid_map_fob2);
}

void ttc_hid_two_error(uint32_t now_us)
{
    ttc_hid_cancel_pending();
    fob_input_error_code = 1;
    fob_input_error_seq++;
    fob_error_until_us = now_us ? now_us : 1;
    vibro_double_pulse();
    hid_two_hint_us = 0;
    ESP_LOGW(TTC_TAG, "HID two-fob: WON conflict -> input error");
    ttc_hid_publish_state();
    game_full_redraw();
}

void ttc_hid_reset_mapping()
{
    hid_mapping_clear_nvs();
    state.hid_map_valid = false;
    state.hid_color1 = HID_COLOR_WHITE;
    state.hid_color2 = HID_COLOR_ORANGE;
    memset(state.hid_map_fob1, 0, 6);
    memset(state.hid_map_fob2, 0, 6);
    hid_pair_reset();
    ttc_hid_cancel_pending();
    ttc_hid_configure_targets();
    fob_pub_valid = false;
    ESP_LOGI(TTC_TAG, "HID two-fob: MAC mapping cleared");
    two_view_sig_valid = false;
    game_full_redraw();
}

uint8_t ttc_hid_two_player_for(uint8_t fob_slot, uint8_t button)
{
    if (state.hid_ab_mode == 1) {
        return fob_slot == HID_FOB_SLOT1 ? 1 : 2;
    }
    if (fob_slot == HID_FOB_SLOT1) {
        return button == HID_FOB_WON_BTN ? 1 : 2;
    }
    return button == HID_FOB_WON_BTN ? 2 : 1;
}

void ttc_hid_two_press(uint8_t fob_slot, uint8_t button, uint32_t now_us)
{
    now_us = now_us ? now_us : 1;
    if (button == HID_FOB_UNDO_BTN) {
        if (two_pending_won) {
            ttc_hid_cancel_pending();
            return;
        }
        ttc_hid_undo_input();
        return;
    }
    if (button != HID_FOB_WON_BTN && button != HID_FOB_LOSE_BTN) {
        return;
    }
    if (two_pending_won) {
        /* Режим B: WON с другого пульта в пределах 400 мс — ошибка ввода.
         * Остальные нажатия в окне ожидания игнорируются. */
        if (state.hid_ab_mode == 1 && button == HID_FOB_WON_BTN &&
            fob_slot != two_pending_fob) {
            ttc_hid_two_error(now_us);
        }
        return;
    }
    if (game.match_over || game.pending_winner != 0 || game.inter_set_pause) {
        return;
    }
    if (game.serving == 0) {
        /* Выбор подачи обрабатывается сразу и паузу не запускает. */
        ttc_hid_player_input(ttc_hid_two_player_for(fob_slot, button));
        return;
    }
    if (fob_pause_us != 0 &&
        (uint32_t)(now_us - fob_pause_us) < FOB_PAUSE_US) {
        return;  // пауза 5 с: молча игнорируем начисление очка с пультов
    }
    if (state.hid_ab_mode == 0) {
        ttc_hid_player_input(ttc_hid_two_player_for(fob_slot, button));
        return;
    }
    /* Режим B: WON подтверждается окном 400 мс, LOST засчитывается сразу. */
    const uint8_t owner = fob_slot == HID_FOB_SLOT1 ? 1 : 2;
    if (button == HID_FOB_LOSE_BTN) {
        ttc_hid_player_input(owner);
        return;
    }
    two_pending_won = true;
    two_pending_owner = owner;
    two_pending_fob = fob_slot;
    two_pending_us = now_us;
    ESP_LOGI(TTC_TAG, "HID two-fob: WON p%u pending 400 ms", owner);
}

void ttc_hid_two_update_pending(uint32_t now_us)
{
    if (!two_pending_won) {
        return;
    }
    if (!state.game || state.hid_mode != 2) {
        ttc_hid_cancel_pending();
        return;
    }
    now_us = now_us ? now_us : 1;
    if ((uint32_t)(now_us - two_pending_us) < FOB_WON_WINDOW_US) {
        return;
    }
    const uint8_t owner = two_pending_owner;
    ttc_hid_cancel_pending();
    if (!game.match_over && game.pending_winner == 0 &&
        !game.inter_set_pause && game.serving != 0) {
        ESP_LOGI(TTC_TAG, "HID two-fob: WON p%u confirmed", owner);
        ttc_hid_player_input(owner);
    }
}

uint8_t ttc_hid_classify(const uint8_t bytes[4])
{
    if (memcmp(bytes, HID_FOB_WON, 4) == 0 ||
        memcmp(bytes, HID_FOB_WON_ALT, 4) == 0) {
        return HID_FOB_WON_BTN;
    }
    if (memcmp(bytes, HID_FOB_LOSE, 4) == 0 ||
        memcmp(bytes, HID_FOB_LOSE_ALT, 4) == 0) {
        return HID_FOB_LOSE_BTN;
    }
    if (memcmp(bytes, HID_FOB_UNDO, 4) == 0) {
        return HID_FOB_UNDO_BTN;
    }
    return HID_FOB_UNKNOWN_BTN;
}

void ttc_hid_identify_press(const uint8_t *bda, uint32_t now_us)
{
    if (!state.two_screen || state.hid_mode != 2 || state.game ||
        state.hid_map_valid) {
        return;
    }
    if (hid_cache.link_count < 1) {
        return;
    }
    /* В шагах выбора цвета нажатия пультов игнорируются: сначала цвет. */
    if (state.hid_pair_stage == HID_PAIR_COLOR1 ||
        state.hid_pair_stage == HID_PAIR_COLOR2) {
        return;
    }
    if (state.hid_pair_stage == HID_PAIR_PRESS1) {
        memcpy(state.hid_pair_mac1, bda, 6);
        state.hid_pair_stage = HID_PAIR_COLOR2;
        hid_two_hint_us = 0;
        ttc_hid_configure_targets();
        char mac[24] = {};
        hid_format_mac(mac, sizeof(mac), bda);
        ESP_LOGI(TTC_TAG, "HID two-fob: fob 1 detected %s color=%s", mac,
                 hid_color_name(state.hid_pair_color1));
        fob_pub_valid = false;
        two_view_sig_valid = false;
        game_full_redraw();
        return;
    }
    if (state.hid_pair_stage != HID_PAIR_PRESS2) {
        return;
    }
    if (hid_cache.link_count < 2) {
        return;
    }
    if (mac_equal(bda, state.hid_pair_mac1)) {
        snprintf(hid_two_hint, sizeof(hid_two_hint),
                 "Это уже пульт 1");
        hid_two_hint_us = (now_us ? now_us : 1);
        two_view_sig_valid = false;
        game_full_redraw();
        return;
    }
    memcpy(state.hid_map_fob1, state.hid_pair_mac1, 6);
    memcpy(state.hid_map_fob2, bda, 6);
    state.hid_color1 = state.hid_pair_color1;
    state.hid_color2 = state.hid_pair_color2;
    state.hid_map_valid = true;
    state.hid_pair_stage = HID_PAIR_COLOR1;
    memset(state.hid_pair_mac1, 0, 6);
    hid_mapping_save(state.hid_map_fob1, state.hid_map_fob2,
                     state.hid_color1, state.hid_color2);
    hid_two_hint_us = 0;
    ttc_hid_configure_targets();
    char mac1[24] = {};
    char mac2[24] = {};
    hid_format_mac(mac1, sizeof(mac1), state.hid_map_fob1);
    hid_format_mac(mac2, sizeof(mac2), state.hid_map_fob2);
    ESP_LOGI(TTC_TAG,
             "HID two-fob: mapping saved %s=%s %s=%s",
             hid_color_name(state.hid_color1), mac1,
             hid_color_name(state.hid_color2), mac2);
    fob_pub_valid = false;
    two_view_sig_valid = false;
    game_full_redraw();
}

uint8_t ttc_hid_classify_game(const uni_hid_link_t &l, uint32_t now_us,
                              const uint8_t bytes[4])
{
    const uint8_t btn = ttc_hid_classify(bytes);
    if (btn == HID_FOB_UNKNOWN_BTN) {
        return btn;
    }
    if (state.hid_mode == 1) {
        if (btn == HID_FOB_WON_BTN) {
            ESP_LOGI(TTC_TAG, "HID fob: WON -> player 1");
            ttc_hid_player_input(1);
        } else if (btn == HID_FOB_LOSE_BTN) {
            ESP_LOGI(TTC_TAG, "HID fob: проигрыш -> player 2");
            ttc_hid_player_input(2);
        } else {
            ESP_LOGI(TTC_TAG, "HID fob: отмена ввода");
            ttc_hid_undo_input();
        }
        return btn;
    }
    if (state.hid_mode == 2 && state.hid_map_valid) {
        int slot = -1;
        if (mac_equal(l.bda, state.hid_map_fob1)) {
            slot = HID_FOB_SLOT1;
        } else if (mac_equal(l.bda, state.hid_map_fob2)) {
            slot = HID_FOB_SLOT2;
        }
        if (slot >= 0) {
            ttc_hid_two_press((uint8_t)slot, btn, now_us);
        }
    }
    return btn;
}

bool ttc_hid_consume_report(const uni_hid_link_t &l, uint32_t now_us,
                            uint8_t out[4], bool *is_press)
{
    HidRuntime *rt = hid_rt_find(l.bda, true);
    if (!rt) {
        return false;
    }
    *is_press = false;
    if (l.report_count == rt->report_count) {
        return false;
    }
    const bool fresh = l.report_count > rt->report_count;
    rt->report_count = l.report_count;
    if (!fresh) {
        rt->last_valid = false;
        rt->last_us = 0;
        return false;
    }
    if (l.report_len < HID_FOB_REPORT_BYTES) {
        return false;
    }
    uint8_t bytes[HID_FOB_REPORT_BYTES] = {};
    memcpy(bytes, l.report_data, sizeof(bytes));
    const bool same = rt->last_valid &&
                      memcmp(bytes, rt->last_bytes, sizeof(bytes)) == 0;
    const uint32_t gap_us =
        rt->last_us ? (uint32_t)(now_us - rt->last_us) : 0xFFFFFFFFu;
    memcpy(rt->last_bytes, bytes, sizeof(bytes));
    rt->last_valid = true;
    rt->last_us = now_us ? now_us : 1;
    if (same && gap_us < HID_FOB_REPEAT_US) {
        return false;  // удержание/повтор того же отчёта
    }
    bool any = false;
    for (int i = 0; i < HID_FOB_REPORT_BYTES; i++) {
        if (bytes[i] != 0) {
            any = true;
        }
    }
    if (!any) {
        return false;  // release/нулевой отчёт
    }
    memcpy(out, bytes, HID_FOB_REPORT_BYTES);
    *is_press = true;
    return true;
}

void ttc_hid_update_ready_state()
{
    if (state.hid_mode == 1) {
        hid_link_state = hid_cache.link_count > 0 ? 2 : 1;
        return;
    }
    if (state.hid_mode == 2) {
        if (!hid_host_active || hid_host_error) {
            hid_link_state = 1;
        } else if (ttc_hid_two_ready()) {
            hid_link_state = 2;
        } else {
            hid_link_state = 1;
        }
        return;
    }
    hid_link_state = 0;
}

void ttc_hid_poll(uint32_t now_us)
{
    if (state.hid_mode != 1 && state.hid_mode != 2) {
        if (hid_host_active) {
            ttc_hid_release();
        }
        hid_host_error = false;
        hid_link_state = 0;
        hid_cache_clear();
        hid_rt_clear();
        two_pending_won = false;
        ttc_hid_update_low_battery(now_us);
        ttc_hid_check_view_redraw(now_us);
        return;
    }
    if (!state.game) {
        ttc_hid_cancel_pending();
    }
    if (!hid_host_active) {
        // Wait for a previous stop to finish before acquiring again.
        if (hid_radio_retry_us != 0 &&
            (int32_t)(now_us - hid_radio_retry_us) < 0) {
            hid_link_state = 1;
            hid_cache_clear();
            ttc_hid_update_low_battery(now_us);
            ttc_hid_check_view_redraw(now_us);
            ttc_hid_publish_state();
            return;
        }
        hid_radio_retry_us = 0;
        if (!uni_hid_host_try_acquire()) {
            hid_link_state = 1;
            hid_cache_clear();
            ttc_hid_update_low_battery(now_us);
            ttc_hid_check_view_redraw(now_us);
            ttc_hid_publish_state();
            return;
        }
        hid_host_active = true;
        hid_host_error = false;
        hid_rt_clear();
        hid_cache_clear();
        ttc_hid_configure_targets();
        hid_link_state = 1;
        ESP_LOGI(TTC_TAG, "HID mode %u: host acquired (poll)",
                 (unsigned)state.hid_mode);
    }
    uni_hid_snapshot_t snap;
    uni_hid_host_get(&snap);

    if (snap.state == UNI_HID_STATE_ERROR) {
        // Do not release+acquire synchronously in the layout path: request
        // an async stop and retry after a delay.
        ttc_hid_release();
        hid_link_state = 1;
        hid_host_error = true;
        hid_radio_retry_us = (now_us ? now_us : 1) + HID_FOB_RADIO_RETRY_US;
        ttc_hid_update_low_battery(now_us);
        ttc_hid_check_view_redraw(now_us);
        ttc_hid_publish_state();
        return;
    }
    hid_host_error = false;
    hid_radio_retry_us = 0;

    /* Сначала закрываем окно 400 мс по уже идущему WON, затем обрабатываем
     * новые отчёты: отчёт, пришедший после 400 мс, не должен считаться
     * конфликтом. */
    if (state.game && state.hid_mode == 2) {
        ttc_hid_two_update_pending(now_us);
    }

    hid_cache_clear();
    hid_cache.connecting = snap.connecting;
    memcpy(hid_cache.connecting_bda, snap.connecting_bda, 6);
    for (int i = 0; i < snap.link_count && hid_cache.link_count < HID_RT_MAX;
         i++) {
        const uni_hid_link_t &l = snap.links[i];
        const int ci = hid_cache.link_count;
        memcpy(hid_cache.links[ci], l.bda, 6);
        hid_cache.batteries[ci] = l.battery;
        hid_cache.link_count++;
    }
    ttc_hid_update_low_battery(now_us);

    bool seen[HID_RT_MAX] = {};
    for (int i = 0; i < snap.link_count; i++) {
        const uni_hid_link_t &l = snap.links[i];
        if (!l.used || !hid_fob_name(l.name)) {
            continue;
        }
        int rti = -1;
        for (int r = 0; r < HID_RT_MAX; r++) {
            if (hid_rt[r].used && mac_equal(hid_rt[r].bda, l.bda)) {
                rti = r;
                break;
            }
        }
        if (rti < 0) {
            HidRuntime *rt = hid_rt_find(l.bda, true);
            if (!rt) {
                continue;
            }
            for (int r = 0; r < HID_RT_MAX; r++) {
                if (&hid_rt[r] == rt) {
                    rti = r;
                    break;
                }
            }
        }
        if (rti >= 0) {
            seen[rti] = true;
        }
        uint8_t bytes[HID_FOB_REPORT_BYTES] = {};
        bool press = false;
        if (!ttc_hid_consume_report(l, now_us, bytes, &press) || !press) {
            continue;
        }
        if (state.game) {
            ttc_hid_classify_game(l, now_us, bytes);
        } else if (state.hid_mode == 2 && state.two_screen) {
            ttc_hid_identify_press(l.bda, now_us);
        }
    }
    for (int r = 0; r < HID_RT_MAX; r++) {
        if (hid_rt[r].used && !seen[r]) {
            memset(&hid_rt[r], 0, sizeof(hid_rt[r]));
        }
    }

    ttc_hid_update_ready_state();
    ttc_hid_check_view_redraw(now_us);
    ttc_hid_publish_state();
}

void ttc_hid_set_mode(uint8_t mode)
{
    if (mode > 2 || state.hid_mode == mode) {
        return;
    }
    if (mode == 2) {
        if (state.hid_mode != 2) {
            hid_pair_reset();
        }
    } else {
        hid_pair_reset();
        state.two_screen = false;
        state.two_reset_confirm = false;
    }
    state.hid_mode = mode;
    settings_save();
    ttc_hid_apply();
    game_full_redraw();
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

RectI modal_side_rect()
{
    return {MODAL_BTN_X, MODAL_SIDE_Y, MODAL_BTN_W, MODAL_BTN_H};
}

RectI modal_back_rect()
{
    return {MODAL_BTN_X, MODAL_BACK_Y, MODAL_ACTION_W, MODAL_BACK_H};
}

RectI modal_game_rect()
{
    return {MODAL_BTN_X + MODAL_BTN_W - MODAL_ACTION_W, MODAL_BACK_Y,
            MODAL_ACTION_W, MODAL_BACK_H};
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

bool wins_slider_enabled()
{
    return state.display_device;
}

void draw_slider(UiBuilder &ui, const RectI &r, int value)
{
    const bool enabled = wins_slider_enabled();
    ui.slider(r.x, r.y, r.w, r.h, WINS_MIN, WINS_MAX, value, UI_COLOR_DIM,
              enabled ? UI_COLOR_GREEN : COL_SLIDER_OFF,
              enabled ? UI_COLOR_FG : COL_SLIDER_OFF_THUMB);
}

void draw_centered(UiBuilder &ui, const uni_font_t *font, int y,
                   uint16_t color, const char *text)
{
    const int width = ui.font_width(font, text);
    ui.font(font, (SCREEN_W - width) / 2, y, color, text);
}

void draw_at_center_x(UiBuilder &ui, const uni_font_t *font, int cx, int y,
                      uint16_t color, const char *text)
{
    const int width = ui.font_width(font, text);
    ui.font(font, cx - width / 2, y, color, text);
}

void draw_page1(UiBuilder &ui, int scroll)
{
    const int page_y = -scroll;
    if (page_y + SCREEN_H <= 0 || page_y >= SCREEN_H) {
        return;
    }

    draw_centered(ui, &uni_font_maison_28, page_y + 4, UI_COLOR_GREEN,
                  "ttcounter");
    ui.rect(20, page_y + 40, SCREEN_W - 40, 1, COL_PANEL);

    const RectI hid_row = hid_row_rect(page_y + ROW_HID_Y);
    ui.rrect(hid_row.x, hid_row.y, hid_row.w, hid_row.h, PANEL_R, COL_PANEL);
    static const char *const hid_mode_texts[3] = {
        "Выключено HID",
        "Режим: один пульт",
        "Режим: два пульта",
    };
    const uint8_t hid_mode = state.hid_mode <= 2 ? state.hid_mode : 0;
    ui.font(&uni_font_cyr24, hid_row.x + 16, hid_row.y + 5,
            hid_mode == 0 ? UI_COLOR_DIM : UI_COLOR_GREEN,
            hid_mode_texts[hid_mode]);
    const char *hid_link_text = "";
    uint16_t hid_link_color = UI_COLOR_DIM;
    if (hid_mode == 1) {
        if (hid_link_state == 2) {
            hid_link_text = "S01";
            hid_link_color = UI_COLOR_GREEN;
        } else if (hid_link_state == 1) {
            hid_link_text = "поиск";
            hid_link_color = UI_COLOR_BLUE;
        }
    } else if (hid_mode == 2) {
        if (!state.hid_map_valid) {
            hid_link_text = "настройка";
            hid_link_color = UI_COLOR_ORANGE;
        } else if (ttc_hid_two_connected()) {
            hid_link_text = "готово";
            hid_link_color = UI_COLOR_GREEN;
        } else {
            hid_link_text = "поиск";
            hid_link_color = UI_COLOR_BLUE;
        }
    }
    if (hid_link_text[0] != '\0') {
        const int link_w = ui.font_width(&uni_font_cyr24, hid_link_text);
        ui.font(&uni_font_cyr24, hid_row.x + hid_row.w - 16 - link_w,
                hid_row.y + 5, hid_link_color, hid_link_text);
    }
    static const char *const hid_seg_labels[3] = {
        "ВЫКЛ",
        "1 ПУЛЬТ",
        "2 ПУЛЬТА",
    };
    for (int i = 0; i < 3; i++) {
        const RectI seg = hid_seg_rect(i, page_y + ROW_HID_Y);
        ui.rrect(seg.x, seg.y, seg.w, seg.h, 12,
                 hid_mode == i ? COL_TOGGLE_ON : COL_TOGGLE_OFF);
        const int label_w =
            ui.font_width(&uni_font_cyr24, hid_seg_labels[i]);
        ui.font(&uni_font_cyr24, seg.x + (seg.w - label_w) / 2,
                seg.y + (seg.h - 31) / 2, UI_COLOR_FG,
                hid_seg_labels[i]);
        ui.hit((uint16_t)(HIT_HID_SEG0 + i),
               hid_seg_tap_rect(i, page_y + ROW_HID_Y).x,
               hid_seg_tap_rect(i, page_y + ROW_HID_Y).y,
               hid_seg_tap_rect(i, page_y + ROW_HID_Y).w,
               hid_seg_tap_rect(i, page_y + ROW_HID_Y).h);
    }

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

    const RectI row_touch = row_rect(page_y + ROW_TOUCH_Y);
    const RectI row_touch_switch = switch_rect(page_y + ROW_TOUCH_Y);
    ui.rrect(row_touch.x, row_touch.y, row_touch.w, row_touch.h, PANEL_R,
             COL_PANEL);
    ui.font(&uni_font_cyr24, row_touch.x + 16, row_touch.y + 24,
            UI_COLOR_FG, "TOUCH");
    ui.font(&uni_font_cyr24, row_touch.x + 130, row_touch.y + 8,
            state.touch ? UI_COLOR_GREEN : UI_COLOR_DIM, "ON");
    ui.font(&uni_font_cyr24, row_touch.x + 130, row_touch.y + 40,
            state.touch ? UI_COLOR_DIM : UI_COLOR_ORANGE, "OFF");
    draw_switch(ui, row_touch_switch, state.touch);
    ui.hit(HIT_TOUCH, row_touch_switch.x, row_touch_switch.y,
           row_touch_switch.w, row_touch_switch.h);

    const RectI row3 = row_rect(page_y + ROW3_Y);
    ui.rrect(row3.x - 2, row3.y - 2, row3.w + 4, row3.h + 4, PANEL_R + 2,
             UI_COLOR_BLUE);
    ui.rrect(row3.x, row3.y, row3.w, row3.h, PANEL_R,
             state.press == Press::RowWins ? COL_ROW_ACCENT_PRESSED
                                            : COL_ROW_ACCENT);
    ui.font(&uni_font_cyr36, row3.x + 16, row3.y + (ROW_H - 45) / 2,
            UI_COLOR_FG, wins_title);
    ui.hit(HIT_WINS, row3.x, row3.y, row3.w, row3.h);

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

RectI two_mode_rect(int idx)
{
    return {TWO_CARD_X + idx * (TWO_SEG_W + 12), TWO_SEG_Y, TWO_SEG_W,
            TWO_SEG_H};
}

RectI two_reset_rect()
{
    return {TWO_CARD_X, TWO_BTN_Y, TWO_RESET_W, TWO_BTN_H};
}

RectI two_confirm_yes_rect()
{
    return {TWO_CONFIRM_X + TWO_CONFIRM_W / 2 + 6, TWO_CONFIRM_Y + 108,
            TWO_CONFIRM_W / 2 - 22, 46};
}

RectI two_confirm_no_rect()
{
    return {TWO_CONFIRM_X + 16, TWO_CONFIRM_Y + 108,
            TWO_CONFIRM_W / 2 - 22, 46};
}

RectI two_color_rect(int idx)
{
    const int col = idx & 1;
    const int row = idx >> 1;
    return {TWO_COLOR_X + col * (TWO_COLOR_W + TWO_COLOR_GAP_X),
            TWO_COLOR_Y + row * (TWO_COLOR_H + TWO_COLOR_GAP_Y), TWO_COLOR_W,
            TWO_COLOR_H};
}

bool two_color_pick_stage()
{
    if (state.hid_map_valid) {
        return false;
    }
    if (state.hid_pair_stage == HID_PAIR_COLOR1) {
        return hid_cache.link_count >= 1;
    }
    if (state.hid_pair_stage == HID_PAIR_COLOR2) {
        return hid_cache.link_count >= 2;
    }
    return false;
}

void two_fob_status_mapped(const uint8_t *mac, const char **text,
                           uint16_t *color)
{
    if (hid_cache_has(mac)) {
        *text = "подключён";
        *color = UI_COLOR_GREEN;
    } else if (hid_cache_connecting(mac)) {
        *text = "подключение";
        *color = UI_COLOR_BLUE;
    } else {
        *text = "поиск";
        *color = UI_COLOR_BLUE;
    }
}

void draw_two_card(UiBuilder &ui, int y, int mac_slot, const char *title,
                   uint16_t swatch, const char *status, uint16_t status_color,
                   const uint8_t *mac, bool show_mac)
{
    // ui.font() сохраняет указатель до отрисовки кадра, поэтому строка MAC
    // обязана жить статически (отдельный буфер на каждую карточку).
    static char mac_text[2][24];
    ui.rrect(TWO_CARD_X - 1, y - 1, TWO_CARD_W + 2, TWO_CARD_H + 2, 16,
             COL_TWO_CARD_FRAME);
    ui.rrect(TWO_CARD_X, y, TWO_CARD_W, TWO_CARD_H, 15, COL_TWO_CARD);
    const int cx = TWO_CARD_X + 34;
    const int cy = y + 52;
    ui.circle(cx, cy, 22, UI_COLOR_DIM);
    ui.circle(cx, cy, 19, swatch);
    ui.font(&uni_font_cyr24, TWO_CARD_X + 68, y + 5, UI_COLOR_FG, title);
    const char *st = (status && status[0]) ? status : "поиск";
    ui.font(&uni_font_cyr24, TWO_CARD_X + 68, y + 39, status_color, st);
    if (show_mac && mac) {
        hid_format_mac(mac_text[mac_slot & 1], sizeof(mac_text[0]), mac);
        ui.font(&uni_font_maison_20, TWO_CARD_X + 68, y + 76, UI_COLOR_DIM,
                mac_text[mac_slot & 1]);
    } else {
        ui.font(&uni_font_cyr24, TWO_CARD_X + 68, y + 72, UI_COLOR_DIM,
                "MAC не определён");
    }
}

void draw_two_fobs(UiBuilder &ui)
{
    const bool mapped = state.hid_map_valid;
    const int links = hid_cache.link_count;
    const char *st1 = "поиск";
    const char *st2 = "поиск";
    uint16_t col1 = UI_COLOR_BLUE;
    uint16_t col2 = UI_COLOR_BLUE;
    const char *title1 = "Пульт 1";
    const char *title2 = "Пульт 2";
    uint16_t sw1 = ui_color_be(120, 128, 138);
    uint16_t sw2 = ui_color_be(120, 128, 138);
    const uint8_t *mac1 = nullptr;
    const uint8_t *mac2 = nullptr;
    bool show_mac1 = false;
    bool show_mac2 = false;

    if (mapped) {
        title1 = hid_color_name(state.hid_color1);
        title2 = hid_color_name(state.hid_color2);
        sw1 = hid_color_swatch(state.hid_color1);
        sw2 = hid_color_swatch(state.hid_color2);
        mac1 = state.hid_map_fob1;
        mac2 = state.hid_map_fob2;
        show_mac1 = true;
        show_mac2 = true;
        two_fob_status_mapped(mac1, &st1, &col1);
        two_fob_status_mapped(mac2, &st2, &col2);
    } else {
        const bool c1_known = state.hid_pair_stage != HID_PAIR_COLOR1;
        const bool c2_known = state.hid_pair_stage == HID_PAIR_PRESS2;
        if (c1_known) {
            title1 = hid_color_name(state.hid_pair_color1);
            sw1 = hid_color_swatch(state.hid_pair_color1);
        }
        if (c2_known) {
            title2 = hid_color_name(state.hid_pair_color2);
            sw2 = hid_color_swatch(state.hid_pair_color2);
        }
        if (!mac_is_zero(state.hid_pair_mac1)) {
            mac1 = state.hid_pair_mac1;
            show_mac1 = true;
            two_fob_status_mapped(mac1, &st1, &col1);
        } else if (links >= 1) {
            st1 = "подключён";
            col1 = UI_COLOR_GREEN;
        } else if (hid_cache.connecting) {
            st1 = "подключение";
            col1 = UI_COLOR_BLUE;
        }
        if (links >= 2) {
            st2 = "подключён";
            col2 = UI_COLOR_GREEN;
        } else if (hid_cache.connecting) {
            st2 = "подключение";
            col2 = UI_COLOR_BLUE;
        }
    }

    draw_two_card(ui, TWO_CARD1_Y, 0, title1, sw1, st1, col1, mac1,
                  show_mac1);
    draw_two_card(ui, TWO_CARD2_Y, 1, title2, sw2, st2, col2, mac2,
                  show_mac2);

    // Сегмент режима A / B.
    static const char *const mode_labels[2] = {"РЕЖИМ A", "РЕЖИМ B"};
    for (int i = 0; i < 2; i++) {
        const RectI r = two_mode_rect(i);
        const bool on = (state.hid_ab_mode & 1) == i;
        ui.rrect(r.x, r.y, r.w, r.h, 12,
                 on ? COL_TOGGLE_ON : COL_TOGGLE_OFF);
        const int lw = ui.font_width(&uni_font_cyr24, mode_labels[i]);
        ui.font(&uni_font_cyr24, r.x + (r.w - lw) / 2,
                r.y + (r.h - 31) / 2, UI_COLOR_FG, mode_labels[i]);
        ui.hit((uint16_t)(HIT_TWO_MODE_A + i), r.x, r.y, r.w, r.h);
    }
    const char *cap = state.hid_ab_mode == 0
                          ? "A: WON себе, LOST сопернику"
                          : "B: любая кнопка - себе";
    draw_centered(ui, &uni_font_cyr24, TWO_CAP_Y, UI_COLOR_DIM, cap);

    const bool color_pick = two_color_pick_stage();
    if (color_pick) {
        const char *prompt =
            state.hid_pair_stage == HID_PAIR_COLOR1
                ? "Шаг 1: выберите цвет"
                : "Шаг 2: выберите цвет";
        draw_centered(ui, &uni_font_cyr24, TWO_COLOR_PROMPT_Y, UI_COLOR_YELLOW,
                      prompt);
        for (int i = 0; i < HID_COLOR_COUNT; i++) {
            const RectI r = two_color_rect(i);
            const uint8_t color = (uint8_t)i;
            ui.rrect(r.x - 2, r.y - 2, r.w + 4, r.h + 4, 14,
                     COL_TWO_CARD_FRAME);
            ui.rrect(r.x, r.y, r.w, r.h, 12, hid_color_swatch(color));
            const char *label = hid_color_name(color);
            const int lw = ui.font_width(&uni_font_cyr24, label);
            ui.font(&uni_font_cyr24, r.x + (r.w - lw) / 2,
                    r.y + (r.h - 31) / 2, hid_color_fg(color), label);
            ui.hit((uint16_t)(HIT_TWO_COLOR0 + i), r.x, r.y, r.w, r.h);
        }
    } else {
        // Информационная панель: подключение / шаги определения / готовность.
        ui.rrect(TWO_CARD_X - 1, TWO_INFO_Y - 1, TWO_CARD_W + 2,
                 TWO_INFO_H + 2, 16, COL_TWO_CARD_FRAME);
        ui.rrect(TWO_CARD_X, TWO_INFO_Y, TWO_CARD_W, TWO_INFO_H, 15,
                 COL_TWO_CARD);
        const char *line1 = "";
        const char *line2 = "";
        uint16_t c1 = UI_COLOR_FG;
        uint16_t c2 = UI_COLOR_DIM;
        if (mapped) {
            if (ttc_hid_two_connected()) {
                line1 = "Оба пульта подключены";
                c1 = UI_COLOR_GREEN;
                line2 = "Привязка MAC сохранена";
                c2 = UI_COLOR_FG;
            } else {
                line1 = "Ожидание пультов";
                c1 = UI_COLOR_BLUE;
                line2 = "Подключите оба пульта";
                c2 = UI_COLOR_ORANGE;
            }
        } else if (links == 0) {
            line1 = "Подключение пультов...";
            c1 = UI_COLOR_BLUE;
            line2 = "Идёт поиск S01";
            c2 = UI_COLOR_DIM;
        } else if (state.hid_pair_stage == HID_PAIR_PRESS1) {
            line1 = "Шаг 1: нажмите кнопку";
            c1 = UI_COLOR_YELLOW;
            line2 = HID_COLOR_ON_FOB[state.hid_pair_color1];
            c2 = UI_COLOR_FG;
        } else if (state.hid_pair_stage == HID_PAIR_PRESS2 && links >= 2) {
            line1 = "Шаг 2: нажмите кнопку";
            c1 = UI_COLOR_YELLOW;
            const uint32_t now_us = (uint32_t)esp_timer_get_time();
            if (hid_two_hint_us != 0 && hid_two_hint[0] != '\0' &&
                (uint32_t)(now_us - hid_two_hint_us) < FOB_HINT_US) {
                line2 = hid_two_hint;
                c2 = UI_COLOR_ORANGE;
            } else {
                line2 = HID_COLOR_ON_FOB[state.hid_pair_color2];
                c2 = UI_COLOR_FG;
            }
        } else {
            line1 = "Ожидание второго пульта";
            c1 = UI_COLOR_BLUE;
            line2 = "Найден 1 из 2, ждите второй";
            c2 = UI_COLOR_DIM;
        }
        draw_centered(ui, &uni_font_cyr24, TWO_INFO_Y + 5, c1, line1);
        draw_centered(ui, &uni_font_cyr24, TWO_INFO_Y + 40, c2, line2);

        const RectI reset = two_reset_rect();
        const bool reset_on =
            state.hid_map_valid || !mac_is_zero(state.hid_pair_mac1);
        ui.rrect(reset.x, reset.y, reset.w, reset.h, 14,
                 reset_on ? COL_BACK : COL_TOGGLE_OFF);
        const int rlw = ui.font_width(&uni_font_cyr24, "ПЕРЕНАЗНАЧИТЬ");
        ui.font(&uni_font_cyr24, reset.x + (reset.w - rlw) / 2,
                reset.y + (reset.h - 31) / 2,
                reset_on ? UI_COLOR_FG : UI_COLOR_DIM, "ПЕРЕНАЗНАЧИТЬ");
        ui.hit(HIT_TWO_RESET, reset.x, reset.y, reset.w, reset.h);
    }

    if (state.two_reset_confirm) {
        ui.hit(HIT_TWO_CONFIRM_BLOCK, 0, 0, SCREEN_W, SCREEN_H);
        ui.rrect_alpha(0, 0, SCREEN_W, SCREEN_H, 0, ui_color_be(0, 0, 0), 170);
        ui.rrect(TWO_CONFIRM_X - 2, TWO_CONFIRM_Y - 2, TWO_CONFIRM_W + 4,
                 TWO_CONFIRM_H + 4, 20, COL_MODAL_FRAME);
        ui.rrect(TWO_CONFIRM_X, TWO_CONFIRM_Y, TWO_CONFIRM_W, TWO_CONFIRM_H,
                 18, COL_MODAL);
        draw_centered(ui, &uni_font_cyr24, TWO_CONFIRM_Y + 16, UI_COLOR_FG,
                      "Сбросить привязку?");
        draw_centered(ui, &uni_font_cyr24, TWO_CONFIRM_Y + 56, UI_COLOR_DIM,
                      "MAC определятся заново");
        const RectI no = two_confirm_no_rect();
        ui.rrect(no.x, no.y, no.w, no.h, 12, COL_BACK);
        const int nw = ui.font_width(&uni_font_cyr24, "ОТМЕНА");
        ui.font(&uni_font_cyr24, no.x + (no.w - nw) / 2,
                no.y + (no.h - 31) / 2, UI_COLOR_FG, "ОТМЕНА");
        ui.hit(HIT_TWO_CONFIRM_NO, no.x, no.y, no.w, no.h);
        const RectI yes = two_confirm_yes_rect();
        ui.rrect(yes.x, yes.y, yes.w, yes.h, 12, COL_MODAL_GAME);
        const int yw = ui.font_width(&uni_font_cyr24, "СБРОСИТЬ");
        ui.font(&uni_font_cyr24, yes.x + (yes.w - yw) / 2,
                yes.y + (yes.h - 31) / 2, UI_COLOR_FG, "СБРОСИТЬ");
        ui.hit(HIT_TWO_CONFIRM_YES, yes.x, yes.y, yes.w, yes.h);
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
    if (wins_slider_enabled()) {
        ui.hit(HIT_SLIDER, slider.x, slider.y, slider.w, slider.h);
    }

    const RectI balance = modal_balance_rect();
    draw_toggle_button(ui, balance, state.balance,
                       state.press == Press::ModalBalance, balance_text);
    ui.hit(HIT_BALANCE, balance.x, balance.y, balance.w, balance.h);

    const RectI vibration = modal_vibration_rect();
    draw_toggle_button(ui, vibration, state.vibration,
                       state.press == Press::ModalVibration, vibration_text);
    ui.hit(HIT_VIBRATION, vibration.x, vibration.y, vibration.w,
           vibration.h);

    const RectI side = modal_side_rect();
    draw_toggle_button(ui, side, state.side_switch && state.max_wins > 1,
                       state.max_wins > 1 && state.press == Press::ModalSide,
                       side_text);
    ui.hit(HIT_SIDE, side.x, side.y, side.w, side.h);

    const RectI back = modal_back_rect();
    ui.rrect(back.x, back.y, back.w, back.h, 14,
             state.press == Press::ModalBack ? COL_BACK_PRESSED : COL_BACK);
    const int back_w = ui.font_width(&uni_font_cyr24, "НАЗАД");
    ui.font(&uni_font_cyr24, back.x + (back.w - back_w) / 2,
            back.y + (back.h - 31) / 2, UI_COLOR_FG, "НАЗАД");
    ui.hit(HIT_MODAL_BACK, back.x, back.y, back.w, back.h);

    const RectI game_btn = modal_game_rect();
    ui.rrect(game_btn.x, game_btn.y, game_btn.w, game_btn.h, 14,
             state.press == Press::ModalGame ? COL_MODAL_GAME_PRESSED
                                             : COL_MODAL_GAME);
    const int game_w = ui.font_width(&uni_font_cyr24, "ИГРА");
    ui.font(&uni_font_cyr24, game_btn.x + (game_btn.w - game_w) / 2,
            game_btn.y + (game_btn.h - 31) / 2, UI_COLOR_FG, "ИГРА");
    ui.hit(HIT_MODAL_GAME, game_btn.x, game_btn.y, game_btn.w, game_btn.h);
}

RectI fob_low_banner_rect(int visual_idx, int count)
{
    const int total_h =
        count * FOB_LOW_BANNER_H + (count - 1) * FOB_LOW_BANNER_GAP;
    /* В меню (не в игре) предупреждение выводится по центру экрана,
     * в игре — в нижней части экрана. */
    const int y0 = state.game ? SCREEN_H - FOB_LOW_BANNER_BOTTOM - total_h
                              : (SCREEN_H - total_h) / 2;
    return {FOB_LOW_BANNER_X,
            y0 + visual_idx * (FOB_LOW_BANNER_H + FOB_LOW_BANNER_GAP),
            FOB_LOW_BANNER_W, FOB_LOW_BANNER_H};
}

void draw_fob_low_banners(UiBuilder &ui)
{
    int active_slots[2] = {};
    int count = 0;
    for (int i = 0; i < 2; i++) {
        if (fob_low[i].active) {
            active_slots[count++] = i;
        }
    }
    if (count == 0) {
        return;
    }
    static char low_text[2][64];
    for (int j = 0; j < count; j++) {
        const FobLowState &s = fob_low[active_slots[j]];
        const RectI r = fob_low_banner_rect(j, count);
        const uint16_t bg =
            s.red ? COL_MODAL_GAME : hid_color_swatch(s.color);
        const uint16_t fg = s.red ? UI_COLOR_FG : hid_color_fg(s.color);
        ui.rrect(r.x - 1, r.y - 1, r.w + 2, r.h + 2, 17,
                 COL_TWO_CARD_FRAME);
        ui.rrect(r.x, r.y, r.w, r.h, 16, bg);
        snprintf(low_text[j], sizeof(low_text[j]), "Заряд %u%% низкий",
                 (unsigned)s.percent);
        const int tw = ui.font_width(&uni_font_cyr24, low_text[j]);
        ui.font(&uni_font_cyr24, r.x + (r.w - tw) / 2,
                r.y + (r.h - 31) / 2, fg, low_text[j]);
    }
}

bool fob_low_dismiss_touch(int x, int y)
{
    int active_slots[2] = {};
    int count = 0;
    for (int i = 0; i < 2; i++) {
        if (fob_low[i].active) {
            active_slots[count++] = i;
        }
    }
    for (int j = 0; j < count; j++) {
        if (inside(x, y, fob_low_banner_rect(j, count))) {
            fob_low[active_slots[j]].active = false;
            game_full_redraw();
            return true;
        }
    }
    return false;
}

void draw_game(UiBuilder &ui)
{
    ui.hit(HIT_GAME_BLOCK, 0, 0, SCREEN_W, SCREEN_H);
    ui.rect(0, 0, GAME_HALF_W, SCREEN_H, COL_GAME_BLUE);
    ui.rect(GAME_HALF_W, 0, SCREEN_W - GAME_HALF_W, SCREEN_H, COL_GAME_RED);

    static char score1[4];
    static char score2[4];
    static char set1[4];
    static char set2[4];
    snprintf(score1, sizeof(score1), "%u", game.score_p1);
    snprintf(score2, sizeof(score2), "%u", game.score_p2);
    snprintf(set1, sizeof(set1), "%u", game.sets_p1);
    snprintf(set2, sizeof(set2), "%u", game.sets_p2);

    draw_at_center_x(ui, &uni_font_tt_score_100, 135, GAME_SETS_Y,
                     COL_SETS, set1);
    draw_at_center_x(ui, &uni_font_tt_score_100, 275, GAME_SETS_Y,
                     COL_SETS, set2);
    draw_at_center_x(ui, &uni_font_cyr24, 75, GAME_NAME_Y, COL_PLAYER1,
                     "ИГРОК 1");
    draw_at_center_x(ui, &uni_font_cyr24, 335, GAME_NAME_Y, COL_PLAYER2,
                     "ИГРОК 2");
    draw_at_center_x(ui, &uni_font_tt_score_140, 75, GAME_SCORE_Y,
                     COL_SCORE, score1);
    draw_at_center_x(ui, &uni_font_tt_score_140, 335, GAME_SCORE_Y,
                     COL_SCORE, score2);

    const bool advertising = game_advertising();
    const bool connected = game_ble_connected();
    const int adv_want = advertising ? 1 : (connected ? 2 : 0);

    int adv_x0 = 0;
    int adv_y0 = 0;
    int adv_x1 = 0;
    int adv_y1 = 0;
    adv_dots_rect(&adv_x0, &adv_y0, &adv_x1, &adv_y1);

    if (adv_want != 0 || adv_want != adv_dots_state) {
        uni_app_request_damage(adv_x0, adv_y0, adv_x1, adv_y1);
    }
    adv_dots_state = adv_want;

    if (adv_want != 0) {
        const uint16_t dot_color =
            adv_want == 1 ? COL_ADV_DISCONNECT : COL_ADV_CONNECT;
        const int dot_y =
            GAME_SCORE_Y +
            (uni_font_tt_score_140.line_height - ADV_DOT_SIZE) / 2;
        const int cx = SCREEN_W / 2;
        const int first_cx =
            cx - (ADV_DOT_COUNT - 1) * ADV_DOT_SPACING / 2;
        const uint32_t now = (uint32_t)esp_timer_get_time();
        const uint32_t elapsed = now - adv_anim_start_us;
        const int fade =
            elapsed >= ADV_ANIM_FADE_IN_US
                ? 255
                : (int)(255u * elapsed / ADV_ANIM_FADE_IN_US);
        const float t =
            (float)(elapsed % ADV_ANIM_PERIOD_US) /
            (float)ADV_ANIM_PERIOD_US;
        constexpr float TWO_PI = 6.28318530718f;
        for (int i = 0; i < ADV_DOT_COUNT; i++) {
            float p = t - i * 0.14f;
            p -= floorf(p);
            float wave = 0.5f + 0.5f * cosf(p * TWO_PI);
            wave *= wave;
            const int alpha =
                (int)((25.0f + 205.0f * wave) * fade / 255.0f);
            const int ring_alpha =
                (int)(60.0f * wave * fade / 255.0f);
            const int dcx = first_cx + i * ADV_DOT_SPACING;
            ui.rrect_alpha(dcx - ADV_DOT_RING / 2,
                           dot_y - (ADV_DOT_RING - ADV_DOT_SIZE) / 2,
                           ADV_DOT_RING, ADV_DOT_RING,
                           ADV_DOT_RING / 2, dot_color,
                           (uint8_t)ring_alpha);
            ui.rrect_alpha(dcx - ADV_DOT_SIZE / 2, dot_y, ADV_DOT_SIZE,
                           ADV_DOT_SIZE, ADV_DOT_SIZE / 2, dot_color,
                           (uint8_t)alpha);
        }
    }

    if (game.serving == 1) {
        ui.image(SERVE_X_LEFT, SERVE_Y, SERVE_W, SERVE_H,
                 tt_serve2_bin_start, SERVE_W * 2, 1);
    } else if (game.serving == 2) {
        ui.image(SERVE_X_RIGHT, SERVE_Y, SERVE_W, SERVE_H,
                 tt_serve1_bin_start, SERVE_W * 2, 1);
    }

    if (game.side_alert_active) {
        ui.rrect(40, 316, 330, 70, 16, ui_color_be(204, 0, 0));
        draw_centered(ui, &uni_font_cyr24, 336, UI_COLOR_FG,
                      "Смена сторон игроков");
    }

    if (game.inter_set_pause) {
        static char pause_seconds[4];
        snprintf(pause_seconds, sizeof(pause_seconds), "%u",
                 game_inter_set_pause_remaining_sec());
        ui.rrect_alpha(36, 150, 338, 220, 18, ui_color_be(0, 0, 0), 210);
        draw_centered(ui, &uni_font_cyr36, 166, UI_COLOR_FG, "ПАУЗА");
        draw_centered(ui, &uni_font_tt_score_100, 208, COL_WINNER,
                      pause_seconds);
        draw_centered(ui, &uni_font_cyr24, 330, UI_COLOR_FG,
                      "Нажмите кнопку");
    }

    if (game.match_over) {
        ui.rrect_alpha(30, 196, 350, 110, 16, ui_color_be(0, 0, 0), 180);
        const char *winner = game.sets_p1 > game.sets_p2
                                 ? "Игрок 1 выиграл!"
                                 : "Игрок 2 выиграл!";
        draw_centered(ui, &uni_font_cyr24, 234, COL_WINNER, winner);
    }

    if (undo_msg_us != 0) {
        const int x = (SCREEN_W - UNDO_MSG_W) / 2;
        const int y = (SCREEN_H - UNDO_MSG_H) / 2;
        ui.rrect(x, y, UNDO_MSG_W, UNDO_MSG_H, 16, ui_color_be(204, 0, 0));
        draw_centered(ui, &uni_font_cyr24, y + (UNDO_MSG_H - 31) / 2,
                      UI_COLOR_FG, "Отмена ввода");
    }
    const uint32_t ui_now = (uint32_t)esp_timer_get_time();
    if (fob_error_until_us != 0 &&
        (uint32_t)(ui_now - fob_error_until_us) < FOB_ERROR_MSG_US) {
        const int x = (SCREEN_W - UNDO_MSG_W) / 2;
        const int y = (SCREEN_H - UNDO_MSG_H) / 2 - 36;
        ui.rrect(x - 24, y, UNDO_MSG_W + 48, UNDO_MSG_H, 16,
                 ui_color_be(204, 0, 0));
        draw_centered(ui, &uni_font_cyr24, y + (UNDO_MSG_H - 31) / 2,
                      UI_COLOR_FG, "Ошибка ввода");
    }
}

int wins_from_x(int x)
{
    return ui_slider_value_at(x, MODAL_SLIDER_X, MODAL_SLIDER_W, WINS_MIN,
                              WINS_MAX, 2);
}

bool game_touch(int phase, int x, int y, int dx, int dy)
{
    if (!state.touch) {
        game_tap_active = false;
        return true;
    }

    if (game.inter_set_pause) {
        game_tap_active = false;
        return true;
    }

    if (phase == UI_TOUCH_DOWN) {
        game_tap_start_us = (uint32_t)esp_timer_get_time();
        game_tap_start_x = x;
        game_tap_active = true;
        return true;
    }

    if (phase == UI_TOUCH_MOVE) {
        if (game_tap_active &&
            (abs(dx) > GAME_TAP_MOVE_PX || abs(dy) > GAME_TAP_MOVE_PX)) {
            game_tap_active = false;
        }
        return true;
    }

    if (phase == UI_TOUCH_UP) {
        const uint32_t held_us =
            (uint32_t)((uint32_t)esp_timer_get_time() - game_tap_start_us);
        if (game_tap_active && abs(dx) <= GAME_TAP_MOVE_PX &&
            abs(dy) <= GAME_TAP_MOVE_PX && held_us <= GAME_TAP_MAX_US) {
            const uint8_t player =
                game_tap_start_x < GAME_HALF_W ? 1 : 2;
            if (state.display_device) {
                game_local_input(player, true);
            } else {
                game_local_input_phone(player);
            }
        }
        game_tap_active = false;
        return true;
    }

    game_tap_active = false;
    return true;
}

bool modal_touch(int phase, int x, int y, int dx, int dy)
{
    const RectI slider = modal_slider_rect();
    const RectI balance = modal_balance_rect();
    const RectI vibration = modal_vibration_rect();
    const RectI side = modal_side_rect();
    const RectI back = modal_back_rect();
    const RectI game_btn = modal_game_rect();
    const bool wins_enabled = wins_slider_enabled();

    if (phase == UI_TOUCH_DOWN) {
        if (wins_enabled && inside(x, y, slider)) {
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
        if (inside(x, y, side)) {
            if (state.max_wins > 1) {
                state.side_switch = !state.side_switch;
                state.press = Press::ModalSide;
                refresh_side_text();
                settings_save();
                uni_app_request_redraw();
            }
            return true;
        }
        if (inside(x, y, back)) {
            state.press = Press::ModalBack;
            uni_app_request_redraw();
        } else if (inside(x, y, game_btn)) {
            state.press = Press::ModalGame;
            uni_app_request_redraw();
        }
        return true;
    }

    if (phase == UI_TOUCH_MOVE) {
        if (wins_enabled && state.slider_drag) {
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
        if (wins_enabled && state.slider_drag) {
            state.slider_drag = false;
            settings_save();
            request_modal_repaint();
            return true;
        }
        if (state.press == Press::ModalBack && inside(x, y, back)) {
            state.modal = false;
            settings_save();
        } else if (state.press == Press::ModalGame &&
                   inside(x, y, game_btn)) {
            state.modal = false;
            settings_save();
            game_start();
        }
        state.press = Press::None;
        uni_app_request_redraw();
        return true;
    }

    state.press = Press::None;
    state.slider_drag = false;
    return true;
}

bool two_swipe_to_game(int dx, int dy)
{
    return dx <= -TWO_SWIPE_MIN_PX && abs(dx) > abs(dy);
}

bool two_fobs_touch(int phase, int x, int y, int dx, int dy)
{
    if (phase == UI_TOUCH_CANCEL) {
        two_reset_down = false;
        return true;
    }
    if (phase == UI_TOUCH_UP) {
        if (two_reset_down) {
            two_reset_down = false;
            if (two_swipe_to_game(dx, dy)) {
                (void)game_start_from_two_swap();
            } else if (abs(dx) <= 24 && abs(dy) <= 24 &&
                       inside(x, y, two_reset_rect()) &&
                       (state.hid_map_valid ||
                        !mac_is_zero(state.hid_pair_mac1))) {
                state.two_reset_confirm = true;
                game_full_redraw();
            }
            return true;
        }
        if (!state.two_reset_confirm && two_swipe_to_game(dx, dy)) {
            (void)game_start_from_two_swap();
        }
        return true;
    }
    if (phase != UI_TOUCH_DOWN) {
        return true;
    }
    if (state.two_reset_confirm) {
        if (inside(x, y, two_confirm_yes_rect())) {
            state.two_reset_confirm = false;
            ttc_hid_reset_mapping();
        } else if (inside(x, y, two_confirm_no_rect())) {
            state.two_reset_confirm = false;
            game_full_redraw();
        }
        return true;
    }
    if (inside(x, y, two_mode_rect(0))) {
        if (state.hid_ab_mode != 0) {
            state.hid_ab_mode = 0;
            settings_save();
            fob_pub_valid = false;
            ESP_LOGI(TTC_TAG, "HID two-fob: mode A");
            game_full_redraw();
        }
        return true;
    }
    if (inside(x, y, two_mode_rect(1))) {
        if (state.hid_ab_mode != 1) {
            state.hid_ab_mode = 1;
            settings_save();
            fob_pub_valid = false;
            ESP_LOGI(TTC_TAG, "HID two-fob: mode B");
            game_full_redraw();
        }
        return true;
    }
    if (two_color_pick_stage()) {
        for (int i = 0; i < HID_COLOR_COUNT; i++) {
            if (!inside(x, y, two_color_rect(i))) {
                continue;
            }
            const uint8_t color = (uint8_t)i;
            if (state.hid_pair_stage == HID_PAIR_COLOR1) {
                state.hid_pair_color1 = color;
                state.hid_pair_stage = HID_PAIR_PRESS1;
                ESP_LOGI(TTC_TAG, "HID two-fob: fob 1 color %s",
                         hid_color_name(color));
            } else if (state.hid_pair_stage == HID_PAIR_COLOR2) {
                state.hid_pair_color2 = color;
                state.hid_pair_stage = HID_PAIR_PRESS2;
                ESP_LOGI(TTC_TAG, "HID two-fob: fob 2 color %s",
                         hid_color_name(color));
            }
            hid_two_hint_us = 0;
            fob_pub_valid = false;
            two_view_sig_valid = false;
            game_full_redraw();
            return true;
        }
        return true;
    }
    if (inside(x, y, two_reset_rect())) {
        if (state.hid_map_valid || !mac_is_zero(state.hid_pair_mac1)) {
            two_reset_down = true;
        }
        return true;
    }
    return true;
}

bool menu_touch(ui_app_ctx_t *ctx, int phase, int x, int y, int dx, int dy)
{
    const int scroll = (int)(ctx->scroll_y + 0.5f);
    const RectI row1_switch =
        grow_rect(switch_rect(ROW1_Y - scroll), 16, 12);
    const RectI row2_switch =
        grow_rect(switch_rect(ROW2_Y - scroll), 16, 12);
    const RectI row_touch_switch =
        grow_rect(switch_rect(ROW_TOUCH_Y - scroll), 16, 12);
    const RectI row3 = row_rect(ROW3_Y - scroll);

    if (phase == UI_TOUCH_DOWN) {
        for (int i = 0; i < 3; i++) {
            const RectI seg = hid_seg_tap_rect(i, ROW_HID_Y - scroll);
            if (inside(x, y, seg)) {
                if (i == 2) {
                    two_screen_capture_underlay();
                    if (state.hid_mode != 2) {
                        ttc_hid_set_mode(2);
                    }
                    state.two_screen = true;
                    state.two_reset_confirm = false;
                    two_view_sig_valid = false;
                    hid_two_hint_us = 0;
                    game_full_redraw();
                } else {
                    state.two_screen = false;
                    state.two_reset_confirm = false;
                    two_view_sig_valid = false;
                    ttc_hid_set_mode((uint8_t)i);
                    game_full_redraw();
                }
                return true;
            }
        }
        if (inside(x, y, row1_switch)) {
            state.intuitive = !state.intuitive;
            settings_save();
            uni_app_request_redraw();
            return true;
        }
        if (inside(x, y, row2_switch)) {
            state.display_device = !state.display_device;
            settings_save();
            ttc_hid_apply();
            uni_app_request_redraw();
            return true;
        }
        if (inside(x, y, row_touch_switch)) {
            state.touch = !state.touch;
            settings_save();
            uni_app_request_redraw();
            return true;
        }
        if (inside(x, y, row3)) {
            state.press = Press::RowWins;
            state.row_wins_press_us = (uint32_t)ctx->now_us;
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
            const uint32_t held_us =
                (uint32_t)((uint32_t)ctx->now_us - state.row_wins_press_us);
            if (held_us >= ROW_WINS_HOLD_US) {
                game_start();
            } else {
                state.modal = true;
                refresh_wins_text();
                snprintf(balance_text, sizeof(balance_text), "%s",
                         state.balance ? "Игра с балансом"
                                       : "Игра без баланса");
                snprintf(vibration_text, sizeof(vibration_text), "%s",
                         state.vibration ? "Вибрация включена"
                                         : "Вибрация выключена");
                settings_save();
            }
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
    tt_counter_imu_stop();
    uni_ttc_ble_release();
    settings_load();
    state.two_screen = false;
    state.two_reset_confirm = false;
    game_parent_two_screen = false;
    two_reset_down = false;
    hid_pair_reset();
    memset(fob_low, 0, sizeof(fob_low));
    fob_pub_valid = false;
    ttc_hid_apply();
    instruction_build();
    state.modal = false;
    state.game = false;
    state.press = Press::None;
    state.slider_drag = false;
    state.last_scroll = -1;
    phone_last_us = 0;
    ble_was_connected = false;
    battery_last_us = 0;
    sync_last_us = 0;
    undo_msg_us = 0;
    cfg_pending = false;
    sync_seq = 0;
    game_reset();
    vibro_off();
    (void)uni_ui_boot_event();
    (void)uni_ui_pwr_event();
    refresh_wins_text();
    snprintf(balance_text, sizeof(balance_text), "%s",
             state.balance ? "Игра с балансом" : "Игра без баланса");
    snprintf(vibration_text, sizeof(vibration_text), "%s",
             state.vibration ? "Вибрация включена" : "Вибрация выключена");
}

void ui_ttcounter_app_exit(ui_app_ctx_t *ctx)
{
    (void)ctx;
    tt_counter_imu_stop();
    adv_anim_reset();
    uni_ttc_ble_release();
    /* Выход из приложения прямо с игрового экрана тоже снимает режим
     * «2 пульта» на ВЫКЛ; сохранённая привязка MAC остаётся. */
    if (state.hid_mode == 2 && state.game) {
        state.hid_mode = 0;
        settings_save();
    }
    ttc_hid_shutdown();
    uni_ttc_ble_shutdown();
    state.two_screen = false;
    state.two_reset_confirm = false;
    game_parent_two_screen = false;
    two_reset_down = false;
    state.modal = false;
    state.game = false;
    state.press = Press::None;
    state.slider_drag = false;
    vibro_off();
    game_reset();
    if (game_back_underlay) {
        heap_caps_free(game_back_underlay);
        game_back_underlay = nullptr;
    }
    if (two_back_underlay) {
        heap_caps_free(two_back_underlay);
        two_back_underlay = nullptr;
    }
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

    if (!ctx->snapshot) {
        if (state.game) {
            game_now_us = ctx->now_us;
        }
        /* HID-события и 400-мс окно обрабатываем до локального ввода и
         * отрисовки, чтобы счёт/ошибка применились в этом же кадре. */
        ttc_hid_poll(ctx->now_us);
    }

    if (!ctx->snapshot && state.game) {
        game_update_timers(ctx->now_us);
        ble_config_apply_pending();
        adv_anim_update(game_advertising() || game_ble_connected());
        if (state.game) {
            if (!state.display_device) {
                const bool ble_conn = uni_ttc_ble_is_connected();
                if (ble_conn && (!ble_was_connected || battery_last_us == 0 ||
                                 (uint32_t)(ctx->now_us - battery_last_us) >=
                                     BATTERY_NOTIFY_US)) {
                    uni_ttc_ble_notify_battery();
                    battery_last_us = ctx->now_us;
                }
                if (!ble_conn) {
                    battery_last_us = 0;
                }
                ble_was_connected = ble_conn;
                if (sync_last_us == 0 ||
                    (uint32_t)(ctx->now_us - sync_last_us) >= 1000000) {
                    game_publish_state();
                    sync_last_us = ctx->now_us;
                }
            }

            const uint8_t boot = uni_ui_boot_event();
            const uint8_t pwr = uni_ui_pwr_event();
            if (boot || pwr) {
                uni_ui_note_activity();
            }
            if (game.inter_set_pause) {
                if (boot || pwr) {
                    game_resume_after_inter_set_pause();
                }
            } else if ((pwr & UNI_PWR_LONG) &&
                       !(game.match_over || game_pending_match_win())) {
                game_exit_to_menu();
            } else if (state.game) {
                const bool phone = !state.display_device;
                const bool both_clicks =
                    phone && (boot & UNI_BOOT_CLICK) && (pwr & UNI_PWR_CLICK);
                if (boot & UNI_BOOT_BOTH) {
                    if (phone) {
                        game_undo_phone();
                    } else {
                        game_undo();
                    }
                } else if (both_clicks) {
                    game_undo_phone();
                } else if (boot & UNI_BOOT_LONG) {
                    if (phone) {
                        game_undo_phone();
                    } else {
                        game_undo();
                    }
                } else if (boot & UNI_BOOT_CLICK) {
                    if (phone) {
                        game_local_input_phone(1);
                    } else {
                        game_local_input(1, true);
                    }
                }
                if (!both_clicks && (pwr & UNI_PWR_CLICK)) {
                    if (phone) {
                        game_local_input_phone(2);
                    } else {
                        game_local_input(2, true);
                    }
                }
                if (phone && state.intuitive && game.serving != 0) {
                    const uint8_t imu_player = tt_counter_imu_poll_point();
                    if (imu_player == 1) {
                        game_local_input(1, false);
                    } else if (imu_player == 2) {
                        game_local_input(2, false);
                    }
                }
            }
        }
    } else if (!ctx->snapshot) {
        const uint8_t boot = uni_ui_boot_event();
        const uint8_t pwr = uni_ui_pwr_event();
        if (boot || pwr) {
            uni_ui_note_activity();
        }
    }

    if (!ctx->snapshot && !state.game && state.last_scroll != scroll) {
        state.last_scroll = scroll;
        uni_app_request_damage(0, 0, SCREEN_W - 1, SCREEN_H - 1);
        uni_app_request_redraw();
    }

    if (!ctx->snapshot && !state.game && !state.modal &&
        state.press == Press::RowWins) {
        const uint32_t held_us =
            (uint32_t)((uint32_t)ctx->now_us - state.row_wins_press_us);
        if (held_us >= ROW_WINS_HOLD_US) {
            state.press = Press::None;
            game_start();
            uni_app_request_redraw();
        } else {
            uni_app_request_redraw();
        }
    }

    ui.begin();
    ui.screen(t->bg);

    if (state.game) {
        draw_game(ui);
        draw_fob_low_banners(ui);
        return;
    }

    if (state.two_screen) {
        draw_two_fobs(ui);
        draw_fob_low_banners(ui);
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
    draw_fob_low_banners(ui);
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
    if (phase == UI_TOUCH_DOWN && fob_low_dismiss_touch(x, y)) {
        return true;
    }
    if (state.game) {
        return game_touch(phase, x, y, dx, dy);
    }
    if (state.two_screen) {
        return two_fobs_touch(phase, x, y, dx, dy);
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
        if (game_parent_two_screen) {
            game_return_to_two_screen();
        } else {
            game_exit_to_menu();
        }
        return true;
    }
    if (state.two_screen) {
        if (state.two_reset_confirm) {
            state.two_reset_confirm = false;
        } else {
            state.two_screen = false;
            two_view_sig_valid = false;
        }
        game_full_redraw();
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
    return state.game || state.two_screen;
}

const uint16_t *ui_ttcounter_app_back_underlay(ui_app_ctx_t *ctx)
{
    (void)ctx;
    if (state.game) {
        return game_back_underlay;
    }
    if (state.two_screen) {
        return two_back_underlay;
    }
    return nullptr;
}

uint32_t ui_ttcounter_app_idle_timeout(ui_app_ctx_t *ctx)
{
    (void)ctx;
    return state.game ? TTC_GAME_IDLE_MS : TTC_MENU_IDLE_MS;
}

bool ui_ttcounter_app_idle(ui_app_ctx_t *ctx)
{
    (void)ctx;
    if (!state.game) {
        return false;
    }
    game_exit_to_menu();
    return true;
}