#include "status_reporting.h"
#include "nvs.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int durable = -1, pending = -1, fault;

int nvs_open(const char *name, int mode, nvs_handle_t *handle) {
    assert(!strcmp(name, "epaper_report"));
    *handle = 1;
    return fault == 1 ? -1 : ESP_OK;
}
void nvs_close(nvs_handle_t handle) { pending = -1; }
int nvs_get_u16(nvs_handle_t handle, const char *key, uint16_t *out) {
    assert(!strcmp(key, "minutes"));
    if (durable < 0) return ESP_ERR_NVS_NOT_FOUND;
    *out = (uint16_t)durable;
    return ESP_OK;
}
int nvs_set_u16(nvs_handle_t handle, const char *key, uint16_t value) {
    assert(!strcmp(key, "minutes"));
    if (fault == 2) return -1;
    pending = value;
    return ESP_OK;
}
int nvs_commit(nvs_handle_t handle) {
    if (fault == 3) return -1;
    if (pending >= 0) durable = pending;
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
    puts("PASS: hourly reporting, persistence, failures, disable, clock/photo/lock deadlines");
}
