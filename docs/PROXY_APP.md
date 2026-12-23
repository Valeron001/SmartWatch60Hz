# Приложение Proxy на часах — полный порт Selector_proxy_app

> **Для кого:** Hermes AI и разработчики прошивки `ESP32S3_SmartWatch_60hz`.
> **Задача:** заменить заглушку приложения `selector` в лаунчере на полнофункциональное
> приложение **Proxy**, повторяющее поведение `Selector_proxy_app` из Brookesia.
> **Эталон поведения:** `C:\dev\ESP32\ESP32S3_brookesia_SMART_TTCReferree\components\selector_prx_app\`
> (`selector_prx_app.cpp/.hpp`, `proxy3xui_client.c/.h`, `lv_qrcode_widget.c/.h`), а также
> `components/wifi_ota_app/settings_storage.*` (функции `prx_*`), `components/shared_crypto`,
> `components/shared_http_download`.
> **Серверная часть** (`prx_1.bin`, 3x-ui, JSON, AES-ключ) описана в `docs/selector_proxy.md`
> (разделы 3–5, 7–8). Часть про UI там устарела — для UI и полного flow источник истины **этот файл**.
> **Документ самодостаточен:** не задавай уточняющих вопросов — выполняй шаги по порядку.
>
> **Статус (22.12.2026):** актуальная реализация — custom-прошивка **1.5.4+**
> на заводской базе **1.5.0** (последняя опубликованная — 1.5.7). Приложение
> написано заново по этой спецификации: backend `components/uni_proxy/`
> (`uni_proxy.cpp/.h`, `proxy3xui_client.c/.h`, `shared_crypto.c/.h`,
> `shared_http_download.c/.h`), UI `components/uni_ui/apps/app_proxy.cpp`,
> QR `uni_qr.c` + `qrcodegen.c`, плитка `selector` → **PROXY / VPN**. Раздел 0
> ниже — опыт прежних custom-версий 1.2.6–1.2.13 и обязательные фиксы; при
> расхождении приоритет у текущей реализации (0.1) и текущего кода.

---

## 0. Реальный опыт развёртывания 1.2.6–1.2.13 и обязательные исправления

### 0.1. Фактическая реализация: имена, файлы, поток

| Что | Текущая реализация (1.5.4+, база 1.5.0) | Базовая спека ниже |
|---|---|---|
| UI-приложение | `components/uni_ui/apps/app_proxy.cpp` (immediate-mode `UiBuilder`) | то же |
| Плитка лаунчера | id **`selector`**, надписи **PROXY / VPN**, иконка `proxy_icon_bin_start`, флаг `UI_APP_FLAG_BACK_ANIM` | id `proxy`, `PRX / PROXY` |
| Backend | **`components/uni_proxy/`**: `uni_proxy.cpp/.h`, `proxy3xui_client.c/.h`, `shared_crypto.c/.h`, `shared_http_download.c/.h` | `components/uni_proxy/` |
| QR | **`uni_qr.c` + `qrcodegen.c`** (буферы в PSRAM, полноэкранный QR 410×502) | `uni_qr.c` + `qrcodegen.c` |
| Email клиента | **`smartWatch8_<unixtime>`** | `sw8_<MACSUM>-<SEQ>` |
| URL `prx_1.bin` | `settings/ota_url` + `/prx_1.bin`; если ключа нет — fallback **`https://otattcounter.ru`** (заводская 1.5.0 не пишет `ota_url`) | то же |
| NVS | namespace **`settings`**: `prx_config`, `prx_hist_count`, `prx_hist_0..3`, `prx_cli_seq` | то же |
| Worker-задачи | `xTaskCreateStaticPinnedToCore`, стек 12 КБ в PSRAM (fallback — внутренняя RAM) | `xTaskCreatePinnedToCore`, 12 КБ |
| Свайп назад | `BACK_ANIM` + `ui_proxy_app_back_underlay()` (PSRAM-снимки предыдущих экранов, до 3 уровней) | — |

Прежние custom-версии 1.2.6–1.2.13 использовали `components/uni_prx/`,
`qr_code.cpp` и (по отчёту) namespace `prx`; в 1.5.x они не используются —
история и конфиг хранятся в `settings/prx_*` и создаются заново.

Практические выводы:

- Не смешивать `uni_prx` и `uni_proxy` в одном проекте: при повторном
  развёртывании взять тот вариант, который уже используется в workspace, либо
  осознанно заменить все ссылки/CMake/`PRIV_REQUIRES` целиком.
- `uni_qr/qrcodegen` из базового репозитория допустимы, но тогда весь рендер
  должен жить в PSRAM и пройти те же проверки стека, что и `qr_code.cpp`.
- При обновлении уже развёрнутой custom-прошивки **сохранить тот же namespace
  и ключи NVS**, иначе история и `PrxConfig` пропадут. Проверить фактический
  код workspace перед изменением.
- Если переименовывать id `selector` → `proxy`, синхронно обновить ветку
  иконки в `uni_ui.cpp`; для совместимости с уже установленной прошивкой
  безопаснее оставить `selector`.

Реальный поток создания VPN в 1.2.6+:

```text
Кнопка «СОЗДАТЬ VPN»
  → Wi-Fi (uni_wifi_connect, сохранённые credentials)
  → GET /prx_1.bin по HTTPS (URL из settings/ota_url, иначе https://otattcounter.ru)
  → AES-128-CBC + PKCS#7 decode → JSON→ PrxConfig в NVS
  → POST /panel/api/clients/add (email = smartWatch8_<unixtime>)
  → GET  /panel/api/clients/get/<email> (subId)
  → subscription_url + subId → запись в историю (NVS)
  → полноэкранный QR (яркость 40%) → тап/back закрывает, яркость восстанавливается
```

### 0.2. Фактический UI (обязательные экраны и поведение)

**Главный экран (`MAIN`)** — три кнопки строго в порядке:

1. `СОЗДАТЬ VPN`
2. `НАСТРОЙКИ`
3. `ИСТОРИЯ`

**Создание VPN:** экран прогресса/статуса → полноэкранный QR ссылки подписки.
Яркость на QR — 40%, предыдущее значение сохраняется и восстанавливается при
закрытии/выходе/бездействии. Тап по QR (или back) закрывает его.

**Настройки (поток из трёх шагов, не старые help-экраны из 5.9.4):**

1. Выбор ОС — три крупные строки с цветными круглыми иконками:
   - `WINDOWS` — синяя, `W`;
   - `IPHONE` — индиго, `iOS`;
   - `ANDROID` — зелёная, `A`.
2. Выбор приложения — `HAPP` (оранжевая иконка `H`) или `KARING`
   (бирюзовая `K`).
3. Экран QR со ссылкой на скачивание и подписью вида `HAPP / ANDROID`.
   Тап по экрану или back возвращает к выбору приложения, ещё один back —
   к выбору ОС.

Ссылки на скачивание (не хардкодить версии в файлах):

| ОС | Happ | Karing |
|---|---|---|
| Windows | `setup-Happ.x64.exe` из последнего релиза `https://github.com/happ-proxy` | страница `releases/latest` репозитория `https://github.com/KaringX` (выбрать `windows_x64.exe`) |
| iPhone | App Store | App Store |
| Android | `Happ.apk` из последнего релиза `https://github.com/happ-proxy` | страница `releases/latest` репозитория `https://github.com/KaringX` (выбрать `.apk`) |

Для Karing ссылка ведёт на `releases/latest`, потому что версия зашита в имени
файла; пользователь выбирает нужный файл из списка релиза.

**История (`HISTORY`):**

- До **4** сохранённых записей (email + дата создания); при 5-й попытке:
  `Превышен лимит созданных подключений. Удалите лишние в Истории`.
  Удаление записи освобождает слот; общее число созданий за всё время не
  ограничено.
- Тап по строке выделяет её; активные кнопки: **`ПОКАЗАТЬ QR`** (синяя) и
  **`УДАЛИТЬ`**.
- `ПОКАЗАТЬ QR` берёт ссылку подписки из сохранённой записи NVS и снова
  показывает полноэкранный QR **без обращения к панели**. Тап/back возвращает
  обратно в **ИСТОРИЮ** (не на главный экран), яркость 40% → прежняя.
- `УДАЛИТЬ` → диалог подтверждения `ДА`/`НЕТ` → удаление на панели
  (`POST /panel/api/clients/del/{email}`) и из NVS/истории.
- Двойной тап по фону — возврат на главный экран.

### 0.3. Критические проблемы и обязательные фиксы

#### 1. Переполнение стека UI-задачи при первом открытии (падение/перезагрузка)

**Симптом:** при нажатии на плитку PROXY приложение не открывается: экран
гаснет, появляется заставка (Galaxy), затем циферблат; в логе — паника
(`Guru Meditation Error`, `abort()`, backtrace) или `open app ...`.

**Причина:** стек UI-задачи всего ~6 КБ. В `ui_proxy_app_layout` (и других
функциях UI) на стеке оказались буфер матрицы QR 57×57 (~3,2 КБ) и рабочее
пространство `qr_encode` (`Matrix` ~6,5 КБ) — суммарно > 9 КБ.

**Фикс (обязателен для любого нового QR-кода/приложения):**

- Матрица QR, рабочее пространство энкодера и буферы воркеров
  (`uni_prx`/`uni_proxy`, HTTPS, JSON, AES, история) выделяются **только в
  PSRAM** (`heap_caps_malloc(..., MALLOC_CAP_SPIRAM)`), не на стеке UI-задачи.
- Не создавать в `layout()/enter()/touch()` локальные массивы > ~256–512 Б и
  VLA; длинные строки — в static-буферах или PSRAM.
- После сборки проверить `-fstack-usage` для `app_proxy.cpp`,
  `qr_code.cpp`/`uni_qr.c`, `uni_prx`/`uni_proxy`: в реальном фиксе худший кадр
  `ui_proxy_app_layout` — **992 Б**, `qr_encode` — **336 Б** (было > 9 КБ).
- Логику создания/истории/удаления прогнать на хосте под `-fsanitize=address`
  (ASAN) — быстрый способ поймать переполнения без прошивки.
- В приёмочный тест добавить именно **открытие приложения на устройстве**:
  агент 1.2.6 проверил только сборку/сервер и опубликовал прошивку, которая
  падала в UI при первом входе.

#### 2. Нестабильные сетевые ошибки: `ESP_ERR_HTTP_CONNECT (28674)` и `-0x7280`

**Симптомы:**

- `ESP_ERR_HTTP_CONNECT (28674)` = `0x7002`: не удалось установить соединение
  (DNS/TCP/TLS), HTTP-запрос ещё не отправлен;
- `mbedtls_ssl_handshake returned -0x7280` = `MBEDTLS_ERR_SSL_CONN_EOF`:
  обрыв TLS-рукопожатия (сертификат при этом может провериться успешно);
- «через раз» падает создание второго подключения, при этом первый запрос
  проходит.

**Причины/фиксы (применить все):**

1. **Отключение Wi‑Fi modem sleep на время сетевой операции** Proxy:
   ```c
   #include "esp_wifi.h"
   wifi_ps_type_t prev_ps;
   esp_wifi_get_ps(&prev_ps);
   esp_wifi_set_ps(WIFI_PS_NONE);
   /* ... Wi-Fi + HTTPS ... */
   esp_wifi_set_ps(prev_ps);   /* восстановить на выходе/ошибке */
   ```
   Modem sleep добавляет задержки и провоцирует таймауты/обрывы TLS.
   Отключать только пока выполняется сетевой worker; восстанавливать в
   `exit`/после операции.
2. **Повторы только для транспортных сбоев** (`status == 0` / ошибка
   установки соединения):
   - загрузка `prx_1.bin`, `POST /clients/add`, `GET /clients/get/<email>` —
     до **4 попыток** с паузами **1, 2, 3 с**;
   - удаление клиента — до **2 попыток**;
   - если сервер вернул HTTP-статус (401/403/400/500 и т.п.) — повторов нет,
     показывать ошибку сразу.
3. **Безопасный повтор `add`:** email фиксируется **до первой попытки** и не
   меняется между повторами. Если `add` вернул `success:false`/неоднозначный
   результат, клиент мог успеть создаться — приложение всё равно запрашивает
   `GET /clients/get/<email>` и получает `subId`. Это делает повтор идемпотентным.
4. **Показывать код ошибки и этап в UI**, не сворачивать в общий текст:
   - `Нет доступа к панели управления (add)\nESP_ERR_HTTP_CONNECT (28674)`
   - `Нет доступа к панели управления (subId)\nESP_ERR_... (-0x...)`
   - `Ошибка загрузки prx_1\nESP_ERR_...`
   Это позволяет сразу отличить память/DNS/таймаут/TLS.

#### 3. Координаты дочерних узлов Scene — локальные, не экранные

**Симптом:** в «Истории» подпись/дата уезжают вниз под выделенную строку;
текст диалога «УДАЛИТЬ КЛИЕНТА?» смещён относительно рамки.

**Причина:** `uni_scene` считает координаты дочерних узлов от родителя, а не
от экрана. В 1.2.6–1.2.8 email/дата строки и содержимое диалога были заданы
экранными координатами.

**Фикс:** координаты текста строки — локальные внутри строки-родителя;
содержимое диалога — локальные внутри панели диалога. После любого рефакторинга
Scene проверять визуально на устройстве.

#### 4. История, лимит и повторный показ QR

- Хранить до 4 записей (FIFO); 5-я блокируется сообщением лимита; удаление
  освобождает слот.
- Кнопка `ПОКАЗАТЬ QR` в истории использует сохранённый в NVS `link`, не
  обращается к панели; возврат — в историю, не в главное меню.
- Яркость 40% на QR и обязательное восстановление в `exit()` и при закрытии QR.

#### 5. Настройки и QR-ссылки на клиентские приложения

- Не старые help-экраны 5.9.4, а поток ОС → приложение → QR (см. 0.2).
- Иконки ОС/приложений — цветные круглые с буквами (`W`, `iOS`, `A`, `H`, `K`).
- Для Karing — `releases/latest` (в имени файла версия); для Happ — прямой
  asset последнего релиза; iPhone — App Store.
- Навигация back: QR → выбор приложения → выбор ОС → главный экран.

#### 6. Обязательный smoke-тест перед публикацией

Не публиковать custom-прошивку только по результатам сборки/проверки сервера.
Перед `publish` обязательно прошить устройство и пройти:

- [ ] Тап по плитке PROXY открывает приложение (нет перезагрузки/паники).
- [ ] Есть 3 кнопки: СОЗДАТЬ VPN → НАСТРОЙКИ → ИСТОРИЯ.
- [ ] Создание VPN: прогресс → QR, яркость 40%; тап закрывает QR, яркость
      восстановлена; ссылка сканируется Happ/Karing.
- [ ] Создать подряд 2–3 подключения (проверка повторов/`WIFI_PS_NONE`);
      второе/третье не падает «через раз».
- [ ] История: email/дата внутри выделенной строки, не под ней; выделение,
      `ПОКАЗАТЬ QR` (без сети, возврат в историю), `УДАЛИТЬ` с подтверждением,
      удаление освобождает слот; 5-я запись блокируется сообщением лимита.
- [ ] НАСТРОЙКИ: ОС → приложение → QR ссылки; подпись `HAPP / ANDROID` и т.п.;
      back шагами возвращает назад.
