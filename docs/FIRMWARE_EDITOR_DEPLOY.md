# Развёртывание модуля агентской разработки и OTA-публикации прошивки SmartWatch

> Проект: `ESP32S3_SmartWatch_60hz`
> Backend: `C:\dev\ESP32\ESP32S3_brookesia_SMART_TTCReferree\hermes_backend`
> Host: Ubuntu с Hermes AI (Docker), VPS `otattcounter.ru`, FRP.
> Статус: runbook для внедрения. Код модуля появляется в процессе выполнения шагов.

---

## 1. Цель и принципы

Модуль даёт каждому Hermes-агенту возможность:

1. Править **свою** копию исходников SmartWatch.
2. Собирать прошивку в Docker-контейнере ESP-IDF на Ubuntu.
3. Публиковать `.bin` в **свой** OTA-канал на `otattcounter.ru`.
4. Часы владельца агента сами находят свой канал по MAC и обновляются вручную через `WI-FI OTA`.

Ключевые правила:

- **Свой агент → свой workspace → свой OTA-канал.**
- Ключ агента (`X-Firmware-Key`) даёт доступ только к его workspace и его пути публикации.
- Привязка `MAC → agent` хранится в Control Plane; часы запрашивают канал по MAC.
- Публикация выполняется сразу после успешной сборки.
- Первая прошивка с поддержкой MAC-канала публикуется один раз глобально (bootstrap), затем кастомные сборки идут только в персональные каналы.
- Ключ `X-OTA-Key` известен только Control Plane; агенты его не получают.

---

## 2. Итоговая схема

```text
Windows (архив исходников)
        │ одноразовая копия
        ▼
Ubuntu: /opt/hermes_backend/firmware/
        ├── base/smartwatch/                 # эталон для новых агентов
        ├── workspaces/<agent>/smartwatch/   # своя копия на агента
        └── artifacts/<agent>/<build_id>/    # bin, sdkconfig, лог, meta

Hermes Agent (контейнер hermes-agent-<agent>)
        │ видит только /opt/data/firmware
        │ POST /api/v1/firmware/projects/smartwatch/builds
        │      X-Firmware-Key: <ключ агента>
        ▼
Control Plane (hermes-control-plane)
        ├── bump version.txt
        ├── docker run espressif/idf:v5.4.4 → idf.py build
        ├── проверка версии/размера/SHA
        └── PUT https://otattcounter.ru/firmware/<agent>/smartWatch_60hz.bin
        ▼
Часы (WI-FI OTA)
        ├── GET https://control.otattcounter.ru/api/v1/firmware/channel?mac=<MAC>
        ├── получают ota_url своего агента
        └── esp_https_ota → reboot
```

---

## 3. Предварительные требования

### 3.1. Ubuntu host

- Hermes backend уже развёрнут и работает: `docker compose ps` показывает агентов, control-plane, syncthing.
- Docker + Docker Compose, доступ к `docker.sock` у Control Plane.
- SSH-доступ к Ubuntu (для копирования файлов и перезапуска стека).
- Свободно:
  - **диск**: ~6–8 ГБ под образ `espressif/idf:v5.4.4` + ~2–4 ГБ на build-кэш каждого workspace (минимум 10–15 ГБ суммарно);
  - **RAM**: 2–3 ГБ на время сборки (при 8 ГБ хоста сборки запускать по одной).
- Доступ к Docker Hub. Если Docker Hub заблокирован — настроить прокси Docker или загрузить образ через `docker save`/`docker load` с другой машины.

### 3.2. VPS `otattcounter.ru`

- root/sudo для правки nginx.
- Существующий WebDAV-конфиг с `root /var/www/ota`.
- Действующий ключ `X-OTA-Key` (сейчас в `hermes_backend/.credentials`).
- Для защиты записи: возможность добавить `map` и проверку заголовка для `PUT` (см. шаг 9).

### 3.3. Данные, которые нужно подготовить

- **MAC часов** (Wi-Fi STA MAC), который будет привязан к агенту.
- Список агентов: `agent`, `toma`, `timosha`, `tima` (из `hermes.yaml`).
- Значение `OTA_UPLOAD_KEY` (лучше ротировать текущий `X-OTA-Key`).
- IP/пользователь Ubuntu для `scp`/`ssh`.
- Версия текущей прошивки часов (должна быть меньше bootstrap-версии).

---

## 4. Подготовка исходников на Ubuntu

### 4.1. Создать каталоги

```bash
sudo mkdir -p /opt/hermes_backend/firmware/{base,workspaces,artifacts}
sudo mkdir -p /opt/hermes_backend/firmware/base/smartwatch
sudo mkdir -p /opt/hermes_backend/skills
```

### 4.2. Одноразово скопировать проект с Windows

На Windows (PowerShell): подготовить архив без `build/`, `managed_components/`, `sdkconfig`, `sdkconfig.old`.

