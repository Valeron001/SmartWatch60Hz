# YouTube Client для ESP32-S3-Touch-AMOLED-2.06 (ESP-Brookesia)

> Дата: 2026-06-16  
> Автор: ESP32 Dev Team  
> Статус: Спецификация (Draft v0.1)

---

## 1. Обзор

Кастомное приложение **YouTube Music/Video** для фреймворка **ESP-Brookesia Phone 0.6.0**, работающее на плате **Waveshare ESP32-S3-Touch-AMOLED-2.06**.

Из-за аппаратных ограничений ESP32-S3 (240 MHz, 8 MB PSRAM, без GPU) классический YouTube-клиент (WebView, H.264-поток) **невозможен**. Вместо этого используется архитектура с **прокси-сервером**, который берет на себя тяжелые операции (извлечение URL, перекодирование, стриминг).

---

## 2. Цели и нецели

### Цели
- Поиск видео через YouTube Data API v3
- Отображение ленты роликов с thumbnail-превью (сетка или вертикальный список)
- Аудио-плеер с управлением (Play/Pause, прогресс, обложка)
- Видео-плеер в формате **MJPEG 240p–320p @ 5–15 fps**

### Нецели (за рамками проекта)
- Пространственное видео 360°, HDR, AV1/VP9
- DRM-контент (Widevine) и защищённые стримы
- Работа без интернета
- Live-потоки в реальном времени с чатом

---

## 3. Аппаратные ограничения

| Компонент | Характеристика | Влияние |
|-----------|---------------|---------|
| **CPU** | Xtensa LX7, 2× 240 MHz | Нет HW-видеодекодера. MJPEG JPEG в software до ~15 fps @ 320p |
| **RAM** | 320 KB SRAM + 8 MB PSRAM | Достаточно для кольцевого буфера MJPEG + audio |
| **Экран** | SH8601, 410 × 502, AMOLED | MJPEG поток ≥ 410p потребует ~5–8 Мбит/с |
| **Сеть** | Wi-Fi 802.11 b/g/n | Пиковая скорость ~20–40 Мбит/с, latency ~20–50 ms |
| **Аудио** | ES8311 DAC + ES7210 ADC через I2S | 16-bit, 16–48 kHz, stereo |
| **Кодек** | Только ROM JPEG decoder | Ограничен baseline JPEG, до ~30 KB/кадр |

---

## 4. Архитектура системы

### 4.1. Общая схема

```
┌─────────────────────────────────────────┐
│         YouTube Client (Brookesia)      │
│  ┌──────────┐  ┌──────────┐  ┌──────┐ │
│  │ Search   │  │ Thumbnail│  │Player│ │
│  │ UI       │  │ Grid     │  │Screen│ │
│  └────┬─────┘  └────┬─────┘  └──┬───┘ │
└───────┼────────────┼──────────┼──────┘
        │            │          │
        │  HTTP/HTTPS over Wi-Fi │
        ▼            ▼          ▼
┌─────────────────────────────────────────┐
│         Proxy Server (VPS / RPi)        │
│  ┌──────────┐  ┌──────────┐  ┌──────┐  │
│  │ yt-dlp   │  │ ffmpeg   │  │HTTP  │  │
│  │ (extract)│→ │ (transcode)│ │stream│  │
│  └──────────┘  └──────────┘  └──────┘  │
└─────────────────────────────────────────┘
                      │
                      │  YouTube CDN
                      ▼
```

### 4.2. Компоненты ESP32

| Модуль | Технология | Примечание |
|--------|-----------|------------|
| **Wi-Fi STA** | `esp_wifi` + `esp_netif` | Подключение к AP |
| **HTTP Client** | `esp_http_client` (mbedtls) | Chunked download, SSL |
| **JSON Parser** | `json` (cJSON) | Обработка ответов Data API |
| **JPEG Decode** | ROM JPEG decoder | Baseline JPEG, progressive — нет |
| **Audio Pipeline** | `esp_audio` / `esp-adf` или minimp3 | MP3/AAC → I2S → ES8311 |
| **UI Framework** | ESP-Brookesia + LVGL 9.2 | Сетка, списки, слайдер, canvas |

---

## 5. Фазы разработки

### Фаза 1: MVP — Поиск + лента превью
**Срок:** 2–3 дня  
**Статус:** Не начата

