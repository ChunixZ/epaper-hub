#include "bsp_epd.h"
#include "board_pins.h"
#include "bsp_power.h"
#include "diag_log.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

static const char *TAG = "bsp_epd";
static spi_device_handle_t s_spi = NULL;
static bool s_epd_powered = false;
static bool s_epd_in_partial = false;

// Keep 5KB previous framebuffer in ESP32-S3 RTC Slow RAM so partial refresh works cleanly after Deep Sleep!
RTC_DATA_ATTR static uint8_t s_rtc_prev_fb[EPD_BUF_SIZE];
RTC_DATA_ATTR static uint32_t s_rtc_fb_magic = 0;
#define RTC_FB_MAGIC 0xE154F00D

// Official Waveshare 1.54" V1 (SSD1681 / GDEY0154D67) LUT waveforms
static const uint8_t WF_FULL_1IN54[159] = {
    0x80,0x48,0x40,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,
    0x40,0x48,0x80,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,
    0x80,0x48,0x40,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,
    0x40,0x48,0x80,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,
    0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0xA,
    0x0,0x0,0x0,0x0,0x0,0x0,0x8,0x1,0x0,0x8,0x1,0x0,0x2,
    0xA,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,
    0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,
    0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,
    0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,
    0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,
    0x0,0x0,0x0,0x0,0x0,0x22,0x22,0x22,0x22,0x22,0x22,0x0,
    0x0,0x0,0x22,0x17,0x41,0x0,0x32,0x20
};

static const uint8_t WF_PARTIAL_1IN54[159] = {
    0x0,0x40,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,
    0x80,0x80,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,
    0x40,0x40,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,
    0x0,0x80,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,
    0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,
    0xF,0x0,0x0,0x0,0x0,0x0,0x0,0x1,0x1,0x0,0x0,0x0,
    0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,
    0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,
    0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,
    0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,
    0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,
    0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,0x0,
    0x22,0x22,0x22,0x22,0x22,0x22,0x0,0x0,0x0,0x02,
    0x17,0x41,0xB0,0x32,0x28
};

static void delay_ms_safe(uint32_t ms) {
    TickType_t ticks = pdMS_TO_TICKS(ms);
    if (ticks == 0 && ms > 0) ticks = 1;
    vTaskDelay(ticks);
}

static bool epd_wait_busy(uint32_t timeout_ms) {
    int64_t t0 = esp_timer_get_time();
    while (gpio_get_level(EPD_PIN_BUSY) == 1) {
        int64_t elapsed_ms = (esp_timer_get_time() - t0) / 1000LL;
        if (elapsed_ms >= (int64_t)timeout_ms) {
            ESP_LOGW(TAG, "EPD busy timeout after %lld ms", (long long)elapsed_ms);
            diag_logf("EPD_TO %ums", (unsigned)timeout_ms);
            return false;
        }
        (void)esp_task_wdt_reset();
        delay_ms_safe(10);
    }
    return true;
}

static bool epd_wait_activation(uint32_t timeout_ms, bool refresh) {
    int64_t deadline = esp_timer_get_time() + 25000;
    while (!gpio_get_level(EPD_PIN_BUSY)) {
        if (esp_timer_get_time() >= deadline) {
            // Short setup commands can complete between samples. A display
            // waveform keeps BUSY asserted long enough to be observed.
            if (refresh) {
                ESP_LOGW(TAG, "EPD BUSY did not assert for refresh");
                diag_logf("EPD_NO_BUSY");
            }
            return !refresh;
        }
        delay_ms_safe(2);
    }
    return epd_wait_busy(timeout_ms);
}

static void epd_tx(const uint8_t *data, int len, bool is_data) {
    gpio_set_level(EPD_PIN_DC, is_data ? 1 : 0);
    gpio_set_level(EPD_PIN_CS, 0);
    spi_transaction_t t = {.length = (size_t)len * 8, .tx_buffer = data};
    spi_device_polling_transmit(s_spi, &t);
    gpio_set_level(EPD_PIN_CS, 1);
}

static void epd_cmd(uint8_t c) { epd_tx(&c, 1, false); }
static void epd_data(uint8_t d) { epd_tx(&d, 1, true); }

static bool epd_reset(void) {
    gpio_set_level(EPD_PIN_RST, 1); delay_ms_safe(20);
    gpio_set_level(EPD_PIN_RST, 0); delay_ms_safe(10);
    gpio_set_level(EPD_PIN_RST, 1); delay_ms_safe(20);
    return epd_wait_busy(3000);
}