```powershell
$src = "C:\dev\ESP32\ESP32S3_SmartWatch_60hz"
$dst = "$env:TEMP\smartwatch_deploy"
Remove-Item -LiteralPath $dst -Recurse -Force -ErrorAction SilentlyContinue
robocopy $src $dst /E /XD build managed_components .git /XF sdkconfig sdkconfig.old
Compress-Archive -Path "$dst\*" -DestinationPath "$env:TEMP\smartwatch_deploy.zip" -Force
scp "$env:TEMP\smartwatch_deploy.zip" <UBUNTU_USER>@<UBUNTU_IP>:/tmp/
```

На Ubuntu:

```bash
sudo apt-get update && sudo apt-get install -y unzip rsync
sudo unzip -o /tmp/smartwatch_deploy.zip -d /opt/hermes_backend/firmware/base/smartwatch
sudo chown -R <ADMIN_USER>:<ADMIN_USER> /opt/hermes_backend/firmware/base/smartwatch
```

Сохранять `dependencies.lock` обязательно: он фиксирует версии managed components.
Если нужна история git — можно один раз скопировать `.git` отдельно:

```bash
# опционально, с Windows:
# scp -r C:\dev\ESP32\ESP32S3_SmartWatch_60hz\.git <UBUNTU_USER>@<UBUNTU_IP>:/opt/hermes_backend/firmware/base/smartwatch/
```

### 4.3. Обновить `sdkconfig.defaults`

В `firmware/base/smartwatch/sdkconfig.defaults` добавить:

```ini
CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y
# CONFIG_MBEDTLS_HARDWARE_AES is not set
```

Проверить, что уже есть:

```ini
CONFIG_ESPTOOLPY_FLASHSIZE_16MB=y
CONFIG_ESPTOOLPY_FLASHMODE_QIO=y
CONFIG_ESPTOOLPY_FLASHFREQ_80M=y
CONFIG_SPIRAM=y
CONFIG_SPIRAM_MODE_OCT=y
CONFIG_SPIRAM_SPEED_80M=y
CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240=y
CONFIG_FREERTOS_HZ=1000
CONFIG_ESP_MAIN_TASK_STACK_SIZE=8192
CONFIG_PARTITION_TABLE_CUSTOM=y
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions.csv"
CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
CONFIG_UNI_DISPLAY_BAND_ROWS=8
CONFIG_UNI_DISPLAY_DMA_BUFFERS=2
```

Не копировать Windows `sdkconfig` в Ubuntu-сборку: конфиг должен генерироваться из `sdkconfig.defaults`. Если нужен эталон — сравнить один раз и перенести недостающие опции в defaults.

### 4.4. Проверить сборку вручную

```bash
docker pull espressif/idf:v5.4.4

docker run --rm \
  -v /opt/hermes_backend/firmware/base/smartwatch:/project \
  -w /project \
  --user 10000:10000 \
  -e HOME=/tmp \
  espressif/idf:v5.4.4 \
  bash -lc '. /opt/esp/idf/export.sh && idf.py build'
```

Если `--user 10000:10000` не подходит (проверить UID агента):

```bash
docker exec hermes-agent-agent id
```

Ожидаемо `uid=10000(hermes) gid=10000(hermes)`. Если UID другой — заменить в команде и в конфиге модуля.

Проверить результат:

```bash
ls -lh /opt/hermes_backend/firmware/base/smartwatch/build/smartwatch_60hz.bin
python3 - <<'PY'
import json
p='/opt/hermes_backend/firmware/base/smartwatch/build/project_description.json'
print(json.load(open(p))['project_version'])
PY
```

Версия должна совпадать с `version.txt`.

**Правило версий (важно):**

- Заводская (factory) версия — третий разряд всегда `0`: `1.3.0`, `1.4.0`,
  `1.5.0`. Это общая база для всех устройств; её меняет разработка/агент в
  базовом репозитории.
- Кастомная (custom) версия — только на основе заводской `X.Y.0`, третий
  разряд `1..N`: `1.3.1`, `1.3.4`. Кастомные прошивки меняются отдельно для
  каждого устройства/агента; на одной заводской базе может быть много разных
  кастомных версий.
- Нельзя менять кастомные прошивки других устройств и нельзя делать заводскую
  версию с `patch > 0` или кастомную с `patch == 0`.

### 4.5. Создать workspace'ы агентов

```bash
for a in agent toma timosha tima; do
  sudo mkdir -p /opt/hermes_backend/firmware/workspaces/$a
  sudo rm -rf /opt/hermes_backend/firmware/workspaces/$a/smartwatch
  sudo cp -a /opt/hermes_backend/firmware/base/smartwatch /opt/hermes_backend/firmware/workspaces/$a/smartwatch
  sudo chown -R 10000:10000 /opt/hermes_backend/firmware/workspaces/$a
done
```

Для MVP можно создать workspace только нужному агенту; остальные — по мере необходимости.

---

## 5. Изменения в `hermes_backend`

Все пути ниже — на Ubuntu в `/opt/hermes_backend`.

### 5.1. `hermes.yaml`

Добавить секцию:

```yaml
firmware:
  enabled: true
  idf_image: espressif/idf:v5.4.4
  workspace_root: /opt/hermes_backend/firmware/workspaces
  base_dir: /opt/hermes_backend/firmware/base/smartwatch
  artifacts_dir: /opt/hermes_backend/firmware/artifacts
  project: smartwatch
  bin_path: build/smartwatch_60hz.bin
  version_file: version.txt
  build_timeout_s: 900
  keep_builds: 10
  fw_uid: 10000
  fw_gid: 10000
  ota_url_base: https://otattcounter.ru/firmware
  default_ota_url: https://otattcounter.ru/smartWatch_60hz.bin
```

### 5.2. `render.py`

Цель — при генерации `docker-compose.yml`:

1. Сгенерировать и сохранить ключи агентов.
2. Передать каждому агенту его `FIRMWARE_API_KEY`.
3. Смонтировать его workspace.
4. Смонтировать общий skill.
5. Передать Control Plane конфиг и ключи.

Фрагмент для `save_env()` (генерация ключей; значения сохраняются в `.env`):

```python
for agent in cfg.get("agents", []):
    aid = agent["id"].upper()
    key = env.get(f"FIRMWARE_API_KEY_{aid}")
    if not key:
        key = secrets.token_hex(24)
        env[f"FIRMWARE_API_KEY_{aid}"] = key
    lines.append(f"FIRMWARE_API_KEY_{aid}={key}")
```

Фрагмент для env контейнера агента:

```python
env_lines.append(f"      - FIRMWARE_API_KEY=${{FIRMWARE_API_KEY_{aid.upper()}:-}}")
```

Фрагмент для volume'ов агента (в цикле по профилям):

```python
volume_lines.append(f"      - ./firmware/workspaces/{aid}:/opt/data/firmware")
volume_lines.append("      - ./skills/smartwatch:/opt/data/hermes-home/skills/smartwatch:ro")
```

Фрагмент для Control Plane:

```python
cp_env.extend([
    "      FIRMWARE_WORKSPACES_DIR: /opt/hermes_backend/firmware/workspaces",
    "      FIRMWARE_BASE_DIR: /opt/hermes_backend/firmware/base/smartwatch",
    "      FIRMWARE_ARTIFACTS_DIR: /opt/hermes_backend/firmware/artifacts",
    "      FIRMWARE_IDF_IMAGE: espressif/idf:v5.4.4",
    "      FIRMWARE_BIN_PATH: build/smartwatch_60hz.bin",
    "      FIRMWARE_VERSION_FILE: version.txt",
    "      FIRMWARE_BUILD_TIMEOUT_S: 900",
    "      FIRMWARE_KEEP_BUILDS: 10",
    "      FIRMWARE_FW_UID: 10000",
    "      FIRMWARE_FW_GID: 10000",
    "      FIRMWARE_OTA_URL_BASE: https://otattcounter.ru/firmware",
    "      FIRMWARE_DEFAULT_OTA_URL: https://otattcounter.ru/smartWatch_60hz.bin",
    "      OTA_UPLOAD_KEY: ${OTA_UPLOAD_KEY:-}",
])
for agent in cfg["agents"]:
    aid = agent["id"].upper()
    cp_env.append(f"      FIRMWARE_API_KEY_{aid}: ${{FIRMWARE_API_KEY_{aid}:-}}")
```

Если `firmware_router.py` не вшивается в образ, добавить volume:

```python
"      - ./control-plane/firmware_router.py:/app/firmware_router.py:ro",
```

После правок:

```bash
cd /opt/hermes_backend
python3 render.py
grep -n "FIRMWARE" .env
grep -n "firmware" docker-compose.yml
```

### 5.3. `hermes_backend/control-plane/firmware_router.py`

Новый модуль FastAPI. Подключение в `main.py`:

```python
from firmware_router import router as firmware_router
app.include_router(firmware_router)
```

И запуск worker'а в `on_startup()`:

```python
from firmware_router import start_firmware_worker
start_firmware_worker()
```

#### 5.3.1. Таблицы

Создать при инициализации БД:

```sql
CREATE TABLE IF NOT EXISTS firmware_devices (
    mac TEXT PRIMARY KEY,
    agent_id TEXT NOT NULL,
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);

CREATE TABLE IF NOT EXISTS firmware_builds (
    id TEXT PRIMARY KEY,
    agent_id TEXT NOT NULL,
    project TEXT NOT NULL,
    mode TEXT NOT NULL,
    status TEXT NOT NULL,
    version TEXT,
    sha256 TEXT,
    log_path TEXT,
    artifact_path TEXT,
    ota_url TEXT,
    error TEXT,
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    finished_at TIMESTAMP
);
```

`firmware_devices` — источник истины для `MAC → agent` (несколько MAC на агента разрешены).

#### 5.3.2. Аутентификация

- `X-Firmware-Key` — ключ конкретного агента.
- Control Plane перебирает env `FIRMWARE_API_KEY_<AID>` и сравнивает через `hmac.compare_digest`.
- По ключу возвращается `agent_id`; клиент не может передать чужой `agent_id`.
- `X-API-Key` (`CONTROL_PLANE_API_KEY`) — только для административных операций (список сборок/принудительная привязка).

