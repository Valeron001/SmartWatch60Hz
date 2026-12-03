# Watch-face BLE notifications

> Описание BLE-протокола для входящих уведомлений на циферблат `WatchFaceDigits`.
> Файл обновляется вместе с прошивкой `smart_ttcounterreferree.bin`.

---

## 1. Общая архитектура

Устройство проводит большую часть времени в `deep sleep` и просыпается по двум причинам:

- **Timer wake** — каждые 3 минуты для BLE-опроса Android-приложения.
- **POWER wake** — пользователь нажал кнопку POWER (GPIO10), устройство просыпается и показывает UI.

UI (Brookesia + `WatchFaceDigits`) загружается **только** в трёх случаях:

1. Холодный старт.
2. Ручное пробуждение POWER/BOOT.
3. Timer wake, во время которого Android отправило новое уведомление.

Если при timer wake нет уведомления, устройство сразу возвращается в deep sleep — без инициализации дисплея, LVGL и Brookesia. Это ключевое power-оптимизация.

---

## 2. BLE-стек

| Параметр | Значение |
|----------|----------|
| BLE host stack | **Bluedroid** (`CONFIG_BT_BLUEDROID_ENABLED=y`) |
| Компонент | `components/watch_face_ble` |
| Режим | BLE peripheral (GATT server) |
| Bonding / pairing | Отключено |
| Другие Bluetooth-приложения | TT Counter продолжает работать на Bluedroid, не затронут |

---

## 3. Advertising

| Параметр | Значение |
|----------|----------|
| Device name | `SmartWatch` |
| Bluedroid app id | `0x60` |
| Advertising interval min | 20 ms (`0x0020`) |
| Advertising interval max | 40 ms (`0x0040`) |
| Advertising type | connectable undirected (`ADV_TYPE_IND`) |
| Own address type | public (`BLE_ADDR_TYPE_PUBLIC`) |
| Channels | all (`ADV_CHNL_ALL`) |
| Filter policy | allow scan + connect from any (`ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY`) |
| Service UUID в ADV data | `595a08e3-7625-4d18-988d-4d27213c6da0` |
| Scan response | содержит device name, tx power и тот же service UUID |

---

## 4. GATT-сервис и характеристика

### Service UUID (128-bit)

```text
595a08e3-7625-4d18-988d-4d27213c6da0
```

### Characteristic UUIDs (128-bit)

| Характеристика | UUID | Назначение |
|----------------|------|------------|
| Messages | `595a08e3-7625-4d18-988d-4d27213c6da1` | Входящие уведомления (batch payload) |
| OTA URL  | `595a08e3-7625-4d18-988d-4d27213c6da2` | Базовый URL OTA-сервера (часы дописывают `/smart_ttcounterreferree.bin`) |

### Свойства характеристик

| Свойство | Значение |
|----------|----------|
| Access | **Write-only** |
| Permissions | `ESP_GATT_PERM_WRITE` |
| Properties | `ESP_GATT_CHAR_PROP_BIT_WRITE` |
| Response | write without response не используется; Android пишет обычным write |

---

## 5. Формат сообщения

Android записывает в характеристику сообщений `...6da1` бинарный пакет длиной **от 5 до 400 байт** (batch до 5 записей).

| Байты | Поле | Тип | Описание |
|-------|------|-----|----------|
| 0–3   | `timestamp` | `uint32_t`, **little-endian** | Unix timestamp с телефона |
| 4     | `type`      | `uint8_t`                     | Тип уведомления (см. таблицу ниже) |
| 5…    | `sender`    | UTF-8, null-terminated        | Имя отправителя, до 32 байт |
| …     | `text`      | UTF-8, null-terminated        | Текст уведомления, до 30 байт |

Batch: `[count][record_len][record]…`, до 5 записей.

В характеристику URL `...6da2` записывается plain UTF-8 строка базового URL без терминирующего нуля (например, `https://example.com`). Часы дописывают `/smart_ttcounterreferree.bin`.

### Типы уведомлений

```c
typedef enum {
    WATCH_FACE_MSG_TYPE_CALL     = 0x01,
    WATCH_FACE_MSG_TYPE_WHATSAPP = 0x02,
    WATCH_FACE_MSG_TYPE_SMS      = 0x03,
    WATCH_FACE_MSG_TYPE_TELEGRAM = 0x04,
    WATCH_FACE_MSG_TYPE_OTHER    = 0xFF,
} watch_face_msg_type_t;
```

