#include "bsp_power.h"
#include "board_pins.h"
#include "bsp_epd.h"
#include "bsp_sdcard.h"
#include "fw_utils.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "driver/usb_serial_jtag.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "bsp_power";
static adc_oneshot_unit_handle_t s_adc = NULL;
static adc_cali_handle_t s_cali = NULL;
static bool s_led_on = false;

void bsp_power_init(void) {
    // Configure digital outputs to safe levels FIRST, then release RTC/deep-sleep holds
    // so PIN_VBAT_HOLD (GPIO17) NEVER glitches LOW during battery wake from Deep Sleep!
    gpio_set_level(PIN_VBAT_HOLD, 1);
    gpio_set_level(PIN_EPD_PWR, 1);
    gpio_set_level(PIN_AUDIO_PWR, 1);
    gpio_set_level(PIN_LED, 1);

    gpio_config_t cfg = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << PIN_VBAT_HOLD) | (1ULL << PIN_EPD_PWR) | (1ULL << PIN_AUDIO_PWR) | (1ULL << PIN_LED),
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&cfg);
    bsp_vbat_latch(true);
    bsp_epd_power(false);
    bsp_audio_power(false);
    bsp_led_set(false);

    // Now safely transfer pad control from RTC deep-sleep hold back to Digital GPIO
    gpio_deep_sleep_hold_dis();
    rtc_gpio_hold_dis(PIN_VBAT_HOLD);
    rtc_gpio_deinit(PIN_VBAT_HOLD);
    rtc_gpio_hold_dis(PIN_EPD_PWR);
    rtc_gpio_deinit(PIN_EPD_PWR);
    rtc_gpio_hold_dis(PIN_LED);
    rtc_gpio_deinit(PIN_LED);
    gpio_hold_dis(PIN_AUDIO_PWR);
    // Re-assert digital levels after deinit
    gpio_config(&cfg);
    bsp_vbat_latch(true);
    bsp_epd_power(false);
    bsp_audio_power(false);
    bsp_led_set(false);

    // Battery ADC1_CH3 (GPIO4), 2x voltage divider
    adc_oneshot_unit_init_cfg_t unit_cfg = {.unit_id = ADC_UNIT_1};
    if (adc_oneshot_new_unit(&unit_cfg, &s_adc) == ESP_OK) {
        adc_oneshot_chan_cfg_t ch_cfg = {.bitwidth = ADC_BITWIDTH_12, .atten = ADC_ATTEN_DB_12};
        adc_oneshot_config_channel(s_adc, BAT_ADC_CHANNEL, &ch_cfg);
        adc_cali_curve_fitting_config_t cal_cfg = {
            .unit_id = ADC_UNIT_1,
            .atten = ADC_ATTEN_DB_12,
            .bitwidth = ADC_BITWIDTH_12,
        };
        adc_cali_create_scheme_curve_fitting(&cal_cfg, &s_cali);
    }
}

void bsp_vbat_latch(bool on) { gpio_set_level(PIN_VBAT_HOLD, on ? 1 : 0); }
void bsp_epd_power(bool on) { gpio_set_level(PIN_EPD_PWR, on ? 0 : 1); }     // Active LOW
void bsp_audio_power(bool on) { gpio_set_level(PIN_AUDIO_PWR, on ? 0 : 1); } // Active LOW
void bsp_led_set(bool on) {
    s_led_on = on;
    gpio_set_level(PIN_LED, on ? 0 : 1); // Active LOW
}
bool bsp_led_get(void) { return s_led_on; }

float bsp_battery_voltage(void) {
    if (!s_adc) return 0.0f;
    float sum = 0.0f;
    int valid = 0;
    for (int i = 0; i < 4; ++i) {
        int raw = 0, mv = 0;
        if (adc_oneshot_read(s_adc, BAT_ADC_CHANNEL, &raw) != ESP_OK) continue;
        if (s_cali && adc_cali_raw_to_voltage(s_cali, raw, &mv) == ESP_OK) {
            sum += (float)mv * 0.002f; // 2x hardware divider
        } else {
            sum += ((float)raw / 4095.0f) * 3.3f * 2.0f;
        }
        valid++;
    }
    return valid > 0 ? (sum / (float)valid) : 0.0f;
}

uint8_t bsp_battery_percent(void) {
    return fw_battery_ocv_pct(bsp_battery_voltage());
}

bool bsp_is_usb_powered(void) {
    if (usb_serial_jtag_is_connected()) return true;
    return bsp_battery_voltage() >= 4.24f;
}

