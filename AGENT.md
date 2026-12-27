# AGENT.md — Uni SmartWatch

> **Правило:** после любых изменений кода всегда собирать recovery и основную прошивку и **сразу прошивать устройство** через `tools/flash_all.ps1` без дополнительных вопросов. Прошивка — обязательная часть завершения задачи. Не использовать в корне проекта обычный `idf.py flash`: при наличии `factory`-раздела IDF пишет основную прошивку в него и затирает recovery.

> **Память и internal RAM (обязательно):** перед добавлением крупных статических массивов, буферов, задач или BLE/Wi-Fi/TLS-функций прочитать общий документ [`MEMORY_OPTIMIZATION.md`](/opt/data/hermes-home/skills/smartwatch/MEMORY_OPTIMIZATION.md) — разбор OOM 1.5.7, правила PSRAM/`EXT_RAM_BSS_ATTR`, стеков задач и BLE guard.

## 1. Проект

- Устройство: Waveshare ESP32-S3-Touch-AMOLED-2.06.
- MCU: ESP32-S3, 2 ядра, 240 МГц, 512 КБ SRAM + 8 МБ PSRAM.
- Дисплей: SH8601, 410×502, QSPI, TE GPIO13, X offset 22.
- Touch: FT5x06, I2C `0x38`, INT GPIO38, RST GPIO9.
- RTC: PCF85063, I2C `0x51`.
- PMU: AXP2101, I2C `0x34`; IMU: QMI8658.
- OS: ESP-IDF 5.4.4 / FreeRTOS.
- UI: собственный `uni_ui` на raw `unitem`, **без LVGL**.
- Основной циферблат: процедурная галактика + Slipstream neon; есть digits-face.
- Приложения в лаунчере: `ttcounter`, `imu` (IMU BALL), `settings`, `proxy` (сейчас заглушка вместо полного приложения), `agent`, `wifi`, `cust` (CUST: custom OTA + диагностика логов), `recovery` (перезагрузка в постоянный factory-recovery с подтверждением).
- Pay Ticket — отдельный lock/setup-экран, не плитка лаунчера.
- `proxy` в заводском репозитории — только заглушка (`selector`/`PRX`/`SELECTOR`); runbook развёртывания/порта — `docs/PROXY_APP.md`. Полная реализация Proxy VPN осталась в custom-прошивках 1.2.6–1.2.13.
- NVS хранит экран/циферблат; BOOT GPIO0 выключает питание через AXP2101.

### Версии прошивок: заводские и кастомные (обязательно)

В проекте два вида версий, формат `major.minor.patch`:

- **Заводские (factory)** — третий разряд всегда `0`: `1.3.0`, `1.4.0`,
  `1.5.0`. Это общая база для всех устройств; заводские версии меняет
  разработка/агент в базовом репозитории.
- **Кастомные (custom)** — только на основе конкретной заводской версии:
  тот же `major.minor`, третий разряд `1..N`: `1.3.1`, `1.3.4` (на базе
  `1.3.0`). В одном `major.minor` заводская версия всегда `X.Y.0`, кастомные —
  только `X.Y.1+`. Нельзя делать заводскую версию с `patch > 0` или кастомную
  с `patch == 0`.
- **Никогда не менять кастомные прошивки — только заводские.** Кастомные
  прошивки меняются/собираются отдельно для каждого устройства (свой
  workspace/агент). На основе одной заводской версии `X.Y.0` может быть много
  разных кастомных: `1.3.1`, `1.3.2`, `1.3.4` и т.д. для разных устройств.
- Выпуск новой заводской версии: увеличить `minor` (или `major`) и обнулить
  `patch` (`1.2.0 → 1.3.0`); в `version.txt` заводской сборки всегда `.0`.
- Кастомная сборка для устройства берёт заводскую базу `X.Y.0` и получает
  `X.Y.<patch>` (`1..`); `patch` — счётчик кастомных сборок этого устройства
  в рамках этой заводской базы.
- `version_is_custom()` в `uni_wifi.cpp` определяет трек по `patch > 0`:
  `.0` — factory, `> 0` — custom. Не ломать эту семантику.
- **GitHub (обязательно):** в репозиторий `Valeron001/SmartWatch60Hz` пушить
  только заводские (factory) прошивки (`X.Y.0`). Кастомные прошивки (`X.Y.N`,
  `N >= 1`) и изменения конкретных устройств/агентов в GitHub не пушить.

### QMI8658: оси на этом устройстве

Физические оси QMI8658 на этой плате, если смотреть на экран:

- QMI `+X` → **вверх**;
- QMI `+Y` → **вправо, к разъёму USB**;
- QMI `+Z` → **из центра экрана перпендикулярно наружу**.

Акселерометр возвращает proper acceleration, поэтому для движения объекта
после вычитания baseline используется проверенный маппинг:

```cpp
const float screen_ax = -ay;
const float screen_ay =  ax;
```

`az` не используется. Нельзя напрямую применять body-frame X/Y из STEP PONG:
на этой плате QMI развёрнут относительно экрана. Для шара в `IMU BALL`
используется именно этот маппинг; baseline фиксируется при входе в приложение.

### Быстрый старт

Всегда после изменений собирать и прошивать устройство скриптом:
`tools/flash_all.ps1 -Port COM7` (собирает `recovery` и основную прошивку,
затем пишет bootloader, table, otadata с выбором `ota_0`, recovery в
`0x20000` и основную прошивку в `0x140000`). `flash-and-monitor.ps1` вызывает
тот же скрипт и открывает монитор. Обычный `idf.py -p COM7 flash` в корне
опасен: IDF считает `factory`-раздел основным и записывает туда main,
затирая recovery.

```powershell
& "C:\esp\v5.4.4\esp-idf\export.ps1"
# или сразу собрать и прошить оба образа:
& .\tools\flash_all.ps1 -Port COM7
```

Перед прошивкой закрыть/убить VSCode-мониторы, иначе COM7 занят:

```powershell
Get-CimInstance Win32_Process |
  Where-Object { $_.CommandLine -match 'esp_idf_monitor|idf_monitor' -and $_.Name -eq 'python.exe' } |
  ForEach-Object { Stop-Process -Id $_.ProcessId -Force }
```

### Основные файлы