#### 5.3.3. API

```text
POST /api/v1/firmware/projects/smartwatch/builds
  Header: X-Firmware-Key
  Body: {"mode":"compile"|"publish","note":"..."}
  → 202 {"build_id":"...","status":"queued"}

GET  /api/v1/firmware/builds/{build_id}
GET  /api/v1/firmware/builds/{build_id}/log
GET  /api/v1/firmware/projects/smartwatch/status
POST /api/v1/firmware/builds/{build_id}/publish   # повторная публикация готового артефакта

POST /api/v1/firmware/devices/bind
  Header: X-Firmware-Key
  Body: {"mac":"XX:XX:XX:XX:XX:XX"}
  → {"agent_id":"...","mac":"..."}

GET  /api/v1/firmware/channel?mac=XX:XX:XX:XX:XX:XX
  → {"agent_id":"...","ota_url":"https://otattcounter.ru/firmware/<agent>/smartWatch_60hz.bin","latest_version":"1.0.17"}
```

`GET /channel` — публичный: он возвращает только публичный URL прошивки и версию. Запись защищена ключами.

#### 5.3.4. Сборка

Очередь `queue.Queue`, один worker, одна сборка одновременно.

Алгоритм `compile`:

1. Проверить, что workspace существует и находится внутри `FIRMWARE_WORKSPACES_DIR/<agent>/smartwatch`.
2. Сгенерировать build-конфиг диагностических логов CUST (файл в `.gitignore`):
   ```bash
   python3 tools/gen_agent_log_config.py \
     --url "https://control.otattcounter.ru/api/v1/agent-dev/logs/ingest"
   ```
   Создаёт `components/uni_agent_log/include/uni_agent_log_config.h`
   (`UNI_AGENT_LOG_ENABLED 1`, URL ingest). В заводской 1.3.0 логирование
   включено по умолчанию и без заголовка (URL ingest по умолчанию); заголовок
   нужен для переопределения URL, `--disable` пишет `UNI_AGENT_LOG_ENABLED 0`.
3. Запустить Docker:
   ```bash
   docker run --rm --name hermes-fw-<agent>-<build_id> \
     -v <workspace>:/project \
     -v <artifacts>/<agent>/<build_id>:/artifacts \
     -w /project \
     --user <fw_uid>:<fw_gid> \
     -e HOME=/tmp \
     -e IDF_TARGET=esp32s3 \
     espressif/idf:v5.4.4 \
     bash -lc 'set -e; . /opt/esp/idf/export.sh; idf.py build'
   ```
4. Считать `build/project_description.json`, проверить `project_version`.
5. Скопировать `build/smartwatch_60hz.bin`, `build/project_description.json`, `sdkconfig` и лог в artifact-dir.
6. Записать SHA256, размер, статус.

Алгоритм `publish`:

1. Прочитать `version.txt` кастомной сборки этого устройства/агента (заводская
   база `X.Y.0` или предыдущая кастомная `X.Y.N`); вычислить `patch+1`: `0 → 1`
   или `N → N+1` (например, `1.3.0 → 1.3.1`, `1.3.1 → 1.3.2`); записать.
   `major`/`minor` при `publish` не менять: новая заводская версия `X.Y.0`
   приходит только из базового репозитория, после чего кастомная нумерация
   этого устройства начинается с `X.Y.1`.
2. Выполнить сборку (см. выше).
3. Проверить версию в `project_description.json` (равна новой), размер `< 0x7F0000` (OTA-раздел).
4. Скачать текущий файл канала (если есть) и сохранить в artifact-dir как `previous.bin`.
5. `PUT` на `https://otattcounter.ru/firmware/<agent>/smartWatch_60hz.bin`:
   ```text
   Content-Type: application/octet-stream
   X-OTA-Key: <OTA_UPLOAD_KEY>
   ```
6. Проверить `GET` (200, `Content-Length` совпадает).
7. Записать `ota_url`, `latest_version`, статус `published`.
8. При ошибке сборки — откатить `version.txt`; при ошибке загрузки — оставить артефакт и статус `built` для повторной публикации.

#### 5.3.5. Привязка MAC

`POST /devices/bind`:

- Нормализовать MAC (нижний регистр, разделитель `:`).
- Если MAC уже привязан к другому агенту — `409`.
- Если привязан к этому же — идемпотентно `200`.
- Записать в `firmware_devices`.

`GET /channel`:

- Нормализовать MAC.
- Найти в `firmware_devices`; если нет — fallback на `agents.device_mac`.
- Если агент не найден — вернуть `default_ota_url`.
- Если у агента есть последняя опубликованная сборка — вернуть `/firmware/<agent>/smartWatch_60hz.bin` и `latest_version`.
- Если сборки нет — вернуть `default_ota_url` (часы остаются на стабильной прошивке).

#### 5.3.6. Dockerfile Control Plane

