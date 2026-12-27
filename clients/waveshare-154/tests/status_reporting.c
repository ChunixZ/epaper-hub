#include "status_reporting.h"
#include "nvs.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int durable = -1, pending = -1;
static int durable_power = -1, pending_power = -1;
static int fault;

int nvs_open(const char *name, int mode, nvs_handle_t *handle) {
    assert(!strcmp(name, "epaper_report"));
    *handle = 1;
    return fault == 1 ? -1 : ESP_OK;
}
void nvs_close(nvs_handle_t handle) {
    pending = -1;
    pending_power = -1;
}
int nvs_get_u16(nvs_handle_t handle, const char *key, uint16_t *out) {
    if (!strcmp(key, "minutes")) {
        if (durable < 0) return ESP_ERR_NVS_NOT_FOUND;
        *out = (uint16_t)durable;
        return ESP_OK;
    }
    if (!strcmp(key, "power")) {
        if (durable_power < 0) return ESP_ERR_NVS_NOT_FOUND;
        *out = (uint16_t)durable_power;
        return ESP_OK;
    }
    assert(0 && "unexpected NVS key");
    return ESP_ERR_NVS_NOT_FOUND;
}
int nvs_set_u16(nvs_handle_t handle, const char *key, uint16_t value) {
    if (fault == 2) return -1;
    if (!strcmp(key, "minutes")) {
        pending = value;
        return ESP_OK;
    }
    if (!strcmp(key, "power")) {
        pending_power = value;
        return ESP_OK;
    }
    assert(0 && "unexpected NVS key");
    return -1;
}
int nvs_commit(nvs_handle_t handle) {
    if (fault == 3) return -1;
    if (pending >= 0) durable = pending;
    if (pending_power >= 0) durable_power = pending_power;
    return ESP_OK;
}

int main(void) {
    status_reporting_load();
    assert(status_reporting_minutes() == 60 && status_reporting_due(0) && status_reporting_wait(0) == 1);
    status_reporting_attempt(100);
    assert(!status_reporting_due(3699) && status_reporting_wait(3699) == 1);
    assert(status_reporting_due(3700) && status_reporting_wait(3700) == 1);
    assert(status_reporting_wait(100) == 3600 && status_reporting_due(99));
    assert(!status_reporting_save(1) && !status_reporting_save(65535));
    for (fault = 1; fault <= 3; fault++) {
        assert(!status_reporting_save(120) && status_reporting_minutes() == 60);
    }
    fault = 0;
    assert(status_reporting_save(120) && status_reporting_wait(100) == 7200);
    status_reporting_load();
    assert(status_reporting_minutes() == 120);
    assert(status_reporting_save(0) && !status_reporting_due(99999) && !status_reporting_wait(99999));
    status_reporting_load();
    assert(status_reporting_minutes() == 0);
    assert(status_reporting_save(1440));
    status_reporting_attempt(200);
    assert(status_reporting_wait(200) == 86400 && !status_reporting_due(86599) && status_reporting_due(86600));
    durable = 11;
    status_reporting_load();
    assert(status_reporting_minutes() == 60);

    // Low-battery adaptive backoff (<=25% doubles interval up to 360m unless USB powered)
    assert(report_effective_minutes(60, 20, false, true) == 120);
    assert(report_effective_minutes(60, 20, true, true) == 60);
    assert(report_effective_minutes(60, 20, false, false) == 60);
    assert(report_effective_minutes(60, 26, false, true) == 60);
    assert(report_effective_minutes(360, 15, false, true) == 360);
    assert(report_effective_minutes(1440, 15, false, true) == 1440);
    assert(report_effective_minutes(0, 10, false, true) == 0);

    // Night quiet hours: daytime span (00:00..07:00 UTC+8) & overnight wrap (23:00..07:00 UTC+8)
    report_power_cfg_t quiet_day = {true, 0, 7, true};
    assert(report_in_quiet_hours(0, quiet_day) && report_in_quiet_hours(6, quiet_day) && !report_in_quiet_hours(7, quiet_day));
    report_power_cfg_t quiet_wrap = {true, 23, 7, true};
    assert(report_in_quiet_hours(23, quiet_wrap) && report_in_quiet_hours(0, quiet_wrap) && !report_in_quiet_hours(22, quiet_wrap) && !report_in_quiet_hours(7, quiet_wrap));
    assert(!report_power_cfg_valid((report_power_cfg_t){true, 7, 7, true}));

    // Choose a known UTC timestamp: 2026-12-27 00:30:00 UTC+8 == 2026-12-26 16:30:00 UTC
    // Epoch for 2026-12-26 16:00:00 UTC: compute from 1735689600 (2025-01-01 00:00:00 UTC) + (365 + 359)*86400 + 16*3600
    const time_t utc_0030_bj = (time_t)1735689600 + (time_t)(365 + 359) * 86400 + 16 * 3600 + 1800;
    assert(report_quiet_defer_seconds(utc_0030_bj, REPORT_TZ_OFFSET_S, quiet_day) == (6 * 3600 + 1800));
    const time_t utc_2330_bj = utc_0030_bj - 3600; // 23:30 UTC+8
    assert(report_quiet_defer_seconds(utc_2330_bj, REPORT_TZ_OFFSET_S, quiet_wrap) == (7 * 3600 + 1800));
    assert(report_quiet_defer_seconds(utc_2330_bj, REPORT_TZ_OFFSET_S, quiet_day) == 0);

    // Save/load power config through NVS & exercise status_reporting_due/wait with quiet + low battery
    assert(!status_reporting_save_power((report_power_cfg_t){true, 7, 7, true}));
    assert(status_reporting_save_power(quiet_wrap));
    status_reporting_load();
    report_power_cfg_t loaded = status_reporting_power_cfg();
    assert(loaded.quiet_enabled && loaded.quiet_start_hour == 23 && loaded.quiet_end_hour == 7 && loaded.low_bat_backoff);

    status_reporting_set_battery(20, false);
    status_reporting_attempt(utc_2330_bj - 7200); // 21:30 UTC+8, due at 23:30 UTC+8 -> deferred to 07:00 UTC+8
    assert(!status_reporting_due(utc_2330_bj));
    assert(status_reporting_wait(utc_2330_bj) == (1 + 7 * 3600 + 1800) - 1 || status_reporting_wait(utc_2330_bj) == (7 * 3600 + 1800));
    // Verify unsynced epoch never gets blocked by quiet hours
    assert(report_quiet_defer_seconds(1000, REPORT_TZ_OFFSET_S, quiet_wrap) == 0);

    report_sleep_plan_t p = report_sleep_plan(60, 3600, false);
    assert(p.seconds == 60 && !p.report_only && !p.normal_remaining);
    p = report_sleep_plan(900, 1, false);
    assert(p.seconds == 1 && p.normal_remaining == 899 && p.report_only);
    p = report_sleep_plan(p.normal_remaining, 3600, false);
    assert(p.seconds == 899 && !p.normal_remaining && !p.report_only);
    p = report_sleep_plan(0, 3600, true);
    assert(p.seconds == 3600 && p.report_only);
    p = report_sleep_plan(0, 0, true);
    assert(!p.seconds);
    p = report_sleep_plan(15, 0, false);
    assert(p.seconds == 15 && !p.report_only);
    p = report_sleep_plan(3600, 3600, false);
    assert(p.seconds == 3600 && !p.report_only);
    puts("PASS: hourly reporting, quiet hours, low-bat backoff, persistence, failures, disable, clock/photo/lock deadlines");
}