- `components/uni_ui/uni_ui.cpp` — frame engine, canvas, unitem, wheel, damage/bands, NVS/power.
- `components/uni_ui/include/uni_app.h` — `UiBuilder`, `ui_wheel_t`, `ui_wheel_field_t`, `ui_app_t`.
- `components/uni_ui/apps/` — приложения и реестр `ui_apps.cpp`.
- `components/uni_ui/apps/app_settings.cpp` — настройки даты.
- `components/uni_ui/apps/app_pong.cpp` — минимальный тест вложенных колёс.
- `components/uni_display_raw/` — raw QSPI backend.
- `components/uni_ui/assets/` — шрифты, Slipstream-глифы.
- `components/uni_proxy/` — QR-библиотека: `qrcodegen.c/.h` (Nayuki, MIT, адаптирован без LVGL), `uni_qr.c`, `include/uni_qr.h`, `CMakeLists.txt`; сюда же добавляется backend приложения Proxy.
- `components/uni_agent_creds/` — загрузка `https://otattcounter.ru/cr_agent.bin` (или `settings/ota_url`), AES-128-CBC-расшифровка общим ключом Hermes, выбор записи по MAC Wi‑Fi STA, хранение `agent_id/agent_tok/agent_url/dash_user/dash_pass/panel_url` в NVS `settings`; `components/uni_ui/apps/app_agent.cpp` — приложение `AGENT AI` («Создать Hermes», 5 кнопок меню, QR панели/дашборда с логином/паролем, обновление данных; подменю `App Contactor Android` — кнопки «Скачать Contactor_Notify» и «Contactor Token» — заглушки с надписью «Заглушка» и возвратом в подменю, без QR, пока Android-приложение Contactor не готово).
- `components/uni_diag_journal/` — энергонезависимый журнал `BOOTLOG`/`HEALTH`/`RECOVERY`: сырой раздел `diag` (`data/0x40`, `0x12000`, 56 КБ, power-loss-безопасное кольцо с CRC и флагами отправки), при его отсутствии — NVS-кольцо `diag_jr`; `RTC_NOINIT` breadcrumb этапа загрузки, 5-минутные heartbeat, снимок boot/otadata/health; используется main, recovery, OTA, health, BLE/Wi-Fi. Подробности — `docs/DIAG_JOURNAL.md`.
- `components/uni_recovery/` — `uni_recovery_available()`, `uni_recovery_reboot()`, `uni_recovery_health_init()` (health-счётчик panic/WDT сбросов в NVS `uni_health/bad`, порог 2, сброс через 60 с стабильной работы; все события пишутся в `diag`).
- `components/uni_ble_core/` — общий владелец стека Bluedroid (refcount `uni_ble_core_acquire/release`, GAP/GATTS/GATTC диспетчеры, security, MTU 512); потребители — `uni_ttcounter_ble` и `uni_hid_host`.
- `components/uni_hid_host/` — BLE HID-хост (central/HOGP) для внешнего брелока S01 в TTC; низкий duty скана, неблокирующие `uni_hid_host_try_acquire()` / `release_async()`.
- `docs/TTC_HID_брелок_S01.md` — подключение и кнопки брелока S01 в TTC.
- `components/uni_ui/apps/app_recovery.cpp` — приложение лаунчера `RECOVERY`/`REC` с подтверждением перехода в factory recovery.
- `recovery/` — отдельный минимальный проект recovery-прошивки (Wi‑Fi STA + HTTPS OTA завода + минимальный экран статуса/прогресса; ~920 КБ при лимите раздела 1.125 МБ); `recovery/main/main.cpp`, `recovery/main/recovery_ui.cpp/.h`, `recovery/main/Kconfig.projbuild`, `recovery/sdkconfig.defaults`, `recovery/version.txt` (`1.1.0`). Использует общий `../partitions.csv`, `components/uni_display_raw` (2 DMA буфера, 16 строк), PMU AXP2101 через I2C1 (GPIO15/14), компактный 5x7 шрифт (латиница + нужная кириллица), credentials из `settings` (`wifi_ssid_1/2`, `wifi_pass_1/2`, legacy), URL завода `https://otattcounter.ru/smartWatch_60hz.bin`; тестовое переопределение — NVS `settings/recovery_url`. Экран показывает `ВОССТАНОВЛЕНИЕ`, статусы подключения/загрузки/ошибки, версию и прогресс-бар `%`.
- `tools/flash_all.ps1`, `tools/make_ota_data.py` — сборка/прошивка recovery + main и генерация otadata с выбором `ota_0`; `tools/flash_layout.ps1` — однократное обновление только таблицы разделов (`0x8000`) и recovery (`0x20000`) с сохранением NVS/otadata/слотов.
- `partitions.csv` — `nvs 24K @0x9000`, `otadata 8K @0xf000`, `phy_init 4K @0x11000`, `diag data/0x40 56K @0x12000`, `recovery app/factory 0x120000 @0x20000`, `ota_0 app/ota_0 0x760000 @0x140000`, `ota_1 app/ota_1 0x760000 @0x8a0000`. `docs/DIAG_JOURNAL.md` — диагностический журнал и порядок раскатки.
- `docs/RECOVERY_PARTITION.md` — обоснование постоянного recovery-раздела.
- `docs/PROXY_APP.md` — обязательный runbook для Proxy (полный порт `Selector_proxy_app` из Brookesia).
- `docs/selector_proxy.md` — серверная часть Proxy: `prx_1.bin`, 3x-ui, JSON, AES-ключ (UI-часть устарела, см. `docs/PROXY_APP.md`).
- `FONTS.md` — правила использования UI-шрифтов (Brookesia: cyr24/cyr36).

## 2. Архитектура UI

- `UiBuilder` строит кадр из `unitem`-элементов.
- `ui_layout_current()` вызывается один раз за кадр; `ui_build_current()` — чистая сборка.
- `ui_draw_split()` не делает layout; снимки/кэши используют `ui_draw_snapshot_split()`.
- Повреждения (damage) ведутся по горизонтальным полосам.
- Кастомные виджеты: `UNITEM_WHEEL_FIELD`.
- `ui_wheel_field_t` описывает геометрию строки, viewport колеса, scale/spacing, синий бокс и label.
- `ui_wheel_field_draw()` рисует фон строки, label, белую скруглённую панель и содержимое колеса.
- `ui_wheel_draw()` рисует синий selection box и значения; получает **уже обрезанный canvas**.

## 3. Паттерн: сдвиг дочернего рисунка после clip canvas

### Симптом

Внутри белой скруглённой панели синий прямоугольник и текст:

- сдвинуты вниз;
- имеют разрывы;
- частично выходят за пределы родителя;
- белая панель при этом нарисована правильно.

В PONG это воспроизводилось даже на пустых колёсах без цифр и без вращения.

### Причина

В `ui_wheel_draw()` создавалась копия canvas:

```cpp
ui_canvas_t wc = *c;
```

Затем `wc.y0` обрезался до верхней границы колеса:

```cpp
if (wc.y0 < y) wc.y0 = y;
```

Но `wc.buf` продолжал указывать на **старое начало полосы**. Все функции рисования вычисляют строку как:

```cpp
buf + (y - c->y0) * stride + (x - c->buf_x0)
```

После изменения `y0` это давало сдвиг вниз на:

```text
wheel_y - band_y0
```

Поэтому синий бокс и значения уезжали вниз и выходили за родителя. Белая панель рисовалась через исходный `c` без клипа, поэтому оставалась правильной.

### Исправление

Файл: `components/uni_ui/uni_ui.cpp`, `ui_wheel_draw()`.

```cpp
ui_canvas_t wc = *c;
const int old_y0 = wc.y0;

if (wc.x0 < x) wc.x0 = x;
if (wc.y0 < y) wc.y0 = y;
if (wc.x1 > x + w - 1) wc.x1 = x + w - 1;
if (wc.y1 > y + h - 1) wc.y1 = y + h - 1;

if (wc.x0 > wc.x1 || wc.y0 > wc.y1) {
    return;
}

wc.buf += (size_t)(wc.y0 - old_y0) * wc.stride;
```

Строки исправления: `uni_ui.cpp:489-497`.

### Общее правило

