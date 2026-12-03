# AI_Agent — план интеграции Hermes Agent и Ollama
#Deprecated не соответствует текущей реализации 
> **Статус:** MVP v0.2 — до 4 Docker-контейнеров Hermes Agent на клиента, облачная Ollama, Telegram-бот в последнюю очередь.  
> **Целевое устройство:** ESP32-S3 Brookesia SMART TTCReferree.  
> **Документ:** `docs/hermes_agent_plan.md`  
> **Дата:** 2026-09-10
> **Скрипты развёртывания:** `hermes_backend/setup_vps.sh` и `hermes_backend/setup_ubuntu.sh`

---

## 1. Цель проекта

Создать в прошивке часов новое приложение **AI_Agent**, которое:

1. Генерирует ссылки-приглашения в виде QR-кода.
2. Ссылка ведёт на персонального Hermes Agent, развёрнутого в Docker на домашнем Ubuntu 26.
3. Hermes Agent подключён к облачной LLM Ollama.
4. Доступ к агенту осуществляется через VPS `otattcounter.ru` через FRP-туннель.
5. Telegram-бот добавляется в последнюю очередь, после рабочего HTTP/QR flow.

---

## 2. Архитектура

```text
┌─────────────────────────────────────────────────────────────────┐
│                     ESP32-S3 (Brookesia)                       │
│                                                                 │
│  ┌─────────────────┐     ┌─────────────────┐                     │
│  │ AI_Agent app    │     │ watch_face_     │                     │
│  │ - QR-code       │     │ digits_app      │                     │
│  │ - provision     │     │ - Telegram      │                     │
│  │   request       │     │   messages      │                     │
│  └────────┬────────┘     └─────────────────┘                     │
│           │ Wi-Fi                                             │
└───────────┼─────────────────────────────────────────────────────┘
            │ HTTPS
            ▼
┌─────────────────────────────────────────────────────────────────┐
│  VPS otattcounter.ru                                            │
│  ┌──────────────────────────────────────────────────────────┐   │
│  │  Nginx (HTTPS, Let's Encrypt)                            │   │
│  │  - /agent/agent1/*  → FRP tunnel                         │   │
│  │  - /api/v1/*        → Control Plane API                  │   │
│  └───────────────────────┬──────────────────────────────────┘   │
│  ┌───────────────────────▼──────────────────────────────────┐   │
│  │  FRP server (frps) :7000                                  │   │
│  └───────────────────────┬──────────────────────────────────┘   │
└──────────────────────────┼────────────────────────────────────┘
                           │ FRP-туннель (outbound с Ubuntu)
                           ▼
┌─────────────────────────────────────────────────────────────────┐
│  Домашний Ubuntu 26 (Intel i5, 8 GB RAM)                        │
│  ┌──────────────────────────────────────────────────────────┐   │
│  │  Docker network: hermes-net                               │   │
│  │                                                          │   │
│  │  ┌──────────────────┐  ┌──────────────────┐            │   │
│  │  │ hermes-agent-1   │  │ Control Plane    │            │   │
│  │  │ - Hermes Agent   │  │ API (FastAPI)    │            │   │
│  │  │ - profiles/roles │  │ - SQLite state   │            │   │
│  │  │ - Telegram (potom)│  │ - docker.sock    │            │   │
│  │  │ - HTTP API :8377 │  │ - port :8001     │            │   │
│  │  └────────┬─────────┘  └────────┬─────────┘            │   │
│  │           │                     │                      │   │
│  │           └───────┬─────────────┘                      │   │
│  │                   │ Docker volume                        │   │
│  │                   ▼                                    │   │
│  │        hermes-agent-1-data:/root/.hermes                │   │
│  │                                                          │   │
│  │  ┌──────────────────┐  ┌──────────────────┐            │   │
│  │  │ FRP client (frpc)│  │ SQLite messages  │            │   │
│  │  └──────────────────┘  └──────────────────┘            │   │
│  └──────────────────────────────────────────────────────────┘   │
│                                                                 │
│  Внешний endpoint: https://ollama.cloud                         │
│  Token: хранится в credentials_hermes.txt (не коммитится)      │
└─────────────────────────────────────────────────────────────────┘
```

