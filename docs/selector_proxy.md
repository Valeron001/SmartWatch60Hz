# Selector_proxy — VPN-генератор через 3x-ui

> Описание работы приложения `Selector_proxy`, которое в один тап загружает зашифрованный конфиг сервера, создаёт клиента на панели **3x-ui** и показывает готовую ссылку подписки в виде полноэкранного QR-кода.
> Файл обновляется вместе с прошивкой `smart_ttcounterreferree.bin`.
>
> **Watch-версия (PROXY VPN, custom firmware 1.2.6–1.2.13):** фактические
> отличия и исправленные проблемы (падение из-за стека UI, ретраи TLS,
> `WIFI_PS_NONE`, кнопка `ПОКАЗАТЬ QR`, экраны настроек со ссылками Happ/Karing,
> экран истории) описаны в `docs/PROXY_APP.md`, **раздел 0**. Для часов
> `esp_restart()` при back/BOOT не используется.

---

## 1. Общий принцип

На Android-приложении **Contactor** уже реализована отправка базового серверного URL на часы по BLE (характеристика `595a08e3-7625-4d18-988d-4d27213c6da2`). Этот URL используется для OTA-обновлений: часы дописывают `/smart_ttcounterreferree.bin`.

`Selector_proxy` использует тот же самый серверный URL и ожидает, что по пути `/prx_1.bin` на этом сервере лежит зашифрованный конфиг панели 3x-ui.