`ui_canvas_t` задаёт не только границы клипа, но и начало буфера:

- `buf` указывает на первый пиксель строки `y0`;
- `buf_x0` — абсолютная X-координата начала буфера;
- `ui_fill_rect()` и `ui_blend_px()` используют `y - y0` и `x - buf_x0`.

Если создаёшь дочерний canvas и **поднимаешь верхнюю границу** `y0`, обязательно сдвинь `buf`:

```cpp
c.buf += (size_t)(new_y0 - old_y0) * c.stride;
c.y0 = new_y0;
```

Нельзя менять только `y0`.

Если меняется X-начало буфера, аналогично нужно согласованно менять `buf_x0` (и при необходимости `buf`). Для обычного клипа по X без переноса начала буфера достаточно менять `x0/x1`.

### Почему это важно

Это не ошибка геометрии колеса и не повод двигать синий бокс вручную. Любой дочерний рисунок, сделанный через такой canvas, будет сдвинут:

- синий selection box;
- цифры/текст;
- любые будущие вложенные виджеты.

Исправление общее для PONG и SET.

### Как воспроизвести

1. Нарисовать белый скруглённый родитель `176×88`.
2. Внутри нарисовать синий скруглённый прямоугольник `136×88` с тем же `y`.
3. Рисовать синий бокс через canvas, у которого `y0` обрезан по верху родителя, но `buf` не сдвинут.
4. Синий бокс уедет вниз, появятся разрывы и выход за родителя.

### Как проверить

- SET: дата-колёса используют тот же `ui_wheel_draw()`.
- Синий бокс должен быть вровень с белой панелью сверху и снизу.
- PONG теперь проверяет retained scene и clipping дочерней панели.

### Чек-лист диагностики

1. Белый родитель правильный, а дочерний элемент сдвинут? Проверять canvas-копию.
2. Сравнить `y0` родителя и дочернего canvas.
3. Проверить, что `buf` сдвинут на `(new_y0 - old_y0) * stride`.
4. Проверить, что `buf_x0` не изменён без необходимости.
5. Убедиться, что проблема не маскируется ручным `box_dy`.
6. Проверить на колесе, которое пересекает границу полосы.
7. После исправления пересобрать и прошить; проверить PONG и SET.

## 4. Текущее состояние

- Canvas-фикс применён глобально в `ui_wheel_draw()`.
- PONG — тест scene graph: вложенная панель, clipping, кнопки TAP/MOVE/COLOR.
- SET использует тот же код колеса; отдельный фикс в `app_settings.cpp` не нужен.
- Последняя сборка и прошивка выполнены успешно.

## 5. Шрифты Brookesia и Uni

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

## 6. Правила размещения новых UI-элементов

Полная версия: `UI_RULES.md`. Новый экран/виджет без явной схемы координат,
Z-order, hit-rect, жестов и redraw не добавлять.

1. Сначала описать родителя, координаты, размеры, scroll/content height,
   Z-order, состояния, hit-rect, владельца жеста и критерии приёмки.
2. Unitem — абсолютные координаты экрана. Для страниц считать всё от
   одного `page_y = page_top - scroll`; не смешивать page-local и screen coords.
3. Любой clip по `y0` обязан сдвигать `buf`; не менять `y0` без сдвига буфера.
4. Не рисовать прямоугольную заливку поверх скруглённого родителя.
5. После изменения состояния, не видимого в item hash, вызывать
   `uni_app_request_redraw()`.
6. При движении страницы/текста — полный redraw, иначе появляются ghost-глифы.
7. Текст для `ui.font()` хранить только в static/долгоживущем буфере.
8. Один жест — один владелец: колесо, список, страница или back.
9. Список/dropdown позиционировать от поля; поле с белой рамкой не должно
   исчезать. Selected row должен иметь контрастный фон.
10. Шрифты — только из `FONTS.md`; без дробного scale.
11. Ключевые размеры — в именованные константы, не магические числа.
12. Новый примитив сначала проверять в минимальном тестовом приложении:
    границы, band boundary, scroll, open/closed, touch внутри/снаружи.
13. Перед прошивкой пройти чек-лист и тест-матрицу из `UI_RULES.md`.
14. Для любого нового экрана/приложения с анимированным возвратом (SWAP)
    проверить правило ниже: во время анимации показывается предыдущий экран,
    а не заглушка/лаунчер.

### Анимированный SWAP возврата (обязательное правило для всего проекта и новых приложений)

- **Всегда:** при анимации свайпа/возврата (`ui_back_prev`) должен
  показываться предыдущий (parent) экран — тот, куда пользователь
  возвращается. Показывать вместо него заглушку, пустой экран или Launcher
  запрещено, если возврат идёт не в Launcher.
- Это правило действует для **всех приложений проекта и всех новых
  приложений**, включая вложенные экраны внутри одного приложения
  (например, Contactor / подтверждение «Обновить» → меню Agent AI).
  Реальный баг Agent AI: при свайпе с Contactor/Confirm под анимацией
  оказывался Launcher, потому что не был задан `back_underlay`; сам возврат
  при этом был правильным.
- Как реализовать правильно:
  1. Перед переходом с parent-экрана на вложенный экран снять снимок
     parent-экрана в PSRAM (`uni_ui_snapshot_scene()`), например в
     `back_underlay`; делать это до `destroy_scene_only()` / перестройки
     scene.
  2. Для вложенного экрана вернуть этот снимок из `back_underlay` в
     `ui_app_t` и выставить `back_priority` (чтобы свайп, начатый на кнопке,
     тоже шёл через системную анимацию).
  3. Выставить приложению `UI_APP_FLAG_BACK_ANIM`.
  4. При возврате на parent-экран освободить снимок; при выходе из
     приложения (`exit`) обязательно освободить PSRAM.
  5. Проверить свайп из обоих мест: с фона экрана и с кнопки; в обоих
     случаях под анимацией должен быть именно parent-экран.
- Если возврат идёт из приложения в Launcher, parent — Launcher (его
  снапшот `ui_cache[0]`); для внутренних переходов между экранами одного
  приложения parent — предыдущий экран этого приложения.
- Экранная кнопка «Назад» — по желанию пользователя (необязательна).

## 7. Scene graph — фазы 1–2

- API: `components/uni_ui/include/uni_scene.h`, реализация `uni_scene.cpp`.
- Pool: 64 узла, стабильные handle с generation.
- Узлы: `Panel`, `Label`, `Button`.
- Есть локальные координаты, layout в глобальные, parent/child, z-order,
  dirty layout, copy-text, emit в `UiBuilder`.
- Clipping: `clip_children`, `push_clip/pop_clip`, clip в unitem, draw и hit-test.
- Демо: приложение `PONG` (`app_pong.cpp`), дочерняя панель выходит за родителя
  и должна обрезаться.
- Пока нет: flex/grid, scroll-view, event bubble/capture, scene-жестов
  и scene-колеса. Добавлять эти возможности по одной фазе.
- Новые элементы переводить на scene API постепенно; Settings/PONG не ломать.

## 8. Heavy backend lifecycle: IMU, Wi-Fi, BLE

Тяжёлые подсистемы не инициализировать в `app_main()` «на всякий случай».
Правило: **инициализация только при первом реальном использовании,
освобождение всех ресурсов, когда backend больше не нужен.**

