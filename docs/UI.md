# UI — архитектура, рендеринг и производительность

Документ описывает, как устроен UI проекта `ESP32S3_SmartWatch_60hz`: дисплейный backend,
кадровый движок, модель элементов, экраны, память и требования к 60 Гц.
Правила разработки отдельных экранов и виджетов — в [UI_RULES.md](../UI_RULES.md),
шрифты — в [FONTS.md](../FONTS.md).

## 1. Кратко

- Дисплей: SH8601 AMOLED, **410×502**, QSPI, TE на GPIO13, X offset 22.
- UI собственный, **без LVGL**: immediate-mode `unitem` + опциональный scene graph.
- Raw QSPI backend (`uni_display_raw`): полосы по **16 строк**, **3 DMA-буфера**.
- Главная задача кадра: `uni_ui` на core 1, prio 8. Помощник: `uni_helper` на core 0, prio 10.
- Цель: **стабильные 60 Гц** для интерактивных сценариев; полный экран Galaxy — 60 Гц.
- Цвета — RGB565 в panel byte order. Для литералов используется `ui_color_be(r,g,b)`.
- Полный кадр 410×502×2 = **411 640 Б**. При 80 МГц QSPI передача данных ~10.9 мс;
  бюджет кадра TE — 16.67 мс.

## 2. Файлы

| Путь | Назначение |
|---|---|
| `components/uni_ui/uni_ui.cpp` | кадровый движок, canvas, `unitem`, damage, watch faces, launcher, touch/питание |
| `components/uni_ui/uni_scene.cpp` | scene graph, layout, List/Dropdown/Overlay, emit в `UiBuilder` |
| `components/uni_ui/apps/` | приложения; реестр — `apps/ui_apps.cpp` |
| `components/uni_ui/assets/` | шрифты, сегменты, иконки, фон digits |
| `components/uni_display_raw/` | активный raw QSPI backend |
| `components/uni_ui/include/uni_app.h` | контракт приложения, `UiBuilder`, палитра |
| `components/uni_ui/include/uni_scene.h` | API scene graph |
| `components/uni_ui/Kconfig` | полосы, DMA-буферы, frame bench |

## 3. Дисплейный backend

### 3.1. Полосы и DMA

- `UNI_DISPLAY_BAND_ROWS = 16` → 32 полосы (последняя 14 строк).
- `RAW_MAX_BUFS = 4`, в сборке `UNI_DISPLAY_DMA_BUFFERS = 3`.
- Один буфер полосы: 410×16×2 = **13 120 Б**; три буфера — **39 360 Б** internal DMA.
- Буферы выделяются `heap_caps_aligned_alloc(..., MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL)`.
  Драйвер сам откатывается на меньшее число буферов, если памяти не хватает.
- Передача — собственный SPI/GDMA путь: окно `CASET/PASET`, `RAMWR`, далее пиксели
  DMA-дескрипторами. Завершение — `TOTAL_EOF`, освобождение буфера из ISR.

### 3.2. TE и pacing

- TE ISR считает `rise/period/blank` и будит кадровую задачу через task notification.
- `behind` (по умолчанию для частичных обновлений): полоса отправляется перед проходом
  scanline — минимальная задержка появления и отсутствие tearing.
- `ahead` (для full-damage кадра): после TE полосы отправляются максимально быстро,
  без ожидания scanline. Используется для полного экрана Galaxy и full-screen переходов.
  При изменении логики обязательно проверять tearing на устройстве.
- `ui_wait_until()` усыпляет задачу на длинных ожиданиях и крутится на коротких.

### 3.3. Формат цвета

- Панель принимает **big-endian RGB565**.
- `ui_color_be()` сразу формирует panel-order.
- Ассеты изображений хранятся little-endian RGB565; быстрый opaque-путь делает
  `__builtin_bswap16` при записи в буфер.
- Format 0 — opaque image; format 1 — RGB565 + 8-bit alpha (alpha plane после RGB).

