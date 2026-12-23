# HISTORY.md — Uni SmartWatch

Краткая хроника разработки проекта `ESP32S3_SmartWatch_60hz`.
Технические детали и правила для агента: `AGENT.md`.

## 2026-09 — 2026-10: база и документация

- Собрана документация по железу: AXP2101, RTC, SD, аудио, мотор, схемы.
- Появились заметки по power management, BLE-уведомлениям, selector proxy и pay ticket.
- Подготовлены планы Hermes/агентной интеграции.

## 2026-12-02 — 2026-12-04: дисплей и frame engine

- Проект переведён на ESP-IDF 5.4.4, target ESP32-S3.
- Реализован собственный raw QSPI backend для SH8601 410×502:
  - TE GPIO13;
  - 32-строчные полосы;
  - X offset 22;
  - DMA и ISR `TOTAL_EOF`;
  - `esp_lcd` v2 оставлен как fallback.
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

## 2026-12-17: SET — обои под часовым поясом

- Страница SET «Часовой пояс» теперь содержит две секции: сверху timezone
  dropdown, под ним крупный заголовок `ВИДЕО ОБОИ` (`uni_font_cyr36`) и
  dropdown выбора обоев.
- Dropdown обоев убран со страницы «ДИСПЛЕЙ И ЗВУК» (там остались яркость
  и громкость).
- Обои живут в отдельной `faces_scene` на page 2: 45 строк timezone +
  25 строк обоев не помещаются в один `Scene` (MAX_NODES = 64).
- Порядок эмита зависит от открытого dropdown: открытый список timezone
  рисуется поверх секции обоев, и наоборот.
- Под dropdown пояса возвращена текущая дата и время (`uni_font_cyr36`,
  формат `ДД.ММ.ГГГГ ЧЧ:ММ`), секция обоев опущена ниже: заголовок 190,
  поле 244, список 306–498.
- Геометрия page 2 вынесена в константы `PAGE2_*`; hit-rect, список и
  подавление скролла привязаны к `ctx->height - scroll`.

## Открытые задачи

- Проверить и закоммитить полностраничный back-свайп и touch-cancel.
- BLE-уведомления: GATT-сервис, парсер сообщений, badge/overlay на watch face.
- Light sleep/AOD: энергопотребление и пробуждение по таймеру/POWER/IMU.
- Аудио/микрофон: ES7210, уровень сигнала и звуковая обратная связь.
- Почистить тестовые приложения и названия.
- Проверить колесо на границах band и при разных `WHEEL_H`.
- Добавить scrollbar/inertia polish для остальных списков.

## 2026-12-18: HID TEST — подключение BLE-брелока AB Shutter 3

- Новый компонент `components/uni_hid_host/` — BLE HID-хост (central,
  HOGP) на Bluedroid + `esp_hid`:
  - собственный GAP-скан (active, 12 с, перезапуск), до 4 устройств;
  - `esp_hidh_dev_open()` вызывается из отдельной задачи `uni_hid`
    (не из GAP/GATTC callback — там блокирующее ожидание);
  - GATTC callback-обёртка: на `ESP_GATTC_CONNECT_EVT` запрашивает
    `esp_ble_set_encryption(ESP_BLE_SEC_ENCRYPT)`, затем форвардит
    событие в `esp_hidh_gattc_event_handler`;
  - безопасность: `ESP_LE_AUTH_REQ_SC_BOND`, `ESP_IO_CAP_NONE` (Just Works),
    на `SEC_REQ` отвечает `esp_ble_gap_security_rsp(true)`;
  - события: OPEN/CLOSE/INPUT; `esp_hidh_dev_free()` вызывается в CLOSE;
  - ленивый acquire/release по правилу heavy backend (задача, стек, deinit
    Bluedroid и контроллера на release).
- Приложение `HID TEST` (`app_hid.cpp`, id `hidtest`, label `HID`):
  - при входе стартует скан, показывает до 4 найденных устройств
    (имя + RSSI), тап по строке — подключение;
  - статус (`SCANNING`, `CONNECTING`, `CONNECTED: <имя>`), кнопки SCAN и
    DISCONNECT;
  - последний input-репорт: usage, Report ID, длина, hex-байты, декод
    (`ENTER`, `VOL+`, `BITS 0x..`), счётчики RX/PRESS.
