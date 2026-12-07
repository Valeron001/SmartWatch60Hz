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

## 2026-12-06 — 2026-12-07: SET, audio, IMU и Scene

- SET доведён до пяти страниц:
  - дата и время на scene Wheel с записью в RTC;
  - timezone Dropdown, TZ + NVS и локальное время;
  - Display & Sound: яркость (минимум 20%), громкость и тестовый тон 2 с;
  - Power: заряд, напряжение, зарядка, USB-питание и температура PMU;
  - Gyro calibration: описание, кнопка, результат, PSRAM-scene, 3000 сэмплов,
    2σ-отсев и сохранение смещений в NVS.
- Добавлен `Pager` с внутренним вертикальным scroll; страница калибровки
  сдвинута на 32 px.
- Добавлен `components/uni_audio`:
  - ES8311, I2S0 16 kHz mono, PA GPIO46;
  - lazy init/release, громкость, chunked tone.
- Добавлен `components/uni_imu`:
  - QMI8658, lazy acquire/release;
  - фоновая калибровка и NVS;
  - `uni_imu_read_gyro()` применяет сохранённые offsets.
- Scene:
  - `Style`, multiline/wrap, `TEXT_SIZE=256`;
  - `MainAlign`, `grow`, `wrap`;
  - `Pager`;
  - `Switch`, `Bar`, `Arc`, `Image`;
  - `Overlay` с полупрозрачными backdrop/panel;
  - `EventCode` API;
  - PSRAM-allocator сцен; статические сцены больше не держим в DIRAM.
- Добавлены тестовые приложения WIDGETS/LAYOUT, ARC, IMAGE и IMU BALL; в
  реестре 13 приложений. Для шара добавлен `uni_imu_read_accel()`.
- Исправлены артефакты страниц Power и калибровки после перехода на Scene.
- Коммиты: `bcbb846`, `7fbc8fe`.

## 2026-12-07: explicit damage, display benchmark и back gesture

- Scene damage:
  - добавлен `uni_app_request_damage(x0, y0, x1, y1)`;
  - old/new rect, effective visibility и очистка скрытых/удалённых веток;
  - локальные setter'ы помечают damage;
  - `uni_app_request_redraw()` теперь делает relayout, а не full;
  - смена экрана и старт остаются full.
  - Коммит `76353c2`.
- Display:
  - добавлены Kconfig `UNI_DISPLAY_BAND_ROWS` и `UNI_DISPLAY_DMA_BUFFERS`;
  - добавлен fallback при нехватке внутренней DMA-памяти;
  - benchmark 45 с: 32 строки / 3 буфера — лучший результат;
  - 16 строк дают вдвое больше band-транзакций и хуже среднее/max время;
  - 32/4 не помещается в DMA, 16/4 работает, но медленнее;
  - финальная конфигурация: 32 строки / 3 буфера.
  - Коммит `09eb316`.
- Back gesture (не закоммичен):
  - свайп слева-направо по всей площади экрана;
  - приложение → launcher, launcher → часы;
  - добавлен `UI_TOUCH_CANCEL`, Scene и Pager корректно сбрасывают capture;
  - Scene-контролы получили hit-id, поэтому свайп не забирает touch у
    кнопок, Switch, Slider и Wheel;
  - убран старый bypass `x < 36` в SET; приложение получает отмену без
    клика/переключения.
- UI workflow:
  - layout теперь выполняется по `ui_layout_pending`, touch/redraw и
    таймеру 250 мс, а не каждый цикл;
  - приложение/Scene могут запросить layout через
    `uni_app_request_redraw()`;
  - idle-экран не перестраивает unitem без необходимости;
  - SET больше не emit'ит и не обновляет полностью offscreen-страницы;
  - приложения могут перехватывать back через `on_back`; SET и DRP закрывают
    dropdown, LAYOUT закрывает модалку, иначе переход в launcher;
  - `back_priority` разрешает back-свайп с контролов, пока dropdown/modal
    открыт;
  - чистые Scene-приложения (`UI_APP_FLAG_SCENE_ONLY`) больше не гоняют
    unitem-diff, а используют только Scene damage; SET и ручной UI сохраняют
    diff как fallback;
  - выход по tap удалён для всех приложений; остаются back-свайп и
    приложенческий `on_back`.