Если не используется bind-mount `firmware_router.py`, добавить в `control-plane/Dockerfile`:

```dockerfile
COPY firmware_router.py .
```

Образ Control Plane уже содержит `docker` CLI, `httpx`, `sqlite3`; дополнительные пакеты не нужны.

### 5.4. Skill для агентов

Создать:

```text
/opt/hermes_backend/skills/smartwatch/
├── DESCRIPTION.md
└── SKILL.md
```

`DESCRIPTION.md`:

```markdown
SmartWatch firmware editing via Hermes: per-agent workspace, ESP-IDF build,
OTA publish to the agent's own channel.
```

`SKILL.md` — обязательные разделы:

1. Когда использовать: пользователь просит изменить/добавить функционал SmartWatch.
2. Где код: `/opt/data/firmware` (только свой workspace).
3. Обязательные документы: `AGENT.md`, `UI_RULES.md`, `FONTS.md`.
4. Что нельзя: менять `build/`, `managed_components/`, `sdkconfig`, `version.txt` вручную; публиковать чужие каналы; трогать секреты.
5. Команды:
   ```bash
   # compile
   curl -s -X POST "$CONTROL_PLANE_URL/api/v1/firmware/projects/smartwatch/builds" \
     -H "X-Firmware-Key: $FIRMWARE_API_KEY" \
     -H "Content-Type: application/json" \
     -d '{"mode":"compile"}'

   # status
   curl -s "$CONTROL_PLANE_URL/api/v1/firmware/builds/<BUILD_ID>" \
     -H "X-Firmware-Key: $FIRMWARE_API_KEY"

   # publish
   curl -s -X POST "$CONTROL_PLANE_URL/api/v1/firmware/projects/smartwatch/builds" \
     -H "X-Firmware-Key: $FIRMWARE_API_KEY" \
     -H "Content-Type: application/json" \
     -d '{"mode":"publish"}'
   ```
6. Правило: сначала `compile`, затем `publish` после успешной сборки.
7. После `publish` сообщить владельцу версию и попросить нажать `WI-FI OTA → Обновить`.
8. При ошибке сборки прочитать лог, исправить, повторить.

---

## 6. Развёртывание backend-изменений

1. Скопировать/обновить файлы `hermes_backend` на Ubuntu (git pull или `scp`).
2. Сгенерировать конфиги:
   ```bash
   cd /opt/hermes_backend
   python3 render.py
   ```
3. Проверить `.env`:
   ```bash
   grep -E 'FIRMWARE|OTA_UPLOAD' /opt/hermes_backend/.env
   ```
4. Пересоздать контейнеры:
   ```bash
   sg docker -c "docker compose up -d --force-recreate hermes-control-plane hermes-agent-agent hermes-agent-toma hermes-agent-timosha hermes-agent-tima"
   ```
5. Проверить Control Plane:
   ```bash
   sg docker -c "docker logs -f hermes-control-plane"
   curl -s http://127.0.0.1:8001/docs >/dev/null && echo OK
   ```
6. Проверить, что агент видит workspace и ключ:
   ```bash
   sg docker -c "docker exec hermes-agent-agent sh -lc 'id; echo \$HERMES_AGENT_ID; test -w /opt/data/firmware && echo WORKSPACE_OK; ls /opt/data/hermes-home/skills'"
   ```
7. Проверить, что Control Plane видит docker:
   ```bash
   sg docker -c "docker exec hermes-control-plane docker ps"
   ```

---

## 7. Привязка MAC к агенту

Владелец сообщает своему агенту MAC часов. Агент вызывает:

```bash
curl -s -X POST "$CONTROL_PLANE_URL/api/v1/firmware/devices/bind" \
  -H "X-Firmware-Key: $FIRMWARE_API_KEY" \
  -H "Content-Type: application/json" \
  -d '{"mac":"XX:XX:XX:XX:XX:XX"}'
```

Проверка снаружи:

```bash
curl -s "https://control.otattcounter.ru/api/v1/firmware/channel?mac=XX:XX:XX:XX:XX:XX" | python3 -m json.tool
```

Ожидаемо: `agent_id` нужного агента и `ota_url` его канала.
Если у агента ещё нет опубликованной сборки, вернётся `default_ota_url`.

Административная привязка (если нужно принудительно переназначить MAC):

```bash
curl -s -X POST "https://control.otattcounter.ru/api/v1/firmware/devices/bind" \
  -H "X-API-Key: <CONTROL_PLANE_API_KEY>" \
  -H "Content-Type: application/json" \
  -d '{"mac":"XX:XX:XX:XX:XX:XX","agent_id":"agent"}'
```

Эндпоинт для администратора нужно реализовать отдельно (проверка `X-API-Key`).

---

## 8. Изменения в прошивке SmartWatch (канал по MAC)

### 8.1. `components/uni_wifi/uni_wifi.cpp`

Добавить:

- константу Control Plane:
  ```cpp
  constexpr const char *CHANNEL_URL =
      "https://control.otattcounter.ru/api/v1/firmware/channel";
  ```