- Конфиг: в `sdkconfig.defaults` и рабочем `sdkconfig` включены
  `CONFIG_BT_GATTC_ENABLE=y`, `CONFIG_BT_GATTC_NOTIF_REG_MAX=16`,
  `CONFIG_BT_BLE_42_SCAN_EN=y`, `CONFIG_BT_CTRL_BLE_SCAN=y`,
  `CONFIG_BT_ACL_CONNECTIONS=2`.
  Важно: Control Plane-сборка использует `sdkconfig` из рабочей папки,
  поэтому изменения надо дублировать в `sdkconfig.defaults` и в `sdkconfig`
  (иначе новые опции не применяются).
- Сборка: образ 0x30c720 Б, свободно 62% app-раздела.

## 2026-12-19: CUST и диагностические логи (документация)

- Согласована схема диагностики custom-прошивки без постоянной нагрузки на часы:
  - в обычной работе Wi‑Fi не поднимается, логи пишутся в RAM-буфер (PSRAM) и
    компактный журнал в NVS (`namespace crashlog`, без изменения `partitions.csv`),
    чтобы хвост прошлого запуска и `RESET reason` пережили падение/перезагрузку;
  - в custom-сборке добавляется приложение `CUST` (`app_cust.cpp`): кнопка
    `КАСТОМНАЯ ПРОШИВКА` (custom OTA с прогрессом) и кнопка/тумблер
    `ДИАГНОСТИКА ЛОГОВ`; Wi‑Fi используется сохранённый (из `WI-FI OTA`);
  - сессия диагностики запускается по кнопке, работает в фоне до 10 минут или
    до ручного стопа, после чего Wi‑Fi гасится (`uni_wifi_keepalive_*`);
  - логи уходят батчами на `POST /api/v1/agent-dev/logs/ingest` по MAC без
    ключа (сервер ищет `agent_id` в `firmware_devices`);
  - на dev-странице новая вкладка «Логи часов»: история, список устройств,
    SSE live-поток, фильтры/pause/auto-scroll/очистка; агенту доступны
    `/api/v1/agent-dev/logs`, `/logs/devices`, `/logs/stream` по `X-Firmware-Key`;
  - включение логирования только в custom-сборках через
    `tools/gen_agent_log_config.py` → `uni_agent_log_config.h` (gitignored).
- Обновлены `docs/AGENT_DEV_PAGE_DEPLOY.md`, `docs/FIRMWARE_EDITOR_DEPLOY.md`,
  `AGENT.md`. Реализация компонента `uni_agent_log`, приложения CUST и
  серверных endpoints — следующий шаг.

## 2026-12-19: PROXY VPN — реальное развёртывание 1.2.6–1.2.13 и уроки

- В custom-прошивке (workspace) реализовано приложение PROXY VPN: плитка
  `PROXY / VPN` с id `selector`, UI `app_proxy.cpp`, backend
  `components/uni_prx`, собственный QR-энкодер `qr_code.cpp` (byte mode,
  ECC M, v1–10), NVS `prx`, email `smartWatch8_<unixtime>`.
- Опубликованы версии 1.2.6–1.2.13:
  - 1.2.6 — первая версия; падала при открытии: переполнение стека UI-задачи
    (6 КБ) из-за QR-матрицы/workspace энкодера на стеке;
  - 1.2.7 — перенос матрицы/workspace/буферов worker в PSRAM; худший кадр
    `ui_proxy_app_layout` 992 Б, `qr_encode` 336 Б; проверено ASAN на хосте;
  - 1.2.8 — вывод этапа и кода транспортной ошибки (`ESP_ERR_*`, например
    `ESP_ERR_HTTP_CONNECT (28674)`);
  - 1.2.9 — исправлены локальные координаты Scene в истории и диалоге удаления;
  - 1.2.10 — повторы при `status == 0` (add/subId/prx_1) и идемпотентный add;
  - 1.2.11 — `WIFI_PS_NONE` на время сети, 4 попытки 1/2/3 с (удаление — 2);
    причина «через раз» — `mbedtls_ssl_handshake -0x7280`
    (`MBEDTLS_ERR_SSL_CONN_EOF`) и Wi-Fi modem sleep;
  - 1.2.12 — кнопка `ПОКАЗАТЬ QR` в истории (ссылка из NVS, без панели,
    возврат в историю);
  - 1.2.13 — экраны `НАСТРОЙКИ`: ОС (WINDOWS/IPHONE/ANDROID) → приложение
    (HAPP/KARING) → QR ссылки на скачивание (Karing releases/latest, Happ
    latest asset, iOS App Store).