## 4. Кадровый движок

### 4.1. Задачи

| Задача | Core | Prio | Стек | Назначение |
|---|---:|---:|---:|---|
| `uni_ui` | 1 | 8 | 6144 | кадры, layout, damage, отправка |
| `uni_helper` | 0 | 10 | 4096 | вторая половина полосы при split |
| `uni_touch` | 0 | 12 | 3072 | опрос FT5x06 и очередь касаний |

`uni_draw_split()` делит широкую полосу на две части: main рисует ~55%, helper ~45%.
Для мелких damage split не используется (`width < 160`).

### 4.2. Цикл кадра

1. Быстрые poll-и: кнопки, RTC, touch, питание, idle-политики.
2. `ui_update_time()` — обновляет строки времени/даты и, при изменении, ставит layout pending.
3. `ui_layout_current()` / `ui_build_current()` — собирает текущий список `unitem`.
4. `ui_item_diff()` — сравнивает hash-и с `ui_item_prev` и помечает damage.
5. Ожидание TE (кроме ahead-режима) и отрисовка только повреждённых полос.
6. Отправка полос через raw-драйвер (`send_area`) и `wait_idle`.
7. Обновление статистики.

### 4.3. Damage

- Damage хранится по горизонтальным полосам: `ui_dmg_x0[b]`, `ui_dmg_x1[b]`.
- `ui_mark_damage(x0,y0,x1,y1)` расширяет диапазон во всех пересечённых полосах.
- `ui_mark_all()` — полный экран; использовать только для смены экрана/лица,
  AOD wake и аналогичных редких событий.
- `ui_item_diff()` сравнивает элементы по hash (тип, геометрия, цвет, alpha,
  указатели image/font/widget, text, tag) и помечает старые и новые bounds.
- **Нельзя** вызывать `ui_mark_all()` каждый кадр для статического экрана:
  это убивает 60 Гц и батарею.

### 4.4. Оптимизация полосы

- Перед отрисовкой полосы строится список только тех items, которые пересекают её
  (`ui_band_filter_build`); `unitem_draw_all()` идёт по нему.
- Если первый item — непрозрачный фон на весь экран:
  - чёрный `UNITEM_RECT` → буфер очищается `memset`, item 0 пропускается;
  - opaque image (format 0) → фон рисуется напрямую, `memset` не нужен.
- `ui_bg_black()` определяет чёрный full-screen фон (палитра `UI_COLOR_BG`).
- `ui_bg_covers()` — общий случай непрозрачного фона/картинки.
- Не добавляйте лишний `memset`/полный фон, если первый item и так закрывает damage.

### 4.5. Метрики

Лог `ui_stats` (каждые 2 с при наличии кадров):

```text
59.8 fps, frame avg 14628 us, max 14846 us, missed 0, late 0,
dirty 120, full 120, draw 8525, bwait 4567, idle 770,
helper 54714 us, bands 3840, px 205820, free 3
```

- `fps` считает итерации, включая пустые; смотрите `dirty/full`.
- `full` — число кадров, где перерисован весь экран.
- `px` — среднее число пикселей на кадр.
- `draw` — CPU-время отрисовки полос (включая split/helper wait).
- `bwait` — ожидание свободного DMA-буфера (send-bound).
- `idle` — финальное ожидание DMA.
- `helper` — суммарное ожидание helper за период.
- `free` — свободные DMA-буферы на момент лога.

Для оценки реальной плавности используйте `max_us`, `full`, `px`, а не только `fps`.

## 5. Модель рендеринга

### 5.1. `unitem`

`unitem` — плоский элемент immediate-mode (rect, rrect, circle, arc, image, mask,
text, font, galaxy, constellation, neon clock, wheel field, hit). Один элемент ~100 Б.

Статические массивы:

- `ui_watch_items[160]`
- `ui_launcher_items[160]`
- `ui_app_items[160]`
- `ui_sys_items[160]`
- `ui_item_prev` — **в PSRAM**, 160 элементов; используется только для diff.

