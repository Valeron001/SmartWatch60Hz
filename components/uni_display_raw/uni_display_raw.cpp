#include "uni_display_raw.h"

#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hal/dma_types.h"
#include "hal/gdma_ll.h"
#include "hal/spi_ll.h"
#include "soc/gdma_channel.h"
#include "soc/gpio_reg.h"
#include "soc/interrupts.h"
#include "soc/soc_caps.h"

#define RAW_TAG "uni_raw"
#define RAW_W UNI_DISPLAY_RAW_WIDTH
#define RAW_H UNI_DISPLAY_RAW_HEIGHT
#define RAW_ROWS UNI_DISPLAY_RAW_BAND_ROWS
#define RAW_XOFF 22
#define RAW_MAX_BUFS 4
#define RAW_MAX_PX (RAW_ROWS * RAW_W)

#define RAW_PIN_CS 12
#define RAW_PIN_SCLK 11
#define RAW_PIN_D0 4
#define RAW_PIN_D1 5
#define RAW_PIN_D2 6
#define RAW_PIN_D3 7
#define RAW_PIN_RST 8
#define RAW_PIN_TE 13

enum {
    RAW_SHAPE_CMD4 = 0,
    RAW_SHAPE_CMD0,
    RAW_SHAPE_PX,
    RAW_SHAPE_COUNT
};

typedef struct {
    uint32_t ctrl;
    uint32_t user;
    uint32_t user1;
    uint32_t user2;
    uint32_t misc;
} raw_shape_t;

typedef struct {
    const uint16_t *buf;
    int bytes;
    int set_window;
    uint32_t caset;
    uint32_t paset;
    uint16_t y;
    uint16_t rows;
} raw_job_t;

static spi_device_handle_t s_init_dev;
static spi_device_handle_t s_fast_dev;
static raw_shape_t s_shapes[RAW_SHAPE_COUNT];
static dma_descriptor_t s_desc[(RAW_MAX_PX * 2 + 4091) / 4092 + 1];
static int s_dma_ch = -1;
static intr_handle_t s_dma_intr;

static uint16_t *s_bufs[RAW_MAX_BUFS];
static int s_nbufs;
static int s_next_buf;
static SemaphoreHandle_t s_free_sem;
static uint16_t *s_last_buf;

static raw_job_t s_jobs[RAW_MAX_BUFS];
static volatile int s_q_head;
static volatile int s_q_count;
static volatile int s_fly = -1;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static int s_last_x = -1;
static int s_last_w;
static int s_last_y;
static uni_display_raw_damage_cb_t s_damage_cb;

static void IRAM_ATTR raw_cs_low(spi_transaction_t *t)
{
    (void)t;
    REG_WRITE(GPIO_OUT_W1TC_REG, 1u << RAW_PIN_CS);
}

static void IRAM_ATTR raw_cs_high(spi_transaction_t *t)
{
    (void)t;
    REG_WRITE(GPIO_OUT_W1TS_REG, 1u << RAW_PIN_CS);
}

static spi_device_handle_t raw_add_dev(int hz)
{
    spi_device_interface_config_t dev = {};
    dev.command_bits = 8;
    dev.address_bits = 24;
    dev.mode = 0;
    dev.clock_source = SPI_CLK_SRC_DEFAULT;
    dev.clock_speed_hz = hz;
    dev.spics_io_num = -1;
    dev.flags = SPI_DEVICE_HALFDUPLEX;
    dev.queue_size = 1;
    dev.pre_cb = raw_cs_low;
    dev.post_cb = raw_cs_high;
    spi_device_handle_t handle = NULL;
    ESP_ERROR_CHECK(spi_bus_add_device(SPI2_HOST, &dev, &handle));
    return handle;
}

