#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#define REPORT_TZ_OFFSET_S (8 * 3600)
#define REPORT_MIN_VALID_EPOCH ((time_t)1700000000)
#define REPORT_LOW_BAT_PCT 25U

static inline bool report_interval_valid(unsigned minutes) {
    return minutes == 0 || minutes == 15 || minutes == 30 || minutes == 60 ||
           minutes == 120 || minutes == 360 || minutes == 1440;
}

static inline bool report_hour_valid(unsigned hour) {
    return hour <= 23U;
}

typedef struct {
    bool quiet_enabled;
    uint8_t quiet_start_hour;
    uint8_t quiet_end_hour;
    bool low_bat_backoff;
} report_power_cfg_t;

static inline report_power_cfg_t report_power_default(void) {
    return (report_power_cfg_t){false, 0, 7, true};
}

static inline bool report_power_cfg_valid(report_power_cfg_t cfg) {
    return report_hour_valid(cfg.quiet_start_hour) && report_hour_valid(cfg.quiet_end_hour) &&
           (!cfg.quiet_enabled || cfg.quiet_start_hour != cfg.quiet_end_hour);
}

static inline bool report_in_quiet_hours(unsigned hour, report_power_cfg_t cfg) {
    if (!cfg.quiet_enabled || !report_power_cfg_valid(cfg) || !report_hour_valid(hour)) return false;
    if (cfg.quiet_start_hour < cfg.quiet_end_hour) {
        return hour >= cfg.quiet_start_hour && hour < cfg.quiet_end_hour;
    }
    return hour >= cfg.quiet_start_hour || hour < cfg.quiet_end_hour;
}

static inline unsigned report_effective_minutes(unsigned base_minutes, uint8_t bat_pct,
                                                bool usb_powered, bool low_bat_backoff) {
    if (!base_minutes) return 0;
    if (!usb_powered && low_bat_backoff && bat_pct > 0 && bat_pct <= REPORT_LOW_BAT_PCT && base_minutes < 360U) {
        unsigned doubled = base_minutes * 2U;
        return doubled > 360U ? 360U : doubled;
    }
    return base_minutes;
}

static inline unsigned report_quiet_defer_seconds(time_t target_utc, int tz_offset_s, report_power_cfg_t cfg) {
    if (!cfg.quiet_enabled || !report_power_cfg_valid(cfg) || target_utc < REPORT_MIN_VALID_EPOCH) return 0;
    time_t local = target_utc + (time_t)tz_offset_s;
    if (local <= 0) return 0;
    unsigned sec_of_day = (unsigned)(local % 86400);
    unsigned hour = sec_of_day / 3600U;
    if (!report_in_quiet_hours(hour, cfg)) return 0;
    unsigned end_sec = (unsigned)cfg.quiet_end_hour * 3600U;
    if (sec_of_day < end_sec) return end_sec - sec_of_day;
    return (86400U - sec_of_day) + end_sec;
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

static inline unsigned report_wait_seconds_ex(report_schedule_t schedule, time_t now, unsigned base_minutes,
                                              report_power_cfg_t cfg, uint8_t bat_pct, bool usb_powered,
                                              int tz_offset_s) {
    unsigned eff = report_effective_minutes(base_minutes, bat_pct, usb_powered, cfg.low_bat_backoff);
    if (!eff) return 0;
    unsigned wait = report_wait_seconds(schedule, now, eff);
    unsigned defer = report_quiet_defer_seconds(now + (time_t)wait, tz_offset_s, cfg);
    return defer ? (wait + defer) : wait;
}

static inline bool report_due_ex(report_schedule_t schedule, time_t now, unsigned base_minutes,
                                 report_power_cfg_t cfg, uint8_t bat_pct, bool usb_powered, int tz_offset_s) {
    unsigned eff = report_effective_minutes(base_minutes, bat_pct, usb_powered, cfg.low_bat_backoff);
    if (!eff) return false;
    if (report_quiet_defer_seconds(now, tz_offset_s, cfg) > 0) return false;
    return !schedule.attempted || now < schedule.last_attempt ||
           (unsigned)(now - schedule.last_attempt) >= eff * 60U;
}

void status_reporting_load(void);
unsigned status_reporting_minutes(void);
bool status_reporting_save(unsigned minutes);
report_power_cfg_t status_reporting_power_cfg(void);
bool status_reporting_save_power(report_power_cfg_t cfg);
void status_reporting_set_battery(uint8_t bat_pct, bool usb_powered);
bool status_reporting_due(time_t now);
void status_reporting_attempt(time_t now);
unsigned status_reporting_wait(time_t now);