- [ ] Регистрация `YouTubeApp` в Brookesia (класс, `run()`, `back()`)
- [ ] UI: SearchBar (`lv_textarea`) + Button (`lv_btn`)
- [ ] Запрос к YouTube Data API: `search.list` (q=`{query}`, maxResults=10)
- [ ] Парсинг JSON: `items[].snippet.title`, `channelTitle`, `thumbnails.default.url`
- [ ] Download thumbnail JPEG → PSRAM → `lv_image`
- [ ] Layout: Grid или Vertical List (`lv_grid` / `lv_list`)
- [ ] Tap на элемент → Detail Page (title, description, viewCount, duration)
- [ ] Кнопка Play (заглушка, пока не активна)

**Ключевые файлы:**
- `components/youtube_app/youtube_app.cpp`
- `components/youtube_app/youtube_app.hpp`
- `main/youtube_api_client.cpp` (HTTP + JSON)

---

### Фаза 2: Аудио-плеер (YouTube Music)
**Срок:** 4–6 дней  
**Статус:** Не начата

- [ ] Прокси-сервер: `yt-dlp -f bestaudio` → `ffmpeg` → MP3 / Opus
- [ ] ESP32: HTTP range-download → кольцевой буфер в PSRAM (64–128 KB)
- [ ] Software Decoder: `minimp3` (lightweight) или `opusfile`
- [ ] I2S вывод: `i2s_std` → ES8311 (16-bit, 44.1 kHz, stereo)
- [ ] UI плеера: Album Art (thumbnail), Title/Channel, Progress Slider, Play/Pause/Next
- [ ] Синхронизация прогресса: таймер + HTTP Range (bytes ↔ время)

**Ключевые файлы:**
- `components/youtube_app/audio_player.cpp`
- `components/youtube_app/audio_decoder.cpp`

---

### Фаза 3: MJPEG-видеоплеер
**Срок:** 6–8 дней  
**Статус:** Не начата

- [ ] Прокси: `ffmpeg -i "%(url)s" -vf scale=320:-1 -q:v 5 -f mjpeg pipe:1`
- [ ] ESP32: HTTP chunked stream → parse JPEG markers (SOI `FF D8`, EOI `FF D9`)
- [ ] Ring buffer: 2× кадра в PSRAM (~50–100 KB/frame @ 320p)
- [ ] ROM JPEG decode → `lv_canvas` или `lv_image` (ARGB8888 / RGB565)
- [ ] FPS target: 10–15 fps (CPU-bound)
- [ ] UI: Видео-зона + overlay controls (Play, Pause, Seek, Volume)

**Ключевые файлы:**
- `components/youtube_app/mjpeg_stream.cpp`
- `components/youtube_app/video_player.cpp`

---

### Фаза 4: Audio+Video синхронизация
**Срок:** 5–7 дней  
**Статус:** Не начата

- [ ] Прокси: mux audio + MJPEG в один HTTP-поток ( boundary markers )
- [ ] ESP32: demux, audio → I2S ring buffer, video → JPEG decode buffer
- [ ] Software A/V sync: таймер-шкала, drift correction (±50 ms)
- [ ] Buffer underrun recovery: pause → re-buffer → resume

---

## 6. Прокси-сервер (Proxy)

### Минимальная конфигурация

**OS:** Ubuntu 22.04 / Debian 12 / Raspberry Pi OS  
**RAM:** 2 GB+  
**CPU:** 2 core+ (для ffmpeg transcoding)

### Stack

```
Node.js 18+ / Python 3.10+
├── express / fastapi          (HTTP API для ESP32)
├── yt-dlp                     (извлечение прямых URL)
├── ffmpeg                     (transcode MJPEG + MP3)
└── nginx (optional)           (reverse proxy, gzip, cache)
```

### Пример endpoint

```http
GET /api/search?q=lofi+hip+hop&maxResults=10
GET /api/stream-audio?id={videoId}&format=mp3&bitrate=128k
GET /api/stream-video?id={videoId}&res=320p&fps=15
```

### Безопасность
- YouTube Data API key: **environment variable**, never hardcoded
- Rate limiting: 10 req/sec с одного IP
- yt-dlp cookies: использовать `--cookies-from-browser` для age-restricted (если нужно)

---

## 7. UI/UX спецификация (Brookesia)

### Экраны