- [ ] После перезагрузки история/конфиг сохраняются; повторный QR доступен из
      истории.
- [ ] Нет `Guru Meditation`/`abort`/WDT в мониторе; `-fstack-usage` в норме.
- [ ] Опубликованный `.bin`: версия и sha256 совпадают с артефактом сборки.

### 0.4. Порядок повторного развёртывания

1. Взять актуальный workspace/base, проверить, какая реализация уже есть
   (`uni_prx` + `qr_code.cpp` или базовая `uni_proxy` + `uni_qr`).
2. Проверить `sdkconfig.defaults` (раздел 3.1: TLS/PSRAM, external mem alloc).
3. Перенести/реализовать backend, UI, QR с учётом 0.1–0.3 (PSRAM, ретраи,
   `WIFI_PS_NONE`, локальные координаты Scene, поток настроек, кнопка
   `ПОКАЗАТЬ QR`, лимит 4).
4. Собрать (`idf.py build`), проверить `-fstack-usage` и отсутствие больших
   стековых массивов; при возможности прогнать логику под ASAN на хосте.
5. Прошить устройство (USB) и выполнить smoke-тест из 0.3(6).
6. Опубликовать через Control Plane (`compile`/`publish`) и проверить
   версию/sha256; затем OTA на часах и повторить открытие PROXY.

---

## 1. Результат (Definition of Done)

> **Примечание:** пункты этого раздела и дальше — базовая спека. Фактические
> имена (`uni_prx`, `qr_code.cpp`, id `selector`, email `smartWatch8_<unixtime>`)
> и обязательные фиксы см. в разделе 0; при расхождении приоритет у раздела 0.

После выполнения этого документа в репозитории должно быть:

1. Новый компонент `components/uni_proxy/`:
   - **уже добавлено в репозиторий:** `qrcodegen.c/.h` (адаптированный Nayuki QR),
     `uni_qr.c`, `include/uni_qr.h` и минимальный `CMakeLists.txt` (собирает QR-часть);
   - нужно добавить: `uni_proxy.cpp/.h` — фоновые задачи создания/удаления клиента 3x-ui,
     NVS-хранение, Wi-Fi-оркестрация, очередь событий для UI;
   - `proxy3xui_client.c/.h` — REST-клиент 3x-ui (как в Brookesia);
   - `shared_crypto.c/.h` — AES-128-CBC расшифровка `prx_1.bin`;
   - `shared_http_download.c/.h` — HTTPS-загрузка `prx_1.bin`.
2. Новый файл UI `components/uni_ui/apps/app_proxy.cpp` — все экраны и тач-логика.
3. В `components/uni_ui/apps/ui_apps.cpp` запись `selector` заменена на `proxy`.
4. В `components/uni_ui/uni_ui.cpp` иконка `proxy_icon_bin_start` рисуется для id `"proxy"`.
5. В `components/uni_ui/CMakeLists.txt` в `PRIV_REQUIRES` добавлен `uni_proxy`.
6. В `sdkconfig.defaults` присутствуют опции TLS/PSRAM из раздела 3.
7. `idf.py build` проходит без ошибок.
8. Приложение работает по разделу 10 (проверочная матрица).

**Чего делать НЕЛЬЗЯ:**

- Нельзя тянуть LVGL или Brookesia: в проекте часов собственная immediate-mode UI (`uni_ui`).
  LVGL-код из `selector_prx_app.cpp/.hpp` копировать нельзя — его логика переносится на `UiBuilder`.
- Нельзя вызывать `esp_restart()` из `on_back`/после создания/удаления. В watch-версии приложение
  не перезагружает устройство: переходы между экранами выполняются внутри приложения.
- Нельзя удалять/останавливать другие приложения и вызывать `uninstallOtherApps()`.
- Нельзя использовать `settings/brightness` напрямую: яркость часов хранится в `uni_ui` и
  меняется только через `uni_settings_brightness_percent()/uni_settings_set_brightness_percent()`.
- Нельзя менять существующие приложения (`ttcounter`, `wifi`, `settings`, `agent`) и `uni_wifi`.
- Нельзя править `sdkconfig` (генерируемый файл) и `managed_components/`.

---

## 2. Архитектура: Brookesia → часы

| Brookesia (`selector_prx_app`) | Часы (`ESP32S3_SmartWatch_60hz`) |
|---|---|
| `selector_prx_app.cpp/.hpp` (UI + flow + worker) | flow и worker → `components/uni_proxy/uni_proxy.cpp`; UI → `components/uni_ui/apps/app_proxy.cpp` |
| `proxy3xui_client.c/.h` | копируется дословно в `components/uni_proxy/` |
| `components/shared_crypto` | копируется дословно в `components/uni_proxy/` |
| `components/shared_http_download` | копируется дословно в `components/uni_proxy/` |
| `lv_qrcode_widget.c/.h` + `qrcodegen` из LVGL | `uni_qr.c/.h` + `qrcodegen.c/.h` без LVGL (см. 4.6) |
| `settings_storage` (функции `prx_*`) | NVS-функции внутри `uni_proxy.cpp` (namespace `settings`, те же ключи) |
| `wifi_station_init/deinit` | существующий `uni_wifi.h`: `uni_wifi_connect()` + polling + `uni_wifi_stop()` |
| `bsp_display_brightness_set` + `settings_storage::get_brightness` | `uni_settings_brightness_percent()` / `uni_settings_set_brightness_percent()` |
| `lv_timer` (idle 25/45 с) | колбэки `idle_timeout_ms` / `on_idle` из `uni_app_t` |
| BOOT poll task | `uni_ui_boot_event()` в `layout()` + штатный `on_back` (свайп) |
| `uninstallOtherApps()` + `esp_restart()` | не переносится; переходы `showMain/showHistory/...` внутри приложения |
| `lv_qrcode` full-screen 363×363 в белом квадрате 396×396 | та же геометрия, рендер в PSRAM RGB565 и один `ui.image()` |

Потоки:

- **UI-задача** (`uni_ui`, core 1, prio 8): `enter/exit/layout/on_touch/on_back/on_idle`.
- **Worker** (`prx_vpn_create` / `prx_del_client`, core 1, prio 5, stack **12 КБ**):
  Wi-Fi, HTTPS, 3x-ui, NVS. Worker **никогда** не вызывает UI-функции напрямую — только кладёт
  события в очередь `uni_proxy`.
- UI раз в вызов `layout()` забирает события `uni_proxy_poll_event()`. В простое `layout()`
  вызывается движком не реже чем раз в 250 мс — задержка статуса/QR ≤ 250 мс допустима.

---

## 3. Предварительные требования сборки

### 3.1. `sdkconfig.defaults`

Hermes собирает прошивку в чистом Docker-контейнере по `sdkconfig.defaults`. Проверь, что в
`ESP32S3_SmartWatch_60hz/sdkconfig.defaults` есть строки (добавь отсутствующие в конец):

```ini
CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y
CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL=y
CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y
# CONFIG_MBEDTLS_HARDWARE_AES is not set
```

`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y` обязателен: TLS-буферы идут в PSRAM, иначе internal RAM
закончится при HTTPS-запросе.

### 3.2. Доступность компонентов IDF

В проекте уже собираются `json` (cJSON), `esp_http_client`, `esp-tls`, `mbedtls`, `nvs_flash`,
`esp_wifi`, `esp_hw_support` (см. `build/project_description.json`). Новых managed-компонентов
и `idf_component.yml` добавлять **не нужно**.

---

## 4. Компонент `components/uni_proxy`

### 4.1. Состав и CMake

QR-часть компонента **уже создана в репозитории**: `qrcodegen.c/.h`, `uni_qr.c`,
`include/uni_qr.h` и `CMakeLists.txt` (собирает только `uni_qr.c` + `qrcodegen.c`).
Тебе нужно добавить остальные файлы и расширить `CMakeLists.txt` до итогового вида:

```text
components/uni_proxy/
├── CMakeLists.txt
├── include/
│   ├── uni_proxy.h
│   ├── uni_qr.h
│   ├── proxy3xui_client.h
│   ├── shared_crypto.h
│   └── shared_http_download.h
├── uni_proxy.cpp
├── uni_qr.c
├── qrcodegen.c
├── qrcodegen.h
├── proxy3xui_client.c
├── shared_crypto.c
└── shared_http_download.c
```

`components/uni_proxy/CMakeLists.txt` — итоговый вид после добавления всех файлов
(сейчас в нём только `uni_qr.c` и `qrcodegen.c`; не удаляй их):

```cmake
idf_component_register(
    SRCS
        "uni_proxy.cpp"
        "uni_qr.c"
        "qrcodegen.c"
        "proxy3xui_client.c"
        "shared_crypto.c"
        "shared_http_download.c"
    INCLUDE_DIRS "include"
    REQUIRES
        uni_wifi
        esp_http_client
        esp-tls
        json
        mbedtls
        nvs_flash
        esp_hw_support
)
```

Файлы `proxy3xui_client.*`, `shared_crypto.*`, `shared_http_download.*` перенеси **дословно** из
Brookesia (их полный текст — в Приложении A). Не переименовывай функции.

### 4.2. Публичный API `include/uni_proxy.h`

```c
#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UNI_PROXY_MAX_HISTORY 4
#define UNI_PROXY_LINK_LEN 512
#define UNI_PROXY_EMAIL_LEN 64
#define UNI_PROXY_EVENT_TEXT_LEN 512

typedef struct {
    uint32_t timestamp;
    char email[UNI_PROXY_EMAIL_LEN];
    char link[UNI_PROXY_LINK_LEN];
} uni_proxy_history_t;

typedef struct {
    char app_android_happ_url[256];
    char app_android_karing_url[256];
    char app_iphone_url[256];
} uni_proxy_urls_t;

typedef enum {
    UNI_PROXY_EVT_NONE = 0,
    UNI_PROXY_EVT_STATUS,    /* text = статус для главного экрана */
    UNI_PROXY_EVT_QR,        /* text = ссылка подписки для полноэкранного QR */
    UNI_PROXY_EVT_ERROR,     /* text = сообщение для красного экрана ошибки */
    UNI_PROXY_EVT_DELETE_OK  /* text = "Клиент удалён" */
} uni_proxy_event_t;

/* Вызывается из app_proxy_enter(): сброс очереди, загрузка app-URL из NVS, uni_wifi_init(). */
void uni_proxy_init(void);

/* Вызывается из app_proxy_exit(): отмена активной операции (worker сам завершится). */
void uni_proxy_deinit(void);

/* Последние сохранённые в NVS app-URL (Android Happ/Karing, iPhone). Нули, если нет. */
void uni_proxy_get_urls(uni_proxy_urls_t *out);

/* Количество записей истории в NVS (0..4). */
int uni_proxy_history_count(void);

/* Читает до max_count записей истории. Возвращает фактическое число записей. */
int uni_proxy_get_history(uni_proxy_history_t *out, int max_count);

bool uni_proxy_is_busy(void);

/* Асинхронно запускает worker создания клиента. ESP_OK — задача создана; иначе ошибка. */
esp_err_t uni_proxy_start_create(void);

/* Асинхронно запускает worker удаления клиента по email. */
esp_err_t uni_proxy_start_delete(const char *email);

/* Забирает одно событие (FIFO). Возвращает false, если очередь пуста. */
bool uni_proxy_poll_event(uni_proxy_event_t *evt, char *text, size_t text_len);

#ifdef __cplusplus
}
#endif
```

### 4.3. NVS-хранилище внутри `uni_proxy.cpp`

Namespace NVS: **`"settings"`**. Ключи и раскладка должны быть совместимы с Brookesia:

| Ключ | Тип | Содержимое |
|---|---|---|
| `ota_url` | string | Базовый URL сервера (или полный URL прошивки — см. 4.4). Читается, не пишется. |
| `prx_config` | blob | `PrxConfig` — расшифрованный конфиг панели |
| `prx_hist_count` | u8 | Число валидных записей истории, 0..4 |
| `prx_hist_0` … `prx_hist_3` | blob | `PrxHistoryRecord` — записи истории (FIFO) |
| `prx_cli_seq` | u32 | Монотонный счётчик клиентов устройства |
| `prx_result_msg` | string | Watch-версией не используется |

Структуры (байт-в-байт как в Brookesia, порядок полей не менять):

```c
struct PrxConfig {
    uint8_t type;
    char panel_url[256];
    char panel_token[128];
    char subscription_url[256];
    char app_android_happ_url[256];
    char app_android_karing_url[256];
    char app_iphone_url[256];
    int32_t inbound_ids[3];
    uint8_t inbound_count;
};

struct PrxHistoryRecord {
    uint32_t timestamp;
    char email[64];
    char link[512];
    int32_t inbound_ids[3];
    uint8_t inbound_count;
};
```

Требования к private NVS-функциям:

- `nvs_open("settings", ...)`; при отсутствии ключа: `prx_config` → нулевая структура;
  `prx_hist_count` → `0`; `prx_cli_seq` → `0`; `ota_url` → пустая строка/`ESP_ERR_NVS_NOT_FOUND`.
- `add_history(rec)`: прочитать валидные записи (`email[0] != 0`) 0..3, добавить новую; если уже
  4 — сдвинуть `buffer[0..2] = buffer[1..3]`, новую в конец (FIFO); перезаписать
  `prx_hist_0..3` и `prx_hist_count`.
- `remove_history(email)`: прочитать все, `clear` (count=0 + erase ключей), заново добавить все
  записи с `strcmp(rec.email, email) != 0` в исходном порядке.
- После записи — `nvs_commit()`. Все буферы — static/стек достаточного размера, без VLA.

### 4.4. Построение URL конфига `prx_1.bin`

В Brookesia URL берётся из `settings/ota_url` и к нему дописывается `/prx_1.bin`.
В часах `settings/ota_url` может хранить как базовый URL (`https://otattcounter.ru`), так и
полный URL прошивки (`https://otattcounter.ru/firmware/agent/smartWatch_60hz.bin` или
`https://otattcounter.ru/smartWatch_60hz.bin`). Функция `build_config_url(out, out_len)`:

1. Прочитать строку `settings/ota_url` (буфер 256). Если пусто/ошибка — в текущей
   реализации (1.5.5+) используется fallback `https://otattcounter.ru`
   (заводская 1.5.0 не пишет `settings/ota_url`; BLE-характеристики Contactor в
   ней нет). Если и после fallback URL некорректен — вернуть `false`
   (UI покажет `Нет URL настроек.\nОтправьте с телефона.`).
2. Проверить наличие `://` и непустого хоста; иначе `false`.
3. Убрать хвостовые `/`.
4. Найти последний `/` после схемы (`strrchr`). Если последний сегмент заканчивается на `.bin`
   (без учёта регистра) — отрезать этот сегмент вместе с `/` (это имя файла прошивки, а не
   каталог), снова убрать хвостовые `/`.
5. Дописать `/prx_1.bin`. Проверить, что результат помещается в `out` (в worker `out` — 320 байт).

| В NVS `settings/ota_url` | Результат |
|---|---|
| `https://otattcounter.ru` | `https://otattcounter.ru/prx_1.bin` |
| `https://otattcounter.ru/` | `https://otattcounter.ru/prx_1.bin` |
| `https://otattcounter.ru/smartWatch_60hz.bin` | `https://otattcounter.ru/prx_1.bin` |
| `https://otattcounter.ru/firmware/agent/smartWatch_60hz.bin` | `https://otattcounter.ru/prx_1.bin` |
| `https://host/ota` | `https://host/ota/prx_1.bin` |

