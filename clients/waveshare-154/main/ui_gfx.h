#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void gfx_clear(uint8_t *fb, bool white);
void gfx_pixel(uint8_t *fb, int x, int y, bool black);
void gfx_hline(uint8_t *fb, int x, int y, int w, bool black);
void gfx_vline(uint8_t *fb, int x, int y, int h, bool black);
void gfx_rect(uint8_t *fb, int x, int y, int w, int h, bool black, bool filled);
void gfx_rect_thick(uint8_t *fb, int x, int y, int w, int h, int t, bool black);
void gfx_progress(uint8_t *fb, int x, int y, int w, int h, int pct);

// Built-in bold ASCII, Flash CJK UI (12px/16px), & TF-card .epf UTF-8 text renderers
bool gfx_load_epf_font(const char *path);
uint16_t gfx_epf_size(void);
void gfx_set_pref_font_px(uint8_t px);
int  gfx_ascii_width(const char *s, int scale);
void gfx_text_ascii(uint8_t *fb, int x, int y, const char *s, int scale, bool black);
void gfx_text_ascii_bold(uint8_t *fb, int x, int y, const char *s, int scale, bool black);

// Mixed Chinese + ASCII UI text using built-in Flash 12x12 / 16x16 glyphs (works even without TF card!)
int  gfx_ui_width(const char *utf8, int size_px);
void gfx_text_ui(uint8_t *fb, int x, int y, const char *utf8, int size_px, bool black);
void gfx_text_ui_center(uint8_t *fb, int y, const char *utf8, int size_px, bool black);
void gfx_text_ui_center_in(uint8_t *fb, int x0, int box_w, int y, const char *utf8, int size_px, bool black);
int  gfx_text_ipa_center(uint8_t *fb, int y, const char *utf8, bool black);

// Multi-line wrapped box (uses TF .epf if loaded, falls back to built-in 16px Chinese + 2x ASCII)
void gfx_text_utf8(uint8_t *fb, int x, int y, int max_w, const char *utf8, bool black);
size_t gfx_text_utf8_box(uint8_t *fb, int x, int y, int max_w, int max_h, const char *utf8, bool black);

// High-clarity geometric bold digits (razor sharp on 200x200 1-bit e-paper!)
void gfx_draw_giant_clock(uint8_t *fb, int cy_top, const char *hhmm);
int  gfx_med_digits_width(const char *str);
void gfx_draw_med_digits(uint8_t *fb, int x, int y, const char *str, bool black);

// Crisp 20x16 1-bit weather icon mapped from Open-Meteo WMO weather_code
void gfx_draw_weather_icon(uint8_t *fb, int x, int y, int wmo_code, bool black);

// v3 Full-bleed UI widgets (bilingual Chinese/English)
typedef enum {
    NET_ICON_OFF = 0,   // Wi-Fi unconfigured or last link failed (slashed Wi-Fi)
    NET_ICON_WIFI = 1,  // Wi-Fi configured / last link OK
    NET_ICON_BLE = 2,   // BLE phone bridge connected (reserved for v1.1 Companion App)
} net_icon_t;

void gfx_draw_net_icon(uint8_t *fb, int x, int y, net_icon_t state, bool black);
void gfx_set_charging(bool charging);
void gfx_draw_battery(uint8_t *fb, int x, int y, uint8_t pct, bool black);
void gfx_topbar_status(uint8_t *fb, const char *hhmm, const char *mmdd, const char *weather_short, uint8_t bat_pct, net_icon_t net_state);
void gfx_topbar_v2(uint8_t *fb, const char *tag, const char *title, const char *right_str);
void gfx_topbar_v2_bat(uint8_t *fb, const char *tag, const char *title, uint8_t bat_pct, net_icon_t net_state);
void gfx_draw_toggle(uint8_t *fb, int x, int y, bool on, bool inverted);
void gfx_draw_pill(uint8_t *fb, int right_x, int y, const char *text, bool inverted);
void gfx_draw_qr(uint8_t *fb, int x, int y, int scale, const char *text);

// Post-processing before EPD flush: rotation (0=0°,1=90°,2=180°,3=270°) & dark mode inversion
void gfx_finalize_fb(const uint8_t *src, uint8_t *dst, uint8_t rotation, bool invert);
