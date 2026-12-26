#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

static inline bool report_interval_valid(unsigned minutes) {
    return minutes == 0 || minutes == 15 || minutes == 30 || minutes == 60 ||
           minutes == 120 || minutes == 360 || minutes == 1440;
}

typedef struct {
    time_t last_attempt;
    bool attempted;
} report_schedule_t;

typedef struct {
    unsigned seconds, normal_remaining;
    bool report_only;
} report_sleep_plan_t;

static inline report_sleep_plan_t report_sleep_plan(unsigned normal, unsigned report, bool locked) {
    bool report_first = report && (!normal || report < normal);
    unsigned next = report_first ? report : normal;
    return (report_sleep_plan_t){next, normal > next ? normal - next : 0, locked || report_first};
}

static inline unsigned report_wait_seconds(report_schedule_t schedule, time_t now, unsigned minutes) {
    if (!minutes) return 0;
    if (!schedule.attempted || now < schedule.last_attempt) return 1;
    time_t elapsed = now - schedule.last_attempt;
    unsigned interval = minutes * 60U;
    return elapsed >= interval ? 1 : interval - (unsigned)elapsed;
}

void status_reporting_load(void);
unsigned status_reporting_minutes(void);
bool status_reporting_save(unsigned minutes);
bool status_reporting_due(time_t now);
void status_reporting_attempt(time_t now);
unsigned status_reporting_wait(time_t now);