Каждый backend обязан иметь контракт:

```c
esp_err_t backend_bind_xxx(...);  // сохранить bus/handle, без init
bool      backend_acquire(void);  // refcount++; первый acquire -> init
void      backend_release(void);  // refcount--; 0 -> deinit/free
bool      backend_is_ready(void);
```

Требования:

- `acquire`/`release` защищены mutex; refcount атомарный.
- На первом `acquire` инициализировать драйвер; при ошибке refcount откатить.
- На последнем `release` остановить и удалить задачи, очереди, таймеры,
  DMA-буферы и I2C-устройство.
- Для Wi-Fi: `esp_wifi_stop`/`esp_wifi_deinit`, удалить event handler/netif.
- Для BLE: остановить host/controller и задачи GATT/scanning, освободить
  NimBLE/Bluedroid.
- Для IMU: выключить сенсоры и удалить I2C device.
- Долгие операции (калибровка, сканирование, OTA) — в отдельной задаче,
  не в UI/touch task.
- После `release` handles обнулять; следующий `acquire` начинает с чистого
  состояния.

Эталон: `components/uni_imu`:

- `uni_imu_bind_i2c()` — только сохраняет общий I2C bus;
- `uni_imu_acquire()` — lazy init QMI8658;
- `uni_imu_calibrate()` — вызывается из фоновой задачи;
- `uni_imu_release()` — выключает сенсоры и удаляет I2C device.

Страница SET «Калибровка» использует `acquire → calibrate → release`.

Wi-Fi OTA:

- компонент `components/uni_wifi`;
- credentials и URL читаются из NVS namespace `settings`:
  - `wifi_ssid`;
  - `wifi_pass`;
  - `ota_url`;
- если `ota_url` пуст, используется
  `https://otattcounter.ru/smartWatch_60hz.bin`;
- connect/OTA выполняются в отдельной задаче Core 1, UI только опрашивает
  состояние;
- приложение `WIFI OTA` в `components/uni_ui/apps/app_wifi.cpp`;
- экран поддерживает SCAN, выбор сети, Brookesia-клавиатуру и ввод пароля;
- в `WI-FI OTA` только заводская OTA-кнопка; кнопка и запуск custom OTA —
  только в приложении `CUST`;
- credentials сохраняются в NVS только после успешного `connect_ap`;
- из-за внутренней RAM под Wi-Fi используются 16 строк/2 DMA buffers;
  не поднимать band rows обратно без проверки `wifi_scan`/`wifi_init`;
- mbedTLS должен использовать внешний SPIRAM:
  `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y`;
  иначе HTTPS OTA падает на `mbedtls_ssl_setup` с `-0x7F00`
  (`MBEDTLS_ERR_SSL_ALLOC_FAILED`) при нехватке internal RAM;
- hardware AES отключён (`CONFIG_MBEDTLS_HARDWARE_AES=n`): его DMA-буферы
  не помещаются во внутреннюю RAM рядом с дисплеем; используется software AES;
- прогресс OTA отдаётся через `uni_wifi_get_ota_progress()`:
  `percent` / `bytes_read` / `bytes_total`; backend обновляет его после
  каждого `esp_https_ota_perform()`, UI только опрашивает;
- экран OTA (`Mode::OTA`) рисует progress ARC и проценты; не выполнять
  TLS/OTA-вызовы из UI task;
- при `NO_UPDATE`/`ERROR` ARC и проценты скрываются, показывается сообщение
  с текущей/серверной версией;
- после успешного OTA backend пишет `settings/ota_success` и
  `settings/ota_server_version`, UI при загрузке открывает приложение
  `WIFI OTA`, app потребляет флаг и показывает успех;
- для back-анимации вложенного экрана app обязан вернуть готовый
  PSRAM-снимок предыдущего (parent) экрана через `back_underlay`; UI копирует
  его в `ui_back_prev` (общее правило — раздел 6). SET с длинным pager
  не меняется;
- перед записью OTA сравниваются `remote.version` из
  `esp_https_ota_get_img_desc()` и `esp_app_get_description()->version`;
  образ прошивается только если remote **строго новее**; иначе abort и
  состояние `UNI_WIFI_OTA_NO_UPDATE`.

## 9. Паттерн: динамический текст, damage и clip

### Симптом

После изменения `Label`/`Button` остаются хвосты старого текста: в поле
пароля, в строках сканирования Wi-Fi, в списках и других динамических строках.
Особенно заметно при переходе длинная строка → короткая, при удалении
символов и при смене текста без изменения размера узла.

### Причина

Текст может быть шире `Rect` узла. Если при обновлении отметить damage только
по `Rect`, старые глифы за его правой границей не стираются. Дополнительно
текст без clip может рисоваться поверх соседних элементов.

### Решение в `Scene`

Реализовано в `components/uni_ui/uni_scene.cpp`:

1. `Scene::set_text()` ставит `damage_dirty` и вызывает `mark_dirty()`.
2. `Scene::emit()` для `Kind::Label` и `Kind::Button` расширяет damage до
   **всей ширины строки экрана**, а не только до `Rect` узла.
3. `Scene::emit_node()` рисует текст `Label`/`Button` внутри
   `ui.push_clip(...)` по `Rect` узла. Текст не выходит за viewport.

Итог: старый и новый текст всегда очищаются в пределах своей строки, а
длинный текст обрезается по узлу, а не залезает на соседние кнопки.

### Правила для новых экранов

1. Менять динамический текст только через `Scene::set_text()`, не рисовать
   его напрямую через `ui.font()` без собственного полного damage и clip.
2. `Rect` текстового узла — это viewport. Хочешь больше текста — увеличивай
   `Rect`, уменьшай шрифт или делай прокрутку; не рассчитывай на overflow.
3. Не вызывать `uni_app_request_damage()` с узкой областью только под старую
   длину текста: Scene уже делает корректный full-row damage.
4. Для часто меняющихся строк обновлять текст только при реальном изменении
   (`set_text_if_changed` или сравнение), чтобы не гонять полную строку каждый кадр.
5. Поле ввода — отдельный `Panel` (фон/рамка) и `Label` внутри; кнопка
   подтверждения должна быть **вне** поля, если поле должно совпадать по
   ширине с областью ввода.
6. Для placeholder (например SSID) использовать тот же Label: пока строка
   пустая — серый placeholder, после первого символа — обычный текст пароля;
   и то и другое проходит через `Scene::set_text()`.

### Обязательный тест

- длинный текст → короткий;
- короткий → длинный;
- удаление последнего символа и возврат placeholder;
- переключение раскладки/списка без изменения координат;
- проверить, что за правой границей поля и строки нет остатков глифов.

## 10. Black Hole на классическом циферблате

- Чёрная дыра (кот в шляпе) рисуется **вместо Galaxy** на CLASSIC face;
  Galaxy-код сохранён и используется как fallback. Переключатель:
  `UI_WATCH_BG` в `components/uni_ui/uni_ui.cpp` (`UI_WATCH_BG_BLACKHOLE` по
  умолчанию, `UI_WATCH_BG_GALAXY`).
