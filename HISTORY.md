# HISTORY.md — Uni SmartWatch

Краткая хроника разработки проекта `ESP32S3_SmartWatch_60hz`.
Технические детали и правила для агента: `AGENT.md`.
Сравнение с REFWatch: `docs/UNI_vs_REF.md` и `docs/DRIVERS_UNI_vs_REF.md`.

## 2026-09 — 2026-10: база и документация

- Собрана документация по железу: AXP2101, RTC, SD, аудио, мотор, схемы.
- Появились заметки по power management, BLE-уведомлениям, selector proxy и pay ticket.
- Подготовлены планы Hermes/агентной интеграции.

## 2026-12-02 — 2026-12-04: дисплей и сравнение с REF

- Проект переведён на ESP-IDF 5.4.4, target ESP32-S3.
- Реализован собственный raw QSPI backend для SH8601 410×502:
  - TE GPIO13;
  - 32-строчные полосы;
  - X offset 22;
  - DMA и ISR `TOTAL_EOF`;
  - `esp_lcd` v2 оставлен как fallback.
- Изучен REFWatch (Waveshare 1.75C, CO5300 466×466):
  - сравнение железа, драйверов, frame engine и UI;
  - вывод: нельзя переносить тайминги/офсеты REF напрямую.
- Задокументированы отличия драйверов SH8601 и CO5300.

## 2026-12-05: циферблаты, шрифты и UI-shell

- Основной циферблат:
  - процедурная галактика;
  - constellation-вариант;
  - Slipstream neon-часы со спрайт-кэшем и ghost-слоем;
  - digits-face;
  - нижняя полоса батареи.
- Добавлены кириллические шрифты `uni_font_cyr24/36`.
- Сгенерированы маски Slipstream-глифов.
- Развит собственный UI-shell:
  - launcher с карточками 190×150;
  - 7 приложений;
  - приложения вынесены в `components/uni_ui/apps/`;
  - `UiBuilder`, `ui_app_t`, `on_touch/on_swipe`, split-файлы приложений.
- Добавлено сохранение экрана/циферблата в NVS.
- Реализовано выключение по BOOT GPIO0 через AXP2101 `REG 0x10 bit 0`.

## 2026-12-05 — 2026-12-06: frame engine и настройки

- Frame engine:
  - `ui_build_current()` — чистая сборка;
  - `ui_layout_current()` — один раз за кадр;
  - `ui_draw_split()` больше не вызывает layout;
  - снимки/кэши рисуются через `ui_draw_snapshot_split()`;
  - исправлен лишний кадр старого циферблата при face/back-переходе.
- Настройки:
  - сделан Brookesia-подобный экран;
  - добавлены горизонтальные колёса день/месяц/год;
  - RTC-запись пока не реализована;
  - объём/яркость/timezone/gyro/PMU отложены.
- Для колёс сделан кастомный виджет:
  - `ui_wheel_t`;
  - `ui_wheel_field_t`;
  - `UNITEM_WHEEL_FIELD`;
  - один layout-объект на строку;
  - отдельный hit-прямоугольник колеса;
  - отрисовка без мутации состояния.
- Введены общие размеры:
  - `WHEEL_W`;
  - `WHEEL_H`;
  - `WHEEL_BOX_W`;
  - `WHEEL_BOX_H`;
  - колесо и синий selection box используют скругления.

## 2026-12-06: scene graph и перевод SET

- Добавлен собственный retained scene graph `uni_scene`:
  - pool на 64 узла;
  - стабильные handle с generation;
  - узлы `Panel`, `Label`, `Button`, `ScrollView`, `Wheel`;
  - локальные координаты, parent/child, z-order;
  - dirty layout и emit в `UiBuilder`.
- Фаза 2 — clipping:
  - `clip_children`;
  - clip в `unitem`, учёт в draw и hit-test;
  - исправлен сдвиг canvas при clip по `y0`.
- Фаза 3 — layout:
  - `Absolute`, `Row`, `Column`;
  - padding, gap, cross-align;
  - вложенные контейнеры и пересчёт global-координат.
- Фаза 4 — события:
  - hit-test по дереву с clip и z-order;
  - tap-bubbling target → parent;
  - `set_on_tap`, `set_on_touch`, capture и gesture ownership.
- Фаза 5 — ScrollView:
  - content-height, scroll offset, clamp;
  - scrollbar, инерция, touch-scroll;
  - выбор элемента без срабатывания tap при движении.