---

## 3. Принципы

- **Один клиент = один Docker-контейнер Hermes Agent.**
- Hermes Agent сам оркестрирует роли/профили внутри одного процесса (по методологии `smfworks/hermes-ai-team`).
- Ollama работает в облаке, домашний ПК не тратит RAM на LLM.
- Telegram-бот — последний этап, после проверки HTTP/QR flow.
- Все credentials хранятся в `credentials_hermes.txt` и **не коммитятся**.

---

## 4. Backend

### 4.1. VPS — FRP server + Nginx

#### 4.1.1. FRP server (`frps`)

Установка:

```bash
wget https://github.com/fatedier/frp/releases/download/v0.61.1/frp_0.61.1_linux_amd64.tar.gz
tar -xzf frp_0.61.1_linux_amd64.tar.gz
sudo cp frp_0.61.1_linux_amd64/frps /usr/local/bin/
sudo mkdir -p /etc/frp
```

`/etc/frp/frps.toml`:

```toml
bindPort = 7000
auth.method = "token"
auth.token = "<FRP_SECRET>"
```

> `<FRP_SECRET>` — длинный случайный пароль, одинаковый на VPS и Ubuntu.

systemd-сервис `/etc/systemd/system/frps.service`:

```ini
[Unit]
Description=FRP Server
After=network.target

[Service]
Type=simple
ExecStart=/usr/local/bin/frps -c /etc/frp/frps.toml
Restart=on-failure

[Install]
WantedBy=multi-user.target
```

Запуск:

```bash
sudo systemctl daemon-reload
sudo systemctl enable --now frps
```

#### 4.1.2. Nginx — location для agent и API

Фрагмент конфигурации `nginx.conf` или `sites-enabled/otattcounter.ru`:

```nginx
server {
    listen 443 ssl http2;
    server_name otattcounter.ru;

    # SSL Let's Encrypt
    ssl_certificate     /etc/letsencrypt/live/otattcounter.ru/fullchain.pem;
    ssl_certificate_key /etc/letsencrypt/live/otattcounter.ru/privkey.pem;

    # Hermes agent HTTP API (FRP tunnel from home)
    location /agent/agent1/ {
        proxy_pass http://127.0.0.1:8377/;
        proxy_http_version 1.1;
        proxy_set_header Host $host;
        proxy_set_header X-Real-IP $remote_addr;
        proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;
        proxy_set_header X-Forwarded-Proto $scheme;
    }

    # Control Plane API (FRP tunnel from home)
    location /api/v1/ {
        proxy_pass http://127.0.0.1:8001/;
        proxy_http_version 1.1;
        proxy_set_header Host $host;
        proxy_set_header X-Real-IP $remote_addr;
        proxy_set_header Content-Type $content_type;
    }
}
```

Перезапуск:

```bash
sudo nginx -t
sudo systemctl reload nginx
```

### 4.2. Ubuntu 26 — Docker + FRP client + Control Plane

#### 4.2.1. FRP client (`frpc`)

`/etc/frp/frpc.toml`:

```toml
serverAddr = "otattcounter.ru"
serverPort = 7000
auth.method = "token"
auth.token = "<FRP_SECRET>"

[[proxies]]
name = "agent1"
type = "http"
localPort = 8377
customDomains = ["otattcounter.ru"]

[[proxies]]
name = "control-plane"
type = "http"
localPort = 8001
customDomains = ["otattcounter.ru"]
```

systemd-сервис аналогично `frps`.

#### 4.2.2. Docker-образ Hermes Agent

Файловая структура на Ubuntu:

```text
/opt/hermes-agents/
├── docker-compose.yml
├── hermes-agent/
│   ├── Dockerfile
│   └── entrypoint.sh
└── control-plane/
    ├── Dockerfile
    ├── main.py
    ├── requirements.txt
    └── start.sh
```

`Dockerfile` для Hermes Agent (на основе официального репозитория):

```dockerfile
FROM python:3.11-slim

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y \
    git curl ripgrep ffmpeg \
    nodejs npm \
    && rm -rf /var/lib/apt/lists/*

# Install uv
RUN curl -LsSf https://astral.sh/uv/install.sh | sh
ENV PATH="/root/.local/bin:${PATH}"

WORKDIR /app
RUN git clone https://github.com/nousresearch/hermes-agent.git /app/hermes-agent
WORKDIR /app/hermes-agent

# Install Hermes Agent
RUN uv pip install -e ".[all]" --system

# Copy custom profiles/roles from hermes-ai-team methodology (optional later)
# COPY profiles/ /root/.hermes/profiles/

COPY entrypoint.sh /entrypoint.sh
RUN chmod +x /entrypoint.sh

ENV HERMES_HOME=/root/.hermes
ENV OLLAMA_BASE_URL=https://ollama.cloud
ENV MODEL_PROVIDER=ollama

EXPOSE 8377
EXPOSE 8000

ENTRYPOINT ["/entrypoint.sh"]
```

`entrypoint.sh`:

```bash
#!/bin/bash
set -e

# Ensure Hermes home exists
mkdir -p "$HERMES_HOME"

# Run Hermes peer/gateway server on :8377
exec hermes serve --host 0.0.0.0 --port 8377
```

> Примечание: точная CLI-команда `hermes serve` должна быть проверена в коде Hermes Agent. Альтернативы: `hermes gateway start`, `hermes api-server`, или Python-скрипт, запускающий внутренний сервер. Параметры уточняются при первом запуске.

#### 4.2.3. docker-compose.yml

```yaml
version: "3.8"

services:
  hermes-agent-1:
    build: ./hermes-agent
    container_name: hermes-agent-1
    restart: unless-stopped
    environment:
      - HERMES_HOME=/root/.hermes
      - OLLAMA_BASE_URL=https://ollama.cloud
      - MODEL_PROVIDER=ollama
      - OLLAMA_API_KEY=${OLLAMA_API_KEY}
      # Telegram добавляется позже:
      # - TELEGRAM_BOT_TOKEN=${TELEGRAM_BOT_TOKEN_1}
    volumes:
      - hermes-agent-1-data:/root/.hermes
    ports:
      - "8377:8377"
    networks:
      - hermes-net

  control-plane:
    build: ./control-plane
    container_name: hermes-control-plane
    restart: unless-stopped
    environment:
      - DATABASE_URL=sqlite:///data/agents.db
      - FRP_SECRET=${FRP_SECRET}
      - HERMES_IMAGE=hermes-agents-hermes-agent-1
    volumes:
      - /var/run/docker.sock:/var/run/docker.sock:ro
      - control-plane-data:/app/data
    ports:
      - "8001:8000"
    networks:
      - hermes-net

networks:
  hermes-net:
    driver: bridge

volumes:
  hermes-agent-1-data:
  control-plane-data:
```

`.env` файл на Ubuntu (не коммитится):

```bash
OLLAMA_API_KEY=0c255dbd37f54717adb0675af24ae61a.FmArxzyJmU-GqvCya3fy0JVt
FRP_SECRET=<FRP_SECRET>
# TELEGRAM_BOT_TOKEN_1=<token>
```

### 4.3. Control Plane API

#### 4.3.1. Стек

- Python 3.11
- FastAPI
- SQLite (state agents/tokens)
- Docker SDK for Python (управление контейнерами)

#### 4.3.2. Endpoint-ы MVP

