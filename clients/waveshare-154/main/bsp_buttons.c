#include "bsp_buttons.h"
#include "button_gestures.h"
#include "board_pins.h"
#include "bsp_power.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define SAMPLE_US       5000
#define RELEASE_MS      3000

static const char *TAG = "bsp_btn";
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static button_gestures_t s_gestures;

static void delay_ms(uint32_t ms) {
    TickType_t ticks = pdMS_TO_TICKS(ms);
    vTaskDelay(ticks ? ticks : 1);
}

static void sample_locked(void) {
    int64_t now = esp_timer_get_time();
    gestures_sample(&s_gestures, now, gpio_get_level(PIN_BTN_PWR) == 0,
                    gpio_get_level(PIN_BTN_BOOT) == 0);
}

static void btn_gpio_isr(void *arg) {
    (void)arg;
    portENTER_CRITICAL_ISR(&s_mux);
    sample_locked();
    portEXIT_CRITICAL_ISR(&s_mux);
}

static void sample_buttons(void *arg) {
    (void)arg;
    portENTER_CRITICAL(&s_mux);
    sample_locked();
    portEXIT_CRITICAL(&s_mux);
}

void bsp_buttons_init(uint64_t wake_mask, bool discard_wake_press) {
    rtc_gpio_deinit(PIN_BTN_BOOT);
    rtc_gpio_deinit(PIN_BTN_PWR);
    gpio_config_t cfg = {
        .intr_type = GPIO_INTR_ANYEDGE,
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << PIN_BTN_BOOT) | (1ULL << PIN_BTN_PWR),
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));

    esp_err_t err = gpio_install_isr_service(0);
    if (err != ESP_ERR_INVALID_STATE) ESP_ERROR_CHECK(err);
    gestures_init(&s_gestures, esp_timer_get_time(),
                  gpio_get_level(PIN_BTN_PWR) == 0, gpio_get_level(PIN_BTN_BOOT) == 0,
                  (wake_mask & (1ULL << PIN_BTN_PWR)) != 0,
                  (wake_mask & (1ULL << PIN_BTN_BOOT)) != 0, discard_wake_press);
    ESP_ERROR_CHECK(gpio_isr_handler_add(PIN_BTN_PWR, btn_gpio_isr, NULL));
    ESP_ERROR_CHECK(gpio_isr_handler_add(PIN_BTN_BOOT, btn_gpio_isr, NULL));

    esp_timer_handle_t timer;
    const esp_timer_create_args_t timer_args = {
        .callback = sample_buttons, .name = "buttons", .skip_unhandled_events = true,
    };
    ESP_ERROR_CHECK(esp_timer_create(&timer_args, &timer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(timer, SAMPLE_US));
}

void bsp_buttons_discard_boot_events(void) {
    portENTER_CRITICAL(&s_mux);
    sample_locked();
    gestures_discard_boot(&s_gestures);
    portEXIT_CRITICAL(&s_mux);
}

bool bsp_buttons_has_activity(void) {
    portENTER_CRITICAL(&s_mux);
    sample_locked();
    bool active = gestures_pending(&s_gestures) || s_gestures.keys[KEY_PWR].down ||
                  s_gestures.keys[KEY_BOOT].down;
    portEXIT_CRITICAL(&s_mux);
    return active;
}

static void wait_release(bool all) {
    int64_t deadline = esp_timer_get_time() + RELEASE_MS * 1000LL;
    while (esp_timer_get_time() < deadline) {
        portENTER_CRITICAL(&s_mux);
        sample_locked();
        const button_state_t *boot = &s_gestures.keys[KEY_BOOT], *pwr = &s_gestures.keys[KEY_PWR];
        bool released = !boot->down && !boot->settling &&
                        (!all || (!pwr->down && !pwr->settling));
        portEXIT_CRITICAL(&s_mux);
        if (released) return;
        (void)esp_task_wdt_reset();
        delay_ms(10);
    }
}

void bsp_buttons_wait_boot_release(void) { wait_release(false); }
void bsp_buttons_wait_all_release(void) { wait_release(true); }

btn_event_t bsp_buttons_poll(uint32_t timeout_ms) {
    int64_t deadline = esp_timer_get_time() + timeout_ms * 1000LL;
    // A second PWR press can still become a hold after a full double-tap gap.
    // Keep a finite limit for a noisy input.
    int64_t gesture_deadline = deadline + 2500000;
    do {
        portENTER_CRITICAL(&s_mux);
        sample_locked();
        btn_event_t ev = gestures_pop(&s_gestures);
        bool pending = gestures_pending(&s_gestures);
        portEXIT_CRITICAL(&s_mux);

        if (ev != BTN_EV_NONE) {
            if (ev == BTN_EV_PWR_LONG || ev == BTN_EV_BOOT_LONG || ev == BTN_EV_COMBO_LONG) {
                bool led = bsp_led_get();
                bsp_led_set(!led);
                delay_ms(40);
                bsp_led_set(led);
            }
            static const char *const names[] = {
                [BTN_EV_PWR_SHORT] = "PWR SHORT", [BTN_EV_PWR_DOUBLE] = "PWR DOUBLE",
                [BTN_EV_PWR_LONG] = "PWR LONG", [BTN_EV_BOOT_SHORT] = "BOOT SHORT",
                [BTN_EV_BOOT_DOUBLE] = "BOOT DOUBLE", [BTN_EV_BOOT_LONG] = "BOOT LONG",
                [BTN_EV_COMBO_LONG] = "COMBO LONG",
            };
            ESP_LOGI(TAG, "%s", names[ev]);
            return ev;
        }
        int64_t now = esp_timer_get_time();
        if (now >= deadline && (!timeout_ms || !pending || now >= gesture_deadline)) break;
        (void)esp_task_wdt_reset();
        delay_ms(10);
    } while (true);
    return BTN_EV_NONE;
}