- Фаза 6 — Wheel и Dropdown:
  - scene Wheel с vertical drag, snap и инерцией;
  - API `ui_wheel_default_style()`: `gap_px=56`, `drag_step_px=36`;
  - API `set_wheel_gap/set_wheel_step`;
  - Dropdown-композиция: field Button + ScrollView + row Buttons.
- SET:
  - часовой пояс переведён на scene Dropdown;
  - поле остаётся видимым, список скроллится;
  - выбор города применяет TZ, сохраняет индекс в NVS и обновляет локальное время;
  - страница даты пока на существующем wheel-виджете.
- Добавлены тестовые приложения:
  - `PONG` — полноэкранный ScrollView (24 строки);
  - `SCENE WHEEL` — колесо часов с инерцией;
  - `SCENE DROPDOWN` — выбор города.
- Добавлен `UI_RULES.md` — обязательные правила размещения UI-элементов.
- Параметры колёс вынесены в API `ui_wheel_style_t`.

## Исправленные проблемы

### Срез углов белой панели

`ui_wheel_draw()` заливал весь прямоугольник колеса белым и перекрывал
скруглённые углы родительской панели. Заливка убрана: панель рисуется
скруглённой, содержимое колеса — поверх неё.

### Сдвиг синего бокса и текста

В `ui_wheel_draw()` копия canvas обрезалась по `y0`, но `buf` оставался
на старом начале полосы. Из-за этого синий бокс и текст сдвигались вниз
на `wheel_y - band_y0`, появлялись разрывы и выход за родителя.
Белая панель рисовалась без клипа и была правильной.

Исправление: после изменения `wc.y0` сдвигать буфер:

```cpp
wc.buf += (size_t)(wc.y0 - old_y0) * wc.stride;
```

Подробный паттерн и чек-лист: `AGENT.md`, раздел 4.

### Верхние артефакты и лишние элементы

- Убраны верхние белые полосы/заголовок в тестовом экране.
- Убраны лишние подписи и статические тестовые прямоугольники.
- PONG сведён к минимальному тесту колёс.

## PONG как тестовая площадка

PONG прошёл путь от проверки вложенных скруглённых прямоугольников до
полноценного теста scene graph:

1. Белый родитель `176×88`, синий дочерний `136×88`.
2. Несколько одинаковых блоков.
3. Колёса день/месяц/год без цифр и вращения.
4. Scene-тест с панелью, label, кнопками и DRAG ME.
5. Полноэкранный ScrollView с 24 строками, scrollbar и инерцией.

Текущее состояние PONG:

- чёрный фон;
- один полноэкранный ScrollView `410×502`;
- 24 строки `SCROLL ROW 01…24`;
- scrollbar справа;
- touch-scroll и инерция;
- остальные тестовые элементы удалены.

Отдельные тесты:

- `SCENE WHEEL` — колесо часов с drag, snap и инерцией;
- `SCENE DROPDOWN` — поле выбора и скроллируемый список городов.

## Текущее состояние

- Кастомный raw QSPI SH8601 backend и frame engine работают.
- Canvas-фикс `y0`/`buf` применён глобально в `ui_wheel_draw()`.
- Scene graph: clipping, row/column layout, события, ScrollView, Wheel, Dropdown.
- PONG — полноэкранный ScrollView тест.
- `SCENE WHEEL` — тест scene-колеса.
- `SCENE DROPDOWN` — тест dropdown/list.
- SET: вертикальные колёса, RTC-синхронизация и страница часового пояса.
- SET timezone: scene Dropdown, TZ + NVS, локальное время.
- Добавлены все шрифты Brookesia: Maison Neue Book 8–48, Montserrat 8–44,
  игровые 80/100/140; всего 45 наборов, 43 новых.
- OTA-схема как в Brookesia: `otadata` + `ota_0`/`ota_1` по `0x7F0000`.
- NVS 24 КБ, образ ~1.9 МБ помещается в каждый OTA-слот.
- Сборка и прошивка через COM7 работают.
- Созданы `AGENT.md`, `FONTS.md`, `UI_RULES.md`, `HISTORY.md`.
- Последний коммит: `b268058` — scene graph и SET timezone.

## Открытые задачи

- Перевести колёса даты/времени SET на scene Wheel.
- Доделать настройки: яркость, громкость, gyro calibration, PMU-напряжение/заряд.
- Добавить механизм OTA-обновления, не только разделы.
- Почистить тестовые приложения и названия.
- Проверить колесо на границах band и при разных `WHEEL_H`.
- Добавить scrollbar/inertia polish для остальных списков.
