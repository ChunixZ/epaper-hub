#include "bsp_buttons.h"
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
#define DEBOUNCE_US    20000
#define DOUBLE_US     190000
#define COMBO_US      500000
#define RELEASE_MS      3000
#define EVENT_CAP         16

static const char *TAG = "bsp_btn";

typedef struct {
    gpio_num_t pin;
    int64_t long_us;
    btn_event_t short_event;
    btn_event_t double_event;
    btn_event_t long_event;
    int64_t edge_us;
    int64_t down_us;
    int64_t release_us;
    bool raw_down;
    bool down;
    bool consumed;
    bool pending_short;
    bool second_press;
} button_t;

static button_t s_pwr = {
    .pin = PIN_BTN_PWR, .long_us = 800000,
    .short_event = BTN_EV_PWR_SHORT, .double_event = BTN_EV_PWR_DOUBLE,
    .long_event = BTN_EV_PWR_LONG,
};
static button_t s_boot = {
    .pin = PIN_BTN_BOOT, .long_us = 500000,
    .short_event = BTN_EV_BOOT_SHORT, .double_event = BTN_EV_BOOT_DOUBLE,
    .long_event = BTN_EV_BOOT_LONG,
};

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static btn_event_t s_events[EVENT_CAP];
static unsigned s_head, s_count;

static void delay_ms(uint32_t ms) {
    TickType_t ticks = pdMS_TO_TICKS(ms);
    vTaskDelay(ticks ? ticks : 1);
}

static void btn_gpio_isr(void *arg) {
    button_t *btn = arg;
    portENTER_CRITICAL_ISR(&s_mux);
    bool down = gpio_get_level(btn->pin) == 0;
    if (btn->raw_down != down) {
        btn->raw_down = down;
        btn->edge_us = esp_timer_get_time();
    }
    portEXIT_CRITICAL_ISR(&s_mux);
}

static void enqueue(btn_event_t ev) {
    if (s_count == EVENT_CAP) {
        s_head = (s_head + 1) % EVENT_CAP;
        s_count--;
    }
    s_events[(s_head + s_count) % EVENT_CAP] = ev;
    s_count++;
}

static void emit_long(button_t *btn) {
    enqueue(btn->long_event);
    btn->consumed = true;
}

static void debounce(button_t *btn, int64_t now) {
    if (btn->raw_down == btn->down || now - btn->edge_us < DEBOUNCE_US) return;

    btn->down = btn->raw_down;
    if (btn->down) {
        btn->down_us = btn->edge_us;
        btn->consumed = false;
        btn->second_press = btn->pending_short && btn->down_us <= btn->release_us + DOUBLE_US;
        if (btn->pending_short && !btn->second_press) enqueue(btn->short_event);
        btn->pending_short = false;
    } else if (!btn->consumed) {
        if (btn->second_press) {
            enqueue(btn->double_event);
        } else if (btn->edge_us - btn->down_us >= btn->long_us) {
            emit_long(btn);
        } else {
            btn->release_us = btn->edge_us;
            btn->pending_short = true;
        }
        btn->second_press = false;
    }
}

static void check_hold(button_t *btn, button_t *other, int64_t now) {
    if (btn->pending_short && now >= btn->release_us + DOUBLE_US &&
        (!btn->raw_down || btn->edge_us > btn->release_us + DOUBLE_US)) {
        enqueue(btn->short_event);
        btn->pending_short = false;
    }

    if (!btn->down || !btn->raw_down || btn->consumed) return;
    if (btn->second_press) {
        if (now - btn->down_us >= 2500000) {
            enqueue(btn->double_event);
            btn->second_press = false;
            btn->consumed = true;
        }
    } else if ((!other->raw_down || other->consumed) && now - btn->down_us >= btn->long_us) {
        emit_long(btn);
    }
}

