#include "button_gestures.h"
#include <assert.h>
#include <stdio.h>

static button_gestures_t g;
static int interval, previous;
static bool pwr, boot;

static void start(int t, bool p, bool b, bool wp, bool wb, bool locked) {
    previous = t;
    pwr = p;
    boot = b;
    gestures_init(&g, t * 1000LL, p, b, wp, wb, locked);
}

// Always deliver actual GPIO edges. Vary the timer from 5 ms to fully stalled.
static void sample(int t, bool p, bool b) {
    assert(t >= previous);
    if (interval) {
        for (int tick = previous + interval; tick < t; tick += interval)
            gestures_sample(&g, tick * 1000LL, pwr, boot);
    }
    gestures_sample(&g, t * 1000LL, p, b);
    previous = t;
    pwr = p;
    boot = b;
}

static void expect(btn_event_t event) {
    btn_event_t actual = gestures_pop(&g);
    if (actual != event) fprintf(stderr, "timer=%d t=%d expected=%d actual=%d\n", interval, previous, event, actual);
    assert(actual == event);
}

static void done(void) {
    sample(previous + 1000, false, false);
    expect(BTN_EV_NONE);
    assert(!gestures_pending(&g));
}

static void press(int t, bool power) { sample(t, power, !power); }
static void release(int t) { sample(t, false, false); }
static void reset(void) { start(0, false, false, false, false, false); }

static void test_button(bool power) {
    const int hold = power ? 800 : 500;
    const btn_event_t tap = power ? BTN_EV_PWR_SHORT : BTN_EV_BOOT_SHORT;
    const btn_event_t twice = power ? BTN_EV_PWR_DOUBLE : BTN_EV_BOOT_DOUBLE;
    const btn_event_t held = power ? BTN_EV_PWR_LONG : BTN_EV_BOOT_LONG;
    reset();
    press(0, power); release(19);
    done();

    for (int duration = hold - 25; duration <= hold + 25; ++duration) {
        reset();
        press(0, power); release(duration);
        release(duration + 400);
        expect(duration < hold ? tap : held);
        done();
    }
    for (int gap = 20; gap <= 450; gap++) {
        reset();
        press(0, power); release(80);
        press(80 + gap, power); release(150 + gap); release(510 + gap);
        if (gap <= 350) expect(twice);
        else { expect(tap); expect(tap); }
        done();
    }

    // Bounce straddling the long-press deadline must not convert a tap to a hold.
    reset();
    press(0, power); release(hold - 6); press(hold - 2, power);
    press(hold, power); release(hold + 4);
    release(hold + 400); expect(tap); done();

    // Bounce straddling the double-tap deadline must not split one gesture.
    reset();
    press(0, power); release(70);
    press(416, power); release(418); release(420); press(423, power);
    release(510); release(830); expect(twice); done();

    // Sweep jitter around the old and new deadlines, with bounce on
    // both presses and releases. Do not let UI polling pop a premature tap.
    for (int gap = 220; gap <= 380; ++gap) {
        reset();
        press(0, power); release(3); press(6, power);
        release(70); press(74, power); release(77);
        release(250); expect(BTN_EV_NONE);
        int second = 70 + gap;
        press(second, power); release(second + 4); press(second + 9, power);
        press(second + 50, power);
        if (gap <= 350) expect(BTN_EV_NONE);
        else expect(tap);
        release(second + 90); press(second + 93, power); release(second + 97);
        release(second + 500);
        expect(gap <= 350 ? twice : tap);
        done();
    }

    // A short glitch near the deadline is not a second click.
    reset();
    press(0, power); release(70);
    press(416, power); release(421); release(450);
    expect(tap); done();

    // A second down at the inclusive limit may be held past that limit.
    reset();
    press(0, power); release(70);
    press(420, power); press(660, power); expect(BTN_EV_NONE);
    release(700); release(730); expect(twice); done();

    // Press bounce on the first tap, followed by a long second press.
    reset();
    press(0, power); release(3); press(7, power); release(100);
    press(320, power); press(320 + hold, power); expect(held);
    press(320 + hold + 500, power); release(320 + hold + 600); done();

    // A press that has not yet settled when sleep is due still counts as activity.
    reset();
    press(50, power); release(130); press(300, power);
    assert(gestures_pending(&g));
    release(370); release(400); expect(twice); done();
}

static void test_two_buttons(void) {
    reset();
    press(0, false); release(50); press(100, true); release(150);
    press(200, false); release(250); release(650);
    expect(BTN_EV_BOOT_SHORT); expect(BTN_EV_PWR_SHORT); expect(BTN_EV_BOOT_SHORT); done();

    reset();
    press(0, false); sample(80, true, true); sample(579, true, true);
    expect(BTN_EV_NONE);
    sample(580, true, true); expect(BTN_EV_COMBO_LONG);
    sample(700, true, false); release(1600); done();

    reset();
    sample(0, true, true); release(500); release(600); expect(BTN_EV_COMBO_LONG); done();

    reset();
    press(0, true); release(70); press(130, false); release(190); release(500);
    gestures_discard_boot(&g);
    expect(BTN_EV_PWR_SHORT); done();
}

static void test_wake(void) {
    // A wake press released before GPIO setup has unknown duration.
    start(900, false, false, true, false, false);
    release(1300); expect(BTN_EV_PWR_SHORT); done();
    start(900, false, false, false, true, false);
    press(980, false); release(1040); release(1400); expect(BTN_EV_BOOT_DOUBLE); done();
    start(75, true, false, true, false, false);
    press(800, true); expect(BTN_EV_PWR_LONG); release(900); done();
    start(75, false, false, false, true, true);
    release(500); done();
    start(75, true, false, true, false, true);
    release(150); press(450, true); release(540); release(600);
    expect(BTN_EV_PWR_DOUBLE); done();
    start(75, false, false, false, true, true);
    press(250, false); release(320); release(600);
    expect(BTN_EV_BOOT_DOUBLE); done();
    start(75, true, false, true, false, true);
    release(850); release(900); expect(BTN_EV_NONE);
    press(950, true); release(1020); release(1450); expect(BTN_EV_PWR_SHORT); done();
}

int main(void) {
    const int periods[] = {5, 23, 80, 0};
    for (unsigned i = 0; i < sizeof(periods) / sizeof(periods[0]); ++i) {
        interval = periods[i];
        test_button(false);
        test_button(true);
        test_two_buttons();
        test_wake();
    }
    puts("PASS: buttons, debounce, gesture boundaries, delayed timer, combo, wake and discard");
}