- получение MAC:
  ```cpp
  esp_wifi_get_mac(WIFI_IF_STA, mac);
  snprintf(mac_str, sizeof(mac_str),
           "%02x:%02x:%02x:%02x:%02x:%02x",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  ```
- резолвинг URL с приоритетом:
  1. NVS `settings/ota_url` — если задан вручную, использовать его;
  2. `GET CHANNEL_URL?mac=<mac>` — разобрать `ota_url` из JSON;
  3. `DEFAULT_OTA_URL` — fallback.

Вызов выполнять в `ota_task()` после успешного подключения Wi-Fi и **до** `perform_ota()`.
Не перезаписывать пользовательский `ota_url`; канал хранить в отдельной переменной (и, при желании, в NVS `ota_channel_url` для отображения).

Требования:

- HTTPS через `esp_crt_bundle_attach`.
- Таймаут 10–15 с.
- При любой ошибке — fallback на `DEFAULT_OTA_URL`.
- Разбор JSON: cJSON (компонент `json`) или минимальный парсер `"ota_url"`.
- Если добавляется cJSON — подключить компонент `json` в CMake.
- Проверить стек OTA-задачи; при необходимости увеличить (например, до 12 КБ).
- Освободить HTTP-клиент до запуска OTA.

### 8.2. `components/uni_ui/apps/app_wifi.cpp`

Рекомендуется показать в экране `WI-FI OTA`:

- MAC часов;
- выбранный канал (URL или agent_id);
- текущую и серверную версию (уже есть).

Это ускоряет диагностику.

### 8.3. Bootstrap-прошивка

Порядок первого обновления:

1. Собрать прошивку с поддержкой MAC-канала.
2. Установить заводскую версию `X.Y.0` (выше текущей, например `1.3.0`;
   `1.0.16` в старых заметках — устаревший пример кастомной нумерации;
   заводская всегда с `.0`).
3. Опубликовать её **один раз** в глобальный файл:
   ```bash
   curl -X PUT -T build/smartwatch_60hz.bin \
     -H "Content-Type: application/octet-stream" \
     -H "X-OTA-Key: <OTA_UPLOAD_KEY>" \
     https://otattcounter.ru/smartWatch_60hz.bin
   ```
   (ключ теперь проверяется nginx; без него будет 403.)
4. На часах: `WI-FI OTA → Обновить` → reboot.
5. После reboot прошивка при следующем OTA сама запросит канал по MAC.
6. Все последующие кастомные сборки публиковать только через API в `/firmware/<agent>/...`.

Примечание: другие часы, если нажмут OTA, получат только этот общий bootstrap (инфраструктурное обновление). Кастомные изменения им недоступны, пока их MAC не привязан к агенту с собственной сборкой.

### 8.4. CUST и диагностические логи

В заводской 1.3.0 и custom-прошивках есть приложение **CUST** и компонент
`components/uni_agent_log/` для разбора проблем запуска/работы новой прошивки.
Подробный runbook по серверу и странице — `docs/AGENT_DEV_PAGE_DEPLOY.md`
(разделы 5.5, 6.10, 9.7, 10.5).

Правила:

- В обычной работе Wi‑Fi не поднимается; перехват ESP_LOG идёт в RAM-буфер
  (PSRAM) + компактный журнал в существующей NVS (`namespace crashlog`, без
  изменения `partitions.csv`). Журнал переживает падение/перезагрузку
  (хвост логов прошлого запуска + `RESET reason=...`), но не хранит
  panic-backtrace ROM и может терять последние ~0.5–1 с до падения.
- В CUST есть:
  - кнопка **`КАСТОМНАЯ ПРОШИВКА`** — custom OTA с прогрессом (по сохранённым
    в `WI-FI OTA` credentials; если их нет — подсказка настроить Wi‑Fi);
  - кнопка/тумблер **`ДИАГНОСТИКА ЛОГОВ`** — запускает сессию: подключение
    Wi‑Fi по сохранённым credentials, отправка RAM-буфера (включая `prev=true`)
    и live-батчей на `POST https://control.otattcounter.ru/api/v1/agent-dev/logs/ingest`.
- Сессия диагностики работает в фоне после выхода из CUST, авто-стоп через
  10 минут или по кнопке; после остановки Wi‑Fi гасится (через
  `uni_wifi_keepalive_acquire/release`).
- Ingest не требует ключа: агент определяется по MAC из `firmware_devices`
  (непривязанный MAC → 403, часы повторяют с backoff). MAC привязывается
  через `/api/v1/agent-dev/macs/bind` или `/api/v1/firmware/devices/bind`.
- В заводской 1.3.0 логирование включено по умолчанию (без заголовка,
  ingest URL по умолчанию). `tools/gen_agent_log_config.py` вызывается в build
  worker (см. 5.3.4) для переопределения URL; `--disable` пишет
  `UNI_AGENT_LOG_ENABLED 0`.
