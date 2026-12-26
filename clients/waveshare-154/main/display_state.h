#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <time.h>

enum { PAGE_HISTORY = 32 };
typedef struct {
    long offsets[PAGE_HISTORY];
    unsigned next, count;
} page_history_t;

static inline void page_remember(page_history_t *h, long pos) {
    h->offsets[h->next] = pos;
    h->next = (h->next + 1) % PAGE_HISTORY;
    if (h->count < PAGE_HISTORY) h->count++;
}

static inline long page_previous(page_history_t *h) {
    if (!h->count) return -1;
    h->next = (h->next + PAGE_HISTORY - 1) % PAGE_HISTORY;
    h->count--;
    return h->offsets[h->next];
}

static inline bool page_has_next(long pos, size_t used, long total) {
    return pos >= 0 && pos < total && used && used < (size_t)(total - pos);
}

// IDF RTC+HRT system time survives deep sleep. Only evaluate on scheduled wakes.
typedef struct {
    time_t last_attempt;
    unsigned delay_s;
} sync_schedule_t;

static inline bool sync_due(sync_schedule_t schedule, time_t now) {
    return now < schedule.last_attempt || now - schedule.last_attempt >= schedule.delay_s;
}

static inline void sync_finished(sync_schedule_t *schedule, time_t now, bool success) {
    schedule->last_attempt = now;
    if (success) schedule->delay_s = 1800;
    else if (schedule->delay_s == 0 || schedule->delay_s == 1800) schedule->delay_s = 300;
    else if (schedule->delay_s < 1200) schedule->delay_s *= 2;
}

// Unix time from the gateway, independent of the MCU's elapsed time used for scheduling.
typedef struct {
    uint32_t clock_ts;
    uint32_t telemetry_ts;
    uint32_t diag_ts;
} sync_success_t;

static inline void record_sync(sync_success_t *last, uint32_t stamp, bool clock_ok, bool posted, bool diag_ok) {
    if (!stamp) return;
    if (clock_ok) last->clock_ts = stamp;
    if (posted) last->telemetry_ts = stamp;
    if (diag_ok) last->diag_ts = stamp;
}

static inline const char *telemetry_mode(int mode) {
    static const char *const names[] = {"clock", "dashboard", "voice", "book", "vocab", "photo", "settings"};
    return (unsigned)mode < sizeof(names) / sizeof(names[0]) ? names[mode] : "unknown";
}