- **Ассеты хранятся на SD-карте** (FAT32): несколько файлов в
  `/sdcard/faces/*.bin` (до 24) + совместимый `/sdcard/blackhole.bin`;
  в списке обоев последним пунктом всегда есть встроенная **«Галактика»**
  (путь-маркер `@galaxy`, фон Galaxy).
  Заголовок и формат прежние: **205×251**, indexed8, **94 кадра, ~11.75 fps, 8.0 с**,
  `format 2` (индексы + палитра 256×RGB565 LE), заголовок 4 КБ, magic
  `0x41484255`, `frame_bytes = 51968`, `reserved[0]` = loop_ms (8000),
  `reserved[1]` = mode. На экран выводится с ровным 2× nearest upscale до
  **410×502** (full-screen), позиция `(0, 0)`. Источник: `images/catHat.mp4`
  (1280×720, 24 fps, 8.0 с). Ассет 4 889 088 Б.
- SD-слот (плата Waveshare 2.06, `docs/SD_Card.png`) подключён как SPI:
  MOSI=GPIO1, SCK=GPIO2, MISO=GPIO3, CS=GPIO17; CD/D1/D2 не разведены.
  Реализация по образцу Brookesia
  (`C:\dev\ESP32\ESP32S3_brookesia_SMART_TTCReferree\components\sd_service`):
  - основной путь — **SDMMC 1-bit** (`CLK=GPIO2`, `CMD=GPIO1`, `D0=GPIO3`,
    GPIO17 подтянут вверх как D3), 40 МГц High Speed;
  - fallback — **SDSPI** (`SPI3_HOST`, CS=GPIO17, 400 кГц init → 20 МГц);
  - `esp_vfs_fat_sdmmc_mount` / `esp_vfs_fat_sdspi_mount` в `/sdcard`,
    `format_if_mount_failed=false`; поддерживается только FAT32 (exFAT в
    IDF 5.4.4 не включён). В `sdkconfig.defaults`:
    `CONFIG_FATFS_LFN_HEAP=y`, `CONFIG_FATFS_MAX_LFN=255`,
    `CONFIG_FATFS_API_ENCODING_UTF_8=y` (кириллица в именах файлов),
    `CONFIG_FATFS_ALLOC_PREFER_EXTRAM` выключен (DMA-буферы FATFS во
    внутренней RAM).
- Выбор ассета: при входе в `SET` и после mount `ui_bh_task` сканирует
  `/sdcard/faces/*.bin` (проверка заголовка `ui_bh_header_valid`) и
  `/sdcard/blackhole.bin`, сортирует по имени; имя в списке = имя файла без
  `.bin` (до 28 байт UTF-8, длинное обрезается с `...`), legacy
  `/sdcard/blackhole.bin` показывается как **«Кот в шляпе»**, а
  `/sdcard/faces/mermaid1.bin` — как **«Русалка»**. Последним пунктом всегда
  добавляется **«Галактика»** (`UI_FACE_GALAXY_PATH = "@galaxy"`). Активный
  путь хранится в NVS `uni_ui/face_path` (`@galaxy` для «Галактики»); если
  выбранный файл пропал — берётся первый валидный ассет; если SD нет — в
  списке остаётся только «Галактика» и рисуется Galaxy. API для UI:
  `uni_faces_refresh/count/get_name/active/select` (`include/uni_ui.h`).
- Переключение: `uni_faces_select()` обновляет путь, пишет NVS, инкрементит
  `ui_bh_reload_gen` и будит задачу. `ui_bh_task` прерывает потоковое чтение,
  закрывает файл, переаллоцирует кольцо под новый `frame_bytes` и открывает
  новый ассет без размонтирования SD; стартовый `start_seq` считается от
  общего времени анимации (`ui_bh_total_us` под `ui_bh_time_mux`) под новые
  `frames`/`loop_ms`. Во время `SET` watch-фон скрыт, поэтому новый ассет
  успевает наполнить кольцо до возврата. Для «Галактики» задача ставит
  `ui_bh_ready = 0`, не открывает файл и ждёт смены `ui_bh_reload_gen`
  (SD остаётся смонтированной); `ui_watch_layout` рисует встроенный Galaxy.
- Режим **`pingpong`** (`reserved[1] = 2`, `convert_anim.py --mode pingpong`)
  используется для «Черная дыра 2» и «Русалка». Логический `seq` идёт вперёд,
  а `ui_bh_sequence_frame()` отображает его треугольником `0..N-1..1`;
  читатель делает `lseek` на кадр (замер обратного чтения: avg ~39.7 мс,
  max ~50.3 мс). Цикл жёстко синхронизирован с AOD-таймером 10 с
  (`UI_WATCH_DIM_MS`), `loop_ms` для mode 2 не используется:
  `want = ui_bh_pp_cycle * (N - 1) + floor(elapsed * N / 10000)`, где
  `elapsed = ui_now_ms() - ui_last_interaction_ms` (clamp 0..10000),
  `idx` clamp 0..N-1. В начале активного периода (старт/пробуждение) кадр 0
  показывается первым, кадр N-1 — последним ~за 60 мс до DIM; после DIM и
  касания `ui_bh_pp_cycle++`: обратный ход начинается с кадра N-1 и
  заканчивается кадром 0 перед DIM, затем снова вперёд. При смене ассета
  `cycle = 0` (и `ui_last_interaction_ms = now`), задача для mode 2 стартует
  кольцо с `seq = 0`. Таймеры AOD (10 с / 10 мин) не изменены.
- Потоковое чтение (`ui_bh_task`, core 0, приоритет 5, стек 8192):
  заголовок читается из файла и валидируется динамически (размеры, формат,
  `frames` до 4096); кадры читаются в **кольцевой буфер из PSRAM** (до 8
  слотов × `frame_bytes`, лимит ~700 КБ, минимум 2 слота). UI не блокируется:
  `ui_bh_pick()` берёт последний готовый кадр ≤ текущего времени анимации,
  `item->tag` = абсолютный номер кадра (item-diff по нему срабатывает даже при
  повторе указателя слота). В AOD чтение останавливается; при ошибке
  чтения/вынимании карты — **Galaxy fallback** и повторный mount раз в 3–5 с.
- Авто-копирование legacy flash-ассета из хвоста app-раздела удалено:
  прошивка играет только файлы с SD и не восстанавливает `blackhole.bin` из
  flash (иначе при удалении файла появлялся дубль из старого хвоста).
  `tools/append_anim.py` оставлен только для старой схемы app-tail.
- Размер: app-образ 3 104 928 Б < app-раздел 8 323 072 Б (`0x7F0000`);
  свободно ~63%. OTA-образ — обычный `build/smartwatch_60hz.bin` без
  дополнения ассетом. PSRAM: свободно ~2402 КБ после кэш-буферов, кольцо
  кадров занимает ~416 КБ (8×51968).
- Генерация: `python tools\video_keyframes.py --video images/catHat.mp4
  --direct --composite --crop-aspect 4:3 --out-frames 94 --loop-ms 8000
  --width 205 --height 251 --blur-sigma 2 --bg-dark 0.45 --out build\anim\png` →
  `python tools\convert_anim.py --in build\anim\png --format indexed8
  --out build\anim\blackhole.bin --loop-ms 8000 --mode sequence --no-dither`.
  Готовый файл — `build/anim/blackhole.bin` (копия `build/sd/blackhole.bin`);
  положить в `/sdcard/faces/` (любое имя `*.bin`) или в корень как
  `blackhole.bin` (legacy). Дополнительные ассеты — также в `/sdcard/faces/`.
