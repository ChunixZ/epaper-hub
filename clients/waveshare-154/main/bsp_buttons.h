#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    BTN_EV_NONE = 0,
    BTN_EV_PWR_SHORT,
    BTN_EV_PWR_DOUBLE,
    BTN_EV_PWR_LONG,
    BTN_EV_BOOT_SHORT,
    BTN_EV_BOOT_DOUBLE,
    BTN_EV_BOOT_LONG,
    BTN_EV_COMBO_LONG,
} btn_event_t;

void bsp_buttons_init(uint64_t wake_mask, bool discard_wake_press);
void bsp_buttons_discard_boot_events(void);
void bsp_buttons_wait_boot_release(void);
void bsp_buttons_wait_all_release(void);
bool bsp_buttons_has_activity(void);
btn_event_t bsp_buttons_poll(uint32_t timeout_ms);