Активные массивы держатся в internal RAM: они читаются на каждой полосе.

### 5.2. `UiBuilder`

```cpp
ctx->ui->screen(UI_COLOR_BG);
ctx->ui->rect(x, y, w, h, UI_COLOR_BAR);
ctx->ui->rrect(x, y, w, h, radius, UI_COLOR_BLUE);
ctx->ui->font(&uni_font_cyr24, x, y, UI_COLOR_FG, "Text");
ctx->ui->button(id, x, y, w, h, "OK");
```

- `screen()` должен идти первым: это фон.
- `hit()` задаёт отдельную hit-зону, не рисуя пиксели.
- `push_clip()`/`pop_clip()` — clip для последующих элементов.
- `image()` format 0 — opaque, format 1 — RGB565+alpha.
- `wheel_field()` — готовый виджет колеса; логика в `uni_wheel_field_draw()`.

### 5.3. Scene graph

`uni_scene::Scene` — альтернатива ручному списку items: 64 узла по 564 Б,
256-байтные тексты, wrap-буферы. Одна сцена ~40 КБ, создаётся в PSRAM:

```cpp
scene = uni_scene::create_psram_scene();
const auto root = scene->root();
auto title = scene->create(root, uni_scene::Kind::Label);
scene->set_rect(title, {18, 24, 374, 44});
scene->set_text(title, "TITLE");
scene->set_font(title, &uni_font_cyr36);
```

- `dispatch_tap/touch()` обрабатывает hit и события.
- `consume_redraw()` → `uni_app_request_redraw()`.
- `emit(UiBuilder&)` превращает сцену в items; для больших изменений двигайте bounds
  и вызывайте `uni_app_request_damage()` точечно.
- `Scene::MAX_NODES = 64`; не храните долгоживущие сцены без необходимости.
- List/Dropdown/Overlay — готовые помощники в `uni_scene.h`.

## 6. Экраны

### 6.1. Watch — Classic Galaxy

- Чёрный фон + 900 звёзд + Neon clock cache + дата + батарея.
- Galaxy обновляется **60 Гц** (`UI_GALAXY_PERIOD_US = 16667`).
- Позиции звёзд считаются через sine LUT (`ui_sin_tab/ui_cos_tab`) и инкрементальный
  угол; `sinf/cosf` на каждой звезде каждый кадр не используются.
- Звёзды разложены по полосам (`ui_galaxy_band_start/items`), поэтому каждая полоса
  перебирает только свои звёзды.
- Neon clock кэшируется в PSRAM при смене `clock_tag` (раз в минуту);
  спрайт обрезан до 358×120, чтобы меньше пикселей блендить.
- Полный кадр стабильно укладывается в TE; при изменениях проверяйте
  `max_us` и `full`.

### 6.2. Watch — Digits

- Opaque RGB565 фон `watch_digits_face.bin` (alpha-плоскость удалена).
- 42 сегмента (active/inactive), двоеточия, дата, календарь, батарея.
- `watch_anim` для digits включается только при зарядке; в покое экран не
  перерисовывается 60 раз/с.
- При смене секунды помечается **вся область цифровых часов** с запасом 2 px.
  Это гарантирует перерисовку фона и всех сегментов и устраняет «хвосты».
- Полный экран digits в steady state не перерисовывается; при смене минуты/даты
  работают item-diff и точечный damage.
- При смене лица используются snapshots (`ui_back_snap/ui_back_prev`).

### 6.3. AOD и питание

- Watch: DIM через 10 с, выключение через 10 мин (см. `POWER_MANAGEMENT.md`).
- Launcher: light sleep через 45 с, shutdown через 120 с.
- В AOD `watch_anim` выключен: Galaxy не анимируется, фон статичен.
- Любое касание/кнопка сбрасывает idle-таймер.

### 6.4. Launcher