static void raw_idf_tx(spi_device_handle_t dev, uint8_t cmd, const void *data,
                       int bytes, bool quad, int shape)
{
    spi_transaction_t t = {};
    t.cmd = quad ? 0x32 : 0x02;
    t.addr = quad ? 0x003C00 : ((uint32_t)cmd << 8);
    t.flags = quad ? SPI_TRANS_MODE_QIO : 0;
    if (bytes > 0 && bytes <= 4 && !quad) {
        t.flags |= SPI_TRANS_USE_TXDATA;
        memcpy(t.tx_data, data, bytes);
    } else {
        t.tx_buffer = bytes > 0 ? data : NULL;
    }
    t.length = (uint32_t)bytes * 8;
    spi_device_polling_start(dev, &t, portMAX_DELAY);
    if (shape >= 0) {
        spi_dev_t *hw = &GPSPI2;
        s_shapes[shape].ctrl = hw->ctrl.val;
        s_shapes[shape].user = hw->user.val;
        s_shapes[shape].user1 = hw->user1.val;
        s_shapes[shape].user2 = hw->user2.val;
        s_shapes[shape].misc = hw->misc.val;
    }
    spi_device_polling_end(dev, portMAX_DELAY);
}

static void raw_panel_init(void)
{
    gpio_config_t rst = {};
    rst.pin_bit_mask = 1ULL << RAW_PIN_RST;
    rst.mode = GPIO_MODE_OUTPUT;
    rst.pull_up_en = GPIO_PULLUP_DISABLE;
    rst.pull_down_en = GPIO_PULLDOWN_DISABLE;
    rst.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&rst);

    gpio_set_level((gpio_num_t)RAW_PIN_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level((gpio_num_t)RAW_PIN_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(120));
    gpio_set_level((gpio_num_t)RAW_PIN_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(120));

    uint8_t b;
    b = 0x00;
    raw_idf_tx(s_init_dev, 0x36, &b, 1, false, -1);
    b = 0x55;
    raw_idf_tx(s_init_dev, 0x3A, &b, 1, false, -1);
    raw_idf_tx(s_init_dev, 0x11, NULL, 0, false, -1);
    vTaskDelay(pdMS_TO_TICKS(120));
    b = 0x80;
    raw_idf_tx(s_init_dev, 0xC4, &b, 1, false, -1);
    b = 0x00;
    raw_idf_tx(s_init_dev, 0x35, &b, 1, false, -1);
    b = 0x20;
    raw_idf_tx(s_init_dev, 0x53, &b, 1, false, -1);
    vTaskDelay(pdMS_TO_TICKS(10));
    b = 0xFF;
    raw_idf_tx(s_init_dev, 0x63, &b, 1, false, -1);
    vTaskDelay(pdMS_TO_TICKS(10));
    b = 0x00;
    raw_idf_tx(s_init_dev, 0x51, &b, 1, false, -1);
    vTaskDelay(pdMS_TO_TICKS(10));
}

static volatile uint32_t s_te_rise;
static volatile uint32_t s_te_period;
static volatile uint32_t s_te_count;
static volatile uint32_t s_te_blank = 600;
static volatile TaskHandle_t s_te_waiter;
static portMUX_TYPE s_te_lock = portMUX_INITIALIZER_UNLOCKED;

static void IRAM_ATTR raw_te_isr(void *arg)
{
    (void)arg;
    uint32_t now = (uint32_t)esp_timer_get_time();
    if (REG_READ(GPIO_IN_REG) & (1u << RAW_PIN_TE)) {
        portENTER_CRITICAL_ISR(&s_te_lock);
        if (s_te_rise && now - s_te_rise < 25000) {
            s_te_period = now - s_te_rise;
        }
        s_te_rise = now;
        s_te_count = s_te_count + 1;
        portEXIT_CRITICAL_ISR(&s_te_lock);

        TaskHandle_t waiter = s_te_waiter;
        if (waiter) {
            BaseType_t woken = pdFALSE;
            vTaskNotifyGiveFromISR(waiter, &woken);
            if (woken) {
                portYIELD_FROM_ISR();
            }
        }
    } else {
        if (now - s_te_rise < 2000) {
            s_te_blank = now - s_te_rise;
        }
    }
}