| Method | Path | Назначение |
|--------|------|------------|
| `POST` | `/api/v1/provision` | Создать/зарезервировать `agent1`, вернуть URL + token |
| `GET`  | `/api/v1/agents/{agent_id}` | Статус агента |
| `GET`  | `/api/v1/agents/{agent_id}/health` | Проверка доступности агента |
| `POST` | `/api/v1/agents/{agent_id}/reset-token` | Сбросить token и вернуть новый QR-URL |

#### 4.3.3. Пример `POST /api/v1/provision`

Запрос от ESP32:

```json
{
  "device_mac": "A1:B2:C3:D4:E5:F6",
  "device_name": "ttc-watch-001"
}
```

Ответ:

```json
{
  "agent_id": "agent1",
  "agent_url": "https://otattcounter.ru/agent/agent1",
  "token": "ttc_a1b2c3d4e5f6789012345678abcdef",
  "created": true,
  "status": "running"
}
```

#### 4.3.4. Логика provision

1. Проверить, существует ли Docker-контейнер `hermes-agent-1`.
2. Если нет — создать volume и запустить контейнер.
3. Сгенерировать token: `ttc_` + 32 hex символа.
4. Сохранить в SQLite: `agent_id`, `device_mac`, `device_name`, `token`, `created_at`, `status`.
5. Проверить healthcheck контейнера.
6. Вернуть URL + token.

#### 4.3.5. Структура SQLite

```sql
CREATE TABLE agents (
    agent_id TEXT PRIMARY KEY,
    device_mac TEXT,
    device_name TEXT,
    token TEXT NOT NULL,
    status TEXT DEFAULT 'created',
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);

CREATE UNIQUE INDEX idx_agents_token ON agents(token);
CREATE INDEX idx_agents_mac ON agents(device_mac);
```

#### 4.3.6. Пример кода FastAPI

```python
from fastapi import FastAPI, HTTPException
from pydantic import BaseModel
import sqlite3
import hashlib
import uuid
import docker
import os

app = FastAPI()
client = docker.from_env()
DB_PATH = "/app/data/agents.db"

def get_db():
    conn = sqlite3.connect(DB_PATH)
    conn.row_factory = sqlite3.Row
    return conn

class ProvisionRequest(BaseModel):
    device_mac: str
    device_name: str | None = None

@app.post("/api/v1/provision")
def provision(req: ProvisionRequest):
    agent_id = "agent1"
    token = f"ttc_{hashlib.sha256(uuid.uuid4().bytes).hexdigest()[:32]}"

    # Ensure DB
    conn = get_db()
    conn.execute('''
        CREATE TABLE IF NOT EXISTS agents (
            agent_id TEXT PRIMARY KEY,
            device_mac TEXT,
            device_name TEXT,
            token TEXT NOT NULL,
            status TEXT DEFAULT 'created',
            created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
            updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP
        )
    ''')

    # Start container if not exists
    try:
        container = client.containers.get(f"hermes-agent-{agent_id}")
        if container.status != "running":
            container.start()
    except docker.errors.NotFound:
        client.containers.run(
            image=os.environ["HERMES_IMAGE"],
            name=f"hermes-agent-{agent_id}",
            detach=True,
            restart_policy={"Name": "unless-stopped"},
            environment={
                "HERMES_HOME": "/root/.hermes",
                "OLLAMA_BASE_URL": "https://ollama.cloud",
                "MODEL_PROVIDER": "ollama",
                "OLLAMA_API_KEY": os.environ["OLLAMA_API_KEY"],
            },
            volumes={f"hermes-agent-{agent_id}-data": {"bind": "/root/.hermes", "mode": "rw"}},
            network="hermes-agents_hermes-net",
            ports={"8377/tcp": ("0.0.0.0", 8377)},
        )

    # Store in DB
    conn.execute('''
        INSERT INTO agents (agent_id, device_mac, device_name, token, status)
        VALUES (?, ?, ?, ?, 'running')
        ON CONFLICT(agent_id) DO UPDATE SET
            device_mac=excluded.device_mac,
            device_name=excluded.device_name,
            token=excluded.token,
            status='running',
            updated_at=CURRENT_TIMESTAMP
    ''', (agent_id, req.device_mac, req.device_name or "", token))
    conn.commit()
    conn.close()

    return {
        "agent_id": agent_id,
        "agent_url": f"https://otattcounter.ru/agent/{agent_id}",
        "token": token,
        "created": True,
        "status": "running",
    }

@app.get("/api/v1/agents/{agent_id}")
def get_agent(agent_id: str):
    conn = get_db()
    row = conn.execute("SELECT * FROM agents WHERE agent_id = ?", (agent_id,)).fetchone()
    conn.close()
    if not row:
        raise HTTPException(status_code=404, detail="Agent not found")
    return dict(row)
```

