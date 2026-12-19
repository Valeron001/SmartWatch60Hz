# AGENT.md — Uni SmartWatch

> **Правило:** после любых изменений кода всегда собирать (`idf.py build`) и **сразу прошивать устройство** (`idf.py -p COM14 flash`) без дополнительных вопросов. Прошивка — обязательная часть завершения задачи.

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
- Приложения в лаунчере: `ttcounter`, `imu` (IMU BALL), `settings`, `proxy` (сейчас заглушка вместо полного приложения), `agent`, `wifi`, `hidtest` (HID TEST), `cust` (CUST: custom OTA + диагностика логов).
- Pay Ticket — отдельный lock/setup-экран, не плитка лаунчера.
- `proxy` должен быть полным портом `Selector_proxy_app` из Brookesia по `docs/PROXY_APP.md` (VPN через 3x-ui, QR, история).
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

Всегда после изменений сначала собирать, затем сразу прошивать устройство (`idf.py build`, далее `idf.py -p COM14 flash`).

```powershell
& "C:\esp\v5.4.4\esp-idf\export.ps1"
idf.py build
idf.py -p COM14 flash
```

Перед прошивкой закрыть/убить VSCode-мониторы, иначе COM14 занят:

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

## 3. Сравнение с REF

REF: [PopaSpinka/REFWatch](https://github.com/PopaSpinka/REFWatch), MIT.

| Параметр | Uni | REF |
|---|---|---|
| Плата | Waveshare 2.06 | Waveshare 1.75C |
| Дисплей | SH8601, 410×502 | CO5300, 466×466 |
| Touch | FT5x06 | CST9217 |
| RTC | PCF85063 | нет |
| PMU/IMU | AXP2101 / QMI8658 | AXP2101 / QMI8658 |
| OS | ESP-IDF 5.4.4 | Arduino ESP32 core |
| UI | собственный `unitem`, без LVGL | REF/Wear OS-подобный, без LVGL |
| Backend | raw QSPI | raw QSPI |
| Полоса отправки | 16 строк | 16 строк |
| X offset | 22 | 6 |
| Frame task | core 1, prio 8; helper core 0 | core 1, prio 5; helper core 0 |
| TE | GPIO13, raw ISR | GPIO13, raw ISR |
| Full-frame cache | есть, PSRAM + behind | нет |
| Полный кадр | ~10.9–11.2 мс raw | ~26 мс |
| Partial | ~59–60 fps | ~59–60 fps |
| AOD | затемнение через 10 с, выключение через 10 мин | AOD + light sleep |
| UI-стиль | минимальный shell, 7 приложений | богатый Wear OS-подобный UI |

Ключевое отличие: Uni использует **raw QSPI + 16-строчные полосы + PSRAM full-cache**, REF — 16 строк и другой контроллер. Поэтому нельзя слепо переносить тайминги/офсеты REF.

## 4. Паттерн: сдвиг дочернего рисунка после clip canvas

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

## 5. Текущее состояние

- Canvas-фикс применён глобально в `ui_wheel_draw()`.
- PONG — тест scene graph: вложенная панель, clipping, кнопки TAP/MOVE/COLOR.
- SET использует тот же код колеса; отдельный фикс в `app_settings.cpp` не нужен.
- Последняя сборка и прошивка выполнены успешно.

## 6. Шрифты Brookesia и Uni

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

## 7. Правила размещения новых UI-элементов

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

## 8. Scene graph — фазы 1–2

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

## 9. Heavy backend lifecycle: IMU, Wi-Fi, BLE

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
- для back-анимации app может вернуть готовый PSRAM-снимок целевого экрана
  через `back_underlay`; UI копирует его в `ui_back_prev`.
  Это применимо к приложениям с отдельными экранами; SET с длинным pager
  не меняется;
- перед записью OTA сравниваются `remote.version` из
  `esp_https_ota_get_img_desc()` и `esp_app_get_description()->version`;
  образ прошивается только если remote **строго новее**; иначе abort и
  состояние `UNI_WIFI_OTA_NO_UPDATE`.

## 10. Паттерн: динамический текст, damage и clip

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

## 11. Black Hole на классическом циферблате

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

## 12. Kconfig и sdkconfig при сборке через Control Plane

- Сборка Control Plane берёт `sdkconfig` из рабочей папки (копирует его в
  `/project`), поэтому правка **только** `sdkconfig.defaults` новые опции
  не применяет: существующие значения из `sdkconfig` побеждают.
- Любое изменение Kconfig дублировать в оба файла: `sdkconfig.defaults` и
  `sdkconfig` (в `sdkconfig` заменить строку `# CONFIG_X is not set` на
  `CONFIG_X=y`; для числовых — `CONFIG_X=<n>`).
- Legacy-имена из `components/bt/sdkconfig.rename` (например
  `CONFIG_GATTC_ENABLE` → `CONFIG_BT_GATTC_ENABLE`) попадают в `sdkconfig`
  отдельными строками — при включении GATTC обновлять обе.
- Проверка применения: после compile убедиться, что код под
  `#if CONFIG_...` реально скомпилирован (например `esp_hidh_gattc_event_handler`
  доступен только при `CONFIG_GATTC_ENABLE`).

## 13. BLE HID-хост (приложение HID TEST)

- Компонент `components/uni_hid_host/` — Bluedroid + `esp_hid` (HOGP central),
  lazy init по правилу раздела 9 (`uni_hid_host_acquire/release`).
- Скан: собственный GAP active scan (12 с, автоперезапуск), список до 4
  устройств. `esp_hidh_dev_open()` вызывать только из задачи `uni_hid`
  (внутри блокирующее ожидание событий GATTC — нельзя из callback).
- GATTC callback — обёртка: `ESP_GATTC_CONNECT_EVT` →
  `esp_ble_set_encryption(ESP_BLE_SEC_ENCRYPT)`, затем форвард в
  `esp_hidh_gattc_event_handler`. Безопасность: `ESP_LE_AUTH_REQ_SC_BOND`,
  `ESP_IO_CAP_NONE` (Just Works), на `ESP_GAP_BLE_SEC_REQ_EVT` отвечать
  `esp_ble_gap_security_rsp(..., true)`.
- `ESP_HIDH_CLOSE_EVENT` → обязательно `esp_hidh_dev_free()`.
- Приложение `HID TEST` (`app_hid.cpp`, id `hidtest`): скан, тап по строке —
  connect, кнопки SCAN/DISCONNECT, показ usage/Report ID/len/hex/декода и
  счётчиков RX/PRESS. Декод keycode: 0x28 ENTER, 0x80 VOL+, 0x81 VOL- и др.
- AB Shutter 3 (BLE HOGP): кнопка iOS → Volume Up, кнопка Android → Enter
  (у части ревизий — Enter + Volume Up).

## 14. Proxy и QR-библиотека

- Приложение **PROXY VPN** в custom-прошивке (1.2.6–1.2.13) реализовано по
  `docs/PROXY_APP.md` (раздел 0 — обязательные уроки). Фактически:
  - плитка осталась с id `selector`, надписи `PROXY / VPN`, иконка
    `proxy_icon_bin_start` в `uni_ui.cpp`; UI — `app_proxy.cpp`;
  - backend — `components/uni_prx/` (worker, Wi-Fi через `uni_wifi`, HTTPS
    `/prx_1.bin`, AES-128-CBC + PKCS#7, JSON, 3x-ui add/get/del, NVS
    `prx`, события для UI); в базовом репо пока `components/uni_proxy/`
    (не смешивать два варианта в одной сборке);
  - email клиента — `smartWatch8_<unixtime>`; ссылка подписки хранится в NVS;
  - QR-энкодер — `qr_code.cpp` (byte mode, ECC M, v1–10), матрицы сверены с
    эталоном; в базовом репо есть `uni_qr.c`/`qrcodegen.c` — тоже допустимы.
- **Стек UI-задачи 6 КБ:** матрица QR 57×57 (~3,2 КБ) + workspace энкодера
  (~6,5 КБ) на стеке вызывали панику при открытии PROXY. Все крупные буферы
  (QR, энкодер, worker, HTTP/JSON/история) — только в PSRAM. Проверять
  `-fstack-usage` (в фиксе худший кадр `ui_proxy_app_layout` 992 Б,
  `qr_encode` 336 Б) и логику под ASAN на хосте.
- **Сеть:** на время сетевой операции Proxy отключать Wi‑Fi modem sleep
  (`WIFI_PS_NONE`, восстанавливать после); при транспортной ошибке
  (`status == 0`: `ESP_ERR_HTTP_CONNECT (28674)`, `mbedtls` `-0x7280`) — до
  4 попыток с паузами 1/2/3 с для `prx_1.bin`/add/get subId (удаление — 2);
  при HTTP-статусе повторов нет. `add` идемпотентен: email фиксируется до
  первой попытки, при `success:false` всё равно делается `get/<email>`.
  В UI показывать этап (`(add)`, `(subId)`, `prx_1`) и `ESP_ERR_* (<код>)`.
- **Scene:** координаты дочерних узлов локальные относительно родителя; не
  задавать экранные координаты тексту внутри строки истории или диалога.
- **История:** до 4 записей; 5-я блокируется сообщением лимита; удаление
  освобождает слот; кнопка `ПОКАЗАТЬ QR` показывает сохранённую ссылку из NVS
  без обращения к панели и возвращает в историю. На QR яркость 40% и
  восстанавливается на выходе. Двойной тап по фону — назад.
- **Настройки (1.2.13+):** главный экран — `СОЗДАТЬ VPN` → `НАСТРОЙКИ` →
  `ИСТОРИЯ`; поток `ОС (WINDOWS/IPHONE/ANDROID)` → `HAPP/KARING` → QR ссылки
  скачивания (цветные иконки, Karing `releases/latest`, Happ — asset
  последнего релиза, iOS — App Store; back шагами).
- **Перед publish обязателен smoke-тест на устройстве** (открытие PROXY,
  создание, QR, второе подключение, история, настройки); агент 1.2.6
  опубликовал прошивку без запуска UI — она падала при входе.
- QR-часть базового репо: `qrcodegen.c/.h` (Project Nayuki, MIT, без LVGL;
  `LV_ASSERT` = `assert`) и `uni_qr.c` / `include/uni_qr.h` — не удалять без
  необходимости. API QR:
  - `uni_qr_init()` / `uni_qr_deinit()` — рабочие буферы qrcodegen в PSRAM
    (вызывать из `enter`/`exit`, не на стеке UI-задачи);
  - `uni_qr_render_rgb565(text, size_px, dst, stride_px)` — QR ECC Medium в
    RGB565-буфер;
  - `uni_qr_render_fullscreen(text, dst)` — полный экран 410×502: чёрный фон,
    белый квадрат 396×396 в (7,53), QR 363×363 в (23,69); `dst` — PSRAM;
  - для `UiBuilder::image()` — format `0`, stride в байтах (`size_px * 2`);
    после смены содержимого буфера с тем же указателем — `uni_app_request_redraw()`
    + полный `uni_app_request_damage(...)`.
- `components/uni_proxy/CMakeLists.txt` собирает только `uni_qr.c` + `qrcodegen.c`;
  при добавлении файлов Proxy расширить SRCS/REQUIRES по `docs/PROXY_APP.md`.
- После любых изменений Proxy: `idf.py build`, прошить по общему правилу и
  пройти smoke-тест на устройстве.

## 15. CUST и диагностические логи

- **`CUST`** — отдельное приложение в лаунчере (`components/uni_ui/apps/app_cust.cpp`,
  id `cust`). В первой версии: кнопка `КАСТОМНАЯ ПРОШИВКА` (custom OTA с
  прогрессом) и кнопка/тумблер `ДИАГНОСТИКА ЛОГОВ`. Wi‑Fi берётся из
  сохранённых credentials (настраиваются в `WI-FI OTA`); если их нет — показывать
  подсказку, свой экран скана/пароля в CUST не дублировать.
- **Логи пишутся всегда в RAM + NVS, но Wi‑Fi в обычной работе НЕ поднимается.**
  `components/uni_agent_log/` перехватывает `esp_log` в PSRAM-кольцо и
  коалесцированно сбрасывает хвост в NVS (`namespace crashlog`, без изменения
  `partitions.csv`). После падения/перезагрузки прошлый хвост поднимается с
  флагом `prev=true` + строка `RESET reason=...`. Panic-backtrace ROM не
  перехватывается.
- **Передача логов — только по кнопке в CUST.** Сессия диагностики:
  `uni_wifi_keepalive_acquire()` → подключение по сохранённым credentials →
  отправка буфера (prev + текущий) и live-батчей на
  `POST https://control.otattcounter.ru/api/v1/agent-dev/logs/ingest` (по MAC,
  без ключа; сервер ищет `agent_id` в `firmware_devices`). Сессия живёт в фоне
  после выхода из CUST и авто-останавливается через 10 минут или по кнопке;
  после остановки `uni_wifi_keepalive_release()` гасит Wi‑Fi, если он больше
  никому не нужен.
- **`components/uni_wifi`:** keepalive-API (`uni_wifi_keepalive_acquire/release`,
  `uni_wifi_is_connected`); `uni_wifi_stop()`/deinit при keepalive>0 не рвёт
  активное соединение. Диагностика не должна мешать OTA (пауза при busy/OTA).
- **Включение только в custom-сборках:** `tools/gen_agent_log_config.py` пишет
  `components/uni_agent_log/include/uni_agent_log_config.h` (путь в `.gitignore`).
  Без заголовка компонент выключен (factory/base-сборки не нагружаются).
  Firmware worker генерирует заголовок перед `idf.py build` (см.
  `docs/FIRMWARE_EDITOR_DEPLOY.md`).
- Серверная часть, endpoints, SSE, вкладка «Логи часов» и ограничения —
  `docs/AGENT_DEV_PAGE_DEPLOY.md` (разделы 5.5, 6.10, 9.7, 10.5, 14).
  В логи не писать пароли/токены.