static void raw_black_frame(void)
{
    uint8_t caset[4] = {0, RAW_XOFF, 1, (uint8_t)(RAW_XOFF + RAW_W - 1)};
    uint8_t paset[4] = {0, 0, 1, (uint8_t)(RAW_H - 1)};

    raw_idf_tx(s_fast_dev, 0x2A, caset, 4, false, RAW_SHAPE_CMD4);
    raw_idf_tx(s_fast_dev, 0x2B, paset, 4, false, -1);
    raw_idf_tx(s_fast_dev, 0x2C, NULL, 0, false, RAW_SHAPE_CMD0);

    for (int y = 0; y < RAW_H; y += RAW_ROWS) {
        int rows = RAW_H - y;
        if (rows > RAW_ROWS) {
            rows = RAW_ROWS;
        }
        raw_idf_tx(s_fast_dev, 0, s_bufs[0], rows * RAW_W * 2, true, RAW_SHAPE_PX);
    }
}

static void IRAM_ATTR raw_set_shape(int kind, uint32_t addr)
{
    spi_dev_t *hw = &GPSPI2;
    spi_ll_clear_int_stat(hw);
    hw->ctrl.val = s_shapes[kind].ctrl;
    hw->user.val = s_shapes[kind].user;
    hw->user1.val = s_shapes[kind].user1;
    hw->user2.val = s_shapes[kind].user2;
    hw->misc.val = s_shapes[kind].misc;
    hw->addr = addr << 8;
}

static inline void IRAM_ATTR raw_go(void)
{
    raw_cs_low(NULL);
    spi_ll_apply_config(&GPSPI2);
    spi_ll_user_start(&GPSPI2);
}

static inline void IRAM_ATTR raw_finish(void)
{
    while (!spi_ll_usr_is_done(&GPSPI2)) {
    }
    raw_cs_high(NULL);
}

static void IRAM_ATTR raw_own_cmd(uint8_t cmd, uint32_t data, int bytes)
{
    spi_dev_t *hw = &GPSPI2;
    raw_set_shape(bytes ? RAW_SHAPE_CMD4 : RAW_SHAPE_CMD0,
                  (uint32_t)cmd << 8);
    spi_ll_dma_tx_enable(hw, 0);
    if (bytes) {
        hw->data_buf[0] = data;
        spi_ll_set_mosi_bitlen(hw, (uint32_t)bytes * 8);
    }
    raw_go();
    raw_finish();
}

static void IRAM_ATTR raw_own_px(const uint16_t *buf, int bytes)
{
    spi_dev_t *hw = &GPSPI2;
    const uint8_t *p = (const uint8_t *)buf;
    int n = 0;
    for (int left = bytes; left > 0; n++) {
        int len = left > 4092 ? 4092 : left;
        s_desc[n].dw0.size = len;
        s_desc[n].dw0.length = len;
        s_desc[n].dw0.suc_eof = 0;
        s_desc[n].dw0.owner = DMA_DESCRIPTOR_BUFFER_OWNER_DMA;
        s_desc[n].buffer = (void *)p;
        s_desc[n].next = &s_desc[n + 1];
        p += len;
        left -= len;
    }
    s_desc[n - 1].dw0.suc_eof = 1;
    s_desc[n - 1].next = NULL;

    raw_set_shape(RAW_SHAPE_PX, 0x003C00);
    spi_ll_set_mosi_bitlen(hw, (uint32_t)bytes * 8);
    gdma_ll_tx_reset_channel(&GDMA, s_dma_ch);
    spi_ll_dma_tx_fifo_reset(hw);
    spi_ll_outfifo_empty_clr(hw);
    spi_ll_dma_tx_enable(hw, 1);
    gdma_ll_tx_clear_interrupt_status(&GDMA, s_dma_ch,
                                      GDMA_LL_EVENT_TX_TOTAL_EOF);
    gdma_ll_tx_set_desc_addr(&GDMA, s_dma_ch, (uint32_t)s_desc);
    gdma_ll_tx_start(&GDMA, s_dma_ch);
    raw_go();
}

