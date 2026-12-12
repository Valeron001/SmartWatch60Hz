# Развёртывание персональной dev-страницы агента (Control Plane)

> Проект: `ESP32S3_SmartWatch_60hz`
> Backend: `C:\dev\ESP32\ESP32S3_brookesia_SMART_TTCReferree\hermes_backend`
> Связанный документ: `docs/FIRMWARE_EDITOR_DEPLOY.md`
> Host: Ubuntu с Hermes AI (Docker), VPS `otattcounter.ru`, FRP.
> Статус: runbook для внедрения. Код модуля появляется в процессе выполнения шагов.

---

## 1. Назначение

Персональная HTTP-страница владельца Hermes-агента, через которую видно и управляется разработка прошивки SmartWatch:

- статус workspace, версии, сборки, логи, diff, документация;
- OTA-канал и MAC-привязка часов;
- запуск `compile` / `publish`;
- заявки на доработку агенту;
- UI-токены, тема, каталог виджетов и паттернов;
- интерактивный предпросмотр экранов до прошивки;
- devlog агента: что изменено и что проверить.

Страница обслуживается Control Plane и доступна по адресу:

```text
https://control.otattcounter.ru/ui/agent-dev?token=<dev_token>
```

После первого входа токен меняется на HttpOnly-cookie, URL очищается редиректом.

---

## 2. Архитектура

```text
Browser (владелец агента)
   │ token → HttpOnly cookie
   ▼
Control Plane (FastAPI)
   ├── /ui/agent-dev                  HTML/CSS/JS
   ├── /ui/agent-dev/assets/*         статические файлы
   ├── /api/v1/agent-dev/*            dev-token API
   │      ├── overview / builds / logs / diff / docs
   │      ├── theme / screens / devlog / previews
   │      ├── actions/compile|publish
   │      ├── macs/bind
   │      └── requests
   └── firmware service (из FIRMWARE_EDITOR_DEPLOY)
          ├── workspace/<agent>/smartwatch
          ├── firmware_builds / firmware_devices
          └── docker IDF → OTA
```

Принципы:

- **Один dev-токен = один агент.** Все данные и действия ограничены `agent_id` из токена.
- **Admin-ключ не попадает в HTML/JS.** Страница не может вызывать административные endpoints.
- **Действия выполняются сервером** от имени агента: compile/publish, MAC bind, theme write.
- **Агент и страница используют общий workspace** и один build queue.
- **Превью — приблизительное** (Canvas по JSON). Точный рендер прошивки — отдельный этап 3.

---

## 3. Предварительные требования

- Модуль сборки/публикации прошивки уже развёрнут по `docs/FIRMWARE_EDITOR_DEPLOY.md`:
  - `firmware_builds`, `firmware_devices`, `firmware_artifacts`;
  - build queue и Docker IDF;
  - `/api/v1/firmware/...`;
  - OTA-канал `/firmware/<agent>/smartWatch_60hz.bin`.
- Control Plane работает, `/opt/hermes_backend` смонтирован в контейнер.
- Workspace агента существует:
  ```text
  /opt/hermes_backend/firmware/workspaces/<agent>/smartwatch
  ```
- Для каждого workspace желателен git-репозиторий (для diff/истории):
  ```bash
  cd /opt/hermes_backend/firmware/workspaces/agent/smartwatch
  git init
  git add .
  git -c user.name="Hermes" -c user.email="hermes@local" commit -m "base: smartwatch"
  ```
- Доступ к `https://control.otattcounter.ru` (FRP уже поднят).
- Права на запись в workspace у Control Plane (root) и агента (UID 10000).

---

## 4. Доступ и безопасность

### 4.1. Dev-токен

Отдельный токен на агента, не связанный с токеном часов.

- 32+ байта случайности: `secrets.token_urlsafe(32)`.
- В БД хранится **SHA-256 hash**, не сам токен.
- Токен показывается один раз при генерации.
- Ротация: старый токен инвалидируется.

Таблица:

```sql
CREATE TABLE IF NOT EXISTS agent_dev_tokens (
    agent_id TEXT PRIMARY KEY,
    token_hash TEXT NOT NULL,
    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    rotated_at TIMESTAMP
);
```

Генерация/ротация (admin endpoint или CLI):

```text
POST /api/v1/agents/{agent_id}/dev-token
Header: X-API-Key: <CONTROL_PLANE_API_KEY>
→ {"agent_id":"agent","dev_url":"https://control.otattcounter.ru/ui/agent-dev?token=..."}
```

CLI-скрипт `scripts/gen_dev_token.py`:

```python
import hashlib, os, secrets, sqlite3, sys
agent_id = sys.argv[1]
db = os.environ.get("AGENTS_DB_PATH", "/app/data/agents.db")
token = secrets.token_urlsafe(32)
h = hashlib.sha256(token.encode()).hexdigest()
conn = sqlite3.connect(db)
conn.execute("""
    INSERT INTO agent_dev_tokens(agent_id, token_hash, rotated_at)
    VALUES(?,?,CURRENT_TIMESTAMP)
    ON CONFLICT(agent_id) DO UPDATE SET
      token_hash=excluded.token_hash,
      rotated_at=CURRENT_TIMESTAMP
""", (agent_id, h))
conn.commit()
print(f"https://control.otattcounter.ru/ui/agent-dev?token={token}")
```

Скрипт запускать внутри контейнера `hermes-control-plane` (там БД `/app/data/agents.db`) или задать `AGENTS_DB_PATH` на фактический путь.

### 4.2. Cookie и CSRF

- `agent_dev_token`: `HttpOnly; Secure; SameSite=Strict; Path=/; Max-Age=604800`.
- `agent_dev_csrf`: `Secure; SameSite=Strict; Path=/` (не HttpOnly), значение передаётся в HTML `<meta name="csrf-token">`.
- Все POST/PUT/DELETE:
  - требуют `X-CSRF-Token`;
  - проверяют `Origin`/`Referer` (должен быть `https://control.otattcounter.ru`).
- После `GET /ui/agent-dev?token=...`:
  - проверить hash;
  - установить cookies;
  - `302` на `/ui/agent-dev` (URL без токена).

### 4.3. Ограничения

- Rate limit на compile/publish: 1 активная сборка, cooldown 60 с, дневной лимит.
- Rate limit на theme/screens/requests: например, 30 записей/час.
- Файловые endpoints: только workspace агента; запрет `..`, `.env`, `.git/`, `build/`, `managed_components/`; лимит размера 256 КБ на файл.
- Preview assets: только PNG/JPEG/WebP; SVG — как вложение или после санитизации.
- Markdown: серверный `markdown` + `bleach`.
- CSP: `default-src 'self'; img-src 'self' data:; style-src 'self' 'unsafe-inline'; script-src 'self'`.
- Не встраивать `CONTROL_PLANE_API_KEY` в HTML.