- Лимит истории — 4 записи; удаление освобождает слот; яркость QR 40% и
  восстанавливается; двойной тап по фону — назад.
- Обновлены `docs/PROXY_APP.md` (раздел 0 — фактические отличия, проблемы и
  обязательный smoke-тест), `docs/selector_proxy.md`, `AGENT.md`.

## 2026-12-20: заводская 1.3.0 — CUST и возврат правил версий

- Заводская версия `1.3.0` (`version.txt`). Из custom-прошивки перенесены:
  приложение CUST, компонент `uni_agent_log`, keepalive-API `uni_wifi` и
  генератор `tools/gen_agent_log_config.py`.
- Диагностика логов CUST работает в заводской 1.3.0 по умолчанию:
  `UNI_AGENT_LOG_ENABLED 1` и ingest URL действуют без сгенерированного
  заголовка; `uni_agent_log_config.h` используется для переопределения URL.
- Полная реализация PROXY VPN удалена из заводского репозитория: оставлены
  только заглушка `selector`/`PRX`/`SELECTOR` и документация
  `docs/PROXY_APP.md` / `docs/selector_proxy.md`.
- Из заводской прошивки полностью удалены приложение HID TEST и компонент
  `uni_hid_host`; убраны запись `hidtest` в лаунчере, зависимость `uni_ui` и
  BLE GATTC/scan-опции, добавленные под HID. Версия остаётся `1.3.0`.
- Исправлен stack overflow в задаче `sys_evt` после получения Wi‑Fi IP:
  vprintf-хук `uni_agent_log` упрощён (один буфер 256 Б, разбор строки
  in-place, без копий и `tagbuf`/`clean` на стеке), а
  `CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE` увеличен до 4096.
- Добавлена boot-диагностика после custom OTA: кнопка `КАСТОМНАЯ ПРОШИВКА`
  ставит NVS-флаг `crashlog/boot_diag=1`; после перезагрузки логи автоматически
  отправляются на сервер 60-секундным окном (Wi‑Fi сразу, `prev` с
  `RESET reason`, live-батчи каждые ~200 мс, NVS-хвост каждые 500 мс). Флаг
  сбрасывается только после успешного окна; при краше следующая загрузка
  повторяет захват (до 5 попыток). `uni_agent_log` сам вызывает
  `uni_wifi_init()` перед подключением, поэтому диагностика в CUST и boot-захват
  работают без предварительного открытия `WI-FI OTA`.
- Из `WI-FI OTA` убрана кнопка `КАСТОМНАЯ` — custom OTA запускается только из
  `CUST`.
- Уменьшен шум логов: `gpio` → `WARN`; `sdmmc_sd/sdmmc_common/sdmmc_init/`
  `sdmmc_cmd/sdspi_host/sdspi_transaction/vfs_fat_sdmmc` → `NONE`; ошибки
  попыток монтирования SD и периодические fps/full/sd-read логи переведены на
  `DEBUG`; `sd: not mounted` и `sd: no watch-face assets -> galaxy fallback`
  выводятся не чаще раза в 60 с.