- Логи доступны агенту через `X-Firmware-Key`: `GET /api/v1/agent-dev/logs`,
  `GET /api/v1/agent-dev/logs/devices`, `GET /api/v1/agent-dev/logs/stream`
  (SSE, `curl -N`). Не логировать пароли/токены.

---

## 9. Защита OTA на VPS (обязательно)

Сейчас WebDAV принимает `PUT` без проверки. Для изоляции каналов это нужно закрыть.

### 9.1. Найти конфиг

Обычно `otattcounter.ru` server block с `root /var/www/ota` находится в:

```text
/etc/nginx/nginx.conf
или
/etc/nginx/sites-enabled/otattcounter.ru
```

### 9.2. Добавить `map` в `http {}`

```nginx
map $http_x_ota_key $ota_write_allowed {
    default 0;
    "<OTA_UPLOAD_KEY>" 1;
}
```

`<OTA_UPLOAD_KEY>` — новый случайный ключ; он же должен быть в `.env` на Ubuntu как `OTA_UPLOAD_KEY`.

### 9.3. Проверка для PUT в WebDAV `location /`

```nginx
location / {
    autoindex on;
    dav_methods PUT DELETE MKCOL COPY MOVE;
    create_full_put_path on;
    dav_access user:rw group:rw all:r;

    if ($request_method = PUT) {
        if ($ota_write_allowed = 0) {
            return 403;
        }
    }
}
```

Если в конфиге есть вложенный `location ~ ^/(nginx-status|nginx-health)`, оставить его как есть; проверку PUT разместить в родительском `location /`.

Альтернатива: `limit_except GET { auth_basic ...; }` с отдельным `.htpasswd`; тогда Control Plane использует basic-auth вместо `X-OTA-Key`.

### 9.4. Применить и проверить

```bash
sudo nginx -t
sudo systemctl reload nginx
```

Проверка:

```bash
# GET работает без ключа
curl -I https://otattcounter.ru/smartWatch_60hz.bin

# PUT без ключа → 403
curl -i -X PUT -T /tmp/test.bin https://otattcounter.ru/firmware/test/test.bin

# PUT с ключом → 201/204
curl -i -X PUT -T /tmp/test.bin \
  -H "X-OTA-Key: <OTA_UPLOAD_KEY>" \
  https://otattcounter.ru/firmware/test/test.bin
```

После проверки удалить тестовый файл:

```bash
curl -i -X DELETE -H "X-OTA-Key: <OTA_UPLOAD_KEY>" https://otattcounter.ru/firmware/test/test.bin
```

### 9.5. Обновить ключ в окружении

- Ubuntu `.env`: `OTA_UPLOAD_KEY=<new>`
- `hermes_backend/.credentials` (для Windows-скриптов и генераторов): `X-OTA-Key: <new>`
- Перезапустить Control Plane:
  ```bash
  cd /opt/hermes_backend
  sg docker -c "docker compose up -d --force-recreate hermes-control-plane"
  ```

---

## 10. Первый сквозной тест

1. Привязать MAC часов к агенту (шаг 7).
2. Открыть чат с агентом (Telegram/dashboard) и попросить небольшое изменение, например: «Добавь на экран настроек отображение версии прошивки».
3. Агент:
   - читает `AGENT.md`/`UI_RULES.md`;
   - правит файлы в `/opt/data/firmware`;
   - вызывает `compile`;
   - после успеха вызывает `publish`.
4. Control Plane:
   - поднимает версию (например, 1.0.17);
   - собирает;
   - публикует в `https://otattcounter.ru/firmware/<agent>/smartWatch_60hz.bin`.
5. Проверить снаружи:
   ```bash
   curl -I https://otattcounter.ru/firmware/<agent>/smartWatch_60hz.bin
   curl -s "https://control.otattcounter.ru/api/v1/firmware/channel?mac=<MAC>" | python3 -m json.tool
   ```
6. На часах: `WI-FI OTA → Обновить` → прогресс → reboot.
7. Убедиться, что изменение видно и версия новая.

---

## 11. Эксплуатация

### 11.1. Статус и логи

```bash
# последние сборки агента
curl -s "$CONTROL_PLANE_URL/api/v1/firmware/projects/smartwatch/status" \
  -H "X-Firmware-Key: $FIRMWARE_API_KEY"

# лог сборки
curl -s "$CONTROL_PLANE_URL/api/v1/firmware/builds/<BUILD_ID>/log" \
  -H "X-Firmware-Key: $FIRMWARE_API_KEY"

# логи Control Plane
sg docker -c "docker logs --tail=200 hermes-control-plane"
```

### 11.2. Повторная публикация

Если сборка успешна, а PUT не удался:

```bash
curl -s -X POST "$CONTROL_PLANE_URL/api/v1/firmware/builds/<BUILD_ID>/publish" \
  -H "X-Firmware-Key: $FIRMWARE_API_KEY"
```

### 11.3. Откат