- Сетка приложений из `UI_APPS`, скролл с инерцией.
- `ui_cache[0]` — снимок launcher для back-анимации; фоновые плитки — `unitem`.
- Full-damage кадры launcher используют ahead; частичные — behind.
- Иконки приложений — format 1 (alpha), 56×56.

### 6.5. Приложения

Реестр — `apps/ui_apps.cpp`. Флаги:

| Флаг | Смысл |
|---|---|
| `UI_APP_FLAG_SCROLL` | включить общий скролл |
| `UI_APP_FLAG_CACHE` | держать full-frame кэш экрана |
| `UI_APP_FLAG_SCENE_ONLY` | не делать item-diff, сцена сама управляет redraw |
| `UI_APP_FLAG_BACK_ANIM` | back-свайп с анимацией |
| `UI_APP_FLAG_BACK_EASY` | упрощённый back |

Минимальный набор для нового приложения:

1. Скопировать `apps/app_template.cpp`.
2. Добавить файл в `CMakeLists.txt` (glob `apps/*.cpp` уже есть).
3. Добавить запись в `UI_APPS[]` в `apps/ui_apps.cpp`.
4. Реализовать `enter/exit/layout` и нужные `on_tap/on_touch/on_back`.
5. После изменения состояния — `uni_app_request_redraw()` или точечный
   `uni_app_request_damage()`.

Особые случаи:

- Settings держит пять сцен (дата, экран, питание, калибровка, страница) — первый
  вход может быть дорогим из-за создания сцен.
- TTCounter IMU создаёт задачи и PSRAM-стеки; game underlay — full-frame PSRAM.
- WiFi/OTA использует `heap_caps` и PSRAM для underlay; при OTA не закрывать
  экран, пока `uni_wifi_is_busy()`.
- PayTicket/Lock/Setup рисуются через `ui_sys_items` и отдельные сцены.

## 7. Память

### 7.1. Политика

| Тип | Что держим |
|---|---|
| Internal SRAM | DMA-буферы дисплея, активные `unitem`, стеки UI/touch/display/audio, обязательные WiFi/BT буферы |
| PSRAM | full-frame снимки/кэши, сцены, шрифты/картинки (rodata), neon cache, underlay, `ui_item_prev` |
| Flash | код и холодные ассеты; помните, что `SPIRAM_RODATA` копирует rodata в PSRAM |
| IRAM | только критичные ISR; IRAM-регион заполнен, новые `IRAM_ATTR` не добавлять без аудита |

### 7.2. Ориентир на текущей сборке

- Flash: приложение ~3.03 МБ, OTA-слот 8.32 МБ, свободно ~64%.
- Flash Data ~1.77 МБ, Flash Code ~1.11 МБ.
- DIRAM: ~245 КБ / 342 КБ (около 72%), статический запас ~97 КБ.
- IRAM: 16 383 / 16 384 Б (99.99%).
- В PSRAM: ~3 МБ под копии `.text` + `.rodata` (SPIRAM fetch/rodata),
  full-frame кэши/снимки, сцены, ассеты.
- DMA: 3×13 120 Б = 39 360 Б internal.

Числа меняются от сборки к сборке; проверяйте `idf.py size` и лог `free N`
(свободные DMA-буферы), а не только статический отчёт.

### 7.3. Правила

- Не переносить DMA-буферы в PSRAM.
- Не увеличивать `UNITEM_MAX` без замера реального максимума.
- Новые крупные статические данные — в PSRAM (или flash с учётом rodata copy),
  не в `.bss`.
- Новый шрифт/картинка стоит и flash, и PSRAM.
- При нехватке internal: fallback на 2 DMA-буфера, затем уменьшать hot-массивы.
- `ui_item_prev` в PSRAM — холодный; не трогать во время flash-write/OTA, если UI работает.

## 8. 60 Гц: бюджет и приёмы