- Добавлен глобальный радиокоординатор `components/uni_radio/`:
  - перед любым BLE-стеком `uni_radio_acquire_ble()` останавливает
    диагностику/логи и полностью Wi‑Fi; новые Wi‑Fi API при активном BLE
    возвращают `ESP_ERR_INVALID_STATE`;
  - `uni_radio_release_ble()` только разблокирует Wi‑Fi (Wi‑Fi не обязан
    выключаться/включаться при выходе из приложения);
  - `uni_ui` при выходе из приложения принудительно освобождает оставшийся
    BLE и всегда глушит IMU (`tt_counter_imu_stop`, `imu_service_force_release`,
    `uni_imu_force_release`) для любых приложений.
- Добавлена отложенная отправка логов после BLE: во время BLE логи копятся в
  RAM/NVS, в CUST статус `ЛОГИ В БУФЕРЕ (BLE)`; после освобождения BLE
  автоматически стартует 30-секундная Wi‑Fi-сессия `ОТПРАВКА ПОСЛЕ BLE`,
  которая отправляет накопленный буфер и снимает pending после успеха/таймаута
  (логи остаются в кольце для ручной диагностики).
- Ускорена доставка логов: активный цикл 100 мс вместо 1 с, немедленная
  отправка следующего батча при backlog, HTTP keep-alive/переиспользование
  `esp_http_client` (`perform`), подавление capture только в задаче,
  выполняющей HTTP/NVS, и debounce 50 мс по уведомлению от `capture_line()`;
  deferred-сессия после BLE будится сразу.
- В CUST исправлен запуск custom OTA: при нажатии `КАСТОМНАЯ ПРОШИВКА`
  вызывается `uni_wifi_init()`/`uni_wifi_connect()` (раньше без init кнопка
  только ставила boot-флаг и не поднимала Wi‑Fi), индикация загрузки вынесена
  на отдельный экран `ЗАГРУЗКА ПРОШИВКИ` с ARC/процентами/статусом; `uni_wifi`
  public API теперь лениво инициализирует mutex.
- В `WI-FI OTA` кнопка `DISCONNECT` показывает предупреждение при блокировке:
  если активна диагностика/keepalive — `ДИАГНОСТИКА ВКЛЮЧЕНА` /
  `DISCONNECT ЗАБЛОКИРОВАН` (4 с), иначе `ОТКЛЮЧЕНИЕ НЕДОСТУПНО`.

## 2026-12-20: заводская 1.4.0 — постоянный recovery-раздел

- Версия поднята до `1.4.0`. Таблица разделов:
  - `nvs 24K @0x9000`, `otadata 8K @0xf000`, `phy_init 4K @0x11000` — без изменений;
  - `recovery app/factory 0x120000 @0x20000` (1.125 МБ, постоянный);
  - `ota_0 app/ota_0 0x760000 @0x140000`, `ota_1 app/ota_1 0x760000 @0x8a0000`.
- Добавлен отдельный проект `recovery/` (`smartwatch_recovery`, версия `1.0.0`):
  прошивка без BLE/IMU/аудио, только NVS + Wi‑Fi STA + HTTPS OTA + минимальный
  экран статуса. Читает сохранённые credentials из `settings`, подключается по
  слотам 1/2 или legacy, скачивает заводскую прошивку
  `https://otattcounter.ru/smartWatch_60hz.bin` в неактивный OTA-слот
  (`ota_0` при запуске из factory), проверяет и перезагружает часы; при ошибке
  повторяет попытки, не повреждая factory и текущую основную прошивку.
  Для отладки URL можно переопределить NVS `settings/recovery_url`.
- В recovery добавлен минимальный UI: PMU AXP2101 по I2C1 (GPIO15/14),
  `uni_display_raw` с 2 DMA-буферами по 16 строк, компактный 5x7 шрифт
  (латиница + используемая кириллица). Экран показывает `ВОССТАНОВЛЕНИЕ`,
  статусы (`ПОДКЛЮЧЕНИЕ WI-FI`, `WI-FI ПОДКЛЮЧЕН`/IP, `ЗАГРУЗКА ПРОШИВКИ`,
  `УСТАНОВКА`, `ГОТОВО`, ошибки/повтор), версию прошивки и прогресс-бар `%`.
  Размер бинарника — 920 336 Б (`0xe0b10`), лимит раздела — 1 179 648 Б
  (запас ~259 КБ).
