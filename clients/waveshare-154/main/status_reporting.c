#include "status_reporting.h"
#include "esp_attr.h"
#include "nvs.h"

static unsigned interval_minutes = 60;
static report_power_cfg_t power_cfg = {false, 0, 7, true};
static uint8_t s_bat_pct = 100;
static bool s_usb_powered = false;
RTC_DATA_ATTR static report_schedule_t schedule;

static uint16_t pack_power_cfg(report_power_cfg_t cfg) {
    return (uint16_t)(0x8000U |
                      (cfg.quiet_enabled ? 1U : 0U) |
                      (cfg.low_bat_backoff ? 2U : 0U) |
                      (((uint16_t)(cfg.quiet_start_hour & 0x1FU)) << 2) |
                      (((uint16_t)(cfg.quiet_end_hour & 0x1FU)) << 7));
}

static bool unpack_power_cfg(uint16_t packed, report_power_cfg_t *out) {
    if ((packed & 0x8000U) == 0) return false;
    report_power_cfg_t cfg = {
        .quiet_enabled = (packed & 1U) != 0,
        .quiet_start_hour = (uint8_t)((packed >> 2) & 0x1FU),
        .quiet_end_hour = (uint8_t)((packed >> 7) & 0x1FU),
        .low_bat_backoff = (packed & 2U) != 0,
    };
    if (!report_power_cfg_valid(cfg)) return false;
    *out = cfg;
    return true;
}

void status_reporting_load(void) {
    interval_minutes = 60;
    power_cfg = report_power_default();
    nvs_handle_t handle;
    if (nvs_open("epaper_report", NVS_READONLY, &handle) != ESP_OK) return;
    uint16_t saved;
    if (nvs_get_u16(handle, "minutes", &saved) == ESP_OK && report_interval_valid(saved)) interval_minutes = saved;
    uint16_t packed;
    if (nvs_get_u16(handle, "power", &packed) == ESP_OK) {
        report_power_cfg_t loaded;
        if (unpack_power_cfg(packed, &loaded)) power_cfg = loaded;
    }
    nvs_close(handle);
}

unsigned status_reporting_minutes(void) { return interval_minutes; }

report_power_cfg_t status_reporting_power_cfg(void) { return power_cfg; }

void status_reporting_set_battery(uint8_t bat_pct, bool usb_powered) {
    s_bat_pct = bat_pct;
    s_usb_powered = usb_powered;
}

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

bool status_reporting_save_power(report_power_cfg_t cfg) {
    if (!report_power_cfg_valid(cfg)) return false;
    if (power_cfg.quiet_enabled == cfg.quiet_enabled &&
        power_cfg.quiet_start_hour == cfg.quiet_start_hour &&
        power_cfg.quiet_end_hour == cfg.quiet_end_hour &&
        power_cfg.low_bat_backoff == cfg.low_bat_backoff) {
        return true;
    }
    nvs_handle_t handle;
    if (nvs_open("epaper_report", NVS_READWRITE, &handle) != ESP_OK) return false;
    uint16_t packed = pack_power_cfg(cfg);
    bool saved = nvs_set_u16(handle, "power", packed) == ESP_OK && nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    if (saved) power_cfg = cfg;
    return saved;
}

bool status_reporting_due(time_t now) {
    return report_due_ex(schedule, now, interval_minutes, power_cfg, s_bat_pct, s_usb_powered, REPORT_TZ_OFFSET_S);
}

void status_reporting_attempt(time_t now) { schedule = (report_schedule_t){now, true}; }

unsigned status_reporting_wait(time_t now) {
    return report_wait_seconds_ex(schedule, now, interval_minutes, power_cfg, s_bat_pct, s_usb_powered, REPORT_TZ_OFFSET_S);
}