### 4.5. Worker, Wi-Fi и 3x-ui (`uni_proxy.cpp`)

Общие правила:

- Worker-задачи: стек **12 КБ в PSRAM** через `xTaskCreateStaticPinnedToCore`
  (статические TCB; `heap_caps_aligned_alloc(16, 12*1024, MALLOC_CAP_SPIRAM)`),
  fallback — `xTaskCreatePinnedToCore` из внутренней RAM; приоритет 5, core 1.
  Причина: после подъёма Wi-Fi/BT `xTaskCreatePinnedToCore` с 12 КБ не находит
  непрерывный блок внутренней RAM (ошибка «Ошибка запуска задачи» в 1.5.6).
  В конце задачи — `vTaskDelete(nullptr)`.
- Флаги: `volatile bool s_busy`, `s_worker_running`, `s_cancel`.
  `uni_proxy_start_*` отказывает (`ESP_ERR_INVALID_STATE`), если `s_busy || s_worker_running`.
- Очередь событий: кольцо на 8 элементов `{ uint8_t type; char text[512]; }`, head/tail под
  `portMUX_TYPE` (`portENTER_CRITICAL`/`portEXIT_CRITICAL`). `push_event` кладёт событие;
  `uni_proxy_poll_event` забирает FIFO.
- Финальное событие любой операции (`QR`, `ERROR`, `DELETE_OK`): сначала
  `s_busy = false; s_worker_running = false;`, затем `push_event(...)`, затем `vTaskDelete`.
  Перед финальным событием всегда останови Wi-Fi.
- `s_cancel` проверяется во всех ожиданиях (шаг 100–300 мс). При отмене worker ничего не пишет
  в очередь, best-effort останавливает Wi-Fi и завершается.
- Логи: `ESP_LOGI("ProxyApp", ...)` для этапов; `Proxy3xUI` уже в клиенте; `QrWidget` — в `uni_qr.c`.

Wi-Fi (`ensure_wifi`), использовать только `uni_wifi.h`:

```text
если uni_wifi_get_state() == UNI_WIFI_CONNECTED -> true
push STATUS "Подключение к Wi-Fi..."
если !uni_wifi_has_credentials():
    push ERROR "Нет сохранённого Wi-Fi.\nНастройте в Settings."; return false
uni_wifi_init()
err = uni_wifi_connect()
если err != ESP_OK && err != ESP_ERR_INVALID_STATE:
    push ERROR "Ошибка запуска Wi-Fi"; return false
цикл 50 раз по 300 мс (проверять s_cancel):
    state = uni_wifi_get_state()
    если state == UNI_WIFI_CONNECTED -> true
    если state == UNI_WIFI_ERROR && !uni_wifi_is_busy() -> break
если s_cancel -> return false без событий
push ERROR "Не удалось подключиться к Wi-Fi"; return false
```

Остановка Wi-Fi (перед каждым финальным событием и при ошибках):

```c
static void proxy_wifi_stop(void)
{
    for (int i = 0; i < 100 && uni_wifi_is_busy(); ++i) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    uni_wifi_stop();
}
```

**Wi‑Fi power save (обязательно, опыт 1.2.11):** на время сетевой операции
Proxy отключать modem sleep, иначе TLS-рукопожатия периодически рвутся с
`mbedtls_ssl_handshake returned -0x7280` (`MBEDTLS_ERR_SSL_CONN_EOF`) или
`ESP_ERR_HTTP_CONNECT`:

```c
wifi_ps_type_t prev_ps;
esp_wifi_get_ps(&prev_ps);
esp_wifi_set_ps(WIFI_PS_NONE);
/* ... HTTPS/3x-ui ... */
esp_wifi_set_ps(prev_ps);  /* восстановить при завершении/ошибке/отмене */
```

Повторы сетевых запросов (детали — раздел 0.3):

- при `status == 0` (транспортная ошибка, не HTTP-статус) — до 4 попыток с
  паузами 1/2/3 с для загрузки `prx_1.bin`, `add` и `get/subId`; удаление — до
  2 попыток;
- при полученном HTTP-статусе повторов нет;
- `add` идемпотентен: email фиксируется до первой попытки; при `success:false`
  всё равно выполняется `get` по этому email для получения `subId`.

`uni_proxy_init()`: очистить очередь, `s_cancel=false`, загрузить `app_*_url` из `prx_config` в
кэш `s_urls` (если конфига нет — нули), вызвать `uni_wifi_init()`. Не трогать `s_worker_running`.
`uni_proxy_deinit()`: `s_cancel = true`, очистить очередь.

#### 4.5.1. Worker создания клиента

1. Если `s_cancel` — завершить.
2. `build_config_url(cfg_url, sizeof(cfg_url))`; при неудаче:
   ERROR `Нет URL настроек.\nОтправьте с телефона.` → финал.
   Лог `ProxyApp: Config URL: %s`.
3. `ensure_wifi()`; если false — `proxy_wifi_stop()`, финал (ошибка уже в очереди).
   Лог `ProxyApp: Wi-Fi connected`.
4. Загрузка и разбор конфига:
   - `proxy3xui_download_config(cfg_url, &enc_buf, &enc_len)`; ошибка → ERROR `Ошибка загрузки prx_1`.
   - `plain_buf = malloc(enc_len + 1)`;
     `shared_crypto_decrypt(enc_buf, enc_len, plain_buf, &plain_len)`;
     `malloc` fail → ERROR `Нет памяти`; decrypt fail → ERROR `Ошибка расшифровки`.
     Освободить `enc_buf`.
   - `cJSON_Parse((const char *)plain_buf)`; ошибка → ERROR `Неверный формат JSON`.
   - Обязательные поля: `type` (number), `panel_url` (string), `panel_token` (string),
     `subscription_url` (string), `inbound_ids` (array). Нет любого → ERROR `Отсутствуют поля JSON`.
   - `info` (string, опционально): если присутствует и `strcasecmp(info, "ok") != 0` →
     ERROR = текст `info` как есть и выход.
   - Скопировать: `type`, `panel_url` (256), `panel_token` (128), `subscription_url` (256),
     опциональные `appAndroidHAPP_url` (256), `appAndroiodKaring_url` (256, **именно с опечаткой
     `Androiod`**), `appIPhone_url` (256). Отсутствующие строки — пустые.
   - `inbound_ids`: первые до 3 чисел; `inbound_count` 0..3.
   - Сохранить `PrxConfig` в NVS (`prx_config`); ошибка → ERROR `Ошибка сохранения`.
   - Обновить глобальные поля состояния и кэш `s_urls`.
   - push STATUS `Конфиг получен. Создаю клиента...`.
5. Email клиента (**фактически в 1.2.6+**: `smartWatch8_<unixtime>`, как в
   `selector_proxy.md` 5.1; старый вариант `sw8_<MACSUM>-<SEQ>` не
   использовать):

   ```c
   /* Email фиксируется ДО первой попытки add и не меняется при повторах. */
   snprintf(email, sizeof(email), "smartWatch8_%lu", (unsigned long)time(NULL));
   ```

6. Заполнить `proxy3xui_config_t cfg` из сохранённых полей, вызвать
   `proxy3xui_create_client(&cfg, email, &result)`. Ошибка:
   - транспортная (`status == 0`, например `ESP_ERR_HTTP_CONNECT`) → до 4
     попыток с паузами 1/2/3 с; если не удалось — ERROR
     `Нет доступа к панели управления (add)\nESP_ERR_... (<код>)`;
   - иначе → ERROR `Ошибка создания клиента` (с кодом/этапом, если доступен).
   При `success:false`/неоднозначном ответе всё равно выполнить
   `get/<email>`: клиент мог создаться при первой попытке. Получение `subId`
   тоже повторять до 4 попыток при `status == 0`; текст ошибки этапа —
   `(subId)`.
   Затем `proxy_wifi_stop()`, финал.
7. Успех:
   - записать историю: `timestamp = (uint32_t)time(NULL)`, `email`, `link = result.link`
     (`inbound_ids` можно заполнить из конфига);
   - скопировать `link`/`email` в состояние;
   - push STATUS `Создан клиент`;
   - `proxy_wifi_stop()`;
   - `vTaskDelay(pdMS_TO_TICKS(300))`;
   - финальное событие `UNI_PROXY_EVT_QR` с `result.link` (после остановки Wi-Fi и паузы,
     чтобы не было tearing при отрисовке QR).

#### 4.5.2. Worker удаления клиента

Email передаётся в `uni_proxy_start_delete`, сохраняется в `static char s_delete_email[64]`
до запуска задачи:

1. `ensure_wifi()`; при false → `proxy_wifi_stop()`, финал.
2. Прочитать `PrxConfig` из NVS. Если `panel_url[0]=='\0' || panel_token[0]=='\0'` — fallback
   на глобальное состояние (как в Brookesia). Если всё ещё пусто →
   ERROR `Нет конфига панели.\nСоздайте клиента.`, `proxy_wifi_stop()`, финал.
3. `proxy3xui_delete_client(&cfg, s_delete_email)`. Ошибка →
   ERROR `Ошибка удаления клиента`, `proxy_wifi_stop()`, финал.
4. Успех: `remove_history(s_delete_email)`, очистить `s_delete_email[0]`, `proxy_wifi_stop()`,
   финальное событие `UNI_PROXY_EVT_DELETE_OK` с текстом `Клиент удалён`.

#### 4.5.3. Точные сообщения об ошибках

| Ситуация | Строка |
|---|---|
| нет `ota_url` | `Нет URL настроек.\nОтправьте с телефона.` |
| нет Wi-Fi creds | `Нет сохранённого Wi-Fi.\nНастройте в Settings.` |
| не стартует Wi-Fi | `Ошибка запуска Wi-Fi` |
| не подключился Wi-Fi | `Не удалось подключиться к Wi-Fi` |
| ошибка скачивания | `Ошибка загрузки prx_1` |
| нет памяти | `Нет памяти` |
| ошибка расшифровки | `Ошибка расшифровки` |
| не JSON | `Неверный формат JSON` |
| нет полей | `Отсутствуют поля JSON` |
| `info != "ok"` | значение `info` без изменений |
| нет доступа к панели (`ESP_ERR_HTTP_CONNECT`) | `Нет доступа к панели управления` |
| ошибка create | `Ошибка создания клиента` |
| ошибка сохранения конфига | `Ошибка сохранения` |
| нет конфига при delete | `Нет конфига панели.\nСоздайте клиента.` |
| ошибка delete | `Ошибка удаления клиента` |
| лимит истории 4 (проверяет UI) | `Превышен лимит созданных\nподключений. Удалите\nлишние в Истории` |
| не удалось создать задачу worker | `Ошибка запуска задачи` |
| не удалось построить QR | `Ошибка QR` |

### 4.6. QR-модуль `uni_qr.c/.h` и `qrcodegen`

#### 4.6.1. Где взять `qrcodegen.c/.h` (уже добавлено в проект)

Библиотека **уже добавлена** в `components/uni_proxy/`:
`qrcodegen.c`, `qrcodegen.h` (адаптированная копия Nayuki QR Code generator, MIT: убраны
LVGL-обёртки, `LV_ASSERT` определён через `assert`), `uni_qr.c` и `include/uni_qr.h`.
**Не копируй и не создавай их заново** — просто используй `#include "uni_qr.h"` в `app_proxy.cpp`
и `#include "uni_qr.h"`/`uni_qr_*` в `uni_proxy.cpp` (при необходимости).

Справочно, если понадобится восстановить или обновить библиотеку:

1. Скопируй `qrcodegen.c` и `qrcodegen.h` из Brookesia:
   `C:\dev\ESP32\ESP32S3_brookesia_SMART_TTCReferree\managed_components\lvgl__lvgl\src\libs\qrcode\`.
2. Либо скачай upstream: `https://raw.githubusercontent.com/nayuki/QR-Code-generator/master/c/qrcodegen.c`
   и `.../qrcodegen.h`.

Адаптация LVGL-копии (если берёшь её):

- `qrcodegen.h`: удалить `#include "../../../lvgl.h"`, строку `#ifdef LV_USE_QRCODE` и парный
  `#endif` в конце файла.
- `qrcodegen.c`: удалить `#include "../../misc/lv_assert.h"`, строку `#if LV_USE_QRCODE` и парный
  `#endif`; добавить `#include <assert.h>` и `#define LV_ASSERT(x) assert(x)` до первого использования.
  В LVGL-копии в конце файла есть `qrcodegen_version2size`/`qrcodegen_getMinFitVersion` — они не
  мешают, можно оставить (наш `uni_qr.c` их не вызывает).
- Если берёшь upstream Nayuki — править ничего не нужно (там нет LVGL-обёрток).

Используемое API (есть и в LVGL-копии, и в upstream Nayuki): `qrcodegen_encodeBinary`,
`qrcodegen_getSize`, `qrcodegen_getModule`, `qrcodegen_Ecc_MEDIUM`, `qrcodegen_Mask_AUTO`,
`qrcodegen_BUFFER_LEN_MAX`, `qrcodegen_VERSION_MAX`. Размер версии считается как `version*4+17`
(функцию `qrcodegen_version2size` не используем — в upstream её может не быть).

#### 4.6.2. `include/uni_qr.h`

```c
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Выделить рабочие буферы qrcodegen в PSRAM. false — нет памяти. */
bool uni_qr_init(void);
void uni_qr_deinit(void);

/* Отрисовать QR (ECC Medium) в буфер RGB565 size_px x size_px (формат 0 для UiBuilder::image).
 * Белый фон, чёрные модули, целочисленный масштаб, центрирование.
 * Возвращает false при ошибке кодирования/нехватке места. */
bool uni_qr_render_rgb565(const char *text, int size_px, uint16_t *dst, int stride_px);

/* Полноэкранный QR 410x502 (stride 410): чёрный фон, белый квадрат 396x396 в (7,53),
 * внутри него QR 363x363 в (23,69). dst — буфер 410*502 uint16_t в PSRAM. */
bool uni_qr_render_fullscreen(const char *text, uint16_t *dst);

#ifdef __cplusplus
}
#endif
```

#### 4.6.3. Референсная реализация `uni_qr.c` (уже добавлена в проект)

Файл `components/uni_proxy/uni_qr.c` создан по этому коду; при портировании используй его как
готовый. Ниже — для справки и проверки:

```c
#include "uni_qr.h"
#include "qrcodegen.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include <string.h>

static const char *TAG = "QrWidget";

static uint8_t *s_tmp;
static uint8_t *s_qr;

bool uni_qr_init(void)
{
    if (!s_tmp) {
        s_tmp = (uint8_t *)heap_caps_malloc(qrcodegen_BUFFER_LEN_MAX, MALLOC_CAP_SPIRAM);
    }
    if (!s_qr) {
        s_qr = (uint8_t *)heap_caps_malloc(qrcodegen_BUFFER_LEN_MAX, MALLOC_CAP_SPIRAM);
    }
    if (!s_tmp || !s_qr) {
        uni_qr_deinit();
        return false;
    }
    return true;
}

void uni_qr_deinit(void)
{
    if (s_tmp) {
        heap_caps_free(s_tmp);
        s_tmp = NULL;
    }
    if (s_qr) {
        heap_caps_free(s_qr);
        s_qr = NULL;
    }
}

/* Кодирует text; в s_qr остаётся финальная матрица. modules_out — размер в модулях. */
static bool qr_build(const char *text, int region_px, int *modules_out)
{
    if (!s_tmp || !s_qr || !text || !text[0] || region_px <= 0) {
        return false;
    }
    const size_t len = strlen(text);
    if (len > qrcodegen_BUFFER_LEN_MAX) {
        return false;
    }

    memcpy(s_tmp, text, len);
    if (!qrcodegen_encodeBinary(s_tmp, len, s_qr, qrcodegen_Ecc_MEDIUM,
                                1, qrcodegen_VERSION_MAX,
                                qrcodegen_Mask_AUTO, true)) {
        return false;
    }
    int modules = qrcodegen_getSize(s_qr);
    if (modules <= 0) {
        return false;
    }
    const int scale = region_px / modules;
    if (scale < 1) {
        return false;
    }

    /* Как LVGL: берём максимальную версию, пока целочисленный масштаб не меняется. */
    const int min_version = (modules - 17) / 4;
    for (int v = min_version + 1; v <= qrcodegen_VERSION_MAX; ++v) {
        if ((v * 4 + 17) * scale > region_px) {
            break;
        }
        memcpy(s_tmp, text, len);
        if (!qrcodegen_encodeBinary(s_tmp, len, s_qr, qrcodegen_Ecc_MEDIUM,
                                    v, v, qrcodegen_Mask_AUTO, true)) {
            break;
        }
        modules = qrcodegen_getSize(s_qr);
    }
    *modules_out = modules;
    return true;
}

static void fill_white(int size_px, uint16_t *dst, int stride_px, int ox, int oy)
{
    for (int y = 0; y < size_px; ++y) {
        uint16_t *row = dst + (size_t)(oy + y) * stride_px + ox;
        for (int x = 0; x < size_px; ++x) {
            row[x] = 0xFFFF;
        }
    }
}

static void draw_qr_at(uint16_t *dst, int stride_px, int ox, int oy,
                       int size_px, int modules)
{
    const int scale = size_px / modules;
    const int scaled = modules * scale;
    const int margin = (size_px - scaled) / 2;
    ESP_LOGI(TAG, "QR layout size=%d modules=%d scale=%d margin=%d",
             size_px, modules, scale, margin);
    for (int my = 0; my < modules; ++my) {
        for (int mx = 0; mx < modules; ++mx) {
            if (!qrcodegen_getModule(s_qr, mx, my)) {
                continue;
            }
            const int x0 = ox + margin + mx * scale;
            const int y0 = oy + margin + my * scale;
            for (int dy = 0; dy < scale; ++dy) {
                uint16_t *row = dst + (size_t)(y0 + dy) * stride_px + x0;
                for (int dx = 0; dx < scale; ++dx) {
                    row[dx] = 0x0000;
                }
            }
        }
    }
}

static bool render_region(const char *text, int size_px, uint16_t *dst,
                          int stride_px, int ox, int oy)
{
    int modules = 0;
    if (!qr_build(text, size_px, &modules)) {
        return false;
    }
    fill_white(size_px, dst, stride_px, ox, oy);
    draw_qr_at(dst, stride_px, ox, oy, size_px, modules);
    return true;
}

bool uni_qr_render_rgb565(const char *text, int size_px, uint16_t *dst, int stride_px)
{
    if (!dst || size_px <= 0 || stride_px < size_px) {
        return false;
    }
    return render_region(text, size_px, dst, stride_px, 0, 0);
}

bool uni_qr_render_fullscreen(const char *text, uint16_t *dst)
{
    const int W = 410;
    const int H = 502;
    const int FRAME = 7;
    const int SQ = W - 2 * FRAME;            /* 396 */
    const int SQ_X = FRAME;                  /* 7 */
    const int SQ_Y = (H - W) / 2 + FRAME;    /* 53 */
    const int QS = SQ - SQ / 12;             /* 363 */
    const int QX = SQ_X + (SQ - QS) / 2;     /* 23 */
    const int QY = SQ_Y + (SQ - QS) / 2;     /* 69 */

    if (!dst || !text || !text[0]) {
        return false;
    }
    for (int i = 0; i < W * H; ++i) {
        dst[i] = 0x0000;
    }
    for (int y = 0; y < SQ; ++y) {
        uint16_t *row = dst + (size_t)(SQ_Y + y) * W + SQ_X;
        for (int x = 0; x < SQ; ++x) {
            row[x] = 0xFFFF;
        }
    }
    return render_region(text, QS, dst, W, QX, QY);
}
```

Примечания:

- `ui.image()` формата 0 ожидает little-endian RGB565 (для `0xFFFF`/`0x0000` порядок байт
  не важен); stride — в **байтах**: `size_px * 2`, для полного экрана `410 * 2 = 820`.
- `qrcodegen_encodeBinary` изменяет буфер данных — поэтому перед каждым вызовом копируем `text`
  в `s_tmp`.
- Рабочие буферы `s_tmp`/`s_qr` — обязательно PSRAM (≈ 2×4 КБ), не на стеке UI-задачи (стек 6 КБ).
- Ошибка кодирования/памяти → `false`; вызывающий UI показывает экран ошибки `Ошибка QR`.

---

## 5. UI-приложение `components/uni_ui/apps/app_proxy.cpp`

Приложение пишется в **immediate-mode** стиле `uni_ui` (как `app_wifi.cpp` / `app_ttcounter.cpp`):
один файл, статическое состояние, в `layout()` строится список `unitem` через `UiBuilder`.
Не используй `uni_scene` (ограничения на длинные тексты/картинки).

### 5.1. Include

```cpp
#include "uni_app.h"
#include "uni_font.h"
#include "uni_ui.h"
#include "uni_settings.h"
#include "uni_proxy.h"
#include "uni_qr.h"
#include "brookesia_fonts.h"

#include "esp_heap_caps.h"
#include "esp_log.h"

#include <cstdio>
#include <cstring>
#include <ctime>
```

### 5.2. Константы экрана, цветов и ID

```cpp
static constexpr int W = 410;
static constexpr int H = 502;
static constexpr int LINE_H = 34;   /* шаг строки cyr24 (line_height 31 + 3) */

static constexpr uint16_t COL_BG       = UI_COLOR_BG;                /* чёрный */
static constexpr uint16_t COL_WHITE    = ui_color_be(255, 255, 255);
static constexpr uint16_t COL_BLACK    = ui_color_be(0, 0, 0);
static constexpr uint16_t COL_BLUE     = ui_color_be(30, 144, 255);  /* #1E90FF */
static constexpr uint16_t COL_GREEN    = ui_color_be(34, 139, 34);   /* #228B22 */
static constexpr uint16_t COL_HIST_BTN = ui_color_be(51, 51, 51);    /* #333333 */
static constexpr uint16_t COL_ROW      = ui_color_be(34, 34, 34);    /* #222222 */
static constexpr uint16_t COL_ROW_SEL  = ui_color_be(119, 34, 34);   /* #772222 */
static constexpr uint16_t COL_NAME     = ui_color_be(205, 133, 63);  /* #CD853F */
static constexpr uint16_t COL_DELETE   = ui_color_be(170, 34, 34);   /* #AA2222 */
static constexpr uint16_t COL_NO_BTN   = ui_color_be(68, 68, 68);    /* #444444 */
static constexpr uint16_t COL_GRAY     = ui_color_be(136, 136, 136); /* #888888 */
static constexpr uint16_t COL_EMPTY    = ui_color_be(170, 170, 170); /* #AAAAAA */
static constexpr uint16_t COL_ERROR    = ui_color_be(255, 68, 68);   /* #FF4444 */
static constexpr uint16_t COL_IOS_SEC  = ui_color_be(192, 192, 192); /* #C0C0C0 */
static constexpr uint16_t COL_WIN_SEC  = ui_color_be(0, 120, 215);   /* #0078D7 */

enum : uint16_t {
    ID_CREATE = 1, ID_SETUP = 2, ID_HISTORY = 3,
    ID_HIST_QR = 10, ID_HIST_DELETE = 11,
    ID_CONFIRM_YES = 20, ID_CONFIRM_NO = 21,
    ID_SETUP_ANDROID = 30, ID_SETUP_IOS = 31, ID_SETUP_WINDOWS = 32,
    ID_QR_TAP = 40,
    ID_HELP_ANDROID_HAPP = 50, ID_HELP_ANDROID_KARING = 51, ID_HELP_IOS_QR = 52,
    ID_HIST_ROW_BASE = 100, /* строки истории: 100..103 */
};
```

### 5.3. Состояние UI (только UI-задача)

```cpp
enum class Screen : uint8_t {
    NONE, MAIN, HISTORY, SETUP, ANDROID_HELP, IOS_HELP, WINDOWS_HELP, QR, ERROR
};
enum class QrOrigin : uint8_t {
    SUBSCRIPTION, ANDROID_HELP, IOS_HELP, HISTORY
};

static Screen s_screen = Screen::NONE;
static char s_status[96];
static char s_error[128];

static uni_proxy_history_t s_hist[UNI_PROXY_MAX_HISTORY];
static int s_hist_count;
static int s_hist_selected = -1;
static bool s_confirm_visible = false;
static char s_pending_delete_email[UNI_PROXY_EMAIL_LEN];

static char s_help_lines[32][128];
static int s_help_line_count;
static int s_help_scroll;
static int s_help_scroll_max;
static bool s_help_scroll_owner;
static int s_help_scroll_start_y;
static int s_help_scroll_start_val;

static QrOrigin s_qr_origin = QrOrigin::SUBSCRIPTION;
static char s_qr_link[UNI_PROXY_LINK_LEN];
static bool s_qr_dimmed = false;
static int s_brightness_before_qr = 70;

static uint16_t s_pressed_id = 0;
static int s_touch_x0, s_touch_y0;
static bool s_scroll_gesture = false;

/* PSRAM-буферы QR (выделяются в enter, освобождаются в exit) */
static uint16_t *s_qr_full;    /* 410*502 */
static uint16_t *s_qr_happ;    /* 95*95 */
static uint16_t *s_qr_karing;  /* 95*95 */
static uint16_t *s_qr_ios;     /* 100*100 */
static uni_proxy_urls_t s_urls;
```

Строгие правила:

- Все строки, передаваемые в `ui.font()`/`ui.image()`, живут в static-буферах или PSRAM всё время
  кадра (не локальные массивы!). Для коротких имён/дат используй static-массивы на кадр.
- После любого изменения состояния, влияющего на пиксели (смена экрана, статус, выделение,
  overlay, скролл, нажатая кнопка), вызывай:
  ```cpp
  uni_app_request_redraw();
  uni_app_request_damage(0, 0, W - 1, H - 1);
  ```
  Полный damage допустим: экраны статичны, 60 Гц не требуется. На QR-экране после отрисовки
  ничего не вызывать, пока нет изменений.
- `layout()` может вызываться с `ctx->snapshot == true` — в этом режиме **не** трогай состояние,
  не опрашивай события, не меняй яркость; только рисуй текущее состояние.

### 5.4. Вход/выход приложения

`ui_proxy_app_enter(ctx)`:

1. `s_screen = Screen::MAIN; s_status[0]=0; s_error[0]=0; s_confirm_visible=false;
   s_hist_selected=-1; s_hist_count=0; s_pressed_id=0; s_scroll_gesture=false;`
2. `uni_proxy_init();`
3. `uni_proxy_get_urls(&s_urls);`
4. Очистить события кнопок: `(void)uni_ui_boot_event(); (void)uni_ui_pwr_event();`
5. Выделить PSRAM (`heap_caps_malloc(size, MALLOC_CAP_SPIRAM)`):
   `s_qr_full = W*H*2` (411 640 Б); `s_qr_happ = 95*95*2`; `s_qr_karing = 95*95*2`;
   `s_qr_ios = 100*100*2`. Если любой `NULL` или `!uni_qr_init()` → освободить всё,
   `showErrorScreen("Нет памяти")`.
6. `uni_ui_note_activity(); uni_app_request_redraw(); uni_app_request_damage(0,0,W-1,H-1);`

`ui_proxy_app_exit(ctx)`:

1. Если `s_qr_dimmed` → `uni_settings_set_brightness_percent(s_brightness_before_qr); s_qr_dimmed=false;`
2. `s_pressed_id=0; s_scroll_gesture=false; s_help_scroll_owner=false;`
3. Освободить все 4 PSRAM-буфера (обнулить), вызвать `uni_qr_deinit()`.
4. `uni_proxy_deinit();`
5. `s_screen = Screen::NONE;`

### 5.5. Регистрация в `ui_apps.cpp` и иконка

`components/uni_ui/apps/ui_apps.cpp`:

- Добавь объявления:

  ```cpp
  void ui_proxy_app_enter(ui_app_ctx_t *ctx);
  void ui_proxy_app_exit(ui_app_ctx_t *ctx);
  void ui_proxy_app_layout(ui_app_ctx_t *ctx);
  bool ui_proxy_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id,
                          int x, int y, int dx, int dy);
  bool ui_proxy_app_back(ui_app_ctx_t *ctx);
  bool ui_proxy_app_back_priority(ui_app_ctx_t *ctx);
  uint32_t ui_proxy_app_idle_timeout(ui_app_ctx_t *ctx);
  bool ui_proxy_app_idle(ui_app_ctx_t *ctx);
  ```

- Замени запись:

  ```cpp
  {"selector", "PRX", "SELECTOR", UI_COLOR_PURPLE, UI_APP_FLAG_CACHE,
   nullptr, nullptr, ui_generic_app_layout, nullptr, nullptr, nullptr, nullptr},
  ```

  на:

  ```cpp
  {"proxy", "PRX", "PROXY", UI_COLOR_PURPLE, 0,
   ui_proxy_app_enter, ui_proxy_app_exit, ui_proxy_app_layout,
   nullptr, nullptr, nullptr, ui_proxy_app_touch,
   ui_proxy_app_back, ui_proxy_app_back_priority, nullptr,
   ui_proxy_app_idle_timeout, ui_proxy_app_idle},
  ```

  Позицию в массиве сохрани (4-я плитка). `UI_APP_FLAG_CACHE` убрать: кэш строится на старте до
  входа в приложение и Proxy не нужен.

  > **Фактически в 1.2.6+:** id остался **`selector`**, изменены только
  > надписи плитки на **PROXY / VPN** и добавлены обработчики приложения;
  > иконка `proxy_icon_bin_start` осталась. При переименовании id в `proxy`
  > не забыть ветку иконки в `uni_ui.cpp`; для совместимости с уже
  > установленной прошивкой лучше оставить `selector` (см. раздел 0.1).

`components/uni_ui/uni_ui.cpp` (функция `ui_launcher_layout`): замени
`strcmp(UI_APPS[i].id, "selector") == 0` на `strcmp(UI_APPS[i].id, "proxy") == 0`; отрисовка
`proxy_icon_bin_start` остаётся.

`components/uni_ui/CMakeLists.txt`: в `PRIV_REQUIRES` добавь `uni_proxy`.

### 5.6. Idle и back

