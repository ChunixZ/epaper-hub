#pragma once
#include <stdbool.h>
#include <stdint.h>

void bsp_epd_init_bus(void);
// Full refresh (clears ghosting, ~2s) and updates RTC prev_fb
bool bsp_epd_flush_full(const uint8_t *fb_5000);
// Fast flicker-free partial refresh (~0.35s) restoring previous frame from RTC RAM across deep sleep!
bool bsp_epd_flush_partial(const uint8_t *fb_5000);
// Wait for any active refresh to finish, send SSD1681 deep-sleep (0x10 0x01), then cut EPD power.
void bsp_epd_shutdown(void);
bool bsp_epd_has_rtc_prev_frame(void);
bool bsp_epd_frame_matches(const uint8_t *fb_5000);