static void IRAM_ATTR raw_kick(void)
{
    if (s_fly >= 0 || s_q_count <= 0) {
        return;
    }
    int i = s_q_head;
    const raw_job_t *job = &s_jobs[i];
    if (job->set_window) {
        raw_own_cmd(0x2A, job->caset, 4);
        raw_own_cmd(0x2B, job->paset, 4);
        raw_own_cmd(0x2C, 0, 0);
    }
    s_fly = i;
    s_q_head = (i + 1) % s_nbufs;
    s_q_count = s_q_count - 1;
    s_last_buf = (uint16_t *)job->buf;
    raw_own_px(job->buf, job->bytes);
}

static void IRAM_ATTR raw_dma_isr(void *arg)
{
    (void)arg;
    uint32_t st = gdma_ll_tx_get_interrupt_status(&GDMA, s_dma_ch, false);
    gdma_ll_tx_clear_interrupt_status(&GDMA, s_dma_ch, st);
    if (!(st & GDMA_LL_EVENT_TX_TOTAL_EOF)) {
        return;
    }
    bool freed = false;
    portENTER_CRITICAL_ISR(&s_lock);
    if (s_fly >= 0) {
        raw_finish();
        s_fly = -1;
        freed = true;
        raw_kick();
    }
    portEXIT_CRITICAL_ISR(&s_lock);
    if (!freed) {
        return;
    }
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_free_sem, &woken);
    if (woken) {
        portYIELD_FROM_ISR();
    }
}

static void raw_take_free(void)
{
    while (xSemaphoreTake(s_free_sem, pdMS_TO_TICKS(3)) != pdTRUE) {
        int lost_y = -1;
        int lost_rows = 0;
        portENTER_CRITICAL(&s_lock);
        if (s_fly >= 0 && spi_ll_usr_is_done(&GPSPI2) &&
            !(gdma_ll_tx_get_interrupt_status(&GDMA, s_dma_ch, true) &
              GDMA_LL_EVENT_TX_TOTAL_EOF)) {
            lost_y = s_jobs[s_fly].y;
            lost_rows = s_jobs[s_fly].rows;
            gdma_ll_tx_stop(&GDMA, s_dma_ch);
            gdma_ll_tx_reset_channel(&GDMA, s_dma_ch);
            spi_ll_dma_tx_fifo_reset(&GPSPI2);
            gdma_ll_tx_clear_interrupt_status(&GDMA, s_dma_ch, 0xFF);
            raw_cs_high(NULL);
            s_fly = -1;
            s_last_x = -1;
            raw_kick();
        }
        portEXIT_CRITICAL(&s_lock);
        if (lost_y >= 0) {
            xSemaphoreGive(s_free_sem);
            if (s_damage_cb && lost_rows > 0) {
                s_damage_cb(lost_y, lost_y + lost_rows - 1);
            }
        }
    }
}

void uni_display_raw_set_damage_cb(uni_display_raw_damage_cb_t cb)
{
    s_damage_cb = cb;
}