```cpp
uint32_t ui_proxy_app_idle_timeout(ui_app_ctx_t *ctx)
{
    (void)ctx;
    switch (s_screen) {
    case Screen::MAIN:
    case Screen::HISTORY:
        return (uni_proxy_is_busy() || s_confirm_visible) ? 0 : 25000;
    case Screen::SETUP:
    case Screen::ANDROID_HELP:
    case Screen::IOS_HELP:
    case Screen::WINDOWS_HELP:
        return 45000;
    case Screen::QR:
        return 45000;   /* даже если операция ещё числится busy */
    case Screen::ERROR:
        return uni_proxy_is_busy() ? 0 : 45000;
    default:
        return 0;
    }
}
```

`ui_proxy_app_idle(ctx)` вызывается по истечении таймаута; `true` — остаться в приложении
(таймер сбросится), `false` — движок закроет приложение в лаунчер.

```cpp
bool ui_proxy_app_idle(ui_app_ctx_t *ctx)
{
    (void)ctx;
    if (s_confirm_visible) return true;
    if (uni_proxy_is_busy() && s_screen != Screen::QR) return true;
    switch (s_screen) {
    case Screen::MAIN:
        return false;                    /* выход в лаунчер (25 с) */
    case Screen::HISTORY:
    case Screen::SETUP:
    case Screen::ANDROID_HELP:
    case Screen::IOS_HELP:
    case Screen::WINDOWS_HELP:
    case Screen::ERROR:
        showMainScreen("");              /* возврат на главный */
        return true;
    case Screen::QR:
        leaveQrScreen();                 /* tap-эквивалент для 45 с */
        return true;
    default:
        return false;
    }
}
```

Back (`on_back` вызывается движком при системном свайпе вправо; `back_priority` разрешает
движку начать свайп, даже если палец начал движение на кнопке):

```cpp
bool ui_proxy_app_back_priority(ui_app_ctx_t *ctx)
{
    (void)ctx;
    return !uni_proxy_is_busy();
}

bool ui_proxy_app_back(ui_app_ctx_t *ctx)
{
    (void)ctx;
    if (uni_proxy_is_busy()) return true;
    if (s_confirm_visible) {
        s_confirm_visible = false;
        s_pending_delete_email[0] = '\0';
        request_repaint();
        return true;
    }
    if (s_screen == Screen::MAIN) return false;     /* выйти в лаунчер */
    if (s_screen == Screen::QR) {
        leaveQrScreen();
        return true;
    }
    if (s_screen == Screen::ERROR || s_screen == Screen::HISTORY ||
        s_screen == Screen::SETUP || s_screen == Screen::ANDROID_HELP ||
        s_screen == Screen::IOS_HELP || s_screen == Screen::WINDOWS_HELP) {
        showMainScreen("");
        return true;
    }
    return false;
}
```

`request_repaint()` — локальный helper:
`uni_app_request_redraw(); uni_app_request_damage(0, 0, W - 1, H - 1);`

Опрос BOOT: в `layout()` при `!ctx->snapshot`:

```cpp
uint8_t boot = uni_ui_boot_event();
(void)uni_ui_pwr_event();
if ((boot & UNI_BOOT_CLICK) && !uni_proxy_is_busy()) {
    if (s_confirm_visible) { s_confirm_visible = false; request_repaint(); }
    else if (s_screen == Screen::QR) leaveQrScreen();
    else if (s_screen != Screen::MAIN) showMainScreen("");
}
```

На `MAIN` BOOT игнорируется (выход — свайп/back/idle).

**Анимация свайпа назад (1.5.6+):** плитка имеет `UI_APP_FLAG_BACK_ANIM`,
`ui_proxy_app_back_underlay()` возвращает PSRAM-снимок предыдущего экрана
(стек до 3 уровней: Main → SetupOS → SetupApp / History → QR; для Main —
лаунчер). Снимки делаются `uni_ui_copy_current_frame()` при переходах и
освобождаются в `exit()`. Свайп: History/SetupOS/Error → Main; SetupApp →
SetupOS; QR → Main / SetupApp / History; Main → выход в лаунчер.

### 5.7. События и действия

`layout()` при `!ctx->snapshot` в начале вызывает `process_proxy_events()`:

```cpp
static void process_proxy_events(void)
{
    uni_proxy_event_t ev;
    char text[UNI_PROXY_EVENT_TEXT_LEN];
    bool changed = false;
    while (uni_proxy_poll_event(&ev, text, sizeof(text))) {
        switch (ev) {
        case UNI_PROXY_EVT_STATUS:
            strlcpy(s_status, text, sizeof(s_status));
            changed = true;
            break;
        case UNI_PROXY_EVT_QR:
            s_status[0] = '\0';
            uni_proxy_get_urls(&s_urls);   /* свежие app-URL для help */
            showQrScreen(text, QrOrigin::SUBSCRIPTION);
            changed = true;
            break;
        case UNI_PROXY_EVT_ERROR:
            showErrorScreen(text);
            changed = true;
            break;
        case UNI_PROXY_EVT_DELETE_OK:
            strlcpy(s_status, text[0] ? text : "Клиент удалён", sizeof(s_status));
            showMainScreen(s_status);
            changed = true;
            break;
        default:
            break;
        }
    }
    if (changed) {
        uni_ui_note_activity();
        request_repaint();
    }
}
```

#### 5.7.1. Действия пользователя (тапы)

Все действия — только при `!uni_proxy_is_busy()` (кроме QR-экрана, где tap — закрытие QR, и
error-экрана, где tap — возврат на main). Вызывается из `on_touch` при отпускании:

- `ID_CREATE`:
  1. Если `uni_proxy_history_count() >= 4` →
     `showErrorScreen("Превышен лимит созданных\nподключений. Удалите\nлишние в Истории")`; выйти.
  2. `strlcpy(s_status, "Создание...", sizeof(s_status));`
  3. `esp_err_t err = uni_proxy_start_create();`
  4. Если `err != ESP_OK` → `showErrorScreen("Ошибка запуска задачи")`.
  5. `uni_ui_note_activity(); request_repaint();`
- `ID_SETUP` → `showSetupScreen()`
- `ID_HISTORY` → `showHistoryScreen()` (загружает историю из NVS, сбрасывает выделение)
- `ID_HIST_ROW_BASE + i` (`i < s_hist_count`): если выбранный == i → снять выделение; иначе
  выбрать i; `request_repaint()`.
- `ID_HIST_QR` (только если `s_hist_selected >= 0`):
  `showQrScreen(s_hist[s_hist_selected].link, QrOrigin::HISTORY)`.
- `ID_HIST_DELETE` (только если `s_hist_selected >= 0`):
  скопировать `s_hist[s_hist_selected].email` в `s_pending_delete_email`;
  `s_confirm_visible = true; request_repaint();`
- `ID_CONFIRM_NO`: `s_confirm_visible = false; s_pending_delete_email[0] = '\0'; request_repaint();`
- `ID_CONFIRM_YES`:
  1. `s_confirm_visible = false;`
  2. `strlcpy(s_status, "Идёт удаление...", sizeof(s_status));`
  3. `showMainScreen(s_status);`
  4. `esp_err_t err = uni_proxy_start_delete(s_pending_delete_email);`
  5. `s_pending_delete_email[0] = '\0';`
  6. Если `err != ESP_OK` → `showErrorScreen("Ошибка запуска задачи")`.
  7. `uni_ui_note_activity(); request_repaint();`
- `ID_SETUP_ANDROID` → `showAndroidHelp()`
- `ID_SETUP_IOS` → `showIosHelp()`
- `ID_SETUP_WINDOWS` → `showWindowsHelp()`
- `ID_HELP_ANDROID_HAPP` → `showQrScreen(happ_link(), QrOrigin::ANDROID_HELP)`
- `ID_HELP_ANDROID_KARING` → `showQrScreen(karing_link(), QrOrigin::ANDROID_HELP)`
- `ID_HELP_IOS_QR` → `showQrScreen(ios_link(), QrOrigin::IOS_HELP)`
- `ID_QR_TAP` (или любой тап на экране QR) → `leaveQrScreen()`
- любой тап на экране ERROR → `showMainScreen("")`

Ссылки по умолчанию:

- `happ_link()` = `s_urls.app_android_happ_url[0] ? s_urls.app_android_happ_url :
  "https://github.com/Happ-proxy/happ-android/releases/latest"`.
- `karing_link()` = `s_urls.app_android_karing_url[0] ? s_urls.app_android_karing_url :
  "https://github.com/KaringX/karing/releases/latest"`.
- `ios_link()` = `s_urls.app_iphone_url[0] ? s_urls.app_iphone_url :
  "https://apps.apple.com/us/app/karing/id6472431552"`.

#### 5.7.2. Переходы экранов

- `showMainScreen(msg)`:
  `s_screen = MAIN; s_confirm_visible=false; s_pressed_id=0; s_scroll_gesture=false;`
  `if (msg) strlcpy(s_status, msg, sizeof(s_status));`
  `uni_ui_note_activity(); request_repaint();`
- `showHistoryScreen()`:
  `s_screen = HISTORY; s_hist_selected=-1; s_confirm_visible=false; s_pressed_id=0;`
  `s_hist_count = uni_proxy_get_history(s_hist, UNI_PROXY_MAX_HISTORY);`
  `uni_ui_note_activity(); request_repaint();`
- `showSetupScreen()`:
  `s_screen = SETUP; s_pressed_id=0; uni_ui_note_activity(); request_repaint();`
- `showAndroidHelp()/showIosHelp()/showWindowsHelp()`:
  - `s_screen = ...; s_help_scroll=0; s_help_scroll_owner=false; s_pressed_id=0;`
  - подготовить перенос строк (`prepare_help_text(raw)`), для Android/iOS отрисовать маленькие
    QR в PSRAM (`s_qr_happ`, `s_qr_karing`, `s_qr_ios`) через `uni_qr_render_rgb565`; если
    рендер не удался → `showErrorScreen("Ошибка QR")` и выход.
  - `uni_ui_note_activity(); request_repaint();`
- `showQrScreen(link, origin)`:
  - если `link` пустой → `showErrorScreen("Ошибка QR")`, выход.
  - `s_brightness_before_qr = uni_settings_brightness_percent();`
  - `uni_settings_set_brightness_percent(40); s_qr_dimmed = true;`
  - скопировать `link` в `s_qr_link`, `s_qr_origin = origin`;
  - `s_screen = QR; s_pressed_id=0; s_confirm_visible=false;`
  - `if (!uni_qr_render_fullscreen(s_qr_link, s_qr_full))` → восстановить яркость,
    `s_qr_dimmed=false`, `showErrorScreen("Ошибка QR")`, выход.
  - `uni_ui_note_activity(); request_repaint();`
- `leaveQrScreen()`:
  - восстановить яркость (`if (s_qr_dimmed) { uni_settings_set_brightness_percent(s_brightness_before_qr); s_qr_dimmed=false; }`)
  - `switch (s_qr_origin)`:
    - `SUBSCRIPTION`: `strlcpy(s_status, "Клиент создан", ...); showMainScreen(s_status);`
    - `ANDROID_HELP`: `showAndroidHelp();`
    - `IOS_HELP`: `showIosHelp();`
    - `HISTORY`: `showHistoryScreen();`
  - `uni_ui_note_activity(); request_repaint();`
- `showErrorScreen(msg)`:
  - если `s_qr_dimmed` → восстановить яркость, `s_qr_dimmed=false`;
  - `s_screen = ERROR; s_confirm_visible=false; s_pressed_id=0;`
  - `strlcpy(s_error, msg ? msg : "", sizeof(s_error));`
  - `uni_ui_note_activity(); request_repaint();`

### 5.8. Touch-обработка

`on_touch(ctx, phase, id, x, y, dx, dy)`:

- `DOWN`:
  - `s_touch_x0=x; s_touch_y0=y; s_scroll_gesture=false;`
  - если `uni_proxy_is_busy() && s_screen != QR && s_screen != ERROR` → `return true;`
  - `s_pressed_id = id;` (для кнопок; если id не кнопочный — 0)
  - если help-экран и `(x,y)` внутри области прокрутки body (5.9.4), но НЕ внутри hit-зоны
    маленького QR (`ID_HELP_ANDROID_HAPP/KARING/IOS_QR`):
    `s_help_scroll_owner=true; s_help_scroll_start_y=y; s_help_scroll_start_val=s_help_scroll;`
  - `return true;` (всегда захватываем жест)
- `MOVE`:
  - если `|dx| > 30 || |dy| > 30` → `s_scroll_gesture=true; s_pressed_id=0;`
    (свайп-назад движок обработает сам через `back_priority`, придёт `CANCEL`)
  - если `s_help_scroll_owner`: `delta = s_help_scroll_start_y - y`;
    `nv = clamp(s_help_scroll_start_val + delta, 0, s_help_scroll_max)`;
    если изменилось — присвоить, `request_repaint()`; `return true;`
  - `return true;`
- `UP`:
  - `s_help_scroll_owner = false;`
  - если `s_scroll_gesture` → сбросить, `return true;`
  - если `|x - s_touch_x0| < 30 && |y - s_touch_y0| < 30` (tap):
    - если `s_screen == QR` → `leaveQrScreen();`
    - иначе `handle_tap_action(s_pressed_id ? s_pressed_id : id);`
  - `s_pressed_id = 0; return true;`
- `CANCEL`: `s_pressed_id=0; s_help_scroll_owner=false; s_scroll_gesture=false; request_repaint(); return true;`

Примечания:

- `id` из движка вычисляется в момент DOWN по последнему нарисованному кадру (`ui_hit_test`).
  Hit-зоны (`ui.hit()`/`ui.panel()`) добавляй после отрисовки соответствующих элементов.
- Нативный правый свайп движок обрабатывает сам (`dx > 40`), когда `back_priority()` == true
  (`!busy`), затем вызывает `on_back()`. Наш `on_touch` при этом получит `CANCEL` — тап не сработает.
- При видимом оверлее подтверждения `handle_tap_action` обрабатывает только
  `ID_CONFIRM_YES`/`ID_CONFIRM_NO`, остальные id игнорируются.
- При `busy` кнопки не реагируют; на экране ERROR/QR `busy` не блокирует tap (error возвращает
  на main; QR закрывается).

### 5.9. Отрисовка экранов

Общий стиль: `ui.screen(COL_BG)` первым item-ом; шрифты только `uni_font_cyr24` и
`uni_font_cyr36`; кнопки — скруглённые `rrect` радиусом 8; hit-зоны — `ui.hit(id, x, y, w, h)`
(или `ui.panel(id,...)` вместо `rrect` для кнопок/строк). Текст центрируй через
`ui.font_width(font, text)`: `x + (w - tw)/2`, `y + (h - font->line_height)/2`.

Вспомогательные функции:

```cpp
static void draw_text_centered(UiBuilder &ui, const uni_font_t *font, int box_x,
                               int box_y, int box_w, int box_h, uint16_t color,
                               const char *text);
```

рисует одну строку по центру бокса; и

```cpp
static int wrap_text_to_lines(const char *text, int max_w, char lines[][128],
                              int max_lines);
static void draw_text_block(UiBuilder &ui, const uni_font_t *font, int box_x,
                            int box_y, int box_w, int box_h, uint16_t color,
                            const char *text);
```

`wrap_text_to_lines`: учитывает `\n` (принудительный перенос), жадно переносит по пробелам
(ширина через `ui.font_width`), не разрывает UTF-8, максимум 32 строки × 127 байт.
`draw_text_block`: центрирует блок строк по горизонтали и вертикали в боксе с шагом
`LINE_H=34` (высота cyr24 = 31). Используй для статуса, ошибок, подтверждения. Передавай
туда текст из static-буфера (не локальный).