| Значение | Отображаемая иконка/префикс |
|----------|-----------------------------|
| `0x01`   | ☎ (звонок) |
| `0x02`   | `WhatsApp ` |
| `0x03`   | `SMS ` |
| `0x04`   | `Telegram ` |
| `0xFF`   | пусто (только текст) |

### Пример пакета

WhatsApp-сообщение «Привет», timestamp `0x65A4F2C0`:

```hex
C0 F2 A4 65 02 D0 9F D1 80 D0 B8 D0 B2 D0 B5 D1 82 00
```

Разбор:

- `C0 F2 A4 65` → `timestamp = 0x65A4F2C0` (LE)
- `02` → WhatsApp
- `D0 9F D1 80 D0 B8 D0 B2 D0 B5 D1 82 00` → UTF-8 строка `"Привет"`

---

## 6. Поведение устройства

### 6.1 Power-цикл

```
┌─────────────────────────────┐
│  UI активен (watch face)    │  ← показывается после wake или уведомления
│  idle timeout = 45 сек      │
└──────────────┬──────────────┘
               │
               ▼
┌─────────────────────────────┐
│  enterDeepSleepForNotifications()  │
│  deep sleep 3 мин           │
│  wakeup: timer ИЛИ POWER   │
└──────────────┬──────────────┘
               │
               ▼
      timer wake? ──ДА──► BLE init ► 15 сек окно ► есть сообщение?
               │                              ├──ДА──► UI init ► overlay + вибрация
               │                              └──НЕТ─► обратно в deep sleep 3 мин
               │
               НЕТ (POWER/BOOT wake)
               ▼
        UI init ► watch face
```

### 6.2 Timer wake

1. `esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER`.
2. `watch_face_ble_init()` — инициализация Bluedroid, регистрация GAP/GATT callbacks, старт advertising.
3. `vTaskDelay(15000)` — 15-секундное BLE-окно.
4. `watch_face_ble_has_message()` — проверка, пришло ли write.
5. `watch_face_ble_deinit()` — остановка advertising, отключение Bluedroid, освобождение контроллера.
6. Если сообщения нет — сразу `esp_deep_sleep_start()` без загрузки UI.
7. Если сообщение есть — продолжается обычная загрузка: BSP → splash → Brookesia → watch face.

### 6.3 POWER wake

- Пробуждение по `ext0` на GPIO10 (active high).
- Устройство загружает UI и показывает последний активный watch face.
- После 45 сек idle снова уходит в 3-минутный BLE poll cycle.

### 6.4 UI при получении уведомления

- `WatchFaceDigitsApp::run()` читает NVS через `settings_storage::get_messages()`.
- Находит последнее непрочитанное (`read == 0`) сообщение.
- Показывает overlay внизу экрана: тип + текст.
- Вибрирует GPIO18 в течение 300 мс в отдельной FreeRTOS-задаче.
- Помечает все сообщения прочитанными (`mark_messages_read`).
- Overlay скрывается через 10 секунд (`MSG_OVERLAY_MS`).

---

## 7. Хранение сообщений

Сообщения сохраняются в NVS namespace `settings` через `settings_storage`.

```c
typedef struct {
    uint32_t timestamp;
    uint8_t  type;
    char     text[21];
    uint8_t  read;
} settings_storage_message_record_t;
```

| Параметр | Значение |
|----------|----------|
| Максимум записей | 8 (`SETTINGS_STORAGE_MAX_MESSAGES`) |
| Ключи | `msg_0` … `msg_7` + `msg_count` |
| Стратегия переполнения | FIFO: самое старое затирается |
| `read` | `0` — непрочитанное, `1` — прочитанное |

---

## 8. Android-приложение: что нужно сделать

### 8.1 Сканирование

- Искать advertising пакеты с device name `SmartWatch` и service UUID `595a08e3-7625-4d18-988d-4d27213c6da0`.

### 8.2 Подключение

- Подключиться как GATT client.
- Открыть сервис по UUID `595a08e3-7625-4d18-988d-4d27213c6da0`.

### 8.3 Отправка уведомления

- Записать (write) в характеристику `595a08e3-7625-4d18-988d-4d27213c6da1` бинарный пакет: `timestamp + type + text`.
- Для задания OTA-сервера записать базовый URL в характеристику `595a08e3-7625-4d18-988d-4d27213c6da2` (UTF-8, например `https://example.com`). Часы сохранят его в NVS и допишут `/smart_ttcounterreferree.bin` при обновлении.
- Можно отключаться сразу после write.