> Это MVP-код. В production нужно добавить авторизацию Control Plane API (API key), логирование, retry и idempotency.

### 4.4. Hermes Agent + Ollama

#### 4.4.1. Проверка подключения к Ollama

Внутри контейнера:

```bash
hermes config get model
hermes config set model ollama:llama3.2
hermes chat -q "Hello, confirm you work."
```

Или напрямую через curl:

```bash
curl https://ollama.cloud/api/tags \
  -H "Authorization: Bearer 0c255dbd37f54717adb0675af24ae61a.FmArxzyJmU-GqvCya3fy0JVt"
```

#### 4.4.2. Профили/роли (после MVP)

После рабочего HTTP-flow можно добавить профили по методологии `smfworks/hermes-ai-team`:

```bash
hermes profile create search
hermes profile create cron
hermes profile create lawyer
hermes profile create general
```

Каждый профиль получает свой `SOUL.md` в `/root/.hermes/profiles/<name>/SOUL.md`.

---

## 5. ESP32 — приложение AI_Agent

### 5.1. Компонент

```text
components/hermes_agent_app/
├── hermes_agent_app.hpp
├── hermes_agent_app.cpp
├── hermes_agent_app_icon.c
├── assets/
│   ├── gen_icon.py
│   └── hermes_icon_95_95.c
├── lv_qrcode_widget.h      # можно переиспользовать из selector_prx_app
├── lv_qrcode_widget.c
└── CMakeLists.txt
```

### 5.2. UI-экраны

| Экран | Описание |
|-------|----------|
| `MAIN` | Кнопки «Создать агента» / «Показать мой QR» |
| `LOADING` | Индикатор подключения Wi-Fi / provisioning |
| `QR` | Полноэкранный QR-код + URL |
| `ERROR` | Сообщение об ошибке + кнопка повтора |

### 5.3. Алгоритм

1. При входе — вызвать `wifi_station_init()` с SSID/password из NVS (ленивая инициализация).
2. Проверить NVS: если `hermes_agent_id` и `hermes_token` есть — показать QR.
3. Иначе по кнопке:
   - Получить MAC-адрес устройства.
   - `POST https://otattcounter.ru/api/v1/provision`.
   - Сохранить `agent_id`, `token`, `url` в NVS.
   - Показать QR.

### 5.4. QR-код

Содержимое QR:

```text
https://otattcounter.ru/agent/agent1?token=ttc_xxxxxxxx
```

Рендеринг через `lv_qrcode` (уже используется в `selector_prx_app`).

### 5.5. Зависимости CMakeLists.txt

```cmake
idf_component_register(
    SRCS
        hermes_agent_app.cpp
        lv_qrcode_widget.c
        assets/hermes_icon_95_95.c
    INCLUDE_DIRS .
    REQUIRES
        brookesia_core
        lvgl
        nvs_flash
        esp_wifi
        waveshare__esp32_s3_touch_amoled_2_06
        wifi_station
        esp_http_client
        esp-tls
        json
    WHOLE_ARCHIVE
)

target_include_directories(${COMPONENT_LIB} PUBLIC
    "${PROJECT_DIR}/main"
    "${PROJECT_DIR}/components/wifi_ota_app"
)
```