| Экран | Элементы | LVGL Widgets |
|-------|---------|--------------|
| **Home** | SearchBar, History chips, Trending list | `lv_textarea`, `lv_btnmatrix`, `lv_list` |
| **Search Results** | Grid 2×N cards (thumbnail + title) | `lv_grid`, `lv_image`, `lv_label` |
| **Detail** | Large thumb, Title, Channel, Views, Like, Play btn | `lv_image`, `lv_label`, `lv_btn`, `lv_slider` |
| **Audio Player** | Album art, scrubber, Play/Pause/Skip | `lv_image`, `lv_slider`, `lv_btn`, `lv_arc` |
| **Video Player** | MJPEG canvas, overlay controls (auto-hide) | `lv_canvas` / `lv_image`, `lv_obj` (overlay) |

### Тема
- Dark mode (совместимо с текущей stylesheet `STYLESHEET_410_502_DARK`)
- Accent color: YouTube Red `#FF0000`
- Font: Roboto Regular / Bold (embedded in app partition or loaded from SPIFFS)

---

## 8. Форматы потока

### MJPEG over HTTP

```
HTTP/1.1 200 OK
Content-Type: multipart/x-mixed-replace; boundary=frame

--frame
Content-Type: image/jpeg
Content-Length: 18432

[JPEG data 320x240, ~18 KB]
--frame
Content-Type: image/jpeg
Content-Length: 18201

[JPEG data 320x240, ~18 KB]
```

### Audio stream

```
HTTP/1.1 200 OK
Content-Type: audio/mpeg
Content-Length: 5242880

[MP3 data, 128 kbps, ~5 MB]
```

---

## 9. Производительность — ожидания vs реальность

| Метрика | Ожидание | Реальность |
|---------|----------|------------|
| Thumbnail download | < 500 ms | Wi-Fi + ~10 KB JPEG → ~100–300 ms |
| MJPEG decode 320p | 15 fps | 8–12 fps (CPU-bound, особенно при Wi-Fi active) |
| Audio decode 128k MP3 | Real-time | minimp3 @ 44.1 kHz → ~5–10% CPU |
| PSRAM bandwidth | 80 MB/s | Достаточно для 2× MJPEG buffers + audio |
| Battery drain (Wi-Fi + Screen + Audio) | — | ~120–150 mA → 3–4 часа на 1000 mAh |

---

## 10. Зависимости

### ESP-IDF компоненты (уже в проекте)
- `esp_http_client`
- `json`
- `esp_wifi`
- `nvs_flash`
- `esp_psram`

### Новые компоненты (добавить)
- `esp_audio` или `minimp3` (для MP3)
- `esp-adf` (опционально, если нужен pipeline-менеджер)
- `lv_canvas` / `lv_image` (для MJPEG render)

### Прокси зависимости
- `yt-dlp` (pip install yt-dlp)
- `ffmpeg` (apt install ffmpeg)
- `node` + `express` (или Python + FastAPI)

---

## 11. Риски

| Риск | Вероятность | Влияние | Митигация |
|------|------------|---------|-----------|
| MJPEG decode < 10 fps | Высокое | Видео тормозит | Снизить до 240p, 10 fps; пропуск кадров |
| YouTube блокирует IP прокси | Среднее | Нет потоков | Rotate IP, кэширование, fallback на аудио |
| PSRAM fragmentation | Среднее | Неожиданный reboot | Аллокатор `heap_caps_malloc` с флагом `MALLOC_CAP_SPIRAM`, pooling |
| BLE + Wi-Fi одновременно | Низкое | Interference | Избегать активного BLE advertising при стриминге |

---

## 12. Задачи (Kanban)

```markdown
### Todo
- [ ] Создать YouTubeApp skeleton в components/
- [ ] Настроить Wi-Fi в отдельном task (повторно использовать rttf_wifi)
- [ ] Получить YouTube Data API v3 Key
- [ ] Развернуть прокси на VPS/RPi
- [ ] Реализовать HTTP client wrapper (chunked, TLS)

### In Progress
- [ ] —

### Done
- [ ] ESP-IDF 5.4.4 + Brookesia 0.6.0 окружение
- [ ] BSP I2C + PMU + Display + Touch работают
```

---

## 13. Дополнительные материалы

- [YouTube Data API v3 Docs](https://developers.google.com/youtube/v3)
- [yt-dlp README](https://github.com/yt-dlp/yt-dlp)
- [ESP32-S3 Technical Reference Manual (TRM)](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-reference/index.html)
- [LVGL 9.2 Widgets Overview](https://docs.lvgl.io/master/widgets/index.html)
- [ESP-Brookesia 0.6.0 Phone System](https://github.com/esp-arkui/esp-brookesia/tree/master/components/brookesia_core/systems/phone)

---

*Generated: 2026-06-16  
*License: CC0-1.0 / MIT*