### Wi-Fi OTA

- Добавлен `components/uni_wifi`: Wi-Fi STA, connect/deinit, HTTPS OTA.
- Используются NVS-ключи Brookesia: `settings/wifi_ssid`, `settings/wifi_pass`,
  `settings/ota_url`.
- Если `ota_url` не задан, используется
  `https://otattcounter.ru/smartWatch_60hz.bin`.
- Wi-Fi и OTA выполняются в отдельных задачах Core 1, UI не блокируется.
- После успешного OTA образ помечается валидным и выполняется reboot.
- Приложение `WIFI OTA`: статус, IP, SSID, CONNECT и UPDATE FIRMWARE.
- Ориентация осей QMI8658 исправлена и записана в `AGENT.md`.
- Для освобождения DRAM массив звёзд галактики перенесён в PSRAM; после
  добавления Wi-Fi дисплей использует fallback на 2 DMA-буфера.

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
- Дисплей: 32-строчные band'ы, 3 DMA-буфера, TE GPIO13, X offset 22.
- Partial redraw: Scene damage с old/new rect, effective visibility и очисткой
  скрытых/удалённых веток; смена экрана остаётся full.
- Layout on demand: unitem/Scene перестраиваются по pending/redraw/touch,
  idle-таймер 250 мс.
- SET culling: offscreen-страницы не эмитятся и не опрашивают PMU/калибровку.
- Scene graph: clipping, row/column layout, события, ScrollView, Wheel,
  Dropdown, Switch, Bar, Arc, Image, Overlay и Pager.
- SET: пять страниц — дата/время, timezone, Display & Sound, Power,
  Gyro calibration.
- Аудио: ES8311, I2S0 16 kHz mono, PA GPIO46, громкость и тестовый тон.
- IMU: QMI8658, фоновая калибровка, 2σ-отсев, NVS offsets; добавлен
  `IMU BALL` — шарик на виртуальной поверхности без шлейфа, управляемый
  наклоном. Текущий маппинг: screen X = -ay, screen Y = ax; Z не
  используется. Для шара очищаются full-width band'ы старой и новой позиции
  (не вся поверхность): узкий dirty-rect оставлял рваные следы.
- Wi-Fi OTA: `components/uni_wifi`, HTTPS OTA по NVS `settings/ota_url`,
  credentials из `settings/wifi_ssid` и `settings/wifi_pass`.
- Добавлены все шрифты Brookesia: Maison Neue Book 8–48, Montserrat 8–44,
  игровые 80/100/140; всего 45 наборов, 43 новых.
- OTA-схема как в Brookesia: `otadata` + `ota_0`/`ota_1` по `0x7F0000`.
- NVS 24 КБ, образ ~2.0 МБ помещается в каждый OTA-слот.
- Сборка и прошивка через COM14 работают; при смене порта обновлять команду.
- Созданы `AGENT.md`, `FONTS.md`, `UI_RULES.md`, `HISTORY.md`.
- Последний коммит: `af14b20` — IMU BALL и app-level back priorities;
  `874cf4f` — обновление истории.
- В рабочем дереве: Wi-Fi OTA (`components/uni_wifi` и приложение WIFI OTA),
  fallback DMA на 2 буфера и звёзды галактики в PSRAM (ещё не закоммичены).

## Открытые задачи

- Проверить и закоммитить полностраничный back-свайп и touch-cancel.
- BLE-уведомления: GATT-сервис, парсер сообщений, badge/overlay на watch face.
- Light sleep/AOD: энергопотребление и пробуждение по таймеру/POWER/IMU.
- Аудио/микрофон: ES7210, уровень сигнала и звуковая обратная связь.
- Почистить тестовые приложения и названия.
- Проверить колесо на границах band и при разных `WHEEL_H`.
- Добавить scrollbar/inertia polish для остальных списков.