Таким образом, пользователю достаточно:
1. Один раз указать в Contactor URL своего сервера (см. раздел [3](#3-настройка-и-обновление-сервера)).
2. Убедиться, что на сервере доступен `/prx_1.bin`.
3. Открыть на часах приложение `Selector_proxy` и нажать **«Создать VPN»**.
4. Поднести камеру телефона к QR-коду и импортировать подписку в клиент VLESS.

---

## 2. Пользовательский flow

```
┌─────────────────────────────────────┐
│ Открыть Selector_proxy на часах     │
│ Нажать "Создать VPN"                │
└──────────────┬──────────────────────┘
               │
               ▼
┌─────────────────────────────────────┐
│ 1. Загрузить Wi-Fi credentials из  │
│    NVS и подключиться к сети         │
└──────────────┬──────────────────────┘
               │
               ▼
┌─────────────────────────────────────┐
│ 2. Считать OTA URL из NVS, добавить │
│    /prx_1.bin и скачать файл       │
└──────────────┬──────────────────────┘
               │
               ▼
┌─────────────────────────────────────┐
│ 3. AES-128-CBC decrypt + PKCS#7     │
│    unpad → JSON                    │
└──────────────┬──────────────────────┘
               │
               ▼
┌─────────────────────────────────────┐
│ 4. POST /panel/api/clients/add      │
│    + GET  /panel/api/clients/get/   │
│    для получения subId               │
└──────────────┬──────────────────────┘
               │
               ▼
┌─────────────────────────────────────┐
│ 5. Сформировать subscription URL:   │
│    subscription_url + subId          │
└──────────────┬──────────────────────┘
               │
               ▼
┌─────────────────────────────────────┐
│ 6. Полноэкранный QR, яркость 40%    │
│    Tap/back — назад (watch: без     │
│    esp_restart())                    │
└─────────────────────────────────────┘
```

### 2.1 Обработка ошибок

Если что-то пошло не так, на экране появляется красное сообщение:

| Сценарий | Сообщение пользователю |
|----------|------------------------|
| Нет сохранённого Wi-Fi | `Нет сохранённого Wi-Fi. Настройте в Settings.` |
| Не удалось подключиться к Wi-Fi | `Не удалось подключиться к Wi-Fi` |
| Нет OTA URL в NVS | `Нет URL настроек. Отправьте с телефона.` |
| Ошибка скачивания `/prx_1.bin` | `Ошибка загрузки prx_1` |
| Ошибка расшифровки | `Ошибка расшифровки` |
| Неверный JSON / отсутствуют поля | `Неверный формат JSON` / `Отсутствуют поля JSON` |
| `info` != "ok" | Текст из поля `info` |
| Нет доступа к панели (TLS/сеть) | `Нет доступа к панели управления (add/subId)\nESP_ERR_... (<код>)` |
| Ошибка создания клиента | `Ошибка создания клиента` (с этапом и кодом, если доступен) |
| Ошибка сохранения в NVS | `Ошибка сохранения` |
| Превышен лимит 4 подключения | `Превышен лимит созданных\nподключений. Удалите\nлишние в Истории` |
| Ошибка удаления клиента | `Ошибка удаления клиента` |

Watch-версия (1.2.10+): при транспортной ошибке (`status == 0`, например
`ESP_ERR_HTTP_CONNECT (28674)`) выполняются повторы: 4 попытки с паузами
1/2/3 с для загрузки `prx_1.bin`, `add` и `get subId`; 2 попытки для
удаления. При полученном HTTP-статусе повторов нет. На время сетевой операции
отключается Wi‑Fi modem sleep (`WIFI_PS_NONE`). Повтор `add` идемпотентен:
email `smartWatch8_<unixtime>` фиксируется заранее, при `success:false` всё
равно запрашивается `get/<email>`.

### 2.2 Экран истории

- Показывает до **4** сохранённых клиентов (email + дата создания). При попытке
  5-й записи: `Превышен лимит созданных подключений. Удалите лишние в Истории`;
  удаление освобождает слот.
- **Tap на запись** — выделить строку красным фоном.
- **Кнопка «ПОКАЗАТЬ QR»** (watch 1.2.12+) — активна при выделенной строке;
  берёт сохранённую в NVS ссылку подписки и показывает полноэкранный QR без
  обращения к панели; возврат — в историю.
- **Кнопка «Удалить»** внизу экрана (единая для всех записей). Активна только при выделенной строке; открывает диалог подтверждения. При подтверждении клиент удаляется с сервера методом `POST /panel/api/clients/del/{email}`, а запись удаляется из NVS.
- **Двойной tap** на фон — возврат на главный экран.
- Координаты дочерних элементов строки/диалога в Scene задавать локально
  относительно родителя (иначе текст уезжает под строку).

---

## 3. Настройка и обновление сервера

### 3.1 Требования к серверу

- Работает **HTTPS** с валидным сертификатом (или сертификатом, доверенному `esp_crt_bundle`).
- Доступен статический файл `/prx_1.bin` по тому же базовому URL, который указан в Contactor для OTA.
- Панель управления **3x-ui** доступна из интернета по отдельному `panel_url`.
- В панели 3x-ui включён **API Token** (`Settings → Security → API Token`).

### 3.2 Пример структуры URL

| Параметр в Contactor | Пример |
|----------------------|--------|
| OTA / серверный URL | `https://otattcounter.ru` |
| URL, который формирует Selector_proxy | `https://otattcounter.ru/prx_1.bin` |
| OTA-прошивка | `https://otattcounter.ru/smart_ttcounterreferree.bin` |

Если URL заканчивается на `/`, код сам добавит `prx_1.bin` без лишнего слеша.

### 3.3 Генерация `prx_1.bin`

Используется скрипт `gen_prx_1.py` в корне проекта:

```bash
python gen_prx_1.py --panel-url "https://ttcounter.duckdns.org:16235/Zjfy4dE6JMUE1Z1" --panel-token "1uhkjtPQgVZIOQnfHxcJIZuRfNc09j7pp7eoZvVCyjZaA6sS" --subscription-url "https://ttcounter.duckdns.org:2096/sub/" --inbound-ids 1,5,6 --info ok --app-android-happ-url "https://github.com/Happ-proxy/happ-android/releases/download/4.3.0/Happ.apk" --app-android-karing-url "https://github.com/KaringX/karing/releases/download/v1.2.23.2606/karing_1.2.23.2606_android_arm64-v8a.apk" --app-iphone-url "https://apps.apple.com/us/app/karing/id6472431552" --out prx_1.bin
или построчно
python3 gen_prx_1.py \
  --panel-url https://ttcounter.duckdns.org:16235/Zjfy4dE6JMUE1Z1 \
  --panel-token 1uhkjtPQgVZIOQnfHxcJIZuRfNc09j7pp7eoZvVCyjZaA6sS \
  --subscription-url https://ttcounter.duckdns.org:2096/sub/ \
  --inbound-ids 1,5,6 \
  --info ok \
  --app-android-happ-url https://github.com/Happ-proxy/happ-android/releases/download/4.3.0/Happ.apk \
  --app-android-karing-url https://github.com/KaringX/karing/releases/download/v1.2.23.2606/karing_1.2.23.2606_android_arm64-v8a.apk \
  --app-iphone-url https://apps.apple.com/us/app/karing/id6472431552 \
  --out prx_1.bin
```

| Аргумент | Описание |
|----------|----------|
| `--panel-url` | URL панели 3x-ui **без `/panel`**. Код сам дописывает `/panel/api/...` |
| `--panel-token` | API Token из настроек безопасности панели |
| `--subscription-url` | База subscription-ссылки со слешем в конце |
| `--inbound-ids` | Список inbound ID, в которых создавать клиента |
| `--info` | `"ok"` — продолжить; любой другой текст — показать и остановиться |
| `--app-android-happ-url` | Ссылка на Android APK Happ |
| `--app-android-karing-url` | Ссылка на Android APK Karing |
| `--app-iphone-url` | Ссылка на приложение в App Store |
| `--out` | Имя выходного файла |
| `--key-hex` | Опционально: свой AES-ключ |
| `--iv-hex` | Опционально: фиксированный IV |

### 3.4 Структура расшифрованного JSON

```json
{
  "type": 1,
  "panel_url": "https://ttcounter.duckdns.org:16235/Zjfy4dE6JMUE1Z1",
  "panel_token": "1uhkjtPQgVZIOQnfHxcJIZuRfNc09j7pp7eoZvVCyjZaA6sS",
  "subscription_url": "https://ttcounter.duckdns.org:2096/sub/",
  "inbound_ids": [1, 5, 6],
  "info": "ok",
  "appAndroidHAPP_url": "https://github.com/Happ-proxy/happ-android/releases/download/4.3.0/Happ.apk",
  "appAndroiodKaring_url": "https://github.com/KaringX/karing/releases/download/v1.2.23.2606/karing_1.2.23.2606_android_arm64-v8a.apk",
  "appIPhone_url": "https://apps.apple.com/us/app/karing/id6472431552"
}
```

Поле `info` позволяет оперативно отключать сервис: если значение не `"ok"`, часы покажут его текст и остановятся, не обращаясь к панели.

### 3.5 Загрузка на сервер

```bash
# Пример загрузки файла на веб-сервер через curl
curl -X PUT -T prx_1.bin \
  -H "Content-Type: application/octet-stream" \
  -H "X-OTA-Key: bf3152a5bb18b8337dc9d6b78ec9ca04" \
  https://otattcounter.ru/prx_1.bin
```

Для вашего сервера замените URL, метод и заголовки на свои.

---

## 4. Безопасность и аутентификация

### 4.1 Bearer API token

Ранее использовался form-login с cookie/CSRF. Сейчас приложение работает через Bearer-токен:

```http
Authorization: Bearer <panel_token>
Accept: application/json
Content-Type: application/json
```

Токен берётся из JSON-конфига `prx_1.bin` и передаётся во все запросы к `/panel/api/...`.

### 4.2 AES-ключ

Ключ зашит в прошивке в `components/selector_prx_app/prx_crypto.c`:

```c
static const uint8_t PRX_AES_KEY[PRX_AES_KEY_SIZE] = {
    0xe7, 0x44, 0x42, 0xd9, 0x47, 0x6e, 0xc4, 0x0a,
    0x9c, 0x82, 0x4f, 0xbf, 0xd0, 0x6b, 0xab, 0xce
};
```

Он должен совпадать с ключом, использованным при генерации `prx_1.bin`. При смене ключа нужно одновременно обновить прошивку и файл на сервере.
В генераторе конфига (Python):
gen_prx_1.py, строки 21–24
DEFAULT_KEY = bytes([
    0xe7, 0x44, 0x42, 0xd9, 0x47, 0x6e, 0xc4, 0x0a,
    0x9c, 0x82, 0x4f, 0xbf, 0xd0, 0x6b, 0xab, 0xce
])
---

## 5. REST API панели 3x-uickient

### 5.1 Создание клиента

```http
POST https://<panel_url>/panel/api/clients/add
Authorization: Bearer <panel_token>
Content-Type: application/json

{
  "client": {
    "email": "smartWatch8_<unixtime>",
    "enable": true
  },
  "inboundIds": [1, 2, 3],
  "limitHwid": 0
}
```

Часы генерируют email по шаблону `smartWatch8_<unixtime>`.

### 5.2 Получение subId

```http
GET https://<panel_url>/panel/api/clients/get/<email>
Authorization: Bearer <panel_token>
Accept: application/json
```

Из ответа извлекается `obj.client.subId`.

### 5.3 Subscription URL

```text
<subscription_url><subId>
```

Пример: `https://ttcounter.duckdns.org:2096/sub/7a3b9c2e...`

Именно этот URL отображается в QR-коде. Он короче полноценного `vless://`, поэтому QR плотнее и лучше сканируется.

---

## 6. QR-код на экране

### 6.1 Виджет

Файл: `components/selector_prx_app/lv_qrcode_widget.c`

Используется встроенный `lv_qrcode` из LVGL 9 (требует `CONFIG_LV_USE_QRCODE=y`):

- Чёрные модули на белом фоне.
- Чёрная рамка 7 px вокруг QR для защиты от скругления углов экрана.
- Белая подложка и тихая зона (quiet zone) ~8%.
- Полноэкранное размещение по центру.

### 6.2 Яркость

Перед показом QR яркость дисплея сбрасывается на **40%**, чтобы камера телефона не пересвечивала яркие белые модули. Предыдущее значение яркости сохраняется и восстанавливается при возврате на главный экран.

### 6.3 Навигация на экране QR

| Действие | Результат |
|----------|-----------|
| Tap по экрану | Watch: возврат на главный экран (или в историю, если QR открыт из истории), восстановление яркости |
| Swipe-back / BOOT short | Watch: возврат назад по экрану; **без** `esp_restart()` (он был только в Brookesia) |

### 6.4 Экран истории

| Элемент | Описание |
|---------|----------|
| Запись | email + дата создания |
| Tap по записи | Выделить строку красным фоном (для последующего удаления/QR) |
| Кнопка «ПОКАЗАТЬ QR» | Watch 1.2.12+: полноэкранный QR ссылки из NVS без запроса к панели; возврат в историю |
| Кнопка "Удалить" внизу | Диалог подтверждения → удаление на сервере и из NVS; неактивна, если строка не выделена |
| Двойной tap на фон | Возврат на главный экран |

### 6.5 Настройки (watch 1.2.13+)

В главном меню три кнопки: `СОЗДАТЬ VPN` → `НАСТРОЙКИ` → `ИСТОРИЯ`.
Поток настроек: выбор ОС (`WINDOWS`/`IPHONE`/`ANDROID`, цветные круглые
иконки) → выбор приложения (`HAPP`/`KARING`) → QR со ссылкой на скачивание и
подписью вида `HAPP / ANDROID`. Karing ведёт на `releases/latest` (версия в
имени файла), Happ — на asset последнего релиза; iPhone — App Store. Back
возвращает по шагам. Подробности — `docs/PROXY_APP.md` 0.2.

---

## 7. BLE: откуда берётся серверный URL

### 7.1 Характеристика

Серверный URL хранится в NVS под ключом `ota_url` и задаётся Android-приложением **Contactor** по BLE:

| Параметр | Значение |
|----------|----------|
| Service UUID | `595a08e3-7625-4d18-988d-4d27213c6da0` |
| Characteristic UUID (OTA URL) | `595a08e3-7625-4d18-988d-4d27213c6da2` |
| Формат | UTF-8 строка, без терминирующего нуля |

### 7.2 Как указать URL в Contactor

1. Открыть Android-приложение Contactor.
2. Перейти в настройки (иконка шестерёнки).
3. В поле **OTA URL** ввести базовый URL сервера, например `https://otattcounter.ru`.
4. Сохранить — Contactor отправит URL на часы по BLE.

После этого `Selector_proxy` автоматически будет искать `/prx_1.bin` по адресу `https://otattcounter.ru/prx_1.bin`.

---

## 8. Хранение данных в NVS

### 8.1 `PrxConfig` — расшифрованный конфиг панели

```cpp
struct PrxConfig {
    uint8_t type;
    char panel_url[256];
    char panel_token[128];
    char subscription_url[256];
    int32_t inbound_ids[3];
    uint8_t inbound_count;
};
```

Ключ NVS: `prx_config`.

> **Watch-версия:** по отчёту о развёртывании 1.2.6+ конфиг и история лежат в
> NVS namespace `prx`; в базовой спеке — `settings/prx_*`. При обновлении
> существующей custom-прошивки не менять namespace/ключи без миграции, иначе
> история и конфиг панели пропадут.

### 8.2 `PrxHistoryRecord` — история созданных клиентов

```cpp
struct PrxHistoryRecord {
    uint32_t timestamp;
    char email[64];
    char link[512];
};
```

Хранится в `prx_hist_*`, максимум 4 записи, FIFO.

---

## 9. Полезные логи при отладке

```text
BS:SelectorPrx: Run
BS:SelectorPrx: onCreateClicked self=... busy=0 active=1
BS:SelectorPrx: onBackendDeferTimer self=... active=1
BS:SelectorPrx: vpnCreateWorker start
BS:SelectorPrx: Config URL: https://otattcounter.ru/prx_1.bin
BS:SelectorPrx: Wi-Fi connected
Proxy3xUI: Client created
Proxy3xUI: Get client response: {"success":true,"obj":{"client":{"subId":"..."}}}
Proxy3xUI: Parsed subId=...
Proxy3xUI: Subscription link fetched, len=... link=...
QrWidget: Create QR for data len=...: ...
QrWidget: QR layout size=... inner=... qr=...
QrWidget: QR update result=0
BS:SelectorPrx: vpnCreateWorker done
```

Если `QR update result != 0`, QR не создался — проверяйте длину данных и память.

Watch-версия (тег `UNI_PRX`, прошивки 1.2.6–1.2.13):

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

- `-0x7280` = `MBEDTLS_ERR_SSL_CONN_EOF` (обрыв TLS-рукопожатия);
- `28674` = `ESP_ERR_HTTP_CONNECT` (`0x7002`, не удалось установить соединение);
- при таких ошибках (`status == 0`) watch-версия повторяет запрос до 4 раз
  (1/2/3 с), отключает Wi‑Fi modem sleep (`WIFI_PS_NONE`) на время сетевой
  операции и показывает этап+код ошибки в UI.

---

## 10. Релевантные файлы

| Файл | Назначение |
|------|------------|
| `components/selector_prx_app/selector_prx_app.cpp/.hpp` | UI, flow, Core-1 worker |
| `components/selector_prx_app/proxy3xui_client.c/.h` | HTTPS + Bearer API 3x-ui |
| `components/selector_prx_app/prx_crypto.c/.h` | AES-128-CBC decrypt |
| `components/selector_prx_app/lv_qrcode_widget.c/.h` | Полноэкранный QR |
| `components/selector_prx_app/assets/selector_prx_icon_95_95.c` | Иконка в лаунчере |
| `components/selector_prx_app/CMakeLists.txt` | Зависимости компонента |
| `components/wifi_ota_app/settings_storage.hpp/.cpp/.h` | NVS: `PrxConfig`, `PrxHistoryRecord`, OTA URL |
| `gen_prx_1.py` | Генератор зашифрованного конфига |
| `prx_1.bin` | Пример зашифрованного конфига в корне |
| `components/uni_ui/apps/app_proxy.cpp` | Watch: UI Proxy (факт. custom firmware) |
| `components/uni_prx/` | Watch: backend, worker, Wi‑Fi, HTTPS, AES, JSON, NVS, события |
| `qr_code.cpp` | Watch: QR-энкодер (byte mode, ECC M, v1–10) — буферы только в PSRAM |

---

## 11. История изменений

См. `history.md`, раздел **2026-08-28 — Selector_proxy app**.

---

## 12. Watch-развёртывание 1.2.6–1.2.13: что учесть при повторе

Полная версия — `docs/PROXY_APP.md`, раздел 0. Кратко:

1. **Падение при открытии PROXY** (экран гаснет → заставка): переполнение
   стека UI-задачи (6 КБ) из-за QR-матрицы/workspace энкодера/буферов worker.
   Всё тяжёлое — только в PSRAM; проверять `-fstack-usage` (в фиксе худший кадр
   `ui_proxy_app_layout` — 992 Б, `qr_encode` — 336 Б) и тестировать вход в
   приложение на устройстве до публикации.
2. **Нестабильные ошибки TLS** (`ESP_ERR_HTTP_CONNECT (28674)`,
   `-0x7280`): повторы 4× (1/2/3 с) только при `status == 0` для загрузки
   конфига/add/get subId, удаление — 2 попытки; идемпотентный `add` с
   фиксированным email `smartWatch8_<unixtime>` и `get` при `success:false`;
   `WIFI_PS_NONE` на время сетевой операции; в ошибке показывать этап и
   `ESP_ERR_* (<код>)`.
3. **Экран истории**: координаты дочерних узлов Scene локальные, не экранные;
   кнопка «ПОКАЗАТЬ QR» (из NVS, без панели, возврат в историю); лимит 4
   записей, удаление освобождает слот; яркость QR 40% и восстановление.
4. **Настройки**: `СОЗДАТЬ VPN` → `НАСТРОЙКИ` → `ИСТОРИЯ`; внутри — выбор ОС
   (WINDOWS/IPHONE/ANDROID с цветными иконками) → HAPP/KARING → QR со ссылкой
   скачивания (Karing `releases/latest`, Happ — asset последнего релиза,
   iPhone — App Store).