> Отдельная задача: в текущей `provider_keys.html` admin-ключ встраивается в JS. После внедрения dev-страницы убрать это и ротировать ключ. Также рекомендуется закрыть публичный `/docs` Control Plane.

---

## 5. Backend: `agent_dev_router.py`

Новый файл:

```text
/opt/hermes_backend/control-plane/agent_dev_router.py
```

Подключение в `main.py`:

```python
from agent_dev_router import router as agent_dev_router
app.include_router(agent_dev_router)
```

Если файл не вшивается в образ, добавить volume в `render.py`:

```python
"      - ./control-plane/agent_dev_router.py:/app/agent_dev_router.py:ro",
"      - ./control-plane/ui:/app/ui:ro",
```

и в `control-plane/Dockerfile`:

```dockerfile
COPY agent_dev_router.py .
```

UI-файлы читаются с host-пути `/opt/hermes_backend/control-plane/ui/...`, поэтому отдельный COPY не обязателен.

### 5.1. Импорты и константы

```python
from fastapi import APIRouter, Depends, Request, Response, HTTPException, Header
from fastapi.responses import HTMLResponse, JSONResponse, FileResponse, RedirectResponse
from pathlib import Path
import hashlib, hmac, html, json, os, secrets, sqlite3, subprocess, time
import httpx

router = APIRouter()

HOST_PROJECT_DIR = Path(os.environ.get("HOST_PROJECT_DIR", "/opt/hermes_backend"))
DB_PATH = "/app/data/agents.db"
WORKSPACES = Path(os.environ.get("FIRMWARE_WORKSPACES_DIR",
                                 "/opt/hermes_backend/firmware/workspaces"))
CONTROL_PLANE_API_KEY = os.environ.get("CONTROL_PLANE_API_KEY", "")
INTERNAL_API = "http://127.0.0.1:8000"
```

Если БД доступна через общий helper `get_db()` из `main.py`, лучше импортировать его из отдельного `db.py`, чтобы не было циклического импорта.

### 5.2. Auth

```python
def _sha(token: str) -> str:
    return hashlib.sha256(token.encode("utf-8")).hexdigest()

def _db():
    conn = sqlite3.connect(DB_PATH)
    conn.row_factory = sqlite3.Row
    return conn

def _agent_from_dev_token(token: str | None) -> str | None:
    if not token:
        return None
    conn = _db()
    row = conn.execute(
        "SELECT agent_id, token_hash FROM agent_dev_tokens"
    ).fetchall()
    conn.close()
    h = _sha(token)
    for r in row:
        if hmac.compare_digest(r["token_hash"], h):
            return r["agent_id"]
    return None

def _agent_from_firmware_key(key: str | None) -> str | None:
    if not key:
        return None
    for name, value in os.environ.items():
        if name.startswith("FIRMWARE_API_KEY_") and value:
            if hmac.compare_digest(value, key):
                return name[len("FIRMWARE_API_KEY_"):].lower()
    return None

def dev_agent(request: Request,
              x_dev_token: str | None = Header(None),
              x_firmware_key: str | None = Header(None)) -> str:
    token = (request.cookies.get("agent_dev_token")
             or x_dev_token
             or request.query_params.get("token"))
    agent_id = _agent_from_dev_token(token)
    if not agent_id:
        agent_id = _agent_from_firmware_key(x_firmware_key)
    if not agent_id:
        raise HTTPException(status_code=403, detail="Invalid dev token")
    return agent_id
```

Для агентских вызовов (`requests`, `devlog`, `theme`) разрешён `X-Firmware-Key`; страница использует cookie.

CSRF:

```python
def check_csrf(request: Request):
    if request.method in ("GET", "HEAD", "OPTIONS"):
        return
    # Agent calls authenticate with X-Firmware-Key; CSRF applies only to browser cookies.
    if request.headers.get("x-firmware-key"):
        return
    cookie = request.cookies.get("agent_dev_csrf", "")
    token = request.headers.get("x-csrf-token", "")
    if not token or not hmac.compare_digest(cookie, token):
        raise HTTPException(status_code=403, detail="CSRF token mismatch")
    origin = request.headers.get("origin", "")
    if origin and origin != "https://control.otattcounter.ru":
        raise HTTPException(status_code=403, detail="Bad origin")
```

Для браузерных запросов `X-CSRF-Token` обязателен. Для агентских вызовов с `X-Firmware-Key` CSRF не применяется.

### 5.3. Страница

```python
@router.get("/ui/agent-dev", response_class=HTMLResponse)
def page(request: Request):
    token = request.cookies.get("agent_dev_token") or request.query_params.get("token")
    agent_id = _agent_from_dev_token(token)
    if not agent_id:
        return HTMLResponse("<h1>Access denied</h1>", status_code=403)

    csrf = secrets.token_urlsafe(24)
    tpl = (HOST_PROJECT_DIR / "control-plane" / "ui" / "agent_dev.html").read_text(encoding="utf-8")
    tpl = tpl.replace("__AGENT_ID__", html.escape(agent_id))
    tpl = tpl.replace("__CSRF_TOKEN__", html.escape(csrf))
    tpl = tpl.replace("__API_BASE__", html.escape("/api/v1/agent-dev"))

    if request.query_params.get("token"):
        redirect = RedirectResponse("/ui/agent-dev", status_code=302)
        redirect.set_cookie("agent_dev_token", token, httponly=True, secure=True,
                            samesite="strict", path="/", max_age=604800)
        redirect.set_cookie("agent_dev_csrf", csrf, secure=True,
                            samesite="strict", path="/")
        return redirect

    resp = HTMLResponse(tpl)
    resp.headers["Content-Security-Policy"] = (
        "default-src 'self'; img-src 'self' data:; "
        "style-src 'self' 'unsafe-inline'; script-src 'self'"
    )
    resp.set_cookie("agent_dev_csrf", csrf, secure=True, samesite="strict", path="/")
    return resp
```

`__AGENT_ID__` подставляется через `html.escape`, поэтому безопасно для HTML-текста.
`__CSRF_TOKEN__` и `__API_BASE__` также экранируются; кавычки в шаблоне уже стоят в `meta`/JS.

Статика:

```python
UI_DIR = HOST_PROJECT_DIR / "control-plane" / "ui"

@router.get("/ui/agent-dev/assets/{name:path}")
def asset(name: str):
    if ".." in name.split("/"):
        raise HTTPException(404)
    path = (UI_DIR / name).resolve()
    if not str(path).startswith(str(UI_DIR.resolve())) or not path.is_file():
        raise HTTPException(404)
    media = {".css": "text/css", ".js": "application/javascript",
             ".png": "image/png", ".svg": "image/svg+xml"}.get(path.suffix, "application/octet-stream")
    return FileResponse(path, media_type=media)
```