static bool epd_set_lut(const uint8_t *lut) {
    epd_cmd(0x32); epd_tx(lut, 153, true);
    if (!epd_wait_busy(3000)) return false;
    epd_cmd(0x3F); epd_data(lut[153]);
    epd_cmd(0x03); epd_data(lut[154]);
    epd_cmd(0x04); epd_data(lut[155]); epd_data(lut[156]); epd_data(lut[157]);
    epd_cmd(0x2C); epd_data(lut[158]);
    return true;
}

static bool epd_core_init(void) {
    if (!epd_reset()) return false;
    epd_cmd(0x12); // SWRESET
    if (!epd_wait_activation(3000, false)) return false;

    epd_cmd(0x01); epd_data(0xC7); epd_data(0x00); epd_data(0x01);
    epd_cmd(0x11); epd_data(0x01);

    // Window 0..199, 199..0
    epd_cmd(0x44); epd_data(0x00); epd_data((EPD_WIDTH - 1) >> 3);
    epd_cmd(0x45); epd_data(EPD_HEIGHT - 1); epd_data(0x00); epd_data(0x00); epd_data(0x00);

    epd_cmd(0x3C); epd_data(0x01);
    epd_cmd(0x18); epd_data(0x80);
    epd_cmd(0x22); epd_data(0xB1);
    epd_cmd(0x20);
    if (!epd_wait_activation(3000, false)) return false;

    epd_cmd(0x4E); epd_data(0x00);
    epd_cmd(0x4F); epd_data(EPD_HEIGHT - 1); epd_data(0x00);
    return true;
}

static void epd_configure_pins_active(void) {
    gpio_config_t out = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << EPD_PIN_RST) | (1ULL << EPD_PIN_DC) | (1ULL << EPD_PIN_CS),
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
    };
    gpio_config(&out);
    gpio_config_t in = {
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << EPD_PIN_BUSY),
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
    };
    gpio_config(&in);
    gpio_set_level(EPD_PIN_CS, 1);
    gpio_set_level(EPD_PIN_RST, 1);
}

static void epd_configure_pins_unpowered(void) {
    // Prevent back-powering SSD1681 through ESD diodes after cutting PIN_EPD_PWR.
    gpio_config_t out = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << EPD_PIN_RST) | (1ULL << EPD_PIN_DC) | (1ULL << EPD_PIN_CS),
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
    };
    gpio_config(&out);
    gpio_set_level(EPD_PIN_CS, 0);
    gpio_set_level(EPD_PIN_DC, 0);
    gpio_set_level(EPD_PIN_RST, 0);
    gpio_config_t in = {
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << EPD_PIN_BUSY),
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
    };
    gpio_config(&in);
}

void bsp_epd_init_bus(void) {
    if (s_spi) return;
    spi_bus_config_t buscfg = {
        .mosi_io_num = EPD_PIN_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = EPD_PIN_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = EPD_BUF_SIZE + 64,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(EPD_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO));
    spi_device_interface_config_t devcfg = {
        .clock_speed_hz = 20 * 1000 * 1000,
        .mode = 0,
        .spics_io_num = -1,
        .queue_size = 4,
    };
    ESP_ERROR_CHECK(spi_bus_add_device(EPD_SPI_HOST, &devcfg, &s_spi));
    epd_configure_pins_active();
}

bool bsp_epd_has_rtc_prev_frame(void) {
    return s_rtc_fb_magic == RTC_FB_MAGIC;
}

bool bsp_epd_frame_matches(const uint8_t *fb_5000) {
    return bsp_epd_has_rtc_prev_frame() && memcmp(s_rtc_prev_fb, fb_5000, EPD_BUF_SIZE) == 0;
}

