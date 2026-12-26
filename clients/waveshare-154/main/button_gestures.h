#pragma once

#include "bsp_buttons.h"

enum { KEY_PWR, KEY_BOOT, KEY_COUNT, BUTTON_QUEUE_SIZE = 16 };

typedef struct {
    int64_t first_edge_us, last_edge_us, down_us, release_us;
    bool raw_down, down, settling, consumed, wake_only, pending_short, second_press;
} button_state_t;

typedef struct {
    button_state_t keys[KEY_COUNT];
    btn_event_t events[BUTTON_QUEUE_SIZE];
    unsigned head, count;
} button_gestures_t;

// All times are monotonic microseconds. Serialize ISR, timer and UI access.
void gestures_init(button_gestures_t *g, int64_t now, bool pwr, bool boot,
                   bool woke_pwr, bool woke_boot, bool locked);
void gestures_sample(button_gestures_t *g, int64_t now, bool pwr, bool boot);
bool gestures_pending(const button_gestures_t *g);
btn_event_t gestures_pop(button_gestures_t *g);
void gestures_discard_boot(button_gestures_t *g);
