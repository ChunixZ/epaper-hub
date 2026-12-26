#include "status_reporting.h"
#include "esp_attr.h"
#include "nvs.h"

static unsigned interval_minutes = 60;
RTC_DATA_ATTR static report_schedule_t schedule;

void status_reporting_load(void) {
    interval_minutes = 60;
    nvs_handle_t handle;
    if (nvs_open("epaper_report", NVS_READONLY, &handle) != ESP_OK) return;
    uint16_t saved;
    if (nvs_get_u16(handle, "minutes", &saved) == ESP_OK && report_interval_valid(saved)) interval_minutes = saved;
    nvs_close(handle);
}

unsigned status_reporting_minutes(void) { return interval_minutes; }

bool status_reporting_save(unsigned minutes) {
    if (!report_interval_valid(minutes)) return false;
    if (interval_minutes == minutes) return true;
    nvs_handle_t handle;
    if (nvs_open("epaper_report", NVS_READWRITE, &handle) != ESP_OK) return false;
    bool saved = nvs_set_u16(handle, "minutes", (uint16_t)minutes) == ESP_OK && nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    if (saved) interval_minutes = minutes;
    return saved;
}

bool status_reporting_due(time_t now) {
    return interval_minutes && (!schedule.attempted || now < schedule.last_attempt ||
                                now - schedule.last_attempt >= interval_minutes * 60U);
}

void status_reporting_attempt(time_t now) { schedule = (report_schedule_t){now, true}; }
unsigned status_reporting_wait(time_t now) { return report_wait_seconds(schedule, now, interval_minutes); }
