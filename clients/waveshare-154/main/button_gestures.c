#include "button_gestures.h"

enum { DEBOUNCE_US = 20000, DOUBLE_US = 350000, COMBO_US = 500000 };

static const struct {
    int64_t long_us;
    btn_event_t tap, twice, hold;
} keys[KEY_COUNT] = {
    [KEY_PWR]  = {800000, BTN_EV_PWR_SHORT,  BTN_EV_PWR_DOUBLE,  BTN_EV_PWR_LONG},
    [KEY_BOOT] = {500000, BTN_EV_BOOT_SHORT, BTN_EV_BOOT_DOUBLE, BTN_EV_BOOT_LONG},
};

static void enqueue(button_gestures_t *g, btn_event_t event) {
    if (g->count == BUTTON_QUEUE_SIZE) {
        g->head = (g->head + 1) % BUTTON_QUEUE_SIZE;
        --g->count;
    }
    g->events[(g->head + g->count++) % BUTTON_QUEUE_SIZE] = event;
}

btn_event_t gestures_pop(button_gestures_t *g) {
    if (!g->count) return BTN_EV_NONE;
    btn_event_t event = g->events[g->head];
    g->head = (g->head + 1) % BUTTON_QUEUE_SIZE;
    --g->count;
    return event;
}

static void finish_tap(button_gestures_t *g, unsigned i) {
    if (!g->keys[i].pending_short) return;
    g->keys[i].pending_short = false;
    if (!g->keys[i].wake_only) enqueue(g, keys[i].tap);
    g->keys[i].wake_only = false;
}

static void settle(button_gestures_t *g, unsigned i, int64_t now) {
    button_state_t *b = &g->keys[i];
    if (!b->settling || now - b->last_edge_us < DEBOUNCE_US) return;
    b->settling = false;
    if (b->raw_down == b->down) return; // noise returned to the previous state

    // Stability is measured from the last edge. Classify by the first edge
    // so contact bounce cannot move a release across a gesture deadline.
    int64_t at = b->first_edge_us;
    b->down = b->raw_down;
    if (b->down) {
        finish_tap(g, i ^ 1); // BOOT, PWR, BOOT are three separate taps
        b->down_us = at;
        b->consumed = false;
        b->second_press = b->pending_short && at - b->release_us <= DOUBLE_US;
        if (!b->second_press) finish_tap(g, i);
        b->pending_short = false;
        b->wake_only = false;
    } else if (b->wake_only) {
        // A locked wake tap alone only wakes the display. It can still be
        // the first half of a deliberate double tap on the same key.
        b->release_us = at;
        b->pending_short = at - b->down_us < keys[i].long_us;
        if (!b->pending_short) b->wake_only = false;
    } else if (!b->consumed) {
        if (at - b->down_us >= keys[i].long_us) {
            enqueue(g, keys[i].hold);
        } else if (b->second_press) {
            enqueue(g, keys[i].twice);
        } else {
            b->release_us = at;
            b->pending_short = true;
        }
        b->second_press = false;
    }
}

static bool held(const button_state_t *b) {
    return b->down && !b->settling && !b->consumed;
}

static void advance(button_gestures_t *g, int64_t now) {
    // If the timer ran late, resolve stable transitions in physical order.
    unsigned first = g->keys[KEY_BOOT].first_edge_us < g->keys[KEY_PWR].first_edge_us ? KEY_BOOT : KEY_PWR;
    settle(g, first, now);
    settle(g, first ^ 1, now);
    for (unsigned i = 0; i < KEY_COUNT; ++i) {
        button_state_t *b = &g->keys[i];
        if (b->pending_short && now - b->release_us > DOUBLE_US &&
            (!b->settling || b->first_edge_us - b->release_us > DOUBLE_US)) finish_tap(g, i);
    }

    button_state_t *pwr = &g->keys[KEY_PWR], *boot = &g->keys[KEY_BOOT];
    if (held(pwr) && held(boot)) {
        if (now - pwr->down_us >= COMBO_US && now - boot->down_us >= COMBO_US) {
            enqueue(g, BTN_EV_COMBO_LONG);
            pwr->consumed = boot->consumed = true;
            pwr->second_press = boot->second_press = false;
        }
        return;
    }
    for (unsigned i = 0; i < KEY_COUNT; ++i) {
        button_state_t *b = &g->keys[i], *other = &g->keys[i ^ 1];
        if (held(b) && (other->consumed || (!other->down && !other->settling)) &&
            now - b->down_us >= keys[i].long_us) {
            enqueue(g, keys[i].hold);
            b->consumed = true;
            b->second_press = false;
        }
    }
}

void gestures_sample(button_gestures_t *g, int64_t now, bool pwr, bool boot) {
    // Resolve the previous level BEFORE replacing it. Even if the 5 ms
    // timer stalls, every interrupt completes the preceding stable interval.
    advance(g, now);
    const bool levels[KEY_COUNT] = {pwr, boot};
    for (unsigned i = 0; i < KEY_COUNT; ++i) {
        button_state_t *b = &g->keys[i];
        if (levels[i] == b->raw_down) continue;
        if (!b->settling) b->first_edge_us = now;
        b->last_edge_us = now;
        b->settling = true;
        b->raw_down = levels[i];
    }
}

void gestures_init(button_gestures_t *g, int64_t now, bool pwr, bool boot,
                   bool woke_pwr, bool woke_boot, bool locked) {
    *g = (button_gestures_t){0};
    const bool levels[KEY_COUNT] = {pwr, boot};
    const bool wake[KEY_COUNT] = {woke_pwr, woke_boot};
    for (unsigned i = 0; i < KEY_COUNT; ++i) {
        button_state_t *b = &g->keys[i];
        if (wake[i]) {
            b->down = b->raw_down = true;
            b->wake_only = b->consumed = locked;
            // A released wake key has no measurable hold time.
            b->down_us = levels[i] ? 0 : now;
        }
    }
    gestures_sample(g, now, pwr, boot);
}

bool gestures_pending(const button_gestures_t *g) {
    for (unsigned i = 0; i < KEY_COUNT; ++i) {
        const button_state_t *b = &g->keys[i];
        if (b->pending_short || b->settling || (b->down && !b->consumed)) return true;
    }
    return g->count != 0;
}

void gestures_discard_boot(button_gestures_t *g) {
    unsigned count = g->count;
    while (count--) {
        btn_event_t ev = gestures_pop(g);
        if (ev != BTN_EV_BOOT_SHORT && ev != BTN_EV_BOOT_DOUBLE && ev != BTN_EV_BOOT_LONG)
            enqueue(g, ev);
    }
    button_state_t *b = &g->keys[KEY_BOOT];
    b->down = b->raw_down;
    b->consumed = true;
    b->wake_only = b->pending_short = b->second_press = b->settling = false;
}