bool uni_display_raw_begin(uint32_t bus_hz, int buffers, uint8_t brightness)
{
    if (bus_hz == 0) {
        bus_hz = 80000000;
    }
    if (buffers < 2) {
        buffers = 2;
    }
    if (buffers > RAW_MAX_BUFS) {
        buffers = RAW_MAX_BUFS;
    }

    gpio_config_t cs = {};
    cs.pin_bit_mask = 1ULL << RAW_PIN_CS;
    cs.mode = GPIO_MODE_OUTPUT;
    cs.pull_up_en = GPIO_PULLUP_DISABLE;
    cs.pull_down_en = GPIO_PULLDOWN_DISABLE;
    cs.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&cs);
    raw_cs_high(NULL);

    spi_bus_config_t bus = {};
    bus.mosi_io_num = RAW_PIN_D0;
    bus.miso_io_num = RAW_PIN_D1;
    bus.quadwp_io_num = RAW_PIN_D2;
    bus.quadhd_io_num = RAW_PIN_D3;
    bus.sclk_io_num = RAW_PIN_SCLK;
    bus.max_transfer_sz = RAW_MAX_PX * 2;
    bus.flags = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_QUAD |
                SPICOMMON_BUSFLAG_GPIO_PINS;
    if (spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK) {
        ESP_LOGE(RAW_TAG, "SPI bus init failed");
        return false;
    }

    s_init_dev = raw_add_dev(40000000);
    s_fast_dev = raw_add_dev((int)bus_hz);
    if (s_init_dev == NULL || s_fast_dev == NULL) {
        return false;
    }

    s_nbufs = 0;
    for (int want = buffers; want >= 2; want--) {
        int allocated = 0;
        for (; allocated < want; allocated++) {
            s_bufs[allocated] = (uint16_t *)heap_caps_aligned_alloc(
                16, RAW_MAX_PX * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
            if (s_bufs[allocated] == NULL) {
                break;
            }
            memset(s_bufs[allocated], 0, RAW_MAX_PX * 2);
        }
        if (allocated == want) {
            s_nbufs = want;
            break;
        }
        for (int i = 0; i < allocated; i++) {
            heap_caps_free(s_bufs[i]);
            s_bufs[i] = NULL;
        }
        if (want > 2) {
            ESP_LOGW(RAW_TAG, "only %d DMA buffers fit, retrying with %d",
                     allocated, want - 1);
        }
    }
    if (s_nbufs == 0) {
        ESP_LOGE(RAW_TAG, "no DMA memory");
        return false;
    }

    raw_panel_init();
    raw_black_frame();

    s_dma_ch = -1;
    for (int ch = 0; ch < SOC_GDMA_PAIRS_PER_GROUP; ch++) {
        if (GDMA.channel[ch].out.peri_sel.sel == SOC_GDMA_TRIG_PERIPH_SPI2) {
            s_dma_ch = ch;
        }
    }
    if (s_dma_ch < 0) {
        ESP_LOGE(RAW_TAG, "SPI2 DMA channel not found");
        return false;
    }
    if (esp_intr_alloc(ETS_DMA_OUT_CH0_INTR_SOURCE + s_dma_ch,
                       ESP_INTR_FLAG_IRAM, raw_dma_isr, NULL,
                       &s_dma_intr) != ESP_OK) {
        ESP_LOGE(RAW_TAG, "DMA interrupt allocation failed");
        return false;
    }
    gdma_ll_tx_enable_interrupt(&GDMA, s_dma_ch,
                                GDMA_LL_EVENT_TX_TOTAL_EOF, true);

    s_free_sem = xSemaphoreCreateCounting(s_nbufs, s_nbufs);
    if (s_free_sem == NULL) {
        ESP_LOGE(RAW_TAG, "semaphore allocation failed");
        return false;
    }

    ESP_ERROR_CHECK(spi_device_acquire_bus(s_fast_dev, portMAX_DELAY));

    raw_own_cmd(0x29, 0, 0);
    raw_own_cmd(0x51, brightness, 1);
    raw_own_cmd(0x58, 0x00, 1);
    raw_own_cmd(0x35, 0x00, 1);

    gpio_config_t te = {};
    te.pin_bit_mask = 1ULL << RAW_PIN_TE;
    te.mode = GPIO_MODE_INPUT;
    te.pull_up_en = GPIO_PULLUP_DISABLE;
    te.pull_down_en = GPIO_PULLDOWN_DISABLE;
    te.intr_type = GPIO_INTR_ANYEDGE;
    gpio_config(&te);
    esp_err_t isr_ret = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    if (isr_ret != ESP_OK && isr_ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(RAW_TAG, "gpio isr service failed: %s", esp_err_to_name(isr_ret));
        return false;
    }
    ESP_ERROR_CHECK(gpio_isr_handler_add((gpio_num_t)RAW_PIN_TE, raw_te_isr,
                                         NULL));

    s_fly = -1;
    s_q_head = 0;
    s_q_count = 0;
    s_next_buf = 0;
    s_last_x = -1;
    s_last_buf = NULL;

    ESP_LOGI(RAW_TAG, "raw qspi: %d bufs, dma ch %d, own init/te",
             s_nbufs, s_dma_ch);
    return true;
}

