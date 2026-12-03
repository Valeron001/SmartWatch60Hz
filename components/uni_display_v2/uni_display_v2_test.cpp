/*
 * Temporary v2 backend test: TE-paced moving stripes, 32-row bands.
 */

#include "uni_display_v2_test.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "uni_display_v2.h"

static const char *UNI_V2_TEST_TAG = "UNI_V2_TEST";

#define UNI_V2_TEST_W UNI_DISPLAY_V2_WIDTH
#define UNI_V2_TEST_H UNI_DISPLAY_V2_HEIGHT
#define UNI_V2_TEST_BAND UNI_DISPLAY_V2_BAND_ROWS
#define UNI_V2_TEST_NBANDS ((UNI_V2_TEST_H + UNI_V2_TEST_BAND - 1) / UNI_V2_TEST_BAND)

static inline uint16_t uni_v2_test_rgb565be(uint8_t r, uint8_t g, uint8_t b)
{
    const uint16_t v = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    return __builtin_bswap16(v);
}

static const uint16_t UNI_V2_TEST_COL_A = uni_v2_test_rgb565be(0, 120, 255);
static const uint16_t UNI_V2_TEST_COL_B = uni_v2_test_rgb565be(255, 80, 0);
static const uint16_t UNI_V2_TEST_COL_C = uni_v2_test_rgb565be(0, 200, 80);
static const uint16_t UNI_V2_TEST_COL_D = uni_v2_test_rgb565be(200, 0, 200);
static const uint16_t UNI_V2_TEST_COL_W = uni_v2_test_rgb565be(255, 255, 255);

static inline uint32_t uni_v2_test_now_us(void)
{
    return (uint32_t)esp_timer_get_time();
}

static inline uint32_t uni_v2_test_now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void uni_v2_test_wait_until(uint32_t t)
{
    int32_t left = (int32_t)(t - uni_v2_test_now_us());
    if (left > 2500) {
        vTaskDelay(pdMS_TO_TICKS(left / 1000 - 1));
    }
    while ((int32_t)(t - uni_v2_test_now_us()) > 0) {
    }
}

static void uni_v2_test_fill(uint16_t *buf, int y, int rows, uint32_t frame)
{
    const int phase = (int)((frame * 3) & 63);
    const int split = (int)(((frame * 4) % (UNI_V2_TEST_W + 120)) - 60);
    const int line_y = (int)((frame * 5) % UNI_V2_TEST_H);
    for (int r = 0; r < rows; r++) {
        const int yy = y + r;
        uint16_t *row = buf + r * UNI_V2_TEST_W;
        for (int x = 0; x < UNI_V2_TEST_W; x++) {
            uint16_t c;
            if (x == split || x == split + 1 || yy == line_y) {
                c = UNI_V2_TEST_COL_W;
            } else if (((x + phase) & 63) < 32) {
                c = (x < split) ? UNI_V2_TEST_COL_A : UNI_V2_TEST_COL_C;
            } else {
                c = (x < split) ? UNI_V2_TEST_COL_B : UNI_V2_TEST_COL_D;
            }
            row[x] = c;
        }
    }
}

static void uni_v2_test_frame_task(void *arg)
{
    (void)arg;
    uint32_t frame = 0;
    uint32_t plan_te = uni_display_v2_te_count() + 1;
    bool te_ok = true;
    uint32_t stat_ms = uni_v2_test_now_ms();
    uint32_t stat_frames = 0;
    uint32_t stat_missed = 0;
    uint32_t stat_sum_us = 0;
    uint32_t stat_max_us = 0;

    for (;;) {
        if (te_ok) {
            if (!uni_display_v2_wait_te(plan_te, 60)) {
                ESP_LOGW(UNI_V2_TEST_TAG, "TE timeout, timer pacing");
                te_ok = false;
            }
        } else {
            vTaskDelay(pdMS_TO_TICKS(16));
        }

        const uint32_t te = uni_display_v2_te_count();
        if (te_ok && (int32_t)(te - plan_te) > 0) {
            stat_missed += te - plan_te;
        }

        const uint32_t t0 = uni_v2_test_now_us();
        const uint32_t period = uni_display_v2_te_period() ? uni_display_v2_te_period() : 16650;
        const uint32_t blank = uni_display_v2_te_blank();
        const uint32_t te_rise = uni_display_v2_te_rise();
        const float row_us = (float)(period - blank) / (float)UNI_V2_TEST_H;
        const uint32_t scan_start = te_rise + blank;
        const bool behind = te_ok;

        for (int b = 0; b < UNI_V2_TEST_NBANDS; b++) {
            const int y = b * UNI_V2_TEST_BAND;
            const int rows = (UNI_V2_TEST_H - y) < UNI_V2_TEST_BAND
                                 ? (UNI_V2_TEST_H - y)
                                 : UNI_V2_TEST_BAND;
            uint16_t *buf = uni_display_v2_buffer();
            uni_v2_test_fill(buf, y, rows, frame);
            if (behind) {
                const uint32_t t = scan_start + (uint32_t)((float)(y + rows) * row_us) + 40u;
                uni_v2_test_wait_until(t);
            }
            uni_display_v2_send(y, rows);
        }
        uni_display_v2_wait_idle();
        const uint32_t frame_us = uni_v2_test_now_us() - t0;
        stat_frames++;
        stat_sum_us += frame_us;
        if (frame_us > stat_max_us) {
            stat_max_us = frame_us;
        }

        const uint32_t now_ms = uni_v2_test_now_ms();
        if ((int32_t)(now_ms - stat_ms) >= 1000) {
            const uint32_t elapsed = now_ms - stat_ms;
            const uint32_t fps10 = stat_frames * 10000u / elapsed;
            const uint32_t avg = stat_frames ? stat_sum_us / stat_frames : 0;
            ESP_LOGI(UNI_V2_TEST_TAG,
                     "%lu.%lu fps, frame avg %lu us, max %lu us, missed %lu, TE %lu/%lu us, free %d",
                     (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10), (unsigned long)avg,
                     (unsigned long)stat_max_us, (unsigned long)stat_missed,
                     (unsigned long)uni_display_v2_te_period(), (unsigned long)uni_display_v2_te_blank(),
                     uni_display_v2_free_buffers());
            stat_ms = now_ms;
            stat_frames = 0;
            stat_missed = 0;
            stat_sum_us = 0;
            stat_max_us = 0;
        }

        uint32_t te_now = 0;
        uni_display_v2_te_snapshot(&te_now, NULL);
        plan_te = (te_now != te) ? te_now : (te_now + 1);
        frame++;
    }
}

bool uni_display_v2_test_begin(void)
{
    if (!uni_display_v2_begin(80000000, 3, 180)) {
        ESP_LOGE(UNI_V2_TEST_TAG, "display v2 init failed");
        return false;
    }

    vTaskDelay(pdMS_TO_TICKS(250));
    ESP_LOGI(UNI_V2_TEST_TAG, "TE: count %lu, period %lu us, blank %lu us",
             (unsigned long)uni_display_v2_te_count(), (unsigned long)uni_display_v2_te_period(),
             (unsigned long)uni_display_v2_te_blank());

    xTaskCreatePinnedToCore(uni_v2_test_frame_task, "uni_v2_frames", 4096, NULL, 5, NULL, 1);
    ESP_LOGI(UNI_V2_TEST_TAG, "v2 test started");
    return true;
}