- Настройки (`SET`, страница 3 «ДИСПЛЕЙ И ЗВУК»): кнопка «ПРОВЕРИТЬ ЗВУК»
  удалена; добавлены подпись «ОБОИ» (`y = 376`) и `uni_scene::Dropdown`
  (field `{18, 412, 374, 56}`, список `{18, 72, 374, 296}`, строки 44 px,
  раскрывается вверх поверх слайдеров; в списке всегда есть «Галактика»,
  поэтому «НЕТ ФАЙЛОВ» на практике не появляется). При входе в SET вызывается
  `uni_faces_refresh()`; если список
  изменился — `display_scene` пересоздаётся (`destroy_psram_scene` + сброс
  `face_dropdown`). Back и свайп страницы закрывают список. Тапы по полю
  dropdown и по строкам открытого списка обрабатываются до `Pager`
  (`ui_settings_app_touch` возвращает false на Down → release вызывает
  `dispatch_tap`), включая не-scrollable список; иначе `Pager` забирал
  касание и dropdown не открывался/не выбирал.
- Сборка/прошивка: `idf.py build` → `idf.py -p COM14 flash`; либо
  `tools/flash_anim.ps1` (без append).
- Координаты: видео `(0, 0, 410, 502)` на весь экран (резкая полоса 4:3
  занимает `y ≈ 96..404`); поверх него neon-часы `y = 330`, дата `y = 450`,
  батарея `y = 498`. Верхней затемняющей подложки нет (удалена, не затемняет
  видео); нижней затемняющей подложки нет. Отдельных hit-зон нет.
- Redraw: кадры ~11.75 fps (94 кадра / 8 с), damage на весь экран `410×502`
  при смене кадра, UI 60 fps; в AOD кадр замирает. Полнокадровые обновления
  видео идут с behind-scan pacing (`behind` разрешён и при `full_damage`, когда
  `watch_anim`), чтобы не было tearing/смешивания кадров на быстром движении.
- Проверка на устройстве: лог `sd: mounted SD16G via sdmmc 1-bit, 29818 MB`,
  `faces: 4 assets, active 1 (/sdcard/blackhole.bin)` (каталог: «Кот в шляпе»,
  «Черная дыра 1/2», «Русалка»),
  `sd: asset /sdcard/blackhole.bin 205x251, 94 frames, 51968 bytes/frame,
  fmt 2, loop 8000 ms, slots 8, start 0`;
  `sd: read 58 frames, avg 52323 us, max 53529 us` (40 МГц HS; на 20 МГц
  avg ~61 мс); UI `60.0 fps`, `missed 0`, `full 24/2 с`, `max ~21.9 мс`,
  `draw ~4.1 мс`. При отсутствии/SD/битом ассете — Galaxy fallback.
- Подробности: `docs/BLACK_HOLE.md`, раздел 0.

## 11. Kconfig и sdkconfig при сборке через Control Plane

- Сборка Control Plane берёт `sdkconfig` из рабочей папки (копирует его в
  `/project`), поэтому правка **только** `sdkconfig.defaults` новые опции
  не применяет: существующие значения из `sdkconfig` побеждают.
- Любое изменение Kconfig дублировать в оба файла: `sdkconfig.defaults` и
  `sdkconfig` (в `sdkconfig` заменить строку `# CONFIG_X is not set` на
  `CONFIG_X=y`; для числовых — `CONFIG_X=<n>`).
- Проверка применения: после compile убедиться, что нужные опции реально
  попали в `sdkconfig` и код под `#if CONFIG_...` скомпилирован.

## 12. Глобальные правила радиоресурсов (BLE / Wi‑Fi / IMU)

- **Wi‑Fi выключается до BLE всегда, для любых приложений.** Любой BLE-компонент
  перед `esp_bt_controller_init()`/Bluedroid/NimBLE init обязан вызвать
  `uni_radio_acquire_ble(timeout_ms, release_cb)` из `components/uni_radio/`.
  Координатор блокирует новые Wi‑Fi API, вызывает `uni_agent_log_suspend()`,
  полностью останавливает Wi‑Fi (`uni_wifi_stop_wait()`) и только потом
  разрешает BLE. Пока BLE активно, Wi‑Fi `connect/scan/OTA/sync_time`
  возвращают `ESP_ERR_INVALID_STATE`.
- **BLE всегда выключается при выходе из приложения.** `ui_app_exit()` после
  `app->exit` вызывает `ui_app_cleanup_resources()`; если
  `uni_radio_ble_active()` ещё true, выполняется
  `uni_radio_force_release_ble()` через зарегистрированный release-callback.
  `uni_radio_release_ble()` только снимает запрет Wi‑Fi; Wi‑Fi после выхода из
  BLE-приложения не обязан включаться или выключаться.
- **Отложенная отправка логов после BLE:** при захвате радио
  `uni_radio` вызывает `uni_agent_log_begin_deferred_capture()` — логи пишутся в
  RAM/NVS-кольцо, а CUST показывает статус `ЛОГИ В БУФЕРЕ (BLE)`. После
  последнего `uni_radio_release_ble()` (или force-release) вызывается
  `uni_agent_log_after_ble_release()`: запускается 30-секундная deferred-сессия
  (`ОТПРАВКА ПОСЛЕ BLE`), Wi‑Fi поднимается по сохранённым credentials и
  отправляет накопленный буфер; после успешной отправки всех строк или по
  таймауту pending снимается, логи остаются в кольце/NVS для ручной отправки.
- **IMU всегда выключается при выходе из приложения.** `ui_app_cleanup_resources()`
  всегда вызывает `tt_counter_imu_stop()`, `imu_service_force_release()` и
  `uni_imu_force_release()`. Это действует для `IMU BALL`, `TT Counter`, `SET` и
  будущих приложений; повторный вызов безопасен.
- Все переходы из приложения (back, idle, lock, setup, power-off, смена
  приложения) идут через `ui_app_exit()`; ресурсы BLE/IMU не должны оставаться
  активными после выхода.

## 13. Proxy (заводская заглушка) и документация

- В заводской прошивке 1.3.0 приложение Proxy — только заглушка: плитка
  `selector` (`PRX` / `SELECTOR`, `ui_generic_app_layout`), без собственного UI
  и backend.
- Полная реализация PROXY VPN (`app_proxy.cpp`, `components/uni_prx`,
  `qr_code.cpp`) осталась в custom-прошивках 1.2.6–1.2.13; в заводской
  репозиторий её не переносить.
- Runbook развёртывания/порта: `docs/PROXY_APP.md` (раздел 0 — обязательные
  уроки развёртывания 1.2.6–1.2.13). Серверная часть — `docs/selector_proxy.md`.
- Базовая QR-библиотека `components/uni_proxy/` (`qrcodegen.c/.h`,
  `uni_qr.c` / `include/uni_qr.h`) сохранена: `uni_qr_init/deinit`,
  `uni_qr_render_rgb565`, `uni_qr_render_fullscreen`; крупные буферы — только
  в PSRAM, не на стеке UI-задачи (6 КБ).