static bool epd_enter_partial_mode(void) {
    // Exact Waveshare V1 official EPD_Init_Partial() + restore Gate/RAM window after HW reset!
    if (!epd_reset() || !epd_set_lut(WF_PARTIAL_1IN54)) return false;
    epd_cmd(0x37);
    uint8_t pingpong[10] = {0,0,0,0,0,0x40,0,0,0,0};
    epd_tx(pingpong, 10, true);
    epd_cmd(0x3C); epd_data(0x80);
    epd_cmd(0x22); epd_data(0xC0);
    epd_cmd(0x20);
    if (!epd_wait_activation(3000, false)) return false;

    // Restore Gate scan direction, Y-decrement data entry mode, and full 200x200 RAM window
    // (epd_reset() resets these SSD1681 registers to power-on defaults!)
    epd_cmd(0x01); epd_data(0xC7); epd_data(0x00); epd_data(0x01);
    epd_cmd(0x11); epd_data(0x01);
    epd_cmd(0x44); epd_data(0x00); epd_data((EPD_WIDTH - 1) >> 3);
    epd_cmd(0x45); epd_data(EPD_HEIGHT - 1); epd_data(0x00); epd_data(0x00); epd_data(0x00);
    epd_cmd(0x4E); epd_data(0x00);
    epd_cmd(0x4F); epd_data(EPD_HEIGHT - 1); epd_data(0x00);
    if (s_rtc_fb_magic == RTC_FB_MAGIC) {
        epd_cmd(0x26); epd_tx(s_rtc_prev_fb, EPD_BUF_SIZE, true);
    }
    s_epd_in_partial = true;
    return true;
}

static bool epd_refresh_failed(void) {
    s_rtc_fb_magic = 0;
    s_epd_in_partial = false;
    return false;
}

bool bsp_epd_flush_full(const uint8_t *fb_5000) {
    int64_t t0 = esp_timer_get_time();
    bsp_epd_init_bus();
    if (!s_epd_powered) {
        bsp_epd_power(true);
        delay_ms_safe(5);
        epd_configure_pins_active();
        s_epd_powered = true;
        delay_ms_safe(10);
    }
    s_epd_in_partial = false;

    if (!epd_core_init() || !epd_set_lut(WF_FULL_1IN54)) return epd_refresh_failed();
    epd_cmd(0x24); epd_tx(fb_5000, EPD_BUF_SIZE, true);
    epd_cmd(0x26); epd_tx(fb_5000, EPD_BUF_SIZE, true);
    epd_cmd(0x22); epd_data(0xC7);
    epd_cmd(0x20);
    if (!epd_wait_activation(8000, true)) return epd_refresh_failed();

    memcpy(s_rtc_prev_fb, fb_5000, EPD_BUF_SIZE);
    s_rtc_fb_magic = RTC_FB_MAGIC;
    ESP_LOGI(TAG, "Full refresh complete (%lld ms)", (long long)((esp_timer_get_time() - t0) / 1000LL));
    return true;
}

bool bsp_epd_flush_partial(const uint8_t *fb_5000) {
    if (!bsp_epd_has_rtc_prev_frame()) {
        return bsp_epd_flush_full(fb_5000);
    }
    int64_t t0 = esp_timer_get_time();
    bsp_epd_init_bus();
    if (!s_epd_powered) {
        // Cold wake from Deep Sleep: power up EPD and enter partial mode directly
        // (epd_enter_partial_mode resets SSD1681 and restores Old RAM 0x26 from RTC Slow RAM)
        bsp_epd_power(true);
        delay_ms_safe(5);
        epd_configure_pins_active();
        s_epd_powered = true;
        s_epd_in_partial = false;
        delay_ms_safe(10);
    }
    if (!s_epd_in_partial && !epd_enter_partial_mode()) return epd_refresh_failed();

    epd_cmd(0x4E); epd_data(0x00);
    epd_cmd(0x4F); epd_data(EPD_HEIGHT - 1); epd_data(0x00);
    epd_cmd(0x24); epd_tx(fb_5000, EPD_BUF_SIZE, true);
    epd_cmd(0x22); epd_data(0xCF);
    epd_cmd(0x20);
    if (!epd_wait_activation(4000, true)) return epd_refresh_failed();

    memcpy(s_rtc_prev_fb, fb_5000, EPD_BUF_SIZE);
    s_rtc_fb_magic = RTC_FB_MAGIC;
    ESP_LOGI(TAG, "Partial refresh complete (%lld ms)", (long long)((esp_timer_get_time() - t0) / 1000LL));
    return true;
}

void bsp_epd_shutdown(void) {
    if (s_epd_powered && s_spi) {
        // Ensure any in-flight waveform completes before entering SSD1681 deep sleep
        if (epd_wait_busy(6000)) {
            epd_cmd(0x10); // Deep Sleep Mode 1
            epd_data(0x01);
            delay_ms_safe(50);
        } else {
            s_rtc_fb_magic = 0;
            diag_logf("EPD_OFF_BUSY");
        }
    }
    epd_configure_pins_unpowered();
    bsp_epd_power(false);
    s_epd_powered = false;
    s_epd_in_partial = false;
}