Бюджет TE: **16.67 мс**. Полная отправка 410×502 RGB565 при 80 МГц QSPI ~10.9 мс.
Остальное — отрисовка, команды, DMA pipe. Цель: `max_us ≤ 16 500`.

Текущие ориентиры:

| Сцена | Результат |
|---|---|
| Classic Galaxy | 59.8–60 fps, full 120/2 с, `max ~15 мс` |
| Digits, покой | ~1 fps (только секунды), full 0, обновление в пределах кадра |
| Launcher/apps | steady ~14–16 мс; первый вход Settings — единичный выброс ~110 мс |
| DMA | `free 3` |

Основные приёмы, уже применённые:

- damage-only для статических экранов; полный кадр — только для Galaxy/переходов;
- opaque digits-фон и быстрый copy;
- чёрный фон через `memset` + пропуск item 0;
- per-band фильтр items;
- 16-строчные полосы и 3 DMA-буфера;
- ahead для full-damage, behind для частичных;
- быстрый blend (сдвиг вместо деления), clip-строки в image/mask/font;
- split 55/45 под разную скорость ядер;
- Galaxy: 60 Гц, sine LUT, бакеты звёзд, обрезанный neon-спрайт;
- TE notification вместо polling;
- item-diff через PSRAM-историю.

Если `max_us` снова >16.5:

1. Посмотреть `draw/bwait/idle/helper` в логе.
2. `draw` высокий → оптимизировать конкретный слой (image/blend/items).
3. `bwait` высокий → send-bound; проверить число буферов/полос.
4. `helper` высокий → пересмотреть split или нагрузку core 0 (WiFi/BT).
5. Только после этого снижать частоту фоновой анимации; отклик не трогать.

## 9. Частые ошибки

- `ui_mark_all()` каждый кадр — главный убийца 60 Гц.
- Полный фон + `memset` одновременно — двойная запись.
- `unitem` с невалидным `b`/`shown` — элемент не рисуется и не попадает в diff.
- Отрисовка в PSRAM-буфер, который не является DMA/internal, для отправки.
- Забытый `uni_app_request_damage()` после изменения состояния — старый кадр.
- Новые `IRAM_ATTR` при заполненном IRAM.
- Full-screen digits без необходимости: секундное обновление должно быть локальным.
- Слишком мелкий damage для маски/шрифта: добавляйте 1–2 px запаса,
  если есть сглаживание/тень.
- Проверка только `fps` в логе: пустые кадры завышают число.

## 10. Проверка UI

1. `idf.py build`.
2. `idf.py -p COM14 flash monitor`.
3. Проверить:
   - Classic Galaxy: `full 120/2 с`, `max ≤ 16.5 мс`, `missed 0`.
   - Digits: обновление секунд без «хвостов», full 0 в покое.
   - Launcher: скролл без рывков, back-свайп.
   - Все приложения: вход/выход, touch, back.
   - Settings: все пять страниц, первый вход.
   - TTCounter: меню, игра, back.
   - WiFi/OTA: экран и фоновая работа.
   - BLE/IMU: калибровка, уведомления.
   - AOD: DIM через 10 с, wake, shutdown.
4. Проверить `free` DMA-буферов и отсутствие OOM в логе.
5. При подозрении на tearing — сравнить ahead/behind на устройстве.

## 11. Известные ограничения

- Первый вход в Settings может дать единичный выброс ~110 мс из-за создания
  пяти сцен/кэшей; steady-кадры при этом в бюджете.
- Full-screen анимации используют ahead: обязательна визуальная проверка tearing.
- Конфигурация 16×3 расходует ~39 КБ internal DMA; при нехватке памяти
  для WiFi/BT переключить `CONFIG_UNI_DISPLAY_DMA_BUFFERS=2`.
- `ui_watch_bg` и legacy full-canvas путь остаются в коде как резерв;
  frame engine их сейчас не использует.
- Full-screen digits (если принудительно включить) не является целевым
  сценарием 60 Гц; целевой режим — локальные обновления секунд.