### 5.6. Регистрация в проекте

- Добавить `./components/hermes_agent_app` в `CMakeLists.txt` (root).
- В `main/main.cpp`:
  - `#include "../components/hermes_agent_app/hermes_agent_app.hpp"`
  - `HermesAgentApp::requestInstance();`
  - Добавить `WATCH_FACE_AI_AGENT` в `settings_storage` (если нужен auto-resume).

### 5.7. NVS keys

| Key | Тип | Описание |
|-----|-----|----------|
| `hermes_agent_id` | string | `agent1` |
| `hermes_token` | string | `ttc_...` |
| `hermes_url` | string | `https://otattcounter.ru/agent/agent1` |

Добавить в `components/wifi_ota_app/settings_storage.hpp` и `settings_storage.cpp`.

---

## 6. Telegram-интеграция (в последнюю очередь)

### 6.1. Когда подключать

После того, как:
- FRP + Nginx + Control Plane работают,
- ESP32 показывает QR,
- Hermes Agent отвечает через Ollama.

### 6.2. Способ

1. Создать бота в @BotFather, получить token.
2. Добавить `TELEGRAM_BOT_TOKEN_1` в `.env` Ubuntu.
3. Добавить в `docker-compose.yml` переменную окружения для `hermes-agent-1`.
4. Перезапустить контейнер.
5. Hermes Agent запустит `hermes gateway` и Telegram-бота.

### 6.3. Telegram deep-link

QR-код может содержать альтернативную ссылку:

```text
https://t.me/MyHermesTtcBot?start=ttc_xxxxxxxx
```

Или веб-страницу с обеими ссылками:

```text
https://otattcounter.ru/agent/agent1?token=ttc_xxxxxxxx
```

Которая предлагает открыть Telegram.

---

## 7. WatchFaceDigits — отображение Telegram-сообщений (после Telegram)

### 7.1. Идея

- Control Plane API сохраняет входящие Telegram-сообщения в SQLite таблицу `messages`.
- `watch_face_digits_app` периодически (например, раз в 30 секунд при активном экране) делает `GET /api/v1/agents/{agent_id}/messages`.
- Новые сообщения показываются как уведомление на циферблате.
- Двойной tap или отдельный экран — просмотр полного текста сообщения.

### 7.2. Endpoint

```http
GET /api/v1/agents/{agent_id}/messages?unread=1&limit=10
Authorization: Bearer ttc_xxxxxxxx
```

Ответ:

```json
{
  "messages": [
    {
      "id": 1,
      "sender": "user",
      "text": "Привет, что нового?",
      "timestamp": "2026-09-10T12:34:56Z",
      "read": 0
    }
  ]
}
```

### 7.3. Таблица SQLite

```sql
CREATE TABLE messages (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    agent_id TEXT NOT NULL,
    sender TEXT,
    text TEXT,
    timestamp TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    read INTEGER DEFAULT 0
);
```

---

## 8. Порядок реализации

### Этап 0 — Подготовка

- [ ] Добавить `credentials_hermes.txt` в `.gitignore` ✅
- [ ] Подготовить `.env` на Ubuntu с Ollama token и FRP secret.
- [ ] Проверить доступность `https://ollama.cloud` из домашней сети.

### Этап 1 — VPS

- [ ] Установить FRP server (`frps`).
- [ ] Настроить Nginx location `/agent/agent1/` и `/api/v1/`.
- [ ] Проверить HTTPS и FRP connectivity.

### Этап 2 — Ubuntu