### 5.4. Workspace helpers

```python
def workspace(agent_id: str) -> Path:
    p = (WORKSPACES / agent_id / "smartwatch").resolve()
    base = WORKSPACES.resolve()
    if not str(p).startswith(str(base)):
        raise HTTPException(400, "Bad workspace")
    if not p.is_dir():
        raise HTTPException(404, "Workspace not found")
    return p

def read_text(path: Path, limit: int = 262144) -> str:
    data = path.read_bytes()[:limit]
    return data.decode("utf-8", errors="replace")

def atomic_write(path: Path, text: str):
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(path.suffix + ".tmp")
    tmp.write_text(text, encoding="utf-8")
    tmp.replace(path)
```

### 5.5. API endpoints

Все ответы — JSON. Ошибки — `HTTPException`.

```text
GET  /api/v1/agent-dev/overview
GET  /api/v1/agent-dev/builds?limit=20
GET  /api/v1/agent-dev/builds/{build_id}
GET  /api/v1/agent-dev/builds/{build_id}/log
GET  /api/v1/agent-dev/builds/{build_id}/artifact
POST /api/v1/agent-dev/actions/compile
POST /api/v1/agent-dev/actions/publish
GET  /api/v1/agent-dev/diff
GET  /api/v1/agent-dev/files?path=
GET  /api/v1/agent-dev/docs
GET  /api/v1/agent-dev/theme
PUT  /api/v1/agent-dev/theme
GET  /api/v1/agent-dev/screens
GET  /api/v1/agent-dev/screens/{name}
GET  /api/v1/agent-dev/devlog
GET  /api/v1/agent-dev/assets
GET  /api/v1/agent-dev/assets/{name}
GET  /api/v1/agent-dev/macs
POST /api/v1/agent-dev/macs/bind
DELETE /api/v1/agent-dev/macs/{mac}
GET  /api/v1/agent-dev/requests
POST /api/v1/agent-dev/requests
POST /api/v1/agent-dev/requests/{request_id}/status
```

#### Overview

Собрать:

- `version.txt`;
- `git status --porcelain` / `git rev-parse --short HEAD`;
- последняя сборка из `firmware_builds`;
- последняя публикация/канал;
- MAC из `firmware_devices`;
- `preview/theme.json` mtime/hash.

```python
@router.get("/api/v1/agent-dev/overview")
def overview(request: Request, agent_id: str = Depends(dev_agent)):
    ws = workspace(agent_id)
    version = read_text(ws / "version.txt").strip() if (ws / "version.txt").exists() else ""
    ...
    return {"agent_id": agent_id, "version": version, ...}
```

#### Builds

Список сборок и логи лучше читать напрямую из `firmware_builds` (та же БД), чтобы страница не зависела от дополнительных firmware endpoints:

```python
@router.get("/api/v1/agent-dev/builds")
def list_builds(limit: int = 20, agent_id: str = Depends(dev_agent)):
    conn = _db()
    rows = conn.execute("""
        SELECT id, mode, status, version, sha256, log_path, artifact_path,
               ota_url, error, created_at, finished_at
        FROM firmware_builds WHERE agent_id=?
        ORDER BY created_at DESC LIMIT ?
    """, (agent_id, min(max(limit, 1), 100))).fetchall()
    conn.close()
    return {"builds": [dict(r) for r in rows]}

@router.get("/api/v1/agent-dev/builds/{build_id}")
def get_build(build_id: str, agent_id: str = Depends(dev_agent)):
    conn = _db()
    row = conn.execute(
        "SELECT * FROM firmware_builds WHERE id=? AND agent_id=?",
        (build_id, agent_id)).fetchone()
    conn.close()
    if not row:
        raise HTTPException(404, "build not found")
    return dict(row)

@router.get("/api/v1/agent-dev/builds/{build_id}/log")
def build_log(build_id: str, agent_id: str = Depends(dev_agent)):
    row = get_build(build_id, agent_id)
    p = Path(row.get("log_path") or "").resolve()
    root = Path(os.environ.get("FIRMWARE_ARTIFACTS_DIR",
                               "/opt/hermes_backend/firmware/artifacts")).resolve()
    if not str(p).startswith(str(root)) or not p.is_file():
        raise HTTPException(404, "log not found")
    return {"log": read_text(p, 524288)}

@router.get("/api/v1/agent-dev/builds/{build_id}/artifact")
def build_artifact(build_id: str, agent_id: str = Depends(dev_agent)):
    row = get_build(build_id, agent_id)
    p = Path(row.get("artifact_path") or "").resolve()
    root = Path(os.environ.get("FIRMWARE_ARTIFACTS_DIR",
                               "/opt/hermes_backend/firmware/artifacts")).resolve()
    if not str(p).startswith(str(root)) or not p.is_file():
        raise HTTPException(404, "artifact not found")
    return FileResponse(p, media_type="application/octet-stream", filename=p.name)
```

Прокси к firmware API с admin-ключом (если сервис не импортируется напрямую):

```python
async def fw_get(path: str):
    async with httpx.AsyncClient(timeout=30) as c:
        r = await c.get(INTERNAL_API + path, headers={"X-Api-Key": CONTROL_PLANE_API_KEY})
    if r.status_code >= 400:
        raise HTTPException(r.status_code, r.text)
    return r.json()
```

`compile` / `publish`:

```python
@router.post("/api/v1/agent-dev/actions/compile")
async def compile_now(request: Request, agent_id: str = Depends(dev_agent)):
    check_csrf(request)
    # rate limit
    async with httpx.AsyncClient(timeout=30) as c:
        r = await c.post(
            INTERNAL_API + "/api/v1/firmware/projects/smartwatch/builds",
            headers={"X-Api-Key": CONTROL_PLANE_API_KEY},
            json={"mode": "compile", "agent_id": agent_id},
        )
    if r.status_code >= 400:
        raise HTTPException(r.status_code, r.text)
    return r.json()
```

`publish` — аналогично, `mode="publish"`.
Важно: firmware API должен принимать `agent_id` от admin-ключа или derive from a per-agent key. Если firmware API ожидает `X-Firmware-Key`, dev router должен использовать `FIRMWARE_API_KEY_<AGENT_ID>` из env. Внутренний admin-вариант предпочтительнее, чтобы не дублировать ключи.

Control Plane должен работать в одном процессе (uvicorn без `--workers`): build queue и rate limit хранятся в памяти. Если нужен multi-worker, вынести очередь в отдельный сервис или БД и не использовать self-HTTP.

