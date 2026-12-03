Вот готовый Markdown-файл с полной документацией по архитектуре. Вы можете сохранить его как `hermes-vscode-architecture.md` в репозиторий проекта или внутреннюю Wiki.

```markdown
# Архитектура: Hermes Agent + VS Code (Масштабируемая изоляция)

## 1. Обзор архитектуры

Система состоит из трёх физических узлов:
- **Host A**: Локальный сервер с Docker-контейнерами Hermes Agent и файлами workspace.
- **Host B (VPS)**: Прокси (nginx + FRP) для доступа к LLM-модели. Не участвует в передаче файлов.
- **Host C..N**: Машины разработчиков с VS Code.

### Схема потоков данных

```text
🏠 Host A (Agents + Files)            ☁️ VPS (Proxy)             💻 Host C..N (Devs)
┌──────────────────────────┐         ┌─────────────────┐        ┌──────────────────────┐
│ Tailscale (Subnet/Tags)  │◄═══════►│ Coordination    │◄══════►│ Tailscale Client     │
│                          │ P2P VPN │                 │        │                      │
│ Agent-α (:2201) ws-α/    │         │ nginx → FRP Srv │        │ VS Code Remote SSH   │
│ Agent-β (:2202) ws-β/    │◄────────┤      ↓          │        │  → tag:agent-α:22    │
│ Agent-γ (:2203) ws-γ/    │  FRP    │   LLM Model     │        │                      │
│                          │────────►│                 │        │ ❌ Нет доступа к β,γ  │
│ Shared Group: hermes-devs│         └─────────────────┘        └──────────────────────┘
└──────────────────────────┘
```

> **Принцип:** Трафик кода идёт напрямую (P2P через Tailscale). Трафик к модели — через VPS. Изоляция «1 dev = 1 agent» обеспечивается ACL.

---

## 2. Базовая настройка инфраструктуры

### 2.1 Tailscale на Host A и Host C..N

```bash
# Установка (Linux)
curl -fsSL https://tailscale.com/install.sh | sh
sudo tailscale up --ssh
```

### 2.2 Подготовка файловой системы на Host A

```bash
# Создаём общую группу
sudo groupadd hermes-devs

# Создаём workspace для каждого агента
for agent in alpha beta gamma; do
  mkdir -p /opt/hermes/workspaces/$agent
  chgrp hermes-devs /opt/hermes/workspaces/$agent
  chmod 2775 /opt/hermes/workspaces/$agent
done
```

### 2.3 Docker Compose (шаблон агентов)

```yaml
x-agent-template: &agent-template
  image: hermes-agent:latest
  group_add: ["hermes-devs"]
  restart: unless-stopped
  environment:
    - MODEL_API_URL=https://your-frp-domain.com/v1

services:
  agent-alpha:
    <<: *agent-template
    container_name: hermes-agent-alpha
    volumes: ["/opt/hermes/workspaces/alpha:/app/workspace"]
    ports: ["2201:22"]
    profiles: ["alpha"]

  agent-beta:
    <<: *agent-template
    container_name: hermes-agent-beta
    volumes: ["/opt/hermes/workspaces/beta:/app/workspace"]
    ports: ["2202:22"]
    profiles: ["beta"]
```

---

## 3. Изоляция доступа (1 Dev = 1 Agent)

### 3.1 ACL в Tailscale Admin Console

```jsonc
{
  "users": {
    "alice": ["alice@company.com"],
    "bob":   ["bob@company.com"]
  },
  "tagOwners": {
    "tag:agent-alpha": ["autogroup:admin"],
    "tag:agent-beta":  ["autogroup:admin"]
  },
  "acls": [
    // Персональные правила (строгий порядок!)
    { "action": "accept", "src": ["alice"], "dst": ["host-a:2201"] },
    { "action": "accept", "src": ["bob"],   "dst": ["host-a:2202"] }
  ],
  "ssh": [
    { "action": "check", "src": ["alice"], "dst": ["host-a"], "users": ["vscode-user"] },
    { "action": "check", "src": ["bob"],   "dst": ["host-a"], "users": ["vscode-user"] }
  ]
}
```

> ⚠️ **Правила обрабатываются сверху вниз.** Не размещайте широкие group-правила выше персональных.

### 3.2 Конфиг VS Code (генерируется автоматически)

```ssh-config
# ~/.ssh/config.d/hermes.conf
Host hermes-alpha
    HostName host-a
    User vscode-user
    Port 2201
    ProxyCommand tailscale nc %h %p

