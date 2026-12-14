#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "driver/i2c_master.h"

typedef struct {
    int year;
    int month;
    int day;
    int weekday; // 0=Sun..6=Sat
    int hour;
    int minute;
    int second;
} rtc_datetime_t;

bool bsp_sensors_init(void);
i2c_master_bus_handle_t bsp_i2c_get_bus(void);
bool bsp_shtc3_read(float *temp_c, float *hum_pct);
bool bsp_rtc_get_time(rtc_datetime_t *dt);
bool bsp_rtc_set_time(const rtc_datetime_t *dt);
