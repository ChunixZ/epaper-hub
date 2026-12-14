#pragma once
#include <stdbool.h>
#include <stdint.h>

void bsp_power_init(void);
void bsp_epd_power(bool on);
void bsp_audio_power(bool on);
void bsp_led_set(bool on);
bool bsp_led_get(void);
void bsp_vbat_latch(bool on);

float bsp_battery_voltage(void);
uint8_t bsp_battery_percent(void);
bool bsp_is_usb_powered(void);

// Enter Deep Sleep keeping VBAT latched (GPIO17 hold), waking on timer or PWR/BOOT/RTC_INT
void bsp_enter_deep_sleep(uint64_t sleep_seconds);
// Hard power off on battery (releases GPIO17 hold and pulls LOW)
void bsp_hard_power_off(void);