#### 5.9.1. Главный экран (`Screen::MAIN`)

| Элемент | Координаты (x,y,w,h) | Цвет/шрифт/текст |
|---|---|---|
| Заголовок | (0, 20, 410, 31) | `cyr24`, белый, по центру: `Proxy` |
| Кнопка Создать | (75, 76, 260, 80), r=8 | фон `COL_BLUE`, `cyr36`, белый, `Создать VPN`; hit `ID_CREATE` |
| Кнопка Настройка | (75, 176, 260, 70), r=8 | фон `COL_GREEN`, `cyr24`, белый, `Настройка`; hit `ID_SETUP` |
| Кнопка История | (75, 261, 260, 70), r=8 | фон `COL_HIST_BTN`, `cyr24`, белый, `История`; hit `ID_HISTORY` |
| Статус | (10, 347, 390, 80) | `cyr24`, белый, по центру, wrap/`\n`: `s_status` |

Если `uni_proxy_is_busy()`: кнопки рисуются приглушённо (`rrect_alpha(..., bg, 96)`, текст
`COL_GRAY`), hit-зоны можно не добавлять; действия игнорируются.
Порядок: screen → title → buttons → status → hit-зоны.

#### 5.9.2. История (`Screen::HISTORY`)

> **Фактически в 1.2.12+:** кнопки — синяя **`ПОКАЗАТЬ QR`** (берёт ссылку
> из NVS, панель не опрашивает, возврат в историю) и **`УДАЛИТЬ`**.
> Координаты текста строки/диалога — **локальные относительно родителя**
> (экранные координаты давали сдвиг текста под выделенную строку, см. 0.3).

- Заголовок `История`, `cyr24`, белый, по центру, y=20.
- Если `s_hist_count == 0`: `Нет записей`, `cyr24`, `COL_EMPTY`, по центру экрана
  (x=0,y≈235,w=410,h=31); нижние кнопки **не рисовать**.
- Иначе для `i = 0..s_hist_count-1`:
  - строка: `x=15, y=70+i*74, w=376, h=64`, r=6; фон `i==s_hist_selected ? COL_ROW_SEL : COL_ROW`;
    hit `ID_HIST_ROW_BASE+i`.
  - имя: `cyr24`, `COL_NAME`, `x=row_x+10`, `y=row_y+4`:
    ```cpp
    const char *email = s_hist[i].email;
    const char *dash = strrchr(email, '-');
    if (dash && dash[1]) snprintf(name_buf[i], 32, "sw8_%s", dash + 1);
    else snprintf(name_buf[i], 32, "%s", email);
    ```
  - дата: `cyr24`, `COL_BLUE`, справа (`x = row_x + row_w - 10 - ui.font_width(&uni_font_cyr24, date)`),
    `y=row_y+4`:
    ```cpp
    char date[16] = {0};
    time_t ts = (time_t)s_hist[i].timestamp;
    struct tm tmv;
    if (localtime_r(&ts, &tmv)) strftime(date, sizeof(date), "%d.%m.%y", &tmv);
    else snprintf(date, sizeof(date), "%u", (unsigned)s_hist[i].timestamp);
    ```
  - буферы `name_buf[4][32]` и `date_buf[4][16]` — static на файл, заполнять каждый кадр до
    вызова `ui.font`.
- Нижние кнопки (только если есть записи):
  - `QR Code`: x=25, y=402, w=140, h=60, r=8; фон `COL_BLUE`; `cyr24` белый; hit `ID_HIST_QR`;
    активна при `s_hist_selected >= 0`.
  - `Удалить`: x=245, y=402, w=140, h=60, r=8; фон `COL_DELETE`; `cyr24` белый; hit `ID_HIST_DELETE`;
    активна при `s_hist_selected >= 0`.
  - Неактивная кнопка: `rrect_alpha(..., 96)`, текст `COL_GRAY`, действие игнорируется.
- Оверлей подтверждения (`s_confirm_visible == true`) рисуется поверх истории:
  - затемнение: `ui.rrect_alpha(0, 0, W, H, 0, COL_BG, 204)`;
  - бокс: x=20, y=161, w=370, h=180, r=10, фон `COL_ROW` (`#222222`);
  - текст `Удалить клиента\nс сервера?`: `cyr24`, белый, по центру в области
    (30, 181, 350, 90) (`draw_text_block`);
  - кнопка `Да`: x=40, y=271, w=110, h=55, r=8, фон `COL_DELETE`, `cyr24` белый; hit `ID_CONFIRM_YES`;
  - кнопка `Нет`: x=260, y=271, w=110, h=55, r=8, фон `COL_NO_BTN`, `cyr24` белый; hit `ID_CONFIRM_NO`.

#### 5.9.3. Настройка (`Screen::SETUP`)

> **Фактически в 1.2.13+:** вместо help-экранов 5.9.4 используется поток
> «выбор ОС (WINDOWS/IPHONE/ANDROID с цветными иконками) → выбор приложения
> (HAPP/KARING) → QR ссылки на скачивание с подписью вида `HAPP / ANDROID`»;
> ссылки — см. раздел 0.2. Старое описание ниже оставлено как история.

- Заголовок `Настройка клиента`, `cyr24`, белый, по центру, y=20.
- Секции (полная ширина 410, высота 140):
  - Android: `rect(0, 70, 410, 140)`, фон `COL_BLUE`; кнопка `(85, 105, 240, 70)`, r=8, фон
    белый; текст `Android`, `cyr24`, чёрный, по центру; hit `ID_SETUP_ANDROID`.
  - iPhone/iMac: `rect(0, 210, 410, 140)`, фон `COL_IOS_SEC`; кнопка `(85, 245, 240, 70)`, фон
    белый; текст `iPhone/iMac`, `cyr24`, чёрный; hit `ID_SETUP_IOS`.
  - Windows: `rect(0, 350, 410, 140)`, фон `COL_WIN_SEC`; кнопка `(85, 385, 240, 70)`, фон
    белый; текст `Windows`, `cyr24`, чёрный; hit `ID_SETUP_WINDOWS`.

#### 5.9.4. Help-экраны: общий каркас

- Заголовок `cyr24`, белый, по центру в (0, 20, 410, 31).
- `body_x=10`, `body_y=70`, `body_w=390`.
- `body_h`: `280` для `ANDROID_HELP`/`IOS_HELP` (до y=350), `360` для `WINDOWS_HELP` (до y=430).
- Текст: `uni_font_cyr24`, белый, левый, шаг `LINE_H=34`, ширина переноса 390. Хранится в
  `s_help_lines[32][128]`, `s_help_line_count`, `s_help_scroll`, `s_help_scroll_max =
  max(0, s_help_line_count*LINE_H - body_h)`.
- Отрисовка с клипом:

  ```cpp
  ui.push_clip(body_x, body_y, body_x + body_w - 1, body_y + body_h - 1);
  for (int i = 0; i < s_help_line_count; ++i) {
      int y = body_y + i * LINE_H - s_help_scroll;
      if (y + LINE_H <= body_y || y >= body_y + body_h) continue;
      ui.font(&uni_font_cyr24, body_x, y, COL_WHITE, s_help_lines[i]);
  }
  ui.pop_clip();
  ```

- `prepare_help_text(raw)`: разбить по `\n`, каждую часть жадно переносить по словам на ширину
  390; пустые строки сохранять; максимум 32 строки, длина ≤ 127 байт; при слишком длинном слове
  резать по байтам, не разрывая UTF-8 (ведущий байт 0xC0..0xFF + продолжения 0x80..0xBF).
- Прокрутка: `DOWN` в области body (x 10..399, y `body_y..body_y+body_h-1`) и НЕ на маленьком
  QR → `s_help_scroll_owner=true`; в `MOVE` менять `s_help_scroll` (см. 5.8); clamp
  0..`s_help_scroll_max`.

##### 5.9.4.1. Android help

- Заголовок `Android`.
- Точный текст (переводы строк сохранить, пробелы как в Brookesia):

  ```text
  1.Откройте Google Play.
  2.Найдите Happ-Proxy Utitlity
   или Karing-Proxy Utitlity. 
  Воспользуйтесь QRcode 
   ниже для скачивания с gitHub
  3. Установите и откройте.
  4. Нажмите + -> QR-code.
  5.В часах нажмите <Создать VPN>
  6.Из телефона сканируйте QR на экране часов.
  ```

- Маленькие QR 95×95 (`uni_qr_render_rgb565(link, 95, buf, 95)`):
  - Happ: `ui.image(35, 332, 95, 95, (uint8_t*)s_qr_happ, 95*2, 0)`;
    hit `ID_HELP_ANDROID_HAPP` на (35, 332, 95, 95).
  - Karing: `ui.image(280, 332, 95, 95, (uint8_t*)s_qr_karing, 95*2, 0)`;
    hit `ID_HELP_ANDROID_KARING` на (280, 332, 95, 95).
  - Подписи `Happ` и `Karing`: `cyr24`, `COL_GRAY`, по центру под QR: боксы
    `(35, 441, 95, 31)` и `(280, 441, 95, 31)` (`draw_text_centered`).
- Ссылки: `happ_link()`, `karing_link()` (5.7.1).

##### 5.9.4.2. iOS help

- Заголовок `iPhone / iMac`.
- Точный текст:

  ```text
  1. Откройте App Store.
  2. Найдите Karing-Proxy Utitlity.
  или воспользуйтесь QRcode ниже
  3. Установите и откройте.
  4. Нажмите + -> Импорт.
  5.В часах нажмите <Создать VPN>
  6. Из телефона сканируйте QR на смарт часах.
  ```

- Маленький QR 100×100 (`uni_qr_render_rgb565(ios_link(), 100, s_qr_ios, 100)`):
  `ui.image(155, 322, 100, 100, (uint8_t*)s_qr_ios, 100*2, 0)`;
  hit `ID_HELP_IOS_QR` на (145, 312, 120, 120).
- Подсказка `Нажмите и скачайте приложение`: `cyr24`, `COL_GRAY`, по центру, бокс
  `(0, 441, 410, 31)` (`draw_text_centered`).

##### 5.9.4.3. Windows help

- Заголовок `Windows`.
- Точный текст:

  ```text
  1. Скачайте Throne с GitHub:
  1.1 Ссылку на скачивание возьмите из QR ниже.
  1.2 Скопируйте ссылку из QR.
  1.3 Установите Throne.
  2. Запуститите Throne и нажмите Программы
   -> Сканировать QRcode.
  3. В Смарт Часах нажмите <Создать VPN>.
  4. Из телефона камерой сканируйте QR на смарт часах 
   4.1. Сохраните  сканированную ссылку 
  и отправьте её на компъютер любым способом .
  5. В Throne нажмите <Програма> и 
       добавить профиль из буфера обмена.
  6. Запуск VPN -> нажатие start 
        и галочка <Системный прокси>
  ```

- QR нет. Подсказка `BOOT -> назад`: `cyr24`, `COL_GRAY`, по центру, бокс `(0, 457, 410, 31)`.

#### 5.9.5. Полноэкранный QR (`Screen::QR`)

- `layout()`: `ui.screen(COL_BG);` затем
  `ui.image(0, 0, W, H, (const uint8_t *)s_qr_full, W * 2, 0);`
  затем `ui.hit(ID_QR_TAP, 0, 0, W, H);`.
- Никакого текста/кнопок/статуса поверх QR нет.
- Яркость уже снижена до 40% в `showQrScreen`; восстановление — в `leaveQrScreen()`/`exit`.
- Любой тап (UP, движение < 30 px) или 45 с idle → `leaveQrScreen()`.

#### 5.9.6. Экран ошибки (`Screen::ERROR`)

- `ui.screen(COL_BG);`
- Текст `s_error`: `cyr24`, `COL_ERROR` (`#FF4444`), по центру, wrap/`\n`, бокс
  `(10, 352, 390, 120)` (вертикальное и горизонтальное центрирование блока строк, шаг `LINE_H`).
- Любой тап / свайп-назад / BOOT short / 45 с idle → `showMainScreen("")`.
- Кнопок нет.

### 5.10. Главный `layout()`

```cpp
void ui_proxy_app_layout(ui_app_ctx_t *ctx)
{
    if (!ctx->snapshot) {
        process_proxy_events();
        handle_boot_click();
    }

    UiBuilder &ui = *ctx->ui;
    ui.begin();
    ui.screen(COL_BG);

    switch (s_screen) {
    case Screen::MAIN:         draw_main(ui); break;
    case Screen::HISTORY:      draw_history(ui); break;
    case Screen::SETUP:        draw_setup(ui); break;
    case Screen::ANDROID_HELP: draw_help_android(ui); break;
    case Screen::IOS_HELP:     draw_help_ios(ui); break;
    case Screen::WINDOWS_HELP: draw_help_windows(ui); break;
    case Screen::QR:           draw_qr(ui); break;
    case Screen::ERROR:        draw_error(ui); break;
    default:                   draw_main(ui); break;
    }
}
```

`UI_APP_FLAG_SCENE_ONLY` не ставим: движок делает item-diff, а мы дублируем изменения полным
damage. `layout()` вызывается каждые 250 мс в простое — не делай в нём тяжёлых операций
(QR рендерится только в переходах, не в `draw_*`).

---

## 6. Точные тексты (сводка)

> **Фактические тексты 1.2.13+:** главный экран — `СОЗДАТЬ VPN`,
> `НАСТРОЙКИ`, `ИСТОРИЯ`; история — `ПОКАЗАТЬ QR`, `УДАЛИТЬ`; настройки —
> `WINDOWS`, `IPHONE`, `ANDROID`, `HAPP`, `KARING`, подпись QR
> `HAPP / ANDROID` (и аналогичные); ошибки — с этапом и `ESP_ERR_* (<код>)`.
> Полный список — раздел 0.2.

- Главный экран: `Proxy`; кнопки `Создать VPN`, `Настройка`, `История`.
- История: `История`, `Нет записей`, `QR Code`, `Удалить`, `Удалить клиента\nс сервера?`,
  `Да`, `Нет`.
- Настройка: `Настройка клиента`, `Android`, `iPhone/iMac`, `Windows`.
- Help: тексты 5.9.4.1–5.9.4.3; подписи `Happ`, `Karing`; `Нажмите и скачайте приложение`;
  `BOOT -> назад`.
- Статусы: `Создание...`, `Подключение к Wi-Fi...`, `Конфиг получен. Создаю клиента...`,
  `Создан клиент`, `Идёт удаление...`, `Клиент создан`, `Клиент удалён`.
- Ошибки: таблица 4.5.3.

---

## 7. Логи и отладка

Ожидаемые логи (в базовой спеке — теги `ProxyApp`, `Proxy3xUI`,
`QrWidget`; **фактически в 1.2.6+ — `UNI_PRX`** плюс `UNI_UI`,
`esp-tls-mbedtls`, `HTTP_CLIENT`):

```text
ProxyApp: Config URL: https://otattcounter.ru/prx_1.bin
ProxyApp: Wi-Fi connected
Proxy3xUI: Client created
Proxy3xUI: Get client response: {"success":true,"obj":{"client":{"subId":"..."}}}
Proxy3xUI: Parsed subId=...
Proxy3xUI: Subscription link fetched, len=... link=...
QrWidget: QR layout size=363 modules=... scale=... margin=...
```

Реальные строки из отладки 1.2.6–1.2.11:

```text
I (...) UNI_PRX: POST https://<panel>/panel/api/clients/add -> ESP_ERR_HTTP_CONNECT, status=0, len=0
W (...) UNI_PRX: create failed: Нет доступа к панели (add)
ESP_ERR_HTTP_CONNECT (28674)
E (...) esp-tls-mbedtls: mbedtls_ssl_handshake returned -0x7280
I (...) esp-tls-mbedtls: Certificate verified.
E (...) esp-tls: Failed to open new connection
E (...) transport_base: Failed to open a new connection
E (...) HTTP_CLIENT: Connection failed, sock < 0
```

| Симптом | Причина / что проверить |
|---|---|
| `Нет URL настроек` | в NVS `settings/ota_url` пусто; проверить namespace `"settings"` и `nvs_get_str` |
| `Не удалось подключиться к Wi-Fi` | creds в слотах `wifi_ssid_1/wifi_pass_1`/`_2` или legacy; сеть недоступна; таймаут 15 с |
| `Ошибка загрузки prx_1` | HTTP-статус != 200, TLS/сертификат, нет сети, URL не тот; проверить `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE*` и `ota_url` |
| `Ошибка расшифровки` | `prx_1.bin` сгенерирован другим ключом; ключ в `shared_crypto.c` должен совпадать с `gen_prx_1.py` |
| `Неверный формат JSON` / `Отсутствуют поля JSON` | `prx_1.bin` повреждён или не тот файл; обязательные поля из 4.5.1 |
| `Нет доступа к панели управления` | `panel_url` недоступен/неверный TLS; `panel_token` не проверяется на этом шаге |
| `Ошибка создания клиента` | 3x-ui вернул `success:false`/HTTP != 200; смотреть `Proxy3xUI: Create client failed` в логе |
| QR не сканируется | проверить лог `QrWidget: QR layout size=363...`, буферы PSRAM, что `ui.image()` format 0 и stride `size*2`; яркость должна быть 40% |
| Tearing/мигание при QR | Wi-Fi не остановлен до отрисовки QR; проверить `proxy_wifi_stop()` и паузу 300 мс |
| `ui.image` показывает мусор | буфер QR не в PSRAM/переполнен; `stride` в байтах; `s_qr_full` 410*502 uint16_t |
| После выхода из QR яркость осталась 40% | не восстановлена в `leaveQrScreen()`/`exit()`; проверять `s_qr_dimmed` |
| Приложение закрывается во время создания | `idle_timeout_ms` вернул не 0 при busy; проверить таблицу 5.6 |
| Приложение не открывается из лаунчера | id в `UI_APPS` = `"proxy"`, ветка иконки в `uni_ui.cpp` тоже `"proxy"`; в `ui_apps.cpp` не осталось `ui_generic_app_layout` для proxy |
| Сборка падает на `cJSON.h` | в `uni_proxy/CMakeLists.txt` нет `json` в REQUIRES; в `uni_ui` нет `uni_proxy` в PRIV_REQUIRES |
| Сборка падает на `esp_crt_bundle.h` | добавить `mbedtls` в REQUIRES `uni_proxy` |
| OOM / TLS не стартует | `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y` отсутствует в `sdkconfig.defaults`; пересобрать с чистой конфигурацией |
| При открытии PROXY экран гаснет/заставка/перезагрузка | Переполнение стека UI (6 КБ): QR-матрица 57×57 (~3,2 КБ) + `Matrix` энкодера (~6,5 КБ) или буферы worker на стеке. Перенести матрицу, workspace энкодера и буферы worker в PSRAM; проверить `-fstack-usage`; см. 0.3(1) |
| `ESP_ERR_HTTP_CONNECT (28674)` / `status=0` | `0x7002`: не установилось соединение до панели (DNS/TCP/TLS). Добавить повторы 4× (1/2/3 с), показывать этап `(add)/(subId)` и код; проверить Wi‑Fi |
| `mbedtls_ssl_handshake returned -0x7280` | `MBEDTLS_ERR_SSL_CONN_EOF`: обрыв TLS-рукопожатия; нестабильная сеть + Wi‑Fi modem sleep. На время сетевой операции `WIFI_PS_NONE`, повторы; см. 0.3(2) |
| Второе подключение падает «через раз» | Нет повторов/идемпотентного `add`/`get subId` или включён modem sleep; при `success:false` всё равно запрашивать `get/<email>`; см. 0.3(2) |
| Текст в истории под выделенной строкой / диалог смещён | Координаты дочерних узлов Scene заданы экранными; нужны локальные относительно строки/панели; см. 0.3(3) |
| Нет кнопки повторного QR в истории | Добавить синюю `ПОКАЗАТЬ QR` (ссылка из NVS, без панели, возврат в историю); см. 0.3(4) |
| Нет выбора ОС/приложения и QR ссылок на Happ/Karing | Реализовать поток ОС → приложение → QR (иконки W/iOS/A/H/K, ссылки releases/latest); см. 0.2 |
| Опубликовано, но приложение не работает | Не было запуска UI на устройстве; обязателен smoke-тест 0.3(6) до `publish` |

---

## 8. Частые ошибки (не допускать)

- Копирование LVGL-кода (`lv_obj_*`, `lv_timer_*`, `lv_label_*`) в watch-проект.
- Вызов `esp_restart()` / `uninstallOtherApps()` — в watch-версии их нет.
- Использование `settings_storage::get_brightness()`/`bsp_display_brightness_set()` — в часах
  только `uni_settings_*`.
- Хранение `s_tmp/s_qr` qrcodegen на стеке UI-задачи (`uint8_t tmp[3918]` × 2 = 7.8 КБ при стеке 6 КБ).
- Забытый `request_repaint()` после смены экрана/выделения/статуса → старый кадр.
- Передача в `ui.font()`/`ui.image()` указателя на локальный буфер (исчезнет/мусор).
- Запуск worker из `layout()`; worker запускается только из `on_touch` через
  `uni_proxy_start_create/delete`.
- Ожидание завершения worker в `on_touch`/`layout` (блокировка UI-задачи).
- Попытка удалить `s_qr_full` в `exit`, пока worker ещё жив (worker не использует QR-буферы,
  но UI-буферы освобождаются после `uni_proxy_deinit()`; worker трогает только `s_urls`/события).
- Изменение `s_urls` из worker без синхронизации: worker обновляет кэш URL под mutex/критической
  секцией либо UI перечитывает `uni_proxy_get_urls()` после события QR (см. 5.7), это обязательно.
- Забыть `s_busy=false` перед финальным событием worker → UI навсегда остаётся busy.
- **Хранить QR-матрицу/workspace энкодера/буферы worker на стеке UI-задачи** (6 КБ) —
  мгновенное падение при открытии приложения (см. 0.3(1)). Только PSRAM.
- **Не иметь повторов на транспортных ошибках и идемпотентного `add`** — «через раз»
  падает второе подключение (28674 / `-0x7280`); см. 0.3(2).
- **Не отключать Wi‑Fi modem sleep** (`WIFI_PS_NONE`) на время сетевых запросов Proxy.
- **Задавать экранные координаты дочерним узлам Scene** — текст уезжает под строку/рамку
  (см. 0.3(3)).
- **Прятать код и этап ошибки** (`ESP_ERR_HTTP_CONNECT (28674)`) за общим текстом —
  сильно замедляет диагностику.
- **Публиковать прошивку без запуска UI на устройстве** — ошибка 1.2.6 (падение при
  открытии) всплыла только у владельца; обязателен smoke-тест 0.3(6).
- **Менять NVS namespace/ключи или id плитки без миграции** — теряется история/конфиг
  или ломается иконка/совместимость (см. 0.1).

---

## 9. Сборка (Hermes)

1. Убедиться, что `sdkconfig.defaults` содержит опции из 3.1.
2. Собрать:
   ```bash
   docker run --rm -v <workspace>:/project -w /project --user <uid>:<gid> -e HOME=/tmp \
     espressif/idf:v5.4.4 bash -lc '. /opt/esp/idf/export.sh && idf.py build'
   ```
   (в Hermes обычно через `POST /api/v1/firmware/projects/smartwatch/builds` с `mode=compile`).
3. Проверить, что в логе сборки нет ошибок линковки `uni_proxy`/`uni_prx`, QR-части,
   `cJSON`, `esp_http_client`, `mbedtls`, `nvs_flash`.
4. Проверить стек: временно включить `-fstack-usage` для `app_proxy.cpp`,
   `qr_code.cpp`/`uni_qr.c`, `uni_prx`/`uni_proxy` и убедиться, что нет кадров
   больше ~1 КБ (в реальном фиксе: `ui_proxy_app_layout` — 992 Б, `qr_encode` —
   336 Б). Дополнительно прогнать логику создания/истории под ASAN на хосте.
5. Прошить устройство (USB) и **обязательно** пройти smoke-тест 0.3(6), включая
   открытие PROXY на часах. Только после этого публиковать через `publish`.

---

## 10. Приёмочная матрица

- [ ] Лаунчер: 4-я плитка `PRX / PROXY` с иконкой `proxy_icon_bin_start`; вход открывает
      приложение Proxy (не заглушку `APP TEMPLATE`/`SELECTOR`).
- [ ] Главный экран: заголовок `Proxy`, три кнопки, статус пуст; свайп вправо возвращает в лаунчер;
      бездействие 25 с закрывает приложение в лаунчер.
- [ ] Нет Wi-Fi creds: `Создать VPN` → экран ошибки
      `Нет сохранённого Wi-Fi.\nНастройте в Settings.`; тап/свайп/BOOT → главный экран.
- [ ] Нет `ota_url`: `Создать VPN` → `Нет URL настроек.\nОтправьте с телефона.`.
- [ ] Есть Wi-Fi + сервер с `/prx_1.bin` + 3x-ui: `Создать VPN`:
      статусы `Создание...` → `Подключение к Wi-Fi...` → `Конфиг получен. Создаю клиента...` →
      полноэкранный QR (яркость 40%). Тап по QR → главный экран со статусом `Клиент создан`,
      яркость восстановлена. На панели создан клиент `sw8_<MACSUM>-<SEQ>`, в истории появилась
      запись, в NVS сохранены `prx_config`, `prx_hist_count`, `prx_hist_0`, `prx_cli_seq`.
- [ ] Авто-возврат из QR через 45 с работает так же, как тап (`Клиент создан`).
- [ ] Лимит 4: после 4 записей `Создать VPN` показывает
      `Превышен лимит созданных\nподключений. Удалите\nлишние в Истории`.
- [ ] История: до 4 строк (имя `sw8_<seq>`, дата `дд.мм.гг`), тап выделяет строку (`#772222`)
      и активирует `QR Code`/`Удалить`; повторный тап снимает выделение и деактивирует кнопки;
      `QR Code` показывает QR ссылки записи, тап возвращает в историю; `Удалить` открывает
      подтверждение; `Нет` закрывает его; `Да` → `Идёт удаление...` → главный экран
      `Клиент удалён`, клиент удалён на панели и запись исчезла из NVS/истории.
- [ ] При `busy` (создание/удаление) кнопки не реагируют, back/swipe и idle не закрывают
      приложение, QR рисуется только после остановки Wi-Fi.
- [ ] Настройка → Android: инструкция с переносом и прокруткой, два маленьких QR с подписями
      `Happ`/`Karing`; тап по каждому открывает полноэкранный QR; тап по нему возвращает в Android help.
- [ ] Настройка → iPhone/iMac: инструкция, маленький QR, подсказка; тап по QR — fullscreen,
      возврат в iOS help. Яркость восстанавливается.
- [ ] Настройка → Windows: инструкция с прокруткой, подсказка `BOOT -> назад`; BOOT short/свайп
      возвращают на главный экран.
- [ ] Свайп-назад с History/Setup/Help/Error возвращает на главный экран; с Main — в лаунчер.
- [ ] Все русские тексты отображаются без `?`/квадратиков (только `uni_font_cyr24/cyr36`).
- [ ] После перезагрузки: история, конфиг, app-URL и счётчик клиентов сохраняются; Setup help
      использует сохранённые URL (или fallback, если пусто).
- [ ] Нет OOM/wdt в логе; после выхода из приложения PSRAM-буферы освобождены (лог/куча).

### 10.1. Проверки по опыту реального развёртывания 1.2.6–1.2.13

- [ ] Тап по плитке PROXY открывает приложение; нет паники/перезагрузки
      (стек UI: QR-матрица, workspace энкодера, буферы worker — в PSRAM;
      `-fstack-usage` в норме; см. 0.3(1)).
- [ ] Плитка и приложение доступны под фактическими id/надписями (id `selector`,
      PROXY / VPN) либо id `proxy` синхронно с иконкой в `uni_ui.cpp`; старая
      история/конфиг из NVS не потеряны (namespace не менялся).
- [ ] Создание VPN: email `smartWatch8_<unixtime>`; прогресс → QR; яркость 40% →
      восстановление; тап/back закрывает QR.
- [ ] Второе и третье создание подряд проходят без «через раз»: повторы 4× с
      паузами 1/2/3 с только при `status == 0`; `WIFI_PS_NONE` на время
      сетевой операции; безопасный `add` + `get subId` при `success:false`.
- [ ] При ошибке на экране виден этап (`(add)`/`(subId)`/`prx_1`) и
      `ESP_ERR_* (<код>)`, например `ESP_ERR_HTTP_CONNECT (28674)`.
- [ ] История: до 4 записей; email/дата внутри выделенной строки (локальные
      координаты Scene); `ПОКАЗАТЬ QR` из NVS без сети возвращает в историю;
      `УДАЛИТЬ` с подтверждением и освобождением слота; 5-я запись блокируется
      сообщением лимита.