void bsp_enter_deep_sleep(uint64_t sleep_seconds) {
    ESP_LOGI(TAG, "Entering deep sleep for %llu s", (unsigned long long)sleep_seconds);
    bsp_sdcard_unmount();
    bsp_epd_shutdown();
    bsp_audio_power(false);
    bsp_led_set(false);

    // Keep RTC peripherals explicitly powered during deep sleep so EXT1 pull-ups
    // and VBAT_HOLD RTC latch stay rock-solid (RTC_DATA_ATTR RAM is kept on S3 automatically).
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);

    if (sleep_seconds > 0) {
        esp_sleep_enable_timer_wakeup(sleep_seconds * 1000000ULL);
    }
    uint64_t mask = (1ULL << PIN_BTN_BOOT) | (1ULL << PIN_BTN_PWR) | (1ULL << PIN_RTC_INT);
    esp_sleep_enable_ext1_wakeup_io(mask, ESP_EXT1_WAKEUP_ANY_LOW);
    rtc_gpio_pulldown_dis(PIN_BTN_BOOT);
    rtc_gpio_pullup_en(PIN_BTN_BOOT);
    rtc_gpio_pulldown_dis(PIN_BTN_PWR);
    rtc_gpio_pullup_en(PIN_BTN_PWR);
    rtc_gpio_pulldown_dis(PIN_RTC_INT);
    rtc_gpio_pullup_en(PIN_RTC_INT);

    // CRITICAL: Route VBAT_HOLD (GPIO17) to RTC IO output HIGH + hold + deep-sleep hold
    // so battery power NEVER drops during deep sleep (preserves 1-min clock & 15-min lock timer)!
    rtc_gpio_init(PIN_VBAT_HOLD);
    rtc_gpio_set_direction(PIN_VBAT_HOLD, RTC_GPIO_MODE_OUTPUT_ONLY);
    rtc_gpio_set_level(PIN_VBAT_HOLD, 1);
    rtc_gpio_hold_en(PIN_VBAT_HOLD);

    // Keep EPD_PWR (GPIO6), LED (GPIO3), and AUDIO_PWR (GPIO42) cleanly OFF (HIGH) in sleep
    rtc_gpio_init(PIN_EPD_PWR);
    rtc_gpio_set_direction(PIN_EPD_PWR, RTC_GPIO_MODE_OUTPUT_ONLY);
    rtc_gpio_set_level(PIN_EPD_PWR, 1);
    rtc_gpio_hold_en(PIN_EPD_PWR);

    rtc_gpio_init(PIN_LED);
    rtc_gpio_set_direction(PIN_LED, RTC_GPIO_MODE_OUTPUT_ONLY);
    rtc_gpio_set_level(PIN_LED, 1);
    rtc_gpio_hold_en(PIN_LED);

    gpio_hold_en(PIN_AUDIO_PWR);
    gpio_deep_sleep_hold_en();
    esp_deep_sleep_start();
}

void bsp_hard_power_off(void) {
    ESP_LOGW(TAG, "Hard power off (releasing VBAT latch)");
    bsp_sdcard_unmount();
    bsp_epd_shutdown();
    bsp_audio_power(false);
    bsp_led_set(false);
    gpio_deep_sleep_hold_dis();
    rtc_gpio_hold_dis(PIN_VBAT_HOLD);
    rtc_gpio_deinit(PIN_VBAT_HOLD);
    bsp_vbat_latch(false);
    // Give VBAT rail time to collapse on battery power so we never re-latch before shutdown
    vTaskDelay(pdMS_TO_TICKS(250));
    // Still alive => USB is plugged in. Enter deep sleep waiting for button wake with VBAT latch kept LOW!
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    uint64_t mask = (1ULL << PIN_BTN_BOOT) | (1ULL << PIN_BTN_PWR);
    esp_sleep_enable_ext1_wakeup_io(mask, ESP_EXT1_WAKEUP_ANY_LOW);
    rtc_gpio_pulldown_dis(PIN_BTN_BOOT);
    rtc_gpio_pullup_en(PIN_BTN_BOOT);
    rtc_gpio_pulldown_dis(PIN_BTN_PWR);
    rtc_gpio_pullup_en(PIN_BTN_PWR);
    rtc_gpio_init(PIN_VBAT_HOLD);
    rtc_gpio_set_direction(PIN_VBAT_HOLD, RTC_GPIO_MODE_OUTPUT_ONLY);
    rtc_gpio_set_level(PIN_VBAT_HOLD, 0);
    rtc_gpio_hold_en(PIN_VBAT_HOLD);
    rtc_gpio_init(PIN_EPD_PWR);
    rtc_gpio_set_direction(PIN_EPD_PWR, RTC_GPIO_MODE_OUTPUT_ONLY);
    rtc_gpio_set_level(PIN_EPD_PWR, 1);
    rtc_gpio_hold_en(PIN_EPD_PWR);
    rtc_gpio_init(PIN_LED);
    rtc_gpio_set_direction(PIN_LED, RTC_GPIO_MODE_OUTPUT_ONLY);
    rtc_gpio_set_level(PIN_LED, 1);
    rtc_gpio_hold_en(PIN_LED);
    gpio_hold_en(PIN_AUDIO_PWR);
    gpio_deep_sleep_hold_en();
    esp_deep_sleep_start();
}