- [ ] Установить Docker + Docker Compose.
- [ ] Собрать Docker-образ Hermes Agent.
- [ ] Запустить Control Plane API.
- [ ] Запустить FRP client (`frpc`).
- [ ] Запустить `hermes-agent-1` вручную и проверить Ollama.

### Этап 3 — End-to-end backend

- [ ] `curl -X POST https://otattcounter.ru/api/v1/provision` создаёт агента.
- [ ] `curl https://otattcounter.ru/agent/agent1/health` возвращает OK.
- [ ] Проверить чат с агентом через HTTP API.

### Этап 4 — ESP32 приложение AI_Agent

- [ ] Создать `components/hermes_agent_app/`.
- [ ] UI: main, loading, QR, error.
- [ ] HTTP POST `/api/v1/provision`.
- [ ] Генерация QR-кода.
- [ ] NVS storage keys.
- [ ] Регистрация в `CMakeLists.txt` и `main.cpp`.
- [ ] Сборка без прошивки устройства.

### Этап 5 — Telegram

- [ ] Создать Telegram-бота.
- [ ] Добавить `TELEGRAM_BOT_TOKEN` в `.env`.
- [ ] Перезапустить `hermes-agent-1`.
- [ ] Проверить сообщения в Telegram.

### Этап 6 — WatchFaceDigits

- [ ] Endpoint `/api/v1/agents/{agent_id}/messages`.
- [ ] Polling из `watch_face_digits_app`.
- [ ] Экран/overlay для полного текста сообщения.

---

## 9. Безопасность

| Риск | Митигация |
|------|-----------|
| Утечка Ollama token | Хранить в `.env` и `credentials_hermes.txt`, не коммитить |
| Утечка FRP secret | Хранить в `.env`, не коммитить |
| Публичный token в QR URL | Revokable token, endpoint `/reset-token`, TTL опционально |
| Несанкционированный доступ к API | API key на Control Plane, Bearer token для `/messages` |
| Логи с secrets | Не логировать tokens, маскировать в Nginx/FRP |

---

## 10. Первые команды для проверки

### Проверка Ollama cloud

```bash
curl https://ollama.cloud/api/tags \
  -H "Authorization: Bearer 0c255dbd37f54717adb0675af24ae61a.FmArxzyJmU-GqvCya3fy0JVt"
```

### Запуск вручную (до Control Plane)

```bash
docker run -it --rm \
  -e HERMES_HOME=/root/.hermes \
  -e OLLAMA_BASE_URL=https://ollama.cloud \
  -e MODEL_PROVIDER=ollama \
  -e OLLAMA_API_KEY=0c255dbd37f54717adb0675af24ae61a.FmArxzyJmU-GqvCya3fy0JVt \
  -p 8377:8377 \
  hermes-agent:latest \
  hermes serve --host 0.0.0.0 --port 8377
```

> Точная CLI команда `hermes serve` требует проверки. Возможно, используется `hermes api-server` или другой subcommand.

---

## 11. Открытые вопросы для перехода к коду

1. **Корректная CLI-команда Hermes Agent для HTTP-сервера.** Нужно проверить `hermes serve`, `hermes api-server` или аналог.
2. **Точный env variable для Ollama API key.** Hermes может ожидать `OLLAMA_API_KEY`, `OPENAI_API_KEY` или другой.
3. **Нужен ли Control Plane API на VPS или только на Ubuntu?** Сейчас план: API на Ubuntu, Nginx на VPS проксирует `/api/v1/`.
4. **FRP secret** — сгенерировать случайный?
5. **Имя Telegram-бота** — на Этапе 5.
6. **Модель Ollama по умолчанию** — `llama3.2` или другая?

---

## 12. Следующий шаг

Рекомендуется начать с **Этапа 1 + Этапа 2**: настроить FRP и собрать первый Docker-контейнер Hermes Agent вручную. После успешного `curl` к агенту через `otattcounter.ru` переходить к Control Plane API и ESP32-приложению.