- [ ] НАСТРОЙКИ: ОС (`WINDOWS`/`IPHONE`/`ANDROID` с цветными иконками) →
      приложение (`HAPP`/`KARING`) → QR ссылки; подпись `HAPP / ANDROID` и др.;
      ссылки не содержат захардкоженных версий (releases/latest для Karing,
      прямые asset'ы последнего релиза Happ, App Store для iOS); back шагами.
- [ ] После перезагрузки история/конфиг сохраняются; повторный QR из истории
      работает.
- [ ] Перед публикацией выполнен smoke-тест на устройстве (0.3(6)); версия и
      sha256 опубликованного бина совпадают со сборкой.

---

## Приложение A. Исходники вспомогательных модулей (копировать дословно)

### A.1. `include/proxy3xui_client.h`

```c
/*
 * SPDX-FileCopyrightText: 2026
 *
 * SPDX-License-Identifier: CC0-1.0
 *
 * 3x-ui panel REST API client for VLESS client creation and link retrieval.
 */
#pragma once

#include "esp_err.h"
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Max length of a subscription/share link returned by panel. */
#define PROXY3XUI_MAX_LINK_LEN 512

/**
 * @brief Panel connection configuration.
 */
typedef struct {
    char panel_url[256];
    char panel_token[128];
    char subscription_url[256];
    int inbound_ids[8];
    int inbound_count;
    uint8_t panel_type;
} proxy3xui_config_t;

/**
 * @brief Result of client creation + link fetch.
 */
typedef struct {
    char email[64];
    char link[PROXY3XUI_MAX_LINK_LEN];
} proxy3xui_result_t;

esp_err_t proxy3xui_download_config(const char *url, uint8_t **out_buf, size_t *out_len);
esp_err_t proxy3xui_create_client(const proxy3xui_config_t *cfg,
                                  const char *email,
                                  proxy3xui_result_t *result);
esp_err_t proxy3xui_delete_client(const proxy3xui_config_t *cfg,
                                  const char *email);

#ifdef __cplusplus
}
#endif
```

### A.2. `proxy3xui_client.c`

```c
#include "proxy3xui_client.h"
#include "shared_http_download.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "cJSON.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

static const char *TAG = "Proxy3xUI";

#define HTTP_BUF_INITIAL 1024
#define HTTP_BUF_MAX     8192

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} http_response_t;

static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    http_response_t *resp = (http_response_t *)evt->user_data;
    if (!resp) return ESP_OK;
    switch (evt->event_id) {
    case HTTP_EVENT_ON_DATA:
        if (evt->data_len > 0) {
            size_t need = resp->len + evt->data_len + 1;
            if (need > HTTP_BUF_MAX) {
                ESP_LOGE(TAG, "HTTP response too large");
                return ESP_FAIL;
            }
            if (need > resp->cap) {
                size_t new_cap = resp->cap ? resp->cap * 2 : HTTP_BUF_INITIAL;
                while (new_cap < need) new_cap *= 2;
                char *p = (char *)realloc(resp->data, new_cap);
                if (!p) return ESP_ERR_NO_MEM;
                resp->data = p;
                resp->cap = new_cap;
            }
            memcpy(resp->data + resp->len, evt->data, evt->data_len);
            resp->len += evt->data_len;
            resp->data[resp->len] = '\0';
        }
        break;
    default:
        break;
    }
    return ESP_OK;
}

static void free_response(http_response_t *resp)
{
    if (resp && resp->data) {
        free(resp->data);
        resp->data = NULL;
    }
    if (resp) {
        resp->len = 0;
        resp->cap = 0;
    }
}

esp_err_t proxy3xui_download_config(const char *url, uint8_t **out_buf, size_t *out_len)
{
    return shared_http_download(url, out_buf, out_len);
}

esp_err_t proxy3xui_create_client(const proxy3xui_config_t *cfg,
                                  const char *email,
                                  proxy3xui_result_t *result)
{
    if (!cfg || !email || !result) return ESP_ERR_INVALID_ARG;
    memset(result, 0, sizeof(*result));
    if (cfg->inbound_count <= 0 || cfg->inbound_count > 8) return ESP_ERR_INVALID_ARG;
    if (!cfg->panel_token[0]) return ESP_ERR_INVALID_STATE;
    if (!cfg->subscription_url[0]) return ESP_ERR_INVALID_STATE;

    http_response_t resp = {0};
    char url[320];
    snprintf(url, sizeof(url), "%s/panel/api/clients/add", cfg->panel_url);

    esp_http_client_config_t cfg_http = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .event_handler = http_event_handler,
        .user_data = &resp,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 20000,
        .buffer_size = 2048,
        .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg_http);
    if (!client) return ESP_ERR_INVALID_STATE;

    char auth[192];
    snprintf(auth, sizeof(auth), "Bearer %s", cfg->panel_token);
    esp_http_client_set_header(client, "Authorization", auth);
    esp_http_client_set_header(client, "Accept", "application/json");

    char body[512];
    char ids[128] = {0};
    for (int i = 0; i < cfg->inbound_count; ++i) {
        char tmp[16];
        snprintf(tmp, sizeof(tmp), "%s%d", (i > 0) ? "," : "", cfg->inbound_ids[i]);
        strlcat(ids, tmp, sizeof(ids));
    }
    snprintf(body, sizeof(body),
             "{\"client\":{\"email\":\"%s\",\"enable\":true},\"inboundIds\":[%s],\"limitHwid\":0}",
             email, ids);
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, body, strlen(body));

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    bool create_success = false;
    if (err == ESP_OK && status == 200 && resp.data) {
        cJSON *root = cJSON_Parse(resp.data);
        if (root) {
            cJSON *success = cJSON_GetObjectItem(root, "success");
            create_success = cJSON_IsBool(success) && cJSON_IsTrue(success);
            cJSON_Delete(root);
        }
    }
    if (!create_success) {
        ESP_LOGE(TAG, "Create client failed: err=%s status=%d resp=%s", esp_err_to_name(err), status,
                 resp.data ? resp.data : "(null)");
        free_response(&resp);
        return err ? err : ESP_ERR_INVALID_STATE;
    }
    free_response(&resp);
    ESP_LOGI(TAG, "Client created");

    snprintf(url, sizeof(url), "%s/panel/api/clients/get/%s", cfg->panel_url, email);
    http_response_t get_resp = {0};
    cfg_http.url = url;
    cfg_http.method = HTTP_METHOD_GET;
    cfg_http.user_data = &get_resp;
    client = esp_http_client_init(&cfg_http);
    if (!client) return ESP_ERR_INVALID_STATE;
    esp_http_client_set_header(client, "Authorization", auth);
    esp_http_client_set_header(client, "Accept", "application/json");

    err = esp_http_client_perform(client);
    status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK || status != 200) {
        ESP_LOGE(TAG, "Get client failed: err=%s status=%d", esp_err_to_name(err), status);
        free_response(&get_resp);
        return err ? err : ESP_ERR_INVALID_STATE;
    }

    strlcpy(result->email, email, sizeof(result->email));
    if (get_resp.data && get_resp.len > 0) {
        ESP_LOGI(TAG, "Get client response: %s", get_resp.data);
        cJSON *root = cJSON_Parse(get_resp.data);
        if (root) {
            cJSON *success = cJSON_GetObjectItem(root, "success");
            cJSON *obj = cJSON_GetObjectItem(root, "obj");
            cJSON *client_json = cJSON_GetObjectItem(obj, "client");
            cJSON *sub_id = cJSON_GetObjectItem(client_json, "subId");
            ESP_LOGI(TAG, "Parsed subId=%s", cJSON_IsString(sub_id) ? sub_id->valuestring : "(null)");
            if (cJSON_IsBool(success) && cJSON_IsTrue(success) &&
                cJSON_IsString(sub_id) && sub_id->valuestring) {
                snprintf(result->link, sizeof(result->link), "%s%s",
                         cfg->subscription_url, sub_id->valuestring);
            }
            cJSON_Delete(root);
        }
    }
    free_response(&get_resp);
    if (result->link[0] == '\0') {
        ESP_LOGE(TAG, "No subscription link returned");
        return ESP_ERR_INVALID_STATE;
    }
    ESP_LOGI(TAG, "Subscription link fetched, len=%zu link=%s", strlen(result->link), result->link);
    return ESP_OK;
}

esp_err_t proxy3xui_delete_client(const proxy3xui_config_t *cfg,
                                  const char *email)
{
    if (!cfg || !email) return ESP_ERR_INVALID_ARG;
    if (!cfg->panel_token[0]) return ESP_ERR_INVALID_STATE;

    http_response_t resp = {0};
    char url[320];
    snprintf(url, sizeof(url), "%s/panel/api/clients/del/%s", cfg->panel_url, email);

    esp_http_client_config_t cfg_http = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .event_handler = http_event_handler,
        .user_data = &resp,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 20000,
        .buffer_size = 2048,
        .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg_http);
    if (!client) return ESP_ERR_INVALID_STATE;

    char auth[192];
    snprintf(auth, sizeof(auth), "Bearer %s", cfg->panel_token);
    esp_http_client_set_header(client, "Authorization", auth);
    esp_http_client_set_header(client, "Accept", "application/json");
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, "{}", 2);

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    bool delete_success = false;
    if (err == ESP_OK && status == 200 && resp.data) {
        cJSON *root = cJSON_Parse(resp.data);
        if (root) {
            cJSON *success = cJSON_GetObjectItem(root, "success");
            delete_success = cJSON_IsBool(success) && cJSON_IsTrue(success);
            cJSON_Delete(root);
        }
    }
    free_response(&resp);
    if (!delete_success) {
        ESP_LOGE(TAG, "Delete client failed: err=%s status=%d", esp_err_to_name(err), status);
        return err ? err : ESP_ERR_INVALID_STATE;
    }
    ESP_LOGI(TAG, "Client deleted: %s", email);
    return ESP_OK;
}
```

### A.3. `include/shared_crypto.h` и `shared_crypto.c`

```c
/*
 * SPDX-FileCopyrightText: 2026
 *
 * SPDX-License-Identifier: CC0-1.0
 *
 * Shared AES-128-CBC decryption.
 * File layout: [16 bytes IV][AES-128-CBC ciphertext with PKCS#7 padding].
 */
#pragma once

#include "esp_err.h"
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SHARED_AES_KEY_SIZE 16

esp_err_t shared_crypto_decrypt(const uint8_t *input, size_t input_len,
                                 uint8_t *output, size_t *output_len);

#ifdef __cplusplus
}
#endif
```

```c
#include "shared_crypto.h"
#include "esp_log.h"
#include "mbedtls/aes.h"
#include <string.h>

static const char *TAG = "SharedCrypto";

/* AES-128 key for encrypted config decryption. Must match gen_prx_1.py. */
static const uint8_t SHARED_AES_KEY[SHARED_AES_KEY_SIZE] = {
    0xe7, 0x44, 0x42, 0xd9, 0x47, 0x6e, 0xc4, 0x0a,
    0x9c, 0x82, 0x4f, 0xbf, 0xd0, 0x6b, 0xab, 0xce
};

esp_err_t shared_crypto_decrypt(const uint8_t *input, size_t input_len,
                                 uint8_t *output, size_t *output_len)
{
    if (!input || !output || !output_len) return ESP_ERR_INVALID_ARG;
    if (input_len <= SHARED_AES_KEY_SIZE || (input_len % 16) != 0) {
        ESP_LOGE(TAG, "Invalid input length: %zu", input_len);
        return ESP_ERR_INVALID_ARG;
    }

    const uint8_t *iv = input;
    const uint8_t *ciphertext = input + SHARED_AES_KEY_SIZE;
    size_t cipher_len = input_len - SHARED_AES_KEY_SIZE;

    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    int ret = mbedtls_aes_setkey_dec(&ctx, SHARED_AES_KEY, 128);
    if (ret != 0) {
        mbedtls_aes_free(&ctx);
        ESP_LOGE(TAG, "AES setkey_dec failed: %d", ret);
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t iv_copy[16];
    memcpy(iv_copy, iv, 16);

    ret = mbedtls_aes_crypt_cbc(&ctx, MBEDTLS_AES_DECRYPT, cipher_len,
                                iv_copy, ciphertext, output);
    mbedtls_aes_free(&ctx);
    if (ret != 0) {
        ESP_LOGE(TAG, "AES CBC decrypt failed: %d", ret);
        return ESP_ERR_INVALID_STATE;
    }

    /* PKCS#7 unpad */
    uint8_t pad = output[cipher_len - 1];
    if (pad == 0 || pad > 16) {
        ESP_LOGE(TAG, "Invalid PKCS#7 pad: %u", pad);
        return ESP_ERR_INVALID_STATE;
    }
    for (size_t i = 0; i < pad; ++i) {
        if (output[cipher_len - 1 - i] != pad) {
            ESP_LOGE(TAG, "PKCS#7 pad mismatch");
            return ESP_ERR_INVALID_STATE;
        }
    }
    *output_len = cipher_len - pad;
    output[*output_len] = '\0';
    return ESP_OK;
}
```

### A.4. `include/shared_http_download.h` и `shared_http_download.c`

```c
#pragma once

#include "esp_err.h"
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t shared_http_download(const char *url, uint8_t **out_buf, size_t *out_len);

#ifdef __cplusplus
}
#endif
```

```c
#include "shared_http_download.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include <string.h>
#include <stdlib.h>

static const char *TAG = "SharedHttpDownload";

#define HTTP_BUF_INITIAL 1024
#define HTTP_BUF_MAX     8192

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} http_response_t;

static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    http_response_t *resp = (http_response_t *)evt->user_data;
    if (!resp) return ESP_OK;
    switch (evt->event_id) {
    case HTTP_EVENT_ON_DATA:
        if (evt->data_len > 0) {
            size_t need = resp->len + evt->data_len + 1;
            if (need > HTTP_BUF_MAX) {
                ESP_LOGE(TAG, "HTTP response too large");
                return ESP_FAIL;
            }
            if (need > resp->cap) {
                size_t new_cap = resp->cap ? resp->cap * 2 : HTTP_BUF_INITIAL;
                while (new_cap < need) new_cap *= 2;
                char *p = (char *)realloc(resp->data, new_cap);
                if (!p) return ESP_ERR_NO_MEM;
                resp->data = p;
                resp->cap = new_cap;
            }
            memcpy(resp->data + resp->len, evt->data, evt->data_len);
            resp->len += evt->data_len;
            resp->data[resp->len] = '\0';
        }
        break;
    default:
        break;
    }
    return ESP_OK;
}

static void free_response(http_response_t *resp)
{
    if (resp && resp->data) {
        free(resp->data);
        resp->data = NULL;
    }
    if (resp) {
        resp->len = 0;
        resp->cap = 0;
    }
}

esp_err_t shared_http_download(const char *url, uint8_t **out_buf, size_t *out_len)
{
    if (!url || !out_buf || !out_len) return ESP_ERR_INVALID_ARG;
    *out_buf = NULL;
    *out_len = 0;

    http_response_t resp = {0};
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .event_handler = http_event_handler,
        .user_data = &resp,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 20000,
        .buffer_size = 2048,
        .buffer_size_tx = 1024,
    };

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        ESP_LOGE(TAG, "Failed to init HTTP client");
        return ESP_ERR_INVALID_STATE;
    }
    esp_http_client_set_header(client, "Accept", "application/octet-stream");

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK || status != 200) {
        ESP_LOGE(TAG, "Download failed: err=%s status=%d", esp_err_to_name(err), status);
        free_response(&resp);
        return err ? err : ESP_ERR_INVALID_STATE;
    }
    if (resp.len == 0) {
        free_response(&resp);
        return ESP_ERR_INVALID_STATE;
    }

    *out_buf = (uint8_t *)malloc(resp.len);
    if (!*out_buf) {
        free_response(&resp);
        return ESP_ERR_NO_MEM;
    }
    memcpy(*out_buf, resp.data, resp.len);
    *out_len = resp.len;
    free_response(&resp);
    return ESP_OK;
}
```

---

## Приложение B. Быстрый чек-лист изменений в существующих файлах

> **Фактически (1.2.6+):** id плитки остался `selector` (надписи PROXY / VPN),
> backend — `components/uni_prx`, QR — `qr_code.cpp`; см. раздел 0. Пункты ниже —
> базовая спека; при расхождении следовать разделу 0.

1. `components/uni_ui/apps/ui_apps.cpp` — заменить `selector` на `proxy` + объявления (5.5).
2. `components/uni_ui/uni_ui.cpp` — `"selector"` → `"proxy"` в `ui_launcher_layout` (5.5).
3. `components/uni_ui/CMakeLists.txt` — `uni_proxy` в `PRIV_REQUIRES` (5.5).
4. `sdkconfig.defaults` — 4 строки TLS/PSRAM (3.1).
5. `components/uni_proxy/*` — новые файлы (4.1–4.6, Приложение A).
6. `components/uni_ui/apps/app_proxy.cpp` — новый файл (5.1–5.10).
7. Сборка и матрица раздела 10.