- В основную прошивку добавлен компонент `components/uni_recovery`:
  `uni_recovery_available()`, `uni_recovery_reboot()`,
  `uni_recovery_health_init()` (NVS `uni_health/bad`, порог 2 аварийных
  сброса `PANIC/INT_WDT/TASK_WDT/WDT`, сброс счётчика после 60 с стабильной
  работы; после порога `otadata` очищается и загрузчик уходит в factory).
- В лаунчер добавлено приложение `recovery` (`REC`, `RECOVERY`):
  подтверждение → `esp_ota_set_boot_partition(factory)` → перезагрузка.
  `main.cpp` вызывает health-guard до инициализации UI/логов; при ошибке
  `uni_ui_begin()` также уходит в factory recovery, если он доступен.
- В `uni_wifi` уточнены правила смены трека: проверка версии снова только
  внутри одного трека (`same_track && version_cmp <= 0` → `NO_UPDATE`);
  origin → custom разрешает любую версию custom, custom → origin ставит
  последнюю заводскую, custom → custom — только более новую.
- Добавлены `tools/flash_all.ps1` и `tools/make_ota_data.py`; `flash-and-monitor.ps1`
  использует их. Обычный `idf.py flash` в корне опасен: IDF пишет main в
  factory-раздел и затирает recovery. Скрипт собирает оба проекта, генерирует
  otadata с выбором `ota_0` (state NEW) и пишет recovery в `0x20000`, main в
  `0x140000`, сохраняя NVS по `0x9000`.

## 2026-12-21: заводская 1.5.0 — TTC HID-брелок S01

- В заводскую прошивку перенесена поддержка внешнего BLE HID-брелока S01 в TTC:
  - новый общий владелец BLE-стека `components/uni_ble_core/` (refcount
    контроллера/Bluedroid, диспетчеры GAP/GATTS/GATTC, security, MTU 512);
  - `uni_ttcounter_ble` переведён на общий стек, задача `ttc_ble`
    подготавливается до старта BT (`uni_ttc_ble_prepare`), стек 5 КБ;
  - `components/uni_hid_host/` — HID central: скан 25 % duty окнами 3 с/6 с,
    неблокирующие `try_acquire`/`release_async`, DEBUG-логи скана;
  - `app_ttcounter.cpp`: строка «Внешний HID» (`ВЫКЛ/1 БРЕЛОК/2 БРЕЛКА`,
    `2 БРЕЛКА` — заглушка), автоподключение к S01; кнопки `00 84 43 1F` /
    `08 F9 71 3E` → WON (игрок 1), `00 64 40 1F` / `08 F9 01 00` → LOST
    (игрок 2), `08 F4 41 1F` → многократная отмена по истории; повтор отчёта
    <150 мс игнорируется;
  - `ui_touch_task` перенесена на core1; зоны нажатия элементов TTC увеличены;
  - `sdkconfig.defaults`: GATTC, BLE scan, `MAX_ACT=4`, `ACL_CONNECTIONS=2`,
    `BT_ALLOCATION_FROM_SPIRAM_FIRST=y`.
- Полная реализация Proxy VPN, `HID TEST` (`app_hid.cpp`) и `uni_prx` в завод
  не переносились (см. §13).

## 2026-12-23: заводская 1.6.0 — запас internal RAM и защита BLE

- Массивы UI `ui_watch_items`/`ui_launcher_items`/`ui_app_items`/`ui_sys_items`
  (4×18 560 Б) и `ui_faces_paths` (7 200 Б) перенесены в PSRAM через
  `EXT_RAM_BSS_ATTR`; включён `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y`.
- `uni_ble_core::stack_up()` перед инициализацией BT проверяет запас internal
  RAM (`free >= 64 КБ`, `largest >= 12 КБ`), логирует и безопасно отказывает
  при нехватке, не запуская Bluedroid с последующим OOM/assert в HID.
- Проверка по map: `.dram0.bss` 138 656 → 31 432 Б, `_bss_end`
  `0x3FCCB670` → `0x3FCB13B8` (+107 КБ internal heap).
- Версия поднята до `1.6.0`.