uint16_t *uni_display_raw_buffer(void)
{
    if (uxSemaphoreGetCount(s_free_sem) == 0) {
        raw_take_free();
    } else {
        xSemaphoreTake(s_free_sem, 0);
    }
    return s_bufs[s_next_buf];
}

void uni_display_raw_send(int y, int rows)
{
    uni_display_raw_send_area(0, y, RAW_W, rows);
}

void uni_display_raw_send_area(int x, int y, int w, int rows)
{
    if (w <= 0 || rows <= 0 || y < 0 || y + rows > RAW_H ||
        x < 0 || x + w > RAW_W) {
        return;
    }
    int x1 = x + RAW_XOFF;
    int x2 = x1 + w - 1;
    int y2 = y + rows - 1;
    uint8_t win[2][4] = {{(uint8_t)(x1 >> 8), (uint8_t)x1,
                          (uint8_t)(x2 >> 8), (uint8_t)x2},
                         {(uint8_t)(y >> 8), (uint8_t)y,
                          (uint8_t)(y2 >> 8), (uint8_t)y2}};
    s_last_x = x;
    s_last_w = w;
    s_last_y = y + rows;

    raw_job_t job = {s_bufs[s_next_buf], w * rows * 2, 1, 0, 0, 0, 0};
    job.y = (uint16_t)y;
    job.rows = (uint16_t)rows;
    memcpy(&job.caset, win[0], 4);
    memcpy(&job.paset, win[1], 4);

    portENTER_CRITICAL(&s_lock);
    s_jobs[(s_q_head + s_q_count) % s_nbufs] = job;
    s_q_count = s_q_count + 1;
    raw_kick();
    portEXIT_CRITICAL(&s_lock);
    s_next_buf = (s_next_buf + 1) % s_nbufs;
}

void uni_display_raw_wait_idle(void)
{
    for (int i = 0; i < s_nbufs; i++) {
        raw_take_free();
    }
    for (int i = 0; i < s_nbufs; i++) {
        xSemaphoreGive(s_free_sem);
    }
    s_last_x = -1;
}

int uni_display_raw_buffers(void)
{
    return s_nbufs;
}

int uni_display_raw_free_buffers(void)
{
    return s_free_sem ? (int)uxSemaphoreGetCount(s_free_sem) : 0;
}

bool uni_display_raw_wait_te(uint32_t count, uint32_t timeout_ms)
{
    s_te_waiter = xTaskGetCurrentTaskHandle();
    ulTaskNotifyTake(pdTRUE, 0);
    const int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    bool ok = true;
    while ((int32_t)(s_te_count - count) < 0) {
        const int64_t left = deadline - esp_timer_get_time();
        if (left <= 0) {
            ok = false;
            break;
        }
        const TickType_t ticks = pdMS_TO_TICKS((uint32_t)((left + 999) / 1000));
        ok = ulTaskNotifyTake(pdTRUE, ticks ? ticks : 1) > 0;
        if (!ok) {
            break;
        }
    }
    s_te_waiter = NULL;
    return ok;
}

void uni_display_raw_te_snapshot(uint32_t *count, uint32_t *rise)
{
    portENTER_CRITICAL(&s_te_lock);
    if (count) {
        *count = s_te_count;
    }
    if (rise) {
        *rise = s_te_rise;
    }
    portEXIT_CRITICAL(&s_te_lock);
}

uint32_t uni_display_raw_te_count(void)
{
    return s_te_count;
}

uint32_t uni_display_raw_te_period(void)
{
    return (uint32_t)esp_timer_get_time() - s_te_rise < 100000 ? s_te_period : 0;
}

uint32_t uni_display_raw_te_rise(void)
{
    return s_te_rise;
}

uint32_t uni_display_raw_te_blank(void)
{
    return s_te_blank;
}

void uni_display_raw_set_brightness(uint8_t level)
{
    raw_own_cmd(0x51, level, 1);
}

void uni_display_raw_set_power(bool on)
{
    raw_own_cmd(on ? 0x29 : 0x28, 0, 0);
}