#### Diff

```python
@router.get("/api/v1/agent-dev/diff")
def diff(agent_id: str = Depends(dev_agent)):
    ws = workspace(agent_id)
    status = subprocess.run(["git", "-C", str(ws), "status", "--porcelain"],
                            capture_output=True, text=True, timeout=15)
    stat = subprocess.run(["git", "-C", str(ws), "diff", "--stat"],
                          capture_output=True, text=True, timeout=15)
    patch = subprocess.run(["git", "-C", str(ws), "diff", "--no-color"],
                           capture_output=True, text=True, timeout=30)
    return {"status": status.stdout[:20000], "stat": stat.stdout[:20000],
            "patch": patch.stdout[:262144]}
```

#### Docs

Серверный рендер markdown с санитайзером. Добавить в `control-plane/requirements.txt`:

```text
markdown==3.7
bleach==6.2.0
```

```python
import markdown as md
import bleach

DOC_FILES = ["AGENT.md", "UI_RULES.md", "FONTS.md", "HISTORY.md"]

ALLOWED_TAGS = ["h1","h2","h3","h4","p","ul","ol","li","pre","code","blockquote",
                "strong","em","a","table","thead","tbody","tr","th","td","hr","br"]

@router.get("/api/v1/agent-dev/docs")
def docs(agent_id: str = Depends(dev_agent)):
    ws = workspace(agent_id)
    out = {}
    for name in DOC_FILES:
        p = ws / name
        if p.is_file():
            html = md.markdown(read_text(p, 524288), extensions=["fenced_code", "tables"])
            out[name] = bleach.clean(html, tags=ALLOWED_TAGS,
                                     attributes={"a": ["href", "title"]}, strip=True)
    return out
```

#### Theme

```python
THEME_ALLOWED_FONTS = {"cyr24","cyr36","maison_8","maison_10","maison_12",
                       "maison_14","maison_16","maison_18","maison_20",
                       "montserrat_14","step_pong_80","tt_score_100","tt_score_140"}

@router.get("/api/v1/agent-dev/theme")
def get_theme(agent_id: str = Depends(dev_agent)):
    p = workspace(agent_id) / "preview" / "theme.json"
    return json.loads(p.read_text(encoding="utf-8")) if p.is_file() else {}

@router.put("/api/v1/agent-dev/theme")
def set_theme(request: Request, body: dict, agent_id: str = Depends(dev_agent)):
    check_csrf(request)
    for section in ("colors","geometry","fonts"):
        body.setdefault(section, {})
    if body["geometry"].get("screen_w") != 410 or body["geometry"].get("screen_h") != 502:
        raise HTTPException(400, "screen must be 410x502")
    for font in body["fonts"].values():
        if font not in THEME_ALLOWED_FONTS:
            raise HTTPException(400, f"font not allowed: {font}")
    atomic_write(workspace(agent_id) / "preview" / "theme.json",
                 json.dumps(body, ensure_ascii=False, indent=2))
    return {"saved": True}
```

`THEME_ALLOWED_FONTS` дополнить полным списком из `FONTS.md` (Maison Neue 8–48, Montserrat 8–44, cyr24/cyr36, игровые цифры).

#### Screens / devlog / assets

```python
@router.get("/api/v1/agent-dev/screens")
def screens(agent_id: str = Depends(dev_agent)):
    d = workspace(agent_id) / "preview" / "screens"
    return [p.stem for p in sorted(d.glob("*.json"))] if d.is_dir() else []

@router.get("/api/v1/agent-dev/screens/{name}")
def screen(name: str, agent_id: str = Depends(dev_agent)):
    if "/" in name or ".." in name:
        raise HTTPException(400)
    p = workspace(agent_id) / "preview" / "screens" / f"{name}.json"
    if not p.is_file():
        raise HTTPException(404)
    return json.loads(read_text(p, 262144))

@router.get("/api/v1/agent-dev/devlog")
def devlog(agent_id: str = Depends(dev_agent)):
    p = workspace(agent_id) / "preview" / "devlog.md"
    return {"markdown": read_text(p, 262144) if p.is_file() else ""}
```

Assets:

```python
ASSET_EXT = {".png", ".jpg", ".jpeg", ".webp"}

@router.get("/api/v1/agent-dev/assets")
def list_assets(agent_id: str = Depends(dev_agent)):
    d = workspace(agent_id) / "preview" / "assets"
    return [p.name for p in sorted(d.iterdir()) if p.suffix.lower() in ASSET_EXT] if d.is_dir() else []

@router.get("/api/v1/agent-dev/assets/{name}")
def get_asset(name: str, agent_id: str = Depends(dev_agent)):
    if "/" in name or ".." in name:
        raise HTTPException(400)
    p = workspace(agent_id) / "preview" / "assets" / name
    if not p.is_file():
        raise HTTPException(404)
    return FileResponse(p)
```

#### MAC

```python
import re

def _norm_mac(mac: str) -> str:
    mac = (mac or "").strip().lower().replace("-", ":")
    if not re.fullmatch(r"([0-9a-f]{2}:){5}[0-9a-f]{2}", mac):
        raise HTTPException(400, "bad mac")
    return mac

@router.get("/api/v1/agent-dev/macs")
def macs(agent_id: str = Depends(dev_agent)):
    conn = _db()
    rows = conn.execute(
        "SELECT mac FROM firmware_devices WHERE agent_id=? ORDER BY mac",
        (agent_id,)).fetchall()
    conn.close()
    return {"macs": [r["mac"] for r in rows]}

@router.post("/api/v1/agent-dev/macs/bind")
def bind_mac(request: Request, body: dict, agent_id: str = Depends(dev_agent)):
    check_csrf(request)
    mac = _norm_mac(body.get("mac"))
    conn = _db()
    row = conn.execute(
        "SELECT agent_id FROM firmware_devices WHERE mac=?", (mac,)).fetchone()
    if row and row["agent_id"] != agent_id:
        conn.close()
        raise HTTPException(409, "mac already bound to another agent")
    conn.execute("""
        INSERT INTO firmware_devices(mac, agent_id) VALUES(?,?)
        ON CONFLICT(mac) DO UPDATE SET
          agent_id=excluded.agent_id,
          updated_at=CURRENT_TIMESTAMP
    """, (mac, agent_id))
    conn.commit()
    conn.close()
    return {"mac": mac, "agent_id": agent_id}

@router.delete("/api/v1/agent-dev/macs/{mac}")
def unbind_mac(request: Request, mac: str, agent_id: str = Depends(dev_agent)):
    check_csrf(request)
    mac = _norm_mac(mac)
    conn = _db()
    conn.execute(
        "DELETE FROM firmware_devices WHERE mac=? AND agent_id=?",
        (mac, agent_id))
    conn.commit()
    conn.close()
    return {"mac": mac, "unbound": True}
```