- **Автоматический runtime-rollback**: bootloader (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`) + подтверждение в `main.cpp`. Если новая прошивка не подтвердилась — вернётся предыдущая.
- **Ручной откат кода**: в workspace агента checkout/копия предыдущего состояния, затем `publish` (версия автоматически станет выше), часы обновятся на «старый код с новым номером».
- Артефакты предыдущих сборок и `previous.bin` хранятся в `/opt/hermes_backend/firmware/artifacts/<agent>/`.

### 11.4. Обновление базовой версии

При выходе новой стабильной версии:

1. Обновить `/opt/hermes_backend/firmware/base/smartwatch`.
2. При необходимости разложить изменения по workspace'ам агентов вручную (копии независимы).
3. Для новых агентов использовать обновлённый base.

### 11.5. Очистка

Держать последние `keep_builds` сборок на агента; удалять старые каталоги artifacts и build-кэши при нехватке диска. Не удалять последнюю опубликованную сборку и `previous.bin`.

### 11.6. Бэкап

- `/opt/hermes_backend/firmware/base`
- `/opt/hermes_backend/firmware/workspaces`
- `/opt/hermes_backend/firmware/artifacts`
- `/opt/hermes_backend/data/agents.db`
- `.env` (секреты; хранить защищённо)

---

## 12. Troubleshooting

| Симптом | Причина | Решение |
|---|---|---|
| `docker pull espressif/idf:v5.4.4` не идёт | Docker Hub недоступен | Настроить proxy для Docker или загрузить образ `docker save`/`load` с другой машины |
| Сборка падает на managed components | Нет сети/прокси, неверный lock | Проверить `dependencies.lock`, сеть контейнера, прокси; не удалять lock |
| `idf.py: command not found` | Не выполнен export | В команде: `. /opt/esp/idf/export.sh && idf.py build` |
| `Permission denied` в workspace | UID не совпадает | `docker exec hermes-agent-agent id`; выставить `fw_uid/fw_gid` или `chown -R 10000:10000` |
| Control Plane не может запустить Docker | Нет доступа к socket/группе | Проверить `/var/run/docker.sock`, `docker exec hermes-control-plane docker ps`, группу docker |
| PUT возвращает 403 | Нет/неверный `X-OTA-Key` | Сверить ключ в `.env` и `map` nginx; `nginx -t`; reload |
| PUT 404/409 | Нет директории или WebDAV | Проверить `create_full_put_path on`, права на `/var/www/ota` |
| Часы пишут «ПОСЛЕДНЯЯ ВЕРСИЯ» | Версия не выше текущей | Проверить `version.txt`, `project_description.json`, remote bin |
| Часы 404 на канале | Для агента нет опубликованной сборки | Опубликовать сборку или проверить `GET /channel`; fallback должен вернуть default |
| `/channel` возвращает не того агента | MAC привязан неверно | Перепривязать MAC администратором; проверить нормализацию |
| Агент не видит `/opt/data/firmware` | Нет volume в compose | Проверить `render.py`, `docker-compose.yml`, пересоздать контейнер |
| Агент получает 401/403 от API | Неверный `FIRMWARE_API_KEY` | Проверить env контейнера и `.env`; пересоздать контейнер |
| `OCI runtime exec failed`/нет места | Диск/образ | Освободить диск, удалить старые build/artifacts |

---

## 13. Чек-лист приёмки

- [ ] На Ubuntu созданы `firmware/{base,workspaces,artifacts}`, workspace'ы принадлежат UID агента.
- [ ] В `sdkconfig.defaults` добавлены `MBEDTLS_EXTERNAL_MEM_ALLOC` и отключён hardware AES.
- [ ] Ручная сборка `espressif/idf:v5.4.4` проходит, bin и версия совпадают.
- [ ] `render.py` генерирует ключи, env и volume'ы; контейнеры пересозданы.
- [ ] Control Plane видит docker и запускает сборку.
- [ ] Агент видит свой workspace и skill; compile работает.
- [ ] Публикация идёт в `/firmware/<agent>/smartWatch_60hz.bin`, не в чужой путь.
- [ ] MAC привязан к агенту; `/channel` возвращает правильный URL.
- [ ] Bootstrap 1.0.16 установлен на часы; последующий OTA резолвит персональный канал.
- [ ] Кастомная сборка одного агента не видна часам другого агента.
- [ ] PUT на VPS без `X-OTA-Key` возвращает 403; GET работает.
- [ ] Runtime-rollback проверен (опционально: прошивка, падающая до подтверждения).
- [ ] Бэкап base/workspaces/artifacts/agents.db настроен.

---

## 14. Ограничения текущего этапа

- OTA на часах запускается **вручную**; авто-OTA не входит.
- BLE-настройка канала не используется; канал определяется по MAC.
- Один агент может иметь несколько часов (таблица `firmware_devices`), но UI управления устройствами пока нет.
- Ключ `X-Firmware-Key` хранится в env контейнера агента; при ротации ключей нужно обновлять `.env`, `render.py` и пересоздавать контейнеры.
- Публичный `/channel` позволяет узнать `agent_id` по MAC; это не секрет, но при необходимости позже добавить подпись/токен устройства.