### 8.4 Тайминг

- Устройство просыпается каждые 3 минуты на 15 секунд.
- Android-приложение должно либо:
  - само инициировать отправку в момент, когда устройство доступно;
  - либо дать пользователю кнопку «отправить на часы» и ждать, пока часы появятся в эфире;
  - либо постоянно хранить последнее уведомление и сразу отправлять его при обнаружении `SmartWatch`.

---

## 9. Релевантные файлы прошивки

| Файл | Назначение |
|------|------------|
| `components/watch_face_ble/include/watch_face_ble.h` | Публичный API (`watch_face_ble_init`, `watch_face_ble_has_message`, …) |
| `components/watch_face_ble/src/watch_face_ble.c` | Bluedroid peripheral, GAP/GATT callbacks, advertising, write handler |
| `components/watch_face_digits_app/watch_face_digits_app.cpp` | Deep sleep, overlay, вибрация, чтение NVS |
| `components/watch_face_digits_app/watch_face_digits_app.hpp` | Класс `WatchFaceDigitsApp`, константы UI |
| `components/wifi_ota_app/settings_storage.hpp/.cpp/.h` | NVS-хранилище сообщений |
| `main/main.cpp` | Ветвление по wakeup cause, timer wake BLE cycle, auto-start watch face |
| `main/system_sleep.h/.c` | Определения POWER/BOOT GPIO, active levels, системный sleep |
| `sdkconfig.defaults` | `CONFIG_BT_BLUEDROID_ENABLED=y`, Bluedroid-конфигурация |

---

## 10. Тестовый режим

Для проверки UI-отображения уведомлений без Android-приложения реализована инъекция тестового сообщения.

### 10.1 Как вызвать

В приложении `WatchFaceDigits` удерживайте кнопку **BOOT** в течение **2 секунд**.

| Действие BOOT | Результат |
|---------------|-----------|
| Короткое нажатие (< 2 с) | Уход в deep sleep для BLE poll |
| Удержание 2 с | Тестовое уведомление: overlay + вибрация GPIO18 300 мс |

### 10.2 Что происходит

1. `watch_face_ble_inject_test_message()` создаёт пакет:
   - `timestamp = 0x12345678`
   - `type = WATCH_FACE_MSG_TYPE_WHATSAPP (0x02)`
   - `text = "Test message from BOOT"`
2. `watch_face_ble_store_message()` сохраняет его в RAM и NVS.
3. `WatchFaceDigitsApp::onBootPoll()` читает последнее непрочитанное сообщение из NVS.
4. Вызывается `showNotificationOverlay()` — появляется overlay внизу экрана.
5. Срабатывает вибрация GPIO18.
6. Сообщение помечается прочитанным (`mark_messages_read()`).
7. Overlay скрывается через 10 секунд.

### 10.3 API

```c
void watch_face_ble_inject_test_message(void);
```

Функция объявлена в `components/watch_face_ble/include/watch_face_ble.h` и реализована в `components/watch_face_ble/src/watch_face_ble.c`.

---

## 11. Отладка

### 11.1 Полезные логи

```text
Main: Wakeup cause: timer
Main: Timer wake: starting BLE notification window
WatchFaceBLE: Advertising started
WatchFaceBLE: Connected handle=N
WatchFaceBLE_GATT: Registered chr ...
WatchFaceBLE: Message stored: ts=... type=... text=...
Main: Notification received, loading UI
BS:WatchFaceDigits: Entering deep sleep, wake in 3 minutes or on POWER press
```

Если нет сообщения:

```text
Main: BLE window ended, message=0 — returning to deep sleep
```

### 11.2 Проверка UUID

Android приложение должно использовать **128-bit UUID** в little-endian byte order, как в коде:

```c
static uint8_t watch_face_svc_uuid[16] = {
    0x59, 0x5a, 0x08, 0xe3, 0x76, 0x25, 0x4d, 0x18,
    0x98, 0x8d, 0x4d, 0x27, 0x21, 0x3c, 0x6d, 0xa0
};
```

В Android (`ParcelUuid` / `UUID`) это обычно записывается как строка:

```java
UUID.fromString("595a08e3-7625-4d18-988d-4d27213c6da0")
```

---

## 12. История изменений

См. `history.md`, разделы:
- **2026-08-14 — Watch-face BLE-уведомления и power-оптимизированный цикл**
- **2026-08-14 — Тестовый режим уведомлений (BOOT 2 с)**