Если firmware service должен выполнять дополнительную валидацию (например, проверять, что MAC действительно принадлежит устройству), заменить прямые SQL-запросы на вызов firmware API:

```python
key = os.environ.get(f"FIRMWARE_API_KEY_{agent_id.upper()}", "")
```

#### Requests

```python
def ensure_dev_tables():
    conn = _db()
    conn.executescript("""
        CREATE TABLE IF NOT EXISTS agent_dev_tokens (
            agent_id TEXT PRIMARY KEY,
            token_hash TEXT NOT NULL,
            created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
            rotated_at TIMESTAMP
        );
        CREATE TABLE IF NOT EXISTS agent_dev_requests (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            agent_id TEXT NOT NULL,
            title TEXT NOT NULL,
            body TEXT NOT NULL,
            status TEXT DEFAULT 'new',
            priority TEXT DEFAULT 'normal',
            build_id TEXT,
            created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
            updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP
        );
    """)
    conn.commit()
    conn.close()

@router.get("/api/v1/agent-dev/requests")
def list_requests(request: Request, status: str | None = None,
                  agent_id: str = Depends(dev_agent)):
    conn = _db()
    q = "SELECT * FROM agent_dev_requests WHERE agent_id=?"
    args = [agent_id]
    if status:
        q += " AND status=?"
        args.append(status)
    q += " ORDER BY id DESC LIMIT 100"
    rows = [dict(r) for r in conn.execute(q, args).fetchall()]
    conn.close()
    return {"requests": rows}

@router.post("/api/v1/agent-dev/requests")
def create_request(request: Request, body: dict,
                   agent_id: str = Depends(dev_agent)):
    check_csrf(request)
    title = (body.get("title") or "").strip()[:200]
    text = (body.get("body") or "").strip()[:4000]
    if not title or not text:
        raise HTTPException(400, "title and body are required")
    conn = _db()
    cur = conn.execute(
        "INSERT INTO agent_dev_requests(agent_id,title,body,priority) VALUES(?,?,?,?)",
        (agent_id, title, text, body.get("priority", "normal"))
    )
    conn.commit()
    rid = cur.lastrowid
    conn.close()
    return {"id": rid}
```

Агент читает через `X-Firmware-Key` (тот же endpoint) и меняет статус:

```python
@router.post("/api/v1/agent-dev/requests/{request_id}/status")
def set_request_status(request: Request, request_id: int, body: dict,
                       agent_id: str = Depends(dev_agent)):
    check_csrf(request)
    status = body.get("status")
    if status not in ("new", "in_progress", "done", "cancelled"):
        raise HTTPException(400, "bad status")
    conn = _db()
    conn.execute(
        "UPDATE agent_dev_requests SET status=?, updated_at=CURRENT_TIMESTAMP "
        "WHERE id=? AND agent_id=?", (status, request_id, agent_id))
    conn.commit()
    conn.close()
    return {"ok": True}
```

### 5.6. Startup

В `main.py` / `on_startup()`:

```python
from agent_dev_router import ensure_dev_tables
ensure_dev_tables()
```

Или вызвать миграцию в `init_db()`.

### 5.7. Admin: выпуск dev-токена

```python
@router.post("/api/v1/agents/{agent_id}/dev-token")
def issue_dev_token(agent_id: str,
                    x_api_key: str | None = Header(None, alias="X-API-Key")):
    if not CONTROL_PLANE_API_KEY or not hmac.compare_digest(x_api_key or "", CONTROL_PLANE_API_KEY):
        raise HTTPException(status_code=403, detail="Invalid admin key")
    token = secrets.token_urlsafe(32)
    conn = _db()
    conn.execute("""
        INSERT INTO agent_dev_tokens(agent_id, token_hash, rotated_at)
        VALUES(?,?,CURRENT_TIMESTAMP)
        ON CONFLICT(agent_id) DO UPDATE SET
          token_hash=excluded.token_hash,
          rotated_at=CURRENT_TIMESTAMP
    """, (agent_id, _sha(token)))
    conn.commit()
    conn.close()
    return {
        "agent_id": agent_id,
        "dev_url": f"https://control.otattcounter.ru/ui/agent-dev?token={token}",
    }
```

Admin-ключ не должен попадать на страницу; endpoint используется только вручную/CLI.

---

## 6. Frontend

Файлы:

```text
/opt/hermes_backend/control-plane/ui/
├── agent_dev.html
├── agent_dev.css
├── agent_dev.js
├── agent_dev_preview.js
└── vendor/
    ├── marked.min.js
    └── purify.min.js
```

### 6.1. Структура страницы

```html
<!doctype html>
<html lang="ru">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <meta name="csrf-token" content="__CSRF_TOKEN__">
  <title>SmartWatch Dev — __AGENT_ID__</title>
  <link rel="stylesheet" href="/ui/agent-dev/assets/agent_dev.css">
</head>
<body>
  <aside class="sidebar">
    <h1>SmartWatch <span>Dev</span></h1>
    <div class="agent">__AGENT_ID__</div>
    <nav>
      <button data-tab="overview" class="active">Обзор</button>
      <button data-tab="builds">Сборки</button>
      <button data-tab="changes">Изменения</button>
      <button data-tab="design">Дизайн</button>
      <button data-tab="docs">Документы</button>
      <button data-tab="device">Часы / OTA</button>
      <button data-tab="requests">Заявки</button>
    </nav>
  </aside>

  <main>
    <section id="tab-overview" class="tab active">...</section>
    <section id="tab-builds" class="tab">...</section>
    <section id="tab-changes" class="tab">...</section>
    <section id="tab-design" class="tab">
      <div class="design-layout">
        <div class="controls">...</div>
        <div class="watch-wrap">
          <canvas id="watch-canvas" width="410" height="502"></canvas>
        </div>
        <div class="catalog">...</div>
      </div>
    </section>
    <section id="tab-docs" class="tab">...</section>
    <section id="tab-device" class="tab">...</section>
    <section id="tab-requests" class="tab">...</section>
  </main>

  <script src="/ui/agent-dev/assets/vendor/marked.min.js"></script>
  <script src="/ui/agent-dev/assets/vendor/purify.min.js"></script>
  <script src="/ui/agent-dev/assets/agent_dev_preview.js"></script>
  <script src="/ui/agent-dev/assets/agent_dev.js"></script>
</body>
</html>
```

`agent_dev.js`:

```javascript
const API = "__API_BASE__";
const CSRF = document.querySelector('meta[name="csrf-token"]').content;

async function api(path, opts = {}) {
  const r = await fetch(API + path, {
    credentials: "same-origin",
    headers: {"Content-Type": "application/json", "X-CSRF-Token": CSRF, ...(opts.headers||{})},
    ...opts
  });
  if (!r.ok) throw new Error(await r.text());
  return r.json();
}
```

Вкладки переключаются CSS-классом; данные подгружаются по `data-tab`.

### 6.2. Overview

Карточки:

- версия из `version.txt`;
- git branch/commit, dirty/clean;
- последняя сборка: статус/версия/время;
- последняя публикация и `ota_url`;
- MAC-список;
- `theme.json` mtime;
- кнопки `Compile`, `Publish` (с подтверждением).

### 6.3. Builds

- Таблица с автообновлением при `status in (queued, building)`.
- Кнопка «Лог» открывает модальное окно с `<pre>`.
- Ссылки на скачивание bin/log.

### 6.4. Changes

- `git status` + `git diff --stat` + `<pre class="diff">`.
- Простая подсветка строк `+`/`-` цветом.
- Limit: 256 КБ, иначе ссылка на скачивание.

### 6.5. Design Studio

Левая панель:

- цвета: color inputs для `bg/bar/fg/dim/blue/green/...`;
- геометрия: `panel_radius`, `wheel_gap_px`, `wheel_step_px`;
- шрифты: select из разрешённых;
- кнопки `Save`, `Reset`, `Apply & Compile`.

Центр:

- Canvas 410×502, scale для экрана;
- подпись «preview / actual firmware may differ».

Правая панель:

- вкладки `Widgets`, `Patterns`, `Screens`, `Devlog`;
- Widgets: список примитивов, добавление на Canvas, параметры;
- Patterns: карточки из UI_RULES с live-демо;
- Screens: список `preview/screens/*.json`;
- Devlog: markdown из `preview/devlog.md`.

### 6.6. Canvas renderer

`agent_dev_preview.js`:

```javascript
const W = 410, H = 502;

function rgb(hex) { /* #rrggbb → {r,g,b} */ }
function color(theme, name) { return theme.colors[name] || "#ffffff"; }

function roundRect(ctx, x, y, w, h, r) {
  r = Math.min(r, w/2, h/2);
  ctx.beginPath();
  ctx.moveTo(x+r, y);
  ctx.arcTo(x+w, y, x+w, y+h, r);
  ctx.arcTo(x+w, y+h, x, y+h, r);
  ctx.arcTo(x, y+h, x, y, r);
  ctx.arcTo(x, y, x+w, y, r);
  ctx.closePath();
}

function drawItem(ctx, item, theme) {
  switch (item.type) {
    case "rect": ctx.fillStyle = color(theme, item.color); ctx.fillRect(item.x,item.y,item.w,item.h); break;
    case "rrect": roundRect(ctx,item.x,item.y,item.w,item.h,item.r||12);
                  ctx.fillStyle=color(theme,item.color); ctx.fill(); break;
    case "circle": ctx.beginPath(); ctx.arc(item.x,item.y,item.r,0,2*Math.PI);
                   ctx.fillStyle=color(theme,item.color); ctx.fill(); break;
    case "label": drawLabel(ctx, item, theme); break;
    case "button": drawButton(ctx, item, theme); break;
    case "wheel": drawWheel(ctx, item, theme); break;
    case "arc": drawArc(ctx, item, theme); break;
    case "image": drawImage(ctx, item); break;
    default: /* placeholder */ break;
  }
}

function renderScreen(canvas, screen, theme) {
  const ctx = canvas.getContext("2d");
  ctx.save();
  ctx.clearRect(0,0,W,H);
  ctx.fillStyle = color(theme, "bg");
  ctx.fillRect(0,0,W,H);
  for (const item of screen.items || []) drawItem(ctx, item, theme);
  ctx.restore();
}
```

Требования:

- экран 410×502, начало координат сверху-слева;
- цвета — hex → RGB;
- текст — через `ctx.fillText`, шрифт выбирается из theme; шрифты — приближение, укажите это в UI;
- wheel: нарисовать track, выбранный бокс, соседние значения с alpha;
- image: `item.src` — `/api/v1/agent-dev/assets/<name>`;
- состояния: `pressed`, `disabled`, `open` (dropdown);
- `galaxy`/`neon`: либо упрощённый градиент, либо PNG из `preview/assets`.

### 6.7. Theme JSON

```json
{
  "version": 1,
  "colors": {
    "bg": "#000000",
    "bar": "#0e1014",
    "fg": "#f0f0eb",
    "dim": "#565c66",
    "blue": "#50aaff",
    "green": "#50f0a0",
    "orange": "#ff963c",
    "purple": "#be78ff",
    "cyan": "#50dcf0",
    "yellow": "#fad75a",
    "pink": "#ff78b4"
  },
  "geometry": {
    "screen_w": 410,
    "screen_h": 502,
    "panel_radius": 12,
    "wheel_gap_px": 56,
    "wheel_step_px": 36
  },
  "fonts": {
    "title": "cyr36",
    "label": "cyr24",
    "body": "maison_16"
  }
}
```

### 6.8. Screen JSON

```json
{
  "id": "settings_demo",
  "title": "SETTINGS",
  "items": [
    {"type":"rect",  "x":0,  "y":0,  "w":410,"h":502,"color":"bg"},
    {"type":"label", "x":18, "y":24, "w":374,"h":44, "text":"SETTINGS",
     "font":"cyr36","color":"green","align":"center"},
    {"type":"wheel", "x":18, "y":100,"w":374,"h":112,
     "items":["A","B","C"],"selected":1},
    {"type":"button","x":18, "y":366,"w":374,"h":64,
     "text":"APPLY","font":"cyr24","color":"blue","text_color":"bg"}
  ]
}
```

Поддерживаемые типы на первом этапе: `rect`, `rrect`, `circle`, `label`, `button`, `wheel`, `arc`, `image`, `dropdown`, `scroll`.
Остальные — placeholder или PNG.

### 6.9. Devlog

`preview/devlog.md`:

```markdown
## 2026-12-12 19:30 — Stopwatch
- Added `app_stopwatch.cpp`
- Changed `ui_apps.cpp`
- Build `1.0.17` published
- Please check: start/stop, reset, back-swipe
```

Страница показывает markdown; агент обязан обновлять файл после каждой значимой сборки.

---

## 7. Интеграция с агентом

### 7.1. Skill

Дополнить `hermes_backend/skills/smartwatch/SKILL.md`:

1. В начале сессии:
   - прочитать `preview/devlog.md`;
   - получить новые заявки:
     ```bash
     curl -s "$CONTROL_PLANE_URL/api/v1/agent-dev/requests?status=new" \
       -H "X-Firmware-Key: $FIRMWARE_API_KEY"
     ```
2. Перед сборкой:
   - обновить `preview/devlog.md` (что делается);
   - обновить `preview/theme.json`/`preview/screens/*.json`, если меняется UI.
3. После сборки/публикации:
   - добавить в devlog версию, build id, что проверить;
   - отметить заявку `in_progress`/`done`:
     ```bash
     curl -s -X POST "$CONTROL_PLANE_URL/api/v1/agent-dev/requests/42/status" \
       -H "X-Firmware-Key: $FIRMWARE_API_KEY" \
       -H "Content-Type: application/json" \
       -d '{"status":"done"}'
     ```
4. Не писать в `preview/` секреты; только публичные макеты/описания.

### 7.2. Автозапуск заявок

MVP: заявки разбираются агентом при следующем сеансе.
Опционально:

- Hermes cron/профиль, который раз в N минут вызывает `GET /requests?status=new` и инициирует задачу;
- либо Control Plane отправляет уведомление в Telegram владельцу со ссылкой на заявку.

Реализация автозапуска зависит от возможностей Hermes gateway; выделить в отдельную задачу.

---

## 8. Связь темы с прошивкой (Phase 2.5)

### 8.1. Генератор

`smartwatch/tools/gen_theme_header.py`:

1. Читает `preview/theme.json`.
2. Проверяет допустимые шрифты/размеры.
3. Генерирует `components/uni_ui/include/uni_theme_generated.h`:

```cpp
#pragma once
// Auto-generated from preview/theme.json. Do not edit.
#include "uni_app.h"

constexpr uint16_t UI_COLOR_BG_GEN     = ui_color_be(0, 0, 0);
constexpr uint16_t UI_COLOR_BAR_GEN    = ui_color_be(14, 16, 20);
constexpr uint16_t UI_COLOR_FG_GEN     = ui_color_be(240, 240, 235);
constexpr uint16_t UI_COLOR_BLUE_GEN   = ui_color_be(80, 170, 255);
constexpr uint16_t UI_COLOR_GREEN_GEN  = ui_color_be(80, 240, 160);
constexpr int UI_PANEL_RADIUS_GEN      = 12;
constexpr int UI_WHEEL_GAP_GEN         = 56;
constexpr int UI_WHEEL_STEP_GEN        = 36;
```

4. Код постепенно переводится на `*_GEN` константы.
5. Build pipeline запускает генератор перед `idf.py build`.

### 8.2. Build hook

В firmware service перед сборкой:

```python
subprocess.run(["python3", "tools/gen_theme_header.py"], cwd=workspace, check=True)
```

Если тема не менялась — генератор может пропустить запись (сравнить hash).

### 8.3. Критерий

- Изменение цвета/радиуса на странице → `Apply & Compile` → прошивка содержит новые значения.
- Preview и firmware не расходятся по токенам, которые переведены на generator.

---

## 9. Развёртывание

### 9.1. Файлы

Скопировать/создать на Ubuntu:

```text
/opt/hermes_backend/control-plane/agent_dev_router.py
/opt/hermes_backend/control-plane/ui/agent_dev.html
/opt/hermes_backend/control-plane/ui/agent_dev.css
/opt/hermes_backend/control-plane/ui/agent_dev.js
/opt/hermes_backend/control-plane/ui/agent_dev_preview.js
/opt/hermes_backend/control-plane/ui/vendor/marked.min.js
/opt/hermes_backend/control-plane/ui/vendor/purify.min.js
```

`marked.min.js` и `purify.min.js` скачать с официальных CDN и положить локально (CSP `script-src 'self'`).
Если devlog/docs рендерятся только на сервере, vendor-файлы можно не подключать.

Добавить в `control-plane/requirements.txt` (используется в разделе Docs):

```text
markdown==3.7
bleach==6.2.0
```

Обновить `control-plane/Dockerfile`:

```dockerfile
COPY agent_dev_router.py .
```

или добавить volume в `render.py` (см. 5).

### 9.2. Миграция БД

Предпочтительно: `ensure_dev_tables()` вызывается на старте Control Plane (см. 5.6) и создаёт таблицы в правильной БД `/app/data/agents.db`. Достаточно перезапустить контейнер.

Если нужно создать таблицы вручную — выполнить в контейнере:

```bash
sg docker -c "docker exec -i hermes-control-plane python3 -" <<'PY'
import sys
sys.path.insert(0, "/app")
from agent_dev_router import ensure_dev_tables
ensure_dev_tables()
print("ok")
PY
```

Не запускать миграцию по host-пути `/opt/hermes_backend/data/agents.db`: БД Control Plane обычно лежит в volume `control-plane-data:/app/data`, и host-путь может отличаться. Проверить фактический путь можно через `docker inspect` или `docker exec hermes-control-plane ls -la /app/data`.

### 9.3. Перезапуск

```bash
cd /opt/hermes_backend
python3 render.py
sg docker -c "docker compose build control-plane"
sg docker -c "docker compose up -d --force-recreate hermes-control-plane"
sg docker -c "docker logs --tail=100 hermes-control-plane"
```

### 9.4. Выпуск dev-токена

Предпочтительно — admin endpoint:

```bash
curl -s -X POST "https://control.otattcounter.ru/api/v1/agents/agent/dev-token" \
  -H "X-API-Key: <CONTROL_PLANE_API_KEY>" | python3 -m json.tool
```

Fallback — скрипт внутри контейнера:

```bash
sg docker -c "docker cp scripts/gen_dev_token.py hermes-control-plane:/tmp/gen_dev_token.py"
sg docker -c "docker exec -e AGENTS_DB_PATH=/app/data/agents.db hermes-control-plane python3 /tmp/gen_dev_token.py agent"
```

Скопировать `dev_url` и отправить владельцу (Telegram/QR).

### 9.5. Подготовить preview-файлы

В workspace каждого агента:

```bash
cd /opt/hermes_backend/firmware/workspaces/agent/smartwatch
mkdir -p preview/screens preview/assets
```

Создать `preview/theme.json`, `preview/devlog.md`, пример `preview/screens/launcher.json`.
Владелец — UID 10000:

```bash
chown -R 10000:10000 /opt/hermes_backend/firmware/workspaces/agent
```

### 9.6. Проверка страницы

```bash
curl -i "https://control.otattcounter.ru/ui/agent-dev?token=<DEV_TOKEN>"
# ожидается 302 + Set-Cookie
curl -s "https://control.otattcounter.ru/api/v1/agent-dev/overview" \
  --cookie "agent_dev_token=<...>"
```

---