Host hermes-beta
    HostName host-a
    User vscode-user
    Port 2202
    ProxyCommand tailscale nc %h %p
```

---

## 4. Автоматизация масштабирования

### Скрипт добавления новой пары Dev ↔ Agent

```bash
#!/bin/bash
# add-dev-agent.sh <email> <agent-name> <port>
set -euo pipefail

EMAIL=$1; AGENT=$2; PORT=$3
API_KEY="${TAILSCALE_API_KEY:?Set TAILSCALE_API_KEY}"

# 1. Создаём workspace
mkdir -p "/opt/hermes/workspaces/$AGENT"
chgrp hermes-devs "/opt/hermes/workspaces/$AGENT"
chmod 2775 "/opt/hermes/workspaces/$AGENT"

# 2. Запускаем контейнер
docker compose --profile "$AGENT" up -d

# 3. Обновляем ACL через API
curl -sf -H "Authorization: Bearer $API_KEY" \
  https://api.tailscale.com/api/v2/tailnet/-/acl | \
jq --arg email "$EMAIL" --arg port "$PORT" '
  .acls += [{"action":"accept","src":[$email],"dst":["host-a:\($port)"]}]
' | \
curl -sX POST -H "Authorization: Bearer $API_KEY" \
  -H "Content-Type: application/json" -d @- \
  https://api.tailscale.com/api/v2/tailnet/-/acl

echo "✅ Agent '$AGENT' ready for $EMAIL on port $PORT"
```

---

## 5. Таблица соответствий (Источник истины)

| Dev | Email | Agent | Port | Workspace | Status |
|-----|-------|-------|------|-----------|--------|
| Alice | alice@co.com | alpha | 2201 | /opt/hermes/workspaces/alpha | ✅ Active |
| Bob | bob@co.com | beta | 2202 | /opt/hermes/workspaces/beta | ✅ Active |
| Carol | carol@co.com | gamma | 2203 | /opt/hermes/workspaces/gamma | 🔄 Pending |

---

## 6. Чек-листы

### При добавлении нового разработчика
- [ ] Запущен скрипт `add-dev-agent.sh`
- [ ] Контейнер запущен и здоров (`docker ps`)
- [ ] ACL обновлён (проверка в Tailscale Console)
- [ ] Dev получил SSH-конфиг и подключился
- [ ] Dev НЕ может подключиться к чужому агенту (тест изоляции)

### Еженедельный аудит
- [ ] Проверка логов Tailscale на предмет denied access
- [ ] Сверка таблицы соответствий с реальными ACL
- [ ] Проверка прав на workspace (`ls -la /opt/hermes/workspaces/`)
- [ ] Backup workspace выполнен

---

## 7. Troubleshooting

| Проблема | Диагностика | Решение |
|----------|-------------|---------|
| Dev не может подключиться | `tailscale ping host-a` с машины dev | Проверить Tailscale статус, ACL, firewall |
| Permission denied в VS Code | `docker exec agent id` vs `ls -la workspace` | Совпадение UID/GID, группа hermes-devs |
| Агент не видит модель | `docker exec agent curl $MODEL_API_URL` | FRP client, DNS, extra_hosts |
| Чужой агент доступен | Тест изоляции | Порядок правил в ACL, отсутствие широких group-прав |
| Файлы создаются от root | `docker exec agent ls -la /app/workspace` | Добавить `user:` в docker-compose |
```

### Как использовать

1.  Сохраните содержимое в файл `hermes-vscode-architecture.md`.
2.  Поместите в корень репозитория проекта или во внутреннюю Wiki (Confluence, Notion, GitBook).
3.  Таблицу соответствий (раздел 5) ведите как живой документ — это единственный источник истины при масштабировании.
4.  Скрипт из раздела 4 сохраните как `scripts/add-dev-agent.sh` и добавьте в CI/CD или Makefile.