static void sample_buttons(void *arg) {
    (void)arg;
    portENTER_CRITICAL(&s_mux);
    int64_t now = esp_timer_get_time();

    // Keep sampling while the application is drawing, syncing or playing audio.
    // Also sample levels if a GPIO edge was missed while interrupts were masked.
    button_t *buttons[] = {&s_pwr, &s_boot};
    for (unsigned i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
        button_t *btn = buttons[i];
        bool down = gpio_get_level(btn->pin) == 0;
        if (btn->raw_down != down) {
            btn->raw_down = down;
            btn->edge_us = now;
        }
    }

    // Raw edge times also cover a release just before this sample.
    if (s_pwr.down && s_boot.down && !s_pwr.consumed && !s_boot.consumed) {
        int64_t start = s_pwr.down_us > s_boot.down_us ? s_pwr.down_us : s_boot.down_us;
        int64_t end = now;
        if (!s_pwr.raw_down && s_pwr.edge_us < end) end = s_pwr.edge_us;
        if (!s_boot.raw_down && s_boot.edge_us < end) end = s_boot.edge_us;
        if (end - start >= COMBO_US) {
            enqueue(BTN_EV_COMBO_LONG);
            s_pwr.consumed = true;
            s_boot.consumed = true;
            s_pwr.second_press = false;
            s_boot.second_press = false;
        }
    }
    debounce(&s_pwr, now);
    debounce(&s_boot, now);
    check_hold(&s_pwr, &s_boot, now);
    check_hold(&s_boot, &s_pwr, now);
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
    ESP_ERROR_CHECK(gpio_isr_handler_add(PIN_BTN_PWR, btn_gpio_isr, &s_pwr));
    ESP_ERROR_CHECK(gpio_isr_handler_add(PIN_BTN_BOOT, btn_gpio_isr, &s_boot));

    portENTER_CRITICAL(&s_mux);
    button_t *buttons[] = {&s_pwr, &s_boot};
    for (unsigned i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
        button_t *btn = buttons[i];
        bool woke = (wake_mask & (1ULL << btn->pin)) != 0;
        btn->raw_down = gpio_get_level(btn->pin) == 0;
        btn->down = btn->raw_down || woke;
        btn->edge_us = esp_timer_get_time();
        btn->down_us = 0;
        btn->consumed = woke && discard_wake_press;
    }
    portEXIT_CRITICAL(&s_mux);

    esp_timer_handle_t timer;
    const esp_timer_create_args_t timer_args = {
        .callback = sample_buttons, .name = "buttons", .skip_unhandled_events = true,
    };
    ESP_ERROR_CHECK(esp_timer_create(&timer_args, &timer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(timer, SAMPLE_US));
}

static bool is_boot_event(btn_event_t ev) {
    return ev == BTN_EV_BOOT_SHORT || ev == BTN_EV_BOOT_DOUBLE || ev == BTN_EV_BOOT_LONG;
}

void bsp_buttons_discard_boot_events(void) {
    portENTER_CRITICAL(&s_mux);
    unsigned kept = 0;
    for (unsigned i = 0; i < s_count; i++) {
        btn_event_t ev = s_events[(s_head + i) % EVENT_CAP];
        if (!is_boot_event(ev)) s_events[(s_head + kept++) % EVENT_CAP] = ev;
    }
    s_count = kept;
    // A press used by the recording routine may still be in the debounce window.
    s_boot.down = s_boot.raw_down;
    s_boot.consumed = true;
    s_boot.pending_short = false;
    s_boot.second_press = false;
    portEXIT_CRITICAL(&s_mux);
}

bool bsp_buttons_any_pressed(void) {
    return gpio_get_level(PIN_BTN_PWR) == 0 || gpio_get_level(PIN_BTN_BOOT) == 0;
}

static void wait_release(bool all) {
    int64_t deadline = esp_timer_get_time() + RELEASE_MS * 1000LL;
    while (esp_timer_get_time() < deadline) {
        portENTER_CRITICAL(&s_mux);
        bool released = !s_boot.down && !s_boot.raw_down &&
                        (!all || (!s_pwr.down && !s_pwr.raw_down));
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
    int64_t gesture_deadline = deadline + 900000;
    do {
        portENTER_CRITICAL(&s_mux);
        btn_event_t ev = BTN_EV_NONE;
        if (s_count) {
            ev = s_events[s_head];
            s_head = (s_head + 1) % EVENT_CAP;
            s_count--;
        }
        bool pending = s_pwr.pending_short || s_boot.pending_short ||
                       (s_pwr.raw_down && !s_pwr.consumed) ||
                       (s_boot.raw_down && !s_boot.consumed) ||
                       (s_pwr.down && !s_pwr.consumed) || (s_boot.down && !s_boot.consumed);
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