## 10. Тестирование

### 10.1. Доступ

- [ ] Неверный токен → 403.
- [ ] Верный токен → cookie + redirect, URL без токена.
- [ ] Cookie HttpOnly/Secure/SameSite.
- [ ] Другой агент с чужим токеном не видит данные.
- [ ] В HTML нет `CONTROL_PLANE_API_KEY`.
- [ ] POST без CSRF → 403.

### 10.2. Данные

- [ ] Overview: версия, git, последняя сборка, канал, MAC.
- [ ] Builds: список, лог, скачивание.
- [ ] Changes: status/stat/patch, limit.
- [ ] Docs: markdown безопасно отрендерен, XSS не проходит.
- [ ] Theme: чтение/запись, запрет недопустимых шрифтов.
- [ ] Screens: список и рендер в Canvas.
- [ ] Assets: PNG/JPEG/WebP, path traversal blocked.
- [ ] Devlog: markdown.

### 10.3. Действия

- [ ] Compile из UI создаёт build.
- [ ] Publish создаёт новую версию и публикует в канал агента.
- [ ] Второй compile во время сборки → 429/409.
- [ ] MAC bind/unbind работает; 409 при чужом MAC.
- [ ] Заявка создаётся; агент видит её и меняет статус.

### 10.4. Preview

- [ ] 410×502, цвета из темы.
- [ ] Widgets/patterns/screens интерактивны.
- [ ] Theme Save обновляет Canvas.
- [ ] Apply & Compile публикует сборку с новыми токенами (если Phase 2.5 включена).

---

## 11. Эксплуатация

### 11.1. Ротация токена

```bash
python3 scripts/gen_dev_token.py agent
```

Старый URL инвалидируется. Cookie живёт до истечения или до смены токена; для немедленного выхода очистить cookies.

### 11.2. Логи

```bash
sg docker -c "docker logs -f hermes-control-plane"
```

### 11.3. Rate limit

Настройки в `agent_dev_router.py`:

```python
BUILD_COOLDOWN_S = 60
BUILD_DAILY_LIMIT = 20
REQUEST_HOURLY_LIMIT = 20
```

Хранить в памяти процесса (сбрасывается при рестарте) или в SQLite для сохранения.

### 11.4. Бэкап

- `agents.db` (dev tokens/requests);
- workspace `preview/` (theme/screens/devlog/assets);
- `firmware/artifacts`.

### 11.5. Обновление UI

HTML/CSS/JS читаются с host-пути; после копирования файлов достаточно перезагрузить страницу (кроме Python-кода, требующего рестарта).

---

## 12. Troubleshooting

| Симптом | Причина | Решение |
|---|---|---|
| Страница 404 | Router не подключён/путь шаблона | Проверить `main.py`, `HOST_PROJECT_DIR`, `control-plane/ui/agent_dev.html` |
| 403 после перехода | Cookie не установилась/HTTP вместо HTTPS | Открывать через `https://`; проверить Secure/SameSite; токен в query |
| 403 на POST | Нет/неверный CSRF | Проверить meta/cookie/header `X-CSRF-Token` |
| 404 на assets | Неверный путь/права | `ls -la control-plane/ui`; проверить `UI_DIR` |
| 401/403 на compile | Firmware API требует другой ключ | Использовать внутренний admin-прокси или `X-Firmware-Key`; проверить env |
| Сборка не стартует | Firmware queue занят/cooldown | Проверить `/api/v1/firmware/projects/smartwatch/status`; подождать |
| Theme не сохраняется | Нет прав на workspace | `chown -R 10000:10000`; проверить UID Control Plane |
| Preview пустой | Нет `preview/screens/*.json` | Создать screen JSON; проверить API |
| Markdown сломан | Нет `markdown`/`bleach` | Добавить в requirements, пересобрать образ |
| XSS в docs | Нет bleach/DOMPurify | Включить санитайзер; проверить allowed tags |
| MAC bind 409 | MAC уже привязан к другому агенту | Перепривязать администратором/освободить |
| Заявки не видны агенту | Нет `X-Firmware-Key`/таблицы | Проверить env ключ, таблицу, SQL |
| Долгий publish | IDF build/загрузка | Смотреть лог сборки; таймаут 900 с |

---

## 13. Фазы и критерии приёмки

### Phase 1 — Dashboard

- dev token, cookie, CSRF;
- overview/builds/logs/diff/docs;
- compile/publish;
- MAC bind/unbind;
- requests;
- security checks.
- **Готово**, если владелец может вести цикл «изменение → compile → publish → OTA» со страницы, не видя чужих данных.

### Phase 2 — Design Studio

- theme.json editor;
- Canvas 410×502;
- widgets/patterns/screens;
- devlog;
- preview assets.
- **Готово**, если изменение цвета/геометрии сразу видно, а агент может сохранить тему и собрать прошивку.

### Phase 2.5 — Theme → firmware

- `gen_theme_header.py`;
- refactor constants;
- build hook.
- **Готово**, если тема из UI меняет реальную прошивку после сборки.

### Phase 3 — True Simulator (R&D)

- portable renderer / host harness;
- PNG с реальными шрифтами;
- сравнение с часами.
- **Go/No-Go** после spike; если нет — Canvas остаётся.

---

## 14. Известные ограничения

- Canvas-превью приблизительное: другие шрифты/сглаживание, чем на устройстве.
- Тема не меняет прошивку, пока не включён Phase 2.5 и рефакторинг констант.
- Автозапуск заявок агентом не входит в MVP; нужен cron/интеграция Hermes.
- Страница даёт право публикации; dev-токен — секрет.
- `provider_keys.html` всё ещё содержит admin-ключ в JS; исправить отдельно.
- `/docs` Control Plane публичный; рекомендуется закрыть.
- PNG/SVG от агента не проверяются на содержание; SVG не отдавать inline без санитизации.

---

## 15. Быстрый чек-лист развёртывания

- [ ] Модуль прошивки из `FIRMWARE_EDITOR_DEPLOY.md` работает.
- [ ] Созданы `agent_dev_tokens`, `agent_dev_requests`.
- [ ] `agent_dev_router.py` подключён, Control Plane перезапущен.
- [ ] UI-файлы на месте, страница открывается по токену.
- [ ] Cookie/CSRF работают; admin-ключ не в HTML.
- [ ] Compile/publish идут в канал агента.
- [ ] MAC привязан; `/channel` возвращает URL.
- [ ] `preview/theme.json`, `screens`, `devlog.md` созданы.
- [ ] Canvas рисует экран 410×502.
- [ ] Заявка создаётся и видна агенту.
- [ ] Ротация токена проверена.
- [ ] Бэкап `agents.db` и `preview/` настроен.
