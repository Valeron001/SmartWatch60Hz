# Selector_proxy — VPN-генератор через 3x-ui

> Описание работы приложения `Selector_proxy`, которое в один тап загружает зашифрованный конфиг сервера, создаёт клиента на панели **3x-ui** и показывает готовую ссылку подписки в виде полноэкранного QR-кода.
> Файл обновляется вместе с прошивкой `smart_ttcounterreferree.bin`.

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
│    Tap по экрану — назад             │
│    Swipe-back / BOOT — esp_restart()│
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
| Нет доступа к панели (TLS/сеть) | `Нет доступа к панели управления` |
| Ошибка создания клиента | `Ошибка создания клиента` |
| Ошибка сохранения в NVS | `Ошибка сохранения` |
| Превышен лимит 4 подключения | `Превышен лимит созданных\nподключений. Удалите\nлишние в Истории` |
| Ошибка удаления клиента | `Ошибка удаления клиента` |

### 2.2 Экран истории

- Показывает до **4** сохранённых клиентов (email + дата создания).
- **Tap на запись** — выделить строку красным фоном.
- **Кнопка "Удалить"** внизу экрана (единая для всех записей). Активна только при выделенной строке; открывает диалог подтверждения. При подтверждении клиент удаляется с сервера методом `POST /panel/api/clients/del/{email}`, а запись удаляется из NVS.
- **Двойной tap** на фон — возврат на главный экран.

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
| Tap по экрану | Возврат на главный экран, восстановление яркости |
| Swipe-back | `esp_restart()` |
| BOOT short | `esp_restart()` |

### 6.4 Экран истории

| Элемент | Описание |
|---------|----------|
| Запись | email + дата создания |
| Tap по записи | Выделить строку красным фоном (для последующего удаления) |
| Кнопка "Удалить" внизу | Диалог подтверждения → удаление на сервере и из NVS; неактивна, если строка не выделена |
| Двойной tap на фон | Возврат на главный экран |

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

---

## 11. История изменений

См. `history.md`, раздел **2026-08-28 — Selector_proxy app**.