## 14. CUST и диагностические логи

- **`CUST`** — отдельное приложение в лаунчере (`components/uni_ui/apps/app_cust.cpp`,
  id `cust`). В первой версии: кнопка `КАСТОМНАЯ ПРОШИВКА` и кнопка
  `ДИАГНОСТИКА ЛОГОВ`. Wi‑Fi берётся из сохранённых credentials
  (настраиваются в `WI-FI OTA`); если их нет — показывать подсказку, свой экран
  скана/пароля в CUST не дублировать.
- **Экран загрузки прошивки в CUST отдельный:** главный экран — только кнопки и
  статус; при нажатии `КАСТОМНАЯ ПРОШИВКА` CUST вызывает `uni_wifi_init()`,
  при необходимости `uni_wifi_connect()`, ставит `pending_ota` и переключается
  на экран `ЗАГРУЗКА ПРОШИВКИ` с ARC/процентами/байтами/статусом. Ошибка/нет
  обновления показываются на этом же экране; back возвращает в меню CUST после
  завершения/ошибки, во время OTA/подключения back блокируется. `uni_wifi_*`
  API сами делают lazy `uni_wifi_init()`, если mutex ещё не создан.
- **Логи пишутся всегда в RAM + NVS, но Wi‑Fi в обычной работе НЕ поднимается.**
  `components/uni_agent_log/` перехватывает `esp_log` в PSRAM-кольцо и
  коалесцированно сбрасывает хвост в NVS (`namespace crashlog`, без изменения
  `partitions.csv`). После падения/перезагрузки прошлый хвост поднимается с
  флагом `prev=true` + строка `RESET reason=...`. Panic-backtrace ROM не
  перехватывается. `PersistTail` v2 хранит версию/размер/CRC, читает старые
  factory 24/80 и custom 12/64 по размеру blob, неизвестный формат не трогает.
  Дополнительно `uni_diag_journal` пишет boot/ota/health/recovery-цепочку в
  раздел `diag` и отправляет её тегами `BOOTLOG`/`HEALTH`/`RECOVERY` с
  `boot_id` (префикс `b=<hex>`) в тех же сессиях ingest; после 2xx запись
  помечается отправленной в `diag`. Подробности — `docs/DIAG_JOURNAL.md`.
- **Передача логов — только по кнопке в CUST.** Сессия диагностики перед
  подключением сама вызывает `uni_wifi_init()`, поэтому Wi‑Fi поднимается
  независимо от того, открывали ли `WI-FI OTA` в этой загрузке:
  `uni_wifi_keepalive_acquire()` → подключение по сохранённым credentials →
  отправка буфера (prev + текущий) и live-батчей на
  `POST https://control.otattcounter.ru/api/v1/agent-dev/logs/ingest` (по MAC,
  без ключа; сервер ищет `agent_id` в `firmware_devices`). Сессия живёт в фоне
  после выхода из CUST и авто-останавливается через 10 минут или по кнопке;
  после остановки `uni_wifi_keepalive_release()` гасит Wi‑Fi, если он больше
  никому не нужен.
- **`components/uni_wifi`:** keepalive-API (`uni_wifi_keepalive_acquire/release`,
  `uni_wifi_keepalive_count`, `uni_wifi_is_connected`); `uni_wifi_stop()`/deinit
  при keepalive>0 не рвёт активное соединение. Диагностика не должна мешать OTA
  (пауза при busy/OTA). В `WI-FI OTA` кнопка `DISCONNECT` при активной
  диагностике/keepalive заблокирована; при нажатии main-статус на 4 с показывает
  `ДИАГНОСТИКА ВКЛЮЧЕНА` / `DISCONNECT ЗАБЛОКИРОВАН` (при прочих ошибках —
  `ОТКЛЮЧЕНИЕ НЕДОСТУПНО`).
- **Диагностика работает в заводской 1.3.0 по умолчанию:** без заголовка
  `uni_agent_log_config.h` компонент включён (`UNI_AGENT_LOG_ENABLED 1`, URL
  ingest по умолчанию). `tools/gen_agent_log_config.py` пишет
  `components/uni_agent_log/include/uni_agent_log_config.h` (путь в `.gitignore`)
  для переопределения URL в agent-сборках; `--disable` пишет
  `UNI_AGENT_LOG_ENABLED 0`. Firmware worker генерирует заголовок перед
  `idf.py build` (см. `docs/FIRMWARE_EDITOR_DEPLOY.md`).
- **Стек системных задач:** vprintf-хук логгера вызывается из чужих задач
  (включая `sys_evt`), поэтому не делать копий буфера и крупных локальных
  массивов: `agent_log_vprintf` форматирует в один буфер 256 Б, разбор идёт
  in-place. В `sdkconfig.defaults` задан
  `CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE=4096`; при уменьшении начинается
  stack overflow в `sys_evt` при Wi‑Fi событиях/логировании.
- **Скорость доставки логов:** активная сессия `uni_agent_log` просыпается по
  `xTaskNotifyGive()` из `capture_line()` и/или по таймауту 100 мс
  (`ACTIVE_TASK_INTERVAL_MS`), батчится с debounce 50 мс
  (`LOG_DEBOUNCE_MS`). При backlog задача не ждёт следующий интервал
  (`has_unsent_logs()` → немедленный следующий батч). HTTP-клиент
  переиспользуется между батчами (`esp_http_client_perform`, keep-alive) и
  сбрасывается в `diag_cleanup()`/при ошибке. `s_suspend` подавляет capture
  только в задаче, выполняющей NVS/HTTP (логи других задач во время отправки
  не теряются).
- **Фильтр шумных логов:** в `main.cpp` после общего `ESP_LOG_INFO` тег
  `gpio` понижен до `WARN`, теги `sdmmc_*`/`sdspi_*`/`vfs_fat_sdmmc` — до
  `NONE`; периодические fps/full/sd-read статистики переведены на `ESP_LOGD`.
  Ошибки монтирования SD внутри `ui_bh_mount_sd_locked()` — `ESP_LOGD`; в
  `ui_bh_task()` предупреждения `sd: not mounted` и
  `sd: no watch-face assets -> galaxy fallback` не чаще раза в 60 с.
- **Boot-диагностика после custom OTA:** кнопка `КАСТОМНАЯ ПРОШИВКА` сразу
  вызывает `uni_agent_log_arm_boot_capture()`: в NVS `crashlog` пишутся
  `boot_diag=1` и `boot_tries=0`. После перезагрузки `uni_agent_log_init()`
  сам запускает сессию без входа в CUST: окно 60 с (`BOOT_CAPTURE_MS`), Wi‑Fi
  сразу поднимается по сохранённым credentials, `prev`-логи с
  `RESET reason=...` и текущие boot-логи уходят батчами каждые ~200 мс,
  NVS-хвост сбрасывается каждые 500 мс (`BOOT_NVS_FLUSH_INTERVAL_MS`).
  Флаг `boot_diag` сбрасывается только после успешного boot-окна (окно
  прошло, `prev` и live-логи приняты 2xx). При краше/ошибке флаг остаётся,
  следующая загрузка повторяет захват; максимум 5 попыток
  (`BOOT_CAPTURE_MAX_TRIES`), после чего флаг снимается, а логи остаются в
  NVS для ручной диагностики. Ручная «ДИАГНОСТИКА ЛОГОВ» работает как
  раньше (10 минут).
