# FONTS.md — шрифты Brookesia и Uni

Источник правил: Brookesia-проект
`C:\dev\ESP32\ESP32S3_brookesia_SMART_TTCReferree`.

## 1. Разрешённые шрифты

Разрешено использовать все шрифты и размеры, которые есть в Brookesia.

| Семейство | Размеры | Роль | Где в Brookesia |
|---|---|---|---|
| Maison Neue Book | 8–48, шаг 2 (21 размер) | default English/Latin UI | `main/dark/core_data.hpp` |
| Montserrat (LVGL built-in) | 8–44, шаг 2 | fallback/default Latin UI | `sdkconfig` |
| Montserrat Medium Cyrillic | 24, 36 | Latin + Cyrillic UI | `main/dark/lv_font_cyrillic_*` |
| Step Pong digits | 80 | игровые цифры | `step_pong_app` |
| TT Counter digits | 100, 140 | игровые цифры | `tt_counter_app` |

### Maison Neue Book

Основной английский/латинский default-font Brookesia:

```text
8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30, 32, 34, 36, 38, 40, 42, 44, 46, 48
```

21 размер, шаг 2 px. Файлы:
`components/brookesia_core/systems/base/assets/fonts/maison_neue_book/`.

В speaker quick settings явно используются `12`, `16`, `20` px.

### Montserrat (LVGL built-in)

В `sdkconfig` включены размеры:

```text
8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30, 32, 34, 36, 38, 40, 42, 44
```

Default: `CONFIG_LV_FONT_DEFAULT_MONTSERRAT_14=y` — **Montserrat 14 px**.

Явно используются:

| Размер | Где |
|---:|---|
| 10 px | QR-виджет |
| 18 px | календарь digits-face |
| 24 px | pay ticket |
| 40 px | pay ticket |

### Montserrat Medium Cyrillic

`lv_font_cyrillic_24` и `lv_font_cyrillic_36` содержат ASCII + Cyrillic,
поэтому подходят и для английского, и для русского текста.

| Размер | Где |
|---:|---|
| 24 px | заголовок `Settings`, labels, buttons, status |
| 36 px | roller values, colon, large titles |

### Игровые цифровые шрифты

| Шрифт | Размер | Где |
|---|---:|---|
| `step_pong_font_digits_80` | 80 px | Step Pong |
| `tt_counter_font_score_small_100` | 100 px | TT Counter |
| `tt_counter_font_score_big_140` | 140 px | TT Counter |

## 2. Доступность в Uni

Все перечисленные шрифты физически добавлены в Uni.

| Группа | Символы | Количество |
|---|---|---:|
| Maison Neue Book | `uni_font_maison_8` … `uni_font_maison_48` | 21 |
| Montserrat | `uni_font_montserrat_8` … `uni_font_montserrat_44` | 19 |
| Montserrat Medium Cyrillic | `uni_font_cyr24`, `uni_font_cyr36` | 2 |
| Игровые цифры | `uni_font_step_pong_80`, `uni_font_tt_score_100`, `uni_font_tt_score_140` | 3 |

Итого 45 шрифтов, 43 новых набора (21 + 19 + 3).

Заголовок: `components/uni_ui/include/brookesia_fonts.h`.

API реестра:

```cpp
#include "brookesia_fonts.h"

int count = uni_font_brookesia_count();
const uni_font_t *font = uni_font_brookesia_get(index);
```

Готовые extern-имена: `uni_font_maison_*`, `uni_font_montserrat_*`,
`uni_font_cyr24`, `uni_font_cyr36`, `uni_font_step_pong_80`,
`uni_font_tt_score_100`, `uni_font_tt_score_140`.

Генератор: `tools/convert_brookesia_fonts.py`.

## 3. Правила

1. Использовать реальные размеры из таблицы Brookesia.
2. Не придумывать промежуточные размеры.
3. Не менять размер статического текста через дробный `scale`.
4. Для колёс дальние значения уменьшать только по прозрачности, не по размеру.
5. Новый шрифт сначала добавить в `FONTS.md` и `AGENT.md`.
6. Не использовать случайные системные шрифты вне списка Brookesia.

## 4. Исключения

Графические ассеты циферблатов не являются UI-текстом:

- Slipstream neon-глифы;
- сегментные цифры digits-face;
- иконки и изображения.

Они не используются для подписей и обычного UI-текста.

## 5. Текущее использование в Uni

| Место | Шрифт |
|---|---|
| Колёса дня/месяца/года/часов/минут | `uni_font_cyr36` |
| Значения колёс | `uni_font_cyr36`, scale 1.0 |
| Надпись `Settings` | `uni_font_cyr24`, зелёная |
| Кнопка `СИНХРОНИЗАЦИЯ` | `uni_font_cyr24` |