- **Постоянный recovery (заводская 1.9.0 / recovery 1.1.0):**
  - Таблица разделов: `diag` (`data/0x40`, `0x12000`, 56 КБ), `recovery`
    (`app/factory`, `0x20000`, `0x120000` = 1.125 МБ), `ota_0` (`0x140000`,
    `0x760000`), `ota_1` (`0x8a0000`, `0x760000`). `nvs/otadata/phy_init`
    остались на прежних адресах; одноразовое обновление — `flash_layout.ps1`.
  - Recovery-проект `recovery/` собирает образ (`1.0.0`) с Wi‑Fi, HTTPS OTA и
    минимальным экраном статуса/прогресса (дисплей `uni_display_raw` 2×16 строк,
    PMU AXP2101, компактный 5x7 шрифт): читает сохранённые credentials из NVS
    `settings`, подключается и качает заводскую прошивку в `ota_0`, затем
    перезагружает часы. При ошибке повторяет попытки, не трогая factory.
    Размер ~920 КБ < 1.125 МБ.
  - Переход в recovery: приложение лаунчера `RECOVERY` (`REC`, подтверждение →
    `esp_ota_set_boot_partition(factory)` + `esp_restart()`), падение
    неподтверждённой OTA (bootloader rollback), либо health-счётчик
    `uni_recovery_health_init()`: при 2 сбросах `PANIC`/`INT_WDT`/`TASK_WDT`/
    `WDT` (в пределах 60 с стабильной работы) очищает `otadata` и уходит в
    factory recovery.
  - `ota_validate_task` основной прошивки подтверждает образ через 10 с с
    повторами `esp_ota_mark_app_valid_cancel_rollback()` и проверкой состояния
    `VALID` (все попытки и ошибки пишутся в `diag`); health-счётчик закрывает
    падения после подтверждения (bootloop/watchdog), кнопка RECOVERY — сломанные
    Wi‑Fi/OTA при живом UI.
  - В `uni_wifi` проверка версии действует только внутри одного трека
    (`same_track && version_cmp <= 0` → `NO_UPDATE`): origin → custom можно
    ставить **любую** версию custom (включая старую), custom → origin ставит
    последнюю заводскую, custom → custom — только более новую.
  - **Прошивка только через `tools/flash_all.ps1`:** IDF `flash` target пишет
    main в первый app-раздел (`factory`), то есть затирает recovery. Скрипт
    пишет recovery в `0x20000`, main в `0x140000`, а также генерирует
    `build/ota_data_main.bin` с выбором `ota_0` (state NEW). Предупреждение
    `check_sizes` о том, что recovery-раздел меньше main-бинарника, ожидаемо.
- Серверная часть, endpoints, SSE, вкладка «Логи часов» и ограничения —
  `docs/AGENT_DEV_PAGE_DEPLOY.md` (разделы 5.5, 6.10, 9.7, 10.5, 14).
  В логи не писать пароли/токены.

## 15. TTC: внешний HID-брелок S01

- **Приложение TTC (`app_ttcounter.cpp`):** на главной странице меню строка
  «Внешний HID» с 3-позиционным переключателем `ВЫКЛ` / `1 БРЕЛОК` / `2 БРЕЛКА`
  (`state.hid_mode`, NVS `uni_ui/ttc_hid`) над «Игра до … побед»; `2 БРЕЛКА` —
  заглушка (`позже`). Режим «1 БРЕЛОК» ищет в скане устройство `S01`,
  подключается, при обрыве переподключается (throttle 4 с).
- **Общий BLE-стек:** HID-хост (central) и TTC GATT-сервер (peripheral)
  работают одновременно на `components/uni_ble_core/`; `CONFIG_BT_CTRL_BLE_MAX_ACT=5`,
  `CONFIG_BT_ACL_CONNECTIONS=3`, `CONFIG_BT_GATTC_ENABLE=y`,
  `CONFIG_BT_BLE_42_SCAN_EN=y`, `CONFIG_BT_CTRL_BLE_SCAN=y`,
  `CONFIG_BT_ALLOCATION_FROM_SPIRAM_FIRST=y` (в `sdkconfig.defaults` и в
  рабочем `sdkconfig`). В режиме «Телефон» `ttc_ble` создаётся заранее
  (`uni_ttc_ble_prepare`) до старта BT-стека. При недостатке ACL-слотов
  (старый `sdkconfig` 4/2) реклама TTC падает с `Memory Full`, а GATTS
  получает события центральных линков S01; `CMakeLists.txt` блокирует сборку
  с `sdkconfig` меньше 3/5 — удалить устаревший `sdkconfig` и пересобрать из
  `sdkconfig.defaults`.
- **Не блокировать UI:** TTC использует `uni_hid_host_try_acquire()` и
  `uni_hid_host_release_async()`, повтор в `ttc_hid_poll()` (layout ≤250 мс),
  при `UNI_HID_STATE_ERROR` — асинхронный стоп и повтор через 3 с.
- **Скан HID:** низкий duty (interval 0x60 / window 0x18 = 25 %), окно 3 с /
  пауза 6 с; остановка по таймеру в `bt_task`; подключение только при
  `snap.scanning == true`; `adv`/`scan` — DEBUG.
- **Кнопки S01 (HID GENERIC, 4 байта):**
  - WON: `00 84 43 1F` или `08 F9 71 3E` → очко игроку 1;
  - LOST/проигрыш: `00 64 40 1F` или `08 F9 01 00` → очко игроку 2;
  - отмена: `08 F4 41 1F` → `game_undo()`, каждое нажатие — шаг по истории.
  Повтор того же отчёта <150 мс — удержание (игнор), после паузы ≥150 мс —
  новое нажатие. Работает в игре параллельно кнопкам часов.
- **Тач:** `ui_touch_task` закреплена на core1 (prio 12); зоны нажатия TTC
  увеличены (`hid_seg_tap_rect` 124×56, `grow_rect(switch_rect, 16, 12)`).
- **Навигация экрана настройки пультов (`state.two_screen`):** экранная кнопка
  «Назад» на этом экране (включая выбор цвета) не выводится. Возврат в меню
  TTC — back-свайпом (с любой точки экрана) с анимацией swap и показом
  предыдущего (parent) экрана TTC (меню) через `two_back_underlay` /
  `ui_ttcounter_app_back_underlay`; `back_priority` должен быть активен для
  `state.two_screen`, чтобы под экраном показывался parent-экран TTC, а не
  лаунчер/циферблат. Снимок меню делается `two_screen_capture_underlay()`
  перед открытием экрана. Свайп справа налево на `state.two_screen` при
  готовых двух пультах запускает игру через `game_start_from_two_swap()` с
  анимацией swap справа налево (`uni_ui_swap_forward_start()`); если игра
  запущена с этого экрана, back-свайп возвращает на экран «Два пульта» (режим
  2 пульта сохраняется). Общее правило для всех приложений — раздел 6.
- Приложение `HID TEST` (`app_hid.cpp`) в заводскую прошивку не входит;
  компонент `uni_hid_host` используется только TTC.
