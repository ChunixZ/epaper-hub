#include "ui_gfx.h"
#include "board_pins.h"
#include "esp_heap_caps.h"
#include "qr_v3.h"
#include "ui_ipa_font.h"
#include "ui_zh_font.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Compact 5x7 ASCII font (0x20..0x7E)
static const uint8_t FONT5X7[95][5] = {
    {0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},{0x00,0x07,0x00,0x07,0x00},{0x14,0x7F,0x14,0x7F,0x14},
    {0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,0x08,0x64,0x62},{0x36,0x49,0x55,0x22,0x50},{0x00,0x05,0x03,0x00,0x00},
    {0x00,0x1C,0x22,0x41,0x00},{0x00,0x41,0x22,0x1C,0x00},{0x14,0x08,0x3E,0x08,0x14},{0x08,0x08,0x3E,0x08,0x08},
    {0x00,0x50,0x30,0x00,0x00},{0x08,0x08,0x08,0x08,0x08},{0x00,0x60,0x60,0x00,0x00},{0x20,0x10,0x08,0x04,0x02},
    {0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},
    {0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E},{0x00,0x36,0x36,0x00,0x00},{0x00,0x56,0x36,0x00,0x00},
    {0x08,0x14,0x22,0x41,0x00},{0x14,0x14,0x14,0x14,0x14},{0x00,0x41,0x22,0x14,0x08},{0x02,0x01,0x51,0x09,0x06},
    {0x32,0x49,0x79,0x41,0x3E},{0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},{0x3E,0x41,0x49,0x49,0x7A},
    {0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},{0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},
    {0x7F,0x40,0x40,0x40,0x40},{0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},
    {0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},{0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},
    {0x63,0x14,0x08,0x14,0x63},{0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43},{0x00,0x7F,0x41,0x41,0x00},
    {0x02,0x04,0x08,0x10,0x20},{0x00,0x41,0x41,0x7F,0x00},{0x04,0x02,0x01,0x02,0x04},{0x40,0x40,0x40,0x40,0x40},
    {0x00,0x01,0x02,0x04,0x00},{0x20,0x54,0x54,0x54,0x78},{0x7F,0x48,0x44,0x44,0x38},{0x38,0x44,0x44,0x44,0x20},
    {0x38,0x44,0x44,0x48,0x7F},{0x38,0x54,0x54,0x54,0x18},{0x08,0x7E,0x09,0x01,0x02},{0x0C,0x52,0x52,0x52,0x3E},
    {0x7F,0x08,0x04,0x04,0x78},{0x00,0x44,0x7D,0x40,0x00},{0x20,0x40,0x44,0x3D,0x00},{0x7F,0x10,0x28,0x44,0x00},
    {0x00,0x41,0x7F,0x40,0x00},{0x7C,0x04,0x18,0x04,0x78},{0x7C,0x08,0x04,0x04,0x78},{0x38,0x44,0x44,0x44,0x38},
    {0x7C,0x14,0x14,0x14,0x08},{0x08,0x14,0x14,0x18,0x7C},{0x7C,0x08,0x04,0x04,0x08},{0x48,0x54,0x54,0x54,0x20},
    {0x04,0x3F,0x44,0x40,0x20},{0x3C,0x40,0x40,0x20,0x7C},{0x1C,0x20,0x40,0x20,0x1C},{0x3C,0x40,0x30,0x40,0x3C},
    {0x44,0x28,0x10,0x28,0x44},{0x0C,0x50,0x50,0x50,0x3C},{0x44,0x64,0x54,0x4C,0x44},{0x00,0x08,0x36,0x41,0x00},
    {0x00,0x00,0x7F,0x00,0x00},{0x00,0x41,0x36,0x08,0x00},{0x10,0x08,0x08,0x10,0x08}
};

// 7-segment bitmask for crisp geometric digits
static const uint8_t SEG7[10] = {
    0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F,
};

static FILE *s_epf = NULL;
static uint16_t s_epf_size = 0;
static uint16_t s_epf_stride = 0;
static uint32_t s_epf_count = 0;
static uint32_t *s_epf_index = NULL;
static uint8_t *s_epf_glyphs = NULL; // Full glyph bitmap table cached in PSRAM when <= 768KB
#define EPF_CACHE_SLOTS 256
static uint32_t *s_epf_cache_cp = NULL;
static uint8_t *s_epf_cache_bmp = NULL;
static uint8_t s_pref_font_px = 20;

void gfx_set_pref_font_px(uint8_t px) {
    s_pref_font_px = (px == 16 || px == 20 || px == 24) ? px : 20;
}

void gfx_clear(uint8_t *fb, bool white) {
    memset(fb, white ? 0xFF : 0x00, EPD_BUF_SIZE);
}

void gfx_pixel(uint8_t *fb, int x, int y, bool black) {
    if (x < 0 || x >= EPD_WIDTH || y < 0 || y >= EPD_HEIGHT) return;
    int idx = y * 25 + (x >> 3);
    uint8_t mask = (uint8_t)(0x80 >> (x & 7));
    if (black) fb[idx] &= ~mask;
    else       fb[idx] |= mask;
}

void gfx_hline(uint8_t *fb, int x, int y, int w, bool black) {
    for (int i = 0; i < w; i++) gfx_pixel(fb, x + i, y, black);
}

void gfx_vline(uint8_t *fb, int x, int y, int h, bool black) {
    for (int i = 0; i < h; i++) gfx_pixel(fb, x, y + i, black);
}

void gfx_rect(uint8_t *fb, int x, int y, int w, int h, bool black, bool filled) {
    if (w <= 0 || h <= 0) return;
    if (filled) {
        for (int r = 0; r < h; r++) gfx_hline(fb, x, y + r, w, black);
    } else {
        gfx_hline(fb, x, y, w, black);
        gfx_hline(fb, x, y + h - 1, w, black);
        gfx_vline(fb, x, y, h, black);
        gfx_vline(fb, x + w - 1, y, h, black);
    }
}

void gfx_rect_thick(uint8_t *fb, int x, int y, int w, int h, int t, bool black) {
    for (int i = 0; i < t; i++) {
        gfx_rect(fb, x + i, y + i, w - i * 2, h - i * 2, black, false);
    }
}

void gfx_progress(uint8_t *fb, int x, int y, int w, int h, int pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    gfx_rect_thick(fb, x, y, w, h, 2, true);
    int fill = ((w - 6) * pct) / 100;
    if (fill > 0) gfx_rect(fb, x + 3, y + 3, fill, h - 6, true, true);
}

static void draw_round_bar(uint8_t *fb, int x, int y, int w, int h, bool black) {
    gfx_rect(fb, x, y, w, h, black, true);
    if (w >= 4 && h >= 4) {
        gfx_pixel(fb, x, y, !black);
        gfx_pixel(fb, x + w - 1, y, !black);
        gfx_pixel(fb, x, y + h - 1, !black);
        gfx_pixel(fb, x + w - 1, y + h - 1, !black);
    }
}

static void draw_seg_digit(uint8_t *fb, int x, int y, int w, int h, int t, int d, bool black) {
    if (d < 0 || d > 9) return;
    uint8_t m = SEG7[d];
    int mid = y + (h - t) / 2;
    int half_h = (h - t) / 2;
    if (m & 0x01) draw_round_bar(fb, x + 1, y, w - 2, t, black);
    if (m & 0x02) draw_round_bar(fb, x + w - t, y + 1, t, half_h, black);
    if (m & 0x04) draw_round_bar(fb, x + w - t, mid + 1, t, half_h, black);
    if (m & 0x08) draw_round_bar(fb, x + 1, y + h - t, w - 2, t, black);
    if (m & 0x10) draw_round_bar(fb, x, mid + 1, t, half_h, black);
    if (m & 0x20) draw_round_bar(fb, x, y + 1, t, half_h, black);
    if (m & 0x40) draw_round_bar(fb, x + 1, mid, w - 2, t, black);
}

enum {
    CLOCK_DIGIT_W = 36,
    CLOCK_DIGIT_H = 64,
    CLOCK_STROKE = 8,
    CLOCK_VBAR_INSET = 6,
    CLOCK_CENTER_GAP = 2,
    CLOCK_DIGIT_GAP = 6,
    CLOCK_COLON_GAP = 8,
    CLOCK_COLON_W = 8,
};

static void draw_clock_hbar(uint8_t *fb, int x, int y) {
    for (int row = 0; row < CLOCK_STROKE; row++) {
        int inset = row < CLOCK_STROKE / 2 ? 6 - row : row - 1;
        gfx_hline(fb, x + inset, y + row, CLOCK_DIGIT_W - 2 * inset, true);
    }
}

static void draw_clock_vbar(uint8_t *fb, int x, int y, bool right) {
    const int height = (CLOCK_DIGIT_H - CLOCK_CENTER_GAP) / 2 - CLOCK_VBAR_INSET;
    for (int row = 0; row < height; row++) {
        int edge = row < height / 2 ? row : height - 1 - row;
        int width = edge + 2 < CLOCK_STROKE ? edge + 2 : CLOCK_STROKE;
        gfx_hline(fb, x + (right ? CLOCK_DIGIT_W - width : 0), y + row, width, true);
    }
}

static void draw_clock_digit(uint8_t *fb, int x, int y, char digit) {
    if (digit < '0' || digit > '9') return;
    uint8_t segments = SEG7[digit - '0'];
    const int middle = CLOCK_DIGIT_H / 2 - CLOCK_STROKE / 2;
    const int bottom = CLOCK_DIGIT_H - CLOCK_STROKE;
    const int lower_vbar = (CLOCK_DIGIT_H + CLOCK_CENTER_GAP) / 2;
    // Bevel the segment ends so a white gap stays visible at each joint.
    if (segments & 0x01) draw_clock_hbar(fb, x, y);
    if (segments & 0x02) draw_clock_vbar(fb, x, y + CLOCK_VBAR_INSET, true);
    if (segments & 0x04) draw_clock_vbar(fb, x, y + lower_vbar, true);
    if (segments & 0x08) draw_clock_hbar(fb, x, y + bottom);
    if (segments & 0x10) draw_clock_vbar(fb, x, y + lower_vbar, false);
    if (segments & 0x20) draw_clock_vbar(fb, x, y + CLOCK_VBAR_INSET, false);
    if (segments & 0x40) draw_clock_hbar(fb, x, y + middle);
}

void gfx_draw_giant_clock(uint8_t *fb, int cy_top, const char *hhmm) {
    if (!hhmm || strlen(hhmm) != 5 || hhmm[2] != ':') return;
    const int width = 4 * CLOCK_DIGIT_W + 2 * CLOCK_DIGIT_GAP + 2 * CLOCK_COLON_GAP + CLOCK_COLON_W;
    int x = (EPD_WIDTH - width) / 2;
    draw_clock_digit(fb, x, cy_top, hhmm[0]);
    x += CLOCK_DIGIT_W + CLOCK_DIGIT_GAP;
    draw_clock_digit(fb, x, cy_top, hhmm[1]);
    x += CLOCK_DIGIT_W + CLOCK_COLON_GAP;
    gfx_rect(fb, x, cy_top + 16, CLOCK_COLON_W, CLOCK_COLON_W, true, true);
    gfx_rect(fb, x, cy_top + 40, CLOCK_COLON_W, CLOCK_COLON_W, true, true);
    x += CLOCK_COLON_W + CLOCK_COLON_GAP;
    draw_clock_digit(fb, x, cy_top, hhmm[3]);
    draw_clock_digit(fb, x + CLOCK_DIGIT_W + CLOCK_DIGIT_GAP, cy_top, hhmm[4]);
}

int gfx_med_digits_width(const char *str) {
    if (!str) return 0;
    int w = 0;
    for (int i = 0; str[i]; i++) {
        char c = str[i];
        if (c >= '0' && c <= '9') w += 18;
        else if (c == '.') w += 7;
        else if (c == '-') w += 12;
        else if (c == 'C') w += 17;
        else if (c == 'o') w += 9;
        else if (c == '%') w += 14;
        else w += 6;
    }
    return w > 3 ? (w - 2) : w;
}

void gfx_draw_med_digits(uint8_t *fb, int x, int y, const char *str, bool black) {
    const int dw = 15, dh = 26, t = 4;
    int cx = x;
    for (int i = 0; str && str[i]; i++) {
        char c = str[i];
        if (c >= '0' && c <= '9') {
            draw_seg_digit(fb, cx, y, dw, dh, t, c - '0', black);
            cx += dw + 3;
        } else if (c == '.') {
            gfx_rect(fb, cx, y + dh - 5, 4, 5, black, true);
            cx += 7;
        } else if (c == '-') {
            gfx_rect(fb, cx, y + dh / 2 - 2, 9, 4, black, true);
            cx += 12;
        } else if (c == 'C') {
            draw_round_bar(fb, cx + 1, y, 13, 4, black);
            draw_round_bar(fb, cx, y + 1, 4, dh - 2, black);
            draw_round_bar(fb, cx + 1, y + dh - 4, 13, 4, black);
            cx += 17;
        } else if (c == 'o') {
            gfx_rect_thick(fb, cx, y + 1, 7, 7, 2, black);
            cx += 9;
        } else if (c == '%') {
            gfx_text_ascii_bold(fb, cx, y + 8, "%", 2, black);
            cx += 14;
        } else {
            cx += 6;
        }
    }
}

static void draw_ascii_char(uint8_t *fb, int x, int y, char c, int scale, bool black) {
    if (c < 0x20 || c > 0x7E) c = '?';
    const uint8_t *col = FONT5X7[c - 0x20];
    for (int cx = 0; cx < 5; cx++) {
        uint8_t bits = col[cx];
        for (int cy = 0; cy < 7; cy++) {
            if (bits & (1 << cy)) {
                gfx_rect(fb, x + cx * scale, y + cy * scale, scale, scale, black, true);
            }
        }
    }
}

int gfx_ascii_width(const char *s, int scale) {
    return s ? (int)strlen(s) * (6 * scale) : 0;
}

void gfx_text_ascii(uint8_t *fb, int x, int y, const char *s, int scale, bool black) {
    if (!s) return;
    int cx = x;
    while (*s) {
        if (*s == '\n') { cx = x; y += 8 * scale + 2; s++; continue; }
        draw_ascii_char(fb, cx, y, *s, scale, black);
        cx += 6 * scale;
        s++;
    }
}

void gfx_text_ascii_bold(uint8_t *fb, int x, int y, const char *s, int scale, bool black) {
    gfx_text_ascii(fb, x, y, s, scale, black);
    gfx_text_ascii(fb, x + 1, y, s, scale, black);
}

static uint32_t next_utf8(const char **p) {
    const uint8_t *s = (const uint8_t *)(*p);
    if (!*s) return 0;
    if (*s < 0x80) { (*p)++; return *s; }
    if ((*s & 0xE0) == 0xC0 && s[1]) {
        uint32_t cp = ((*s & 0x1F) << 6) | (s[1] & 0x3F);
        (*p) += 2; return cp;
    }
    if ((*s & 0xF0) == 0xE0 && s[1] && s[2]) {
        uint32_t cp = ((*s & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        (*p) += 3; return cp;
    }
    if ((*s & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
        (*p) += 4; return '?';
    }
    (*p)++;
    return '?';
}

static int zh_find(uint32_t cp) {
    int lo = 0, hi = UI_ZH_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        if (UI_ZH_CP[mid] == cp) return mid;
        if (UI_ZH_CP[mid] < cp) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}

static void draw_zh_builtin(uint8_t *fb, int x, int y, int idx, int size_px, bool black) {
    const uint8_t *bmp = (size_px <= 12) ? UI_ZH_12[idx] : UI_ZH_16[idx];
    int sz = (size_px <= 12) ? 12 : 16;
    for (int gy = 0; gy < sz; gy++) {
        for (int gx = 0; gx < sz; gx++) {
            if (bmp[gy * 2 + (gx >> 3)] & (0x80 >> (gx & 7))) {
                gfx_pixel(fb, x + gx, y + gy, black);
            }
        }
    }
}

static const ui_ipa_glyph_t *ipa_find(uint32_t cp) {
    int lo = 0, hi = sizeof(UI_IPA) / sizeof(UI_IPA[0]) - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (UI_IPA[mid].code == cp) return &UI_IPA[mid];
        if (UI_IPA[mid].code < cp) lo = mid + 1;
        else hi = mid - 1;
    }
    return NULL;
}

static bool ipa_mark(uint32_t cp) {
    return cp == 0x0303 || cp == 0x0329 || cp == 0x0361;
}

static const char *ipa_line_end(const char *text, int limit, int *width) {
    *width = 0;
    while (*text && *text != '\n') {
        const char *next = text;
        uint32_t cp = next_utf8(&next);
        const ui_ipa_glyph_t *glyph = ipa_find(cp);
        // The supplied phonetic field can contain Chinese notes as well as IPA.
        int advance = glyph ? glyph->advance : (ipa_mark(cp) ? 0 : (zh_find(cp) >= 0 ? 13 : 6));
        if (*width + advance > limit) break;
        *width += advance;
        text = next;
    }
    return text;
}

static void draw_ipa_mark(uint8_t *fb, int x, int y, uint32_t cp, bool black) {
    if (cp == 0x0303) {
        gfx_hline(fb, x - 2, y + 1, 2, black);
        gfx_hline(fb, x, y + 2, 2, black);
        gfx_pixel(fb, x + 2, y + 1, black);
    } else if (cp == 0x0329) {
        gfx_vline(fb, x, y + 10, 3, black);
    } else {
        gfx_hline(fb, x - 1, y + 1, 3, black);
        gfx_pixel(fb, x - 2, y + 2, black);
        gfx_pixel(fb, x + 2, y + 2, black);
    }
}

int gfx_text_ipa_center(uint8_t *fb, int y, const char *utf8, bool black) {
    int lines = 0;
    const int limit = EPD_WIDTH - 8;
    const ui_ipa_glyph_t *dot = ipa_find('.');
    while (utf8 && *utf8 && lines < 2) {
        int width;
        const char *end = ipa_line_end(utf8, limit, &width);
        bool ellipsis = lines == 1 && *end;
        int suffix = ellipsis ? dot->advance * 3 : 0;
        if (ellipsis) end = ipa_line_end(utf8, limit - suffix, &width);
        int x = (EPD_WIDTH - width - suffix) / 2;
        int previous_advance = 0;
        int dots = ellipsis ? 3 : 0;
        while (utf8 < end || dots > 0) {
            uint32_t cp;
            if (utf8 < end) cp = next_utf8(&utf8);
            else { cp = '.'; dots--; }
            if (ipa_mark(cp)) {
                if (previous_advance > 0) {
                    int center = cp == 0x0361 ? x : x - previous_advance / 2;
                    draw_ipa_mark(fb, center, y, cp, black);
                }
                continue;
            }
            const ui_ipa_glyph_t *glyph = ipa_find(cp);
            if (glyph) {
                for (int gy = 0; gy < UI_IPA_HEIGHT; gy++) {
                    for (int gx = 0; gx < glyph->advance; gx++) {
                        if (glyph->rows[gy] & (0x8000 >> gx)) gfx_pixel(fb, x + gx, y + gy, black);
                    }
                }
                previous_advance = glyph->advance;
            } else {
                int zi = zh_find(cp);
                if (zi >= 0) draw_zh_builtin(fb, x, y, zi, 12, black);
                else draw_ascii_char(fb, x, y + 3, '?', 1, black);
                previous_advance = zi >= 0 ? 13 : 6;
            }
            x += previous_advance;
        }
        if (*utf8 == '\n') utf8++;
        lines++;
        y += UI_IPA_HEIGHT + 1;
    }
    return lines;
}

int gfx_ui_width(const char *utf8, int size_px) {
    if (!utf8) return 0;
    const char *p = utf8;
    int w = 0;
    int cjk_adv = (size_px <= 12) ? 13 : 17;
    int asc_adv = (size_px <= 12) ? 6 : 11;
    while (*p) {
        uint32_t cp = next_utf8(&p);
        if (cp == 0x00B0) w += (size_px <= 12) ? 5 : 7;
        else if (cp < 0x80) w += asc_adv;
        else w += cjk_adv;
    }
    return w;
}

void gfx_text_ui(uint8_t *fb, int x, int y, const char *utf8, int size_px, bool black) {
    if (!utf8) return;
    const char *p = utf8;
    int cx = x;
    int cjk_adv = (size_px <= 12) ? 13 : 17;
    int asc_scale = (size_px <= 12) ? 1 : 2;
    int asc_adv = (size_px <= 12) ? 6 : 11;
    int asc_yoff = (size_px <= 12) ? 3 : 1;

    while (*p) {
        if (*p == '\n') { cx = x; y += size_px + 3; p++; continue; }
        uint32_t cp = next_utf8(&p);
        if (cp == 0x00B0) { // crisp compact degree sign '°'
            if (size_px <= 12) {
                gfx_rect(fb, cx + 1, y + 1, 3, 3, black, false);
                cx += 5;
            } else {
                gfx_rect_thick(fb, cx + 1, y + 1, 5, 5, 1, black);
                cx += 7;
            }
        } else if (cp < 0x80) {
            draw_ascii_char(fb, cx, y + asc_yoff, (char)cp, asc_scale, black);
            if (asc_scale == 2) draw_ascii_char(fb, cx + 1, y + asc_yoff, (char)cp, asc_scale, black);
            cx += asc_adv;
        } else {
            int idx = zh_find(cp);
            if (idx >= 0) {
                draw_zh_builtin(fb, cx, y, idx, size_px, black);
            } else {
                gfx_rect(fb, cx + 1, y + 1, size_px - 2, size_px - 2, black, false);
            }
            cx += cjk_adv;
        }
    }
}

void gfx_text_ui_center(uint8_t *fb, int y, const char *utf8, int size_px, bool black) {
    gfx_text_ui_center_in(fb, 0, EPD_WIDTH, y, utf8, size_px, black);
}

void gfx_text_ui_center_in(uint8_t *fb, int x0, int box_w, int y, const char *utf8, int size_px, bool black) {
    int w = gfx_ui_width(utf8, size_px);
    int x = x0 + (box_w - w) / 2;
    if (x < x0 + 1) x = x0 + 1;
    gfx_text_ui(fb, x, y, utf8, size_px, black);
}

// Helper: draw crisp filled circle for weather icons
static void draw_circle_filled(uint8_t *fb, int cx, int cy, int r, bool black) {
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            if (dx * dx + dy * dy <= r * r) gfx_pixel(fb, cx + dx, cy + dy, black);
        }
    }
}

static void draw_cloud_20(uint8_t *fb, int x, int y, bool black) {
    // Crisp solid cloud body (width ~18, height ~9)
    draw_circle_filled(fb, x + 7, y + 4, 4, black);
    draw_circle_filled(fb, x + 12, y + 3, 4, black);
    draw_circle_filled(fb, x + 15, y + 5, 3, black);
    draw_circle_filled(fb, x + 4, y + 6, 3, black);
    gfx_rect(fb, x + 4, y + 5, 12, 4, black, true);
}

// Crisp 20x16 1-bit weather icon mapped from Open-Meteo WMO code
void gfx_draw_weather_icon(uint8_t *fb, int x, int y, int wmo_code, bool black) {
    if (wmo_code == 0) {
        // Clear Sun: solid core + 8 crisp rays
        int cx = x + 10, cy = y + 8;
        draw_circle_filled(fb, cx, cy, 4, black);
        gfx_vline(fb, cx, y + 0, 3, black);      // N
        gfx_vline(fb, cx, y + 13, 3, black);     // S
        gfx_hline(fb, x + 2, cy, 3, black);      // W
        gfx_hline(fb, x + 15, cy, 3, black);     // E
        // Diagonals
        gfx_pixel(fb, cx - 5, cy - 5, black); gfx_pixel(fb, cx - 4, cy - 4, black);
        gfx_pixel(fb, cx + 5, cy - 5, black); gfx_pixel(fb, cx + 4, cy - 4, black);
        gfx_pixel(fb, cx - 5, cy + 5, black); gfx_pixel(fb, cx - 4, cy + 4, black);
        gfx_pixel(fb, cx + 5, cy + 5, black); gfx_pixel(fb, cx + 4, cy + 4, black);
    } else if (wmo_code == 1 || wmo_code == 2) {
        // Partly cloudy: sun peeking top-left + cloud bottom-right
        draw_circle_filled(fb, x + 6, y + 5, 3, black);
        gfx_vline(fb, x + 6, y + 0, 2, black);
        gfx_hline(fb, x + 0, y + 5, 2, black);
        gfx_pixel(fb, x + 2, y + 1, black);
        gfx_pixel(fb, x + 10, y + 1, black);
        draw_cloud_20(fb, x + 2, y + 6, black);
    } else if (wmo_code == 3) {
        // Overcast cloud
        draw_cloud_20(fb, x + 1, y + 4, black);
    } else if (wmo_code == 45 || wmo_code == 48) {
        // Fog: 3 crisp staggered thick horizontal mist bars
        gfx_rect(fb, x + 1, y + 3, 15, 2, black, true);
        gfx_rect(fb, x + 4, y + 8, 15, 2, black, true);
        gfx_rect(fb, x + 2, y + 13, 14, 2, black, true);
    } else if (wmo_code >= 71 && wmo_code <= 86) {
        // Snow: cloud + 3 crisp snowflake stars
        draw_cloud_20(fb, x + 1, y + 0, black);
        int sx[3] = {x + 5, x + 10, x + 15};
        int sy[3] = {y + 12, y + 14, y + 12};
        for (int i = 0; i < 3; i++) {
            gfx_hline(fb, sx[i] - 1, sy[i], 3, black);
            gfx_vline(fb, sx[i], sy[i] - 1, 3, black);
        }
    } else if (wmo_code >= 95) {
        // Thunderstorm: cloud + bold lightning bolt
        draw_cloud_20(fb, x + 1, y + 0, black);
        gfx_rect(fb, x + 10, y + 9, 3, 2, black, true);
        gfx_rect(fb, x + 8, y + 11, 5, 2, black, true);
        gfx_rect(fb, x + 9, y + 13, 3, 2, black, true);
        gfx_pixel(fb, x + 8, y + 15, black);
    } else {
        // Rain / Drizzle / Shower: cloud + 3 bold diagonal drops
        draw_cloud_20(fb, x + 1, y + 0, black);
        for (int i = 0; i < 3; i++) {
            int rx = x + 5 + i * 5;
            gfx_pixel(fb, rx + 1, y + 11, black);
            gfx_pixel(fb, rx,     y + 12, black);
            gfx_pixel(fb, rx,     y + 13, black);
            gfx_pixel(fb, rx - 1, y + 14, black);
            gfx_pixel(fb, rx + 1, y + 12, black);
            gfx_pixel(fb, rx,     y + 14, black);
        }
    }
}

bool gfx_load_epf_font(const char *path) {
    if (s_epf) { fclose(s_epf); s_epf = NULL; }
    if (s_epf_index) { free(s_epf_index); s_epf_index = NULL; }
    if (s_epf_glyphs) { free(s_epf_glyphs); s_epf_glyphs = NULL; }
    if (s_epf_cache_cp) { free(s_epf_cache_cp); s_epf_cache_cp = NULL; }
    if (s_epf_cache_bmp) { free(s_epf_cache_bmp); s_epf_cache_bmp = NULL; }
    s_epf_size = 0; s_epf_stride = 0; s_epf_count = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    char magic[4];
    uint16_t sz = 0, stride = 0;
    uint32_t cnt = 0, rsv = 0;
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "EPF1", 4) != 0) { fclose(f); return false; }
    if (fread(&sz, 2, 1, f) != 1 || fread(&stride, 2, 1, f) != 1 ||
        fread(&cnt, 4, 1, f) != 1 || fread(&rsv, 4, 1, f) != 1) { fclose(f); return false; }
    if (cnt == 0 || cnt > 30000 || sz == 0 || sz > 32 || stride < (sz + 7) / 8 || stride > 4) { fclose(f); return false; }
    s_epf_index = (uint32_t *)heap_caps_malloc(cnt * sizeof(uint32_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_epf_index) s_epf_index = (uint32_t *)malloc(cnt * sizeof(uint32_t));
    if (!s_epf_index || fread(s_epf_index, sizeof(uint32_t), cnt, f) != cnt) {
        free(s_epf_index); s_epf_index = NULL; fclose(f); return false;
    }
    // Cache entire glyph bitmap table in 2MB PSRAM (when <= 768KB) to eliminate per-char SD seeks!
    size_t glyph_bytes = (size_t)cnt * (size_t)sz * (size_t)stride;
    if (glyph_bytes <= 768U * 1024U) {
        s_epf_glyphs = (uint8_t *)heap_caps_malloc(glyph_bytes, MALLOC_CAP_SPIRAM);
        if (s_epf_glyphs) {
            if (fread(s_epf_glyphs, 1, glyph_bytes, f) == glyph_bytes) {
                fclose(f);
                f = NULL; // Fully resident in PSRAM; no open SD file handle needed
            } else {
                free(s_epf_glyphs);
                s_epf_glyphs = NULL;
            }
        }
    }
    if (!s_epf_glyphs) {
        // Fallback for oversized fonts: 256-slot direct-mapped glyph cache in PSRAM
        size_t gsz = (size_t)sz * (size_t)stride;
        s_epf_cache_cp = (uint32_t *)heap_caps_calloc(EPF_CACHE_SLOTS, sizeof(uint32_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        s_epf_cache_bmp = (uint8_t *)heap_caps_malloc(EPF_CACHE_SLOTS * gsz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_epf_cache_cp || !s_epf_cache_bmp) {
            free(s_epf_cache_cp); s_epf_cache_cp = NULL;
            free(s_epf_cache_bmp); s_epf_cache_bmp = NULL;
        }
    }
    s_epf = f; s_epf_size = sz; s_epf_stride = stride; s_epf_count = cnt;
    return true;
}

uint16_t gfx_epf_size(void) { return (s_epf || s_epf_glyphs) ? s_epf_size : 0; }

static int epf_find(uint32_t cp) {
    int lo = 0, hi = (int)s_epf_count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        if (s_epf_index[mid] == cp) return mid;
        if (s_epf_index[mid] < cp) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}

static void draw_zh_builtin_scaled(uint8_t *fb, int x, int y, int idx, int target_px, bool black) {
    if (target_px <= 16) {
        draw_zh_builtin(fb, x, y, idx, target_px, black);
        return;
    }
    const uint8_t *bmp = UI_ZH_16[idx];
    for (int ty = 0; ty < target_px; ty++) {
        int sy = (ty * 16) / target_px;
        for (int tx = 0; tx < target_px; tx++) {
            int sx = (tx * 16) / target_px;
            if (bmp[sy * 2 + (sx >> 3)] & (0x80 >> (sx & 7))) {
                gfx_pixel(fb, x + tx, y + ty, black);
            }
        }
    }
}

size_t gfx_text_utf8_box(uint8_t *fb, int x, int y, int max_w, int max_h, const char *utf8, bool black) {
    if (!utf8) return 0;
    bool have_epf = (s_epf_glyphs != NULL || s_epf != NULL) && (s_epf_index != NULL);
    int cjk_sz = have_epf ? s_epf_size : (int)s_pref_font_px;
    // Small status rows must fit even with a 20/24 px reading font.
    if (max_h >= 16 && cjk_sz > max_h) cjk_sz = 16;
    int asc_scale = (cjk_sz >= 24) ? 3 : ((cjk_sz >= 16) ? 2 : 1);
    int asc_w = (asc_scale == 3) ? 16 : ((asc_scale == 2) ? 11 : 6);
    int line_h = cjk_sz + 4;
    int cx = x, cy = y;
    const char *p = utf8;
    uint8_t glyph[128];

    while (*p) {
        if (cy + cjk_sz > y + max_h) break;
        if (*p == '\n') { cx = x; cy += line_h; p++; continue; }
        const char *prev_p = p;
        uint32_t cp = next_utf8(&p);
        if (cp >= 0x80) {
            if (cx + cjk_sz > x + max_w) {
                cx = x; cy += line_h;
                if (cy + cjk_sz > y + max_h) { p = prev_p; break; }
            }
            if (have_epf) {
                int idx = epf_find(cp);
                if (idx >= 0) {
                    const uint8_t *bmp = NULL;
                    size_t gsz = (size_t)s_epf_size * (size_t)s_epf_stride;
                    if (s_epf_glyphs) {
                        bmp = s_epf_glyphs + (size_t)idx * gsz;
                    } else if (s_epf) {
                        uint32_t slot = (cp * 2654435761U) & (EPF_CACHE_SLOTS - 1U);
                        if (s_epf_cache_cp && s_epf_cache_cp[slot] == cp) {
                            bmp = s_epf_cache_bmp + (size_t)slot * gsz;
                        } else {
                            long off = 16L + (long)s_epf_count * 4L + (long)idx * (long)gsz;
                            fseek(s_epf, off, SEEK_SET);
                            if (fread(glyph, 1, gsz, s_epf) == gsz) {
                                bmp = glyph;
                                if (s_epf_cache_cp && s_epf_cache_bmp) {
                                    s_epf_cache_cp[slot] = cp;
                                    memcpy(s_epf_cache_bmp + (size_t)slot * gsz, glyph, gsz);
                                }
                            }
                        }
                    }
                    if (bmp) {
                        for (int gy = 0; gy < s_epf_size; gy++) {
                            for (int gx = 0; gx < s_epf_size; gx++) {
                                if (bmp[gy * s_epf_stride + (gx >> 3)] & (0x80 >> (gx & 7))) {
                                    // Map ink into the smaller cell without dropping single-pixel strokes.
                                    int dx = gx, dy = gy;
                                    if (cjk_sz != s_epf_size) {
                                        dx = gx * cjk_sz / s_epf_size;
                                        dy = gy * cjk_sz / s_epf_size;
                                    }
                                    gfx_pixel(fb, cx + dx, cy + dy, black);
                                }
                            }
                        }
                    }
                } else {
                    int zi = zh_find(cp);
                    if (zi >= 0) draw_zh_builtin_scaled(fb, cx, cy, zi, cjk_sz, black);
                    else gfx_rect(fb, cx + 1, cy + 1, cjk_sz - 2, cjk_sz - 2, black, false);
                }
            } else {
                int zi = zh_find(cp);
                if (zi >= 0) draw_zh_builtin_scaled(fb, cx, cy, zi, cjk_sz, black);
                else gfx_rect(fb, cx + 1, cy + 1, cjk_sz - 2, cjk_sz - 2, black, false);
            }
            cx += cjk_sz + 1;
        } else {
            if (cx + asc_w > x + max_w) {
                cx = x; cy += line_h;
                if (cy + cjk_sz > y + max_h) { p = prev_p; break; }
            }
            draw_ascii_char(fb, cx, cy + 1, (char)cp, asc_scale, black);
            cx += asc_w;
        }
    }
    return (size_t)(p - utf8);
}

void gfx_text_utf8(uint8_t *fb, int x, int y, int max_w, const char *utf8, bool black) {
    gfx_text_utf8_box(fb, x, y, max_w, EPD_HEIGHT - y, utf8, black);
}

void gfx_draw_net_icon(uint8_t *fb, int x, int y, net_icon_t state, bool black) {
    // Crisp 11x9px Wi-Fi / BLE status icon vertically aligned with 16x9 battery shell
    static const uint16_t WIFI_ROWS[9] = {
        0x1FC, // ..#######..
        0x202, // .#.......#.
        0x4F9, // #..#####..#
        0x104, // ..#.....#..
        0x070, // ....###....
        0x088, // ...#...#...
        0x020, // .....#.....
        0x070, // ....###....
        0x020, // .....#.....
    };
    static const uint16_t BLE_ROWS[9] = {
        0x020, // .....#.....
        0x030, // .....##....
        0x0A8, // ...#.#.#...
        0x070, // ....###....
        0x222, // .#...#...#.
        0x070, // ....###....
        0x0A8, // ...#.#.#...
        0x030, // .....##....
        0x020, // .....#.....
    };
    const uint16_t *rows = (state == NET_ICON_BLE) ? BLE_ROWS : WIFI_ROWS;
    for (int r = 0; r < 9; r++) {
        uint16_t bits = rows[r];
        for (int c = 0; c < 11; c++) {
            if (bits & (1U << (10 - c))) {
                gfx_pixel(fb, x + c, y + r, black);
            }
        }
    }
    if (state == NET_ICON_OFF) {
        // High-contrast diagonal slash with 1px background cutout across Wi-Fi arcs
        for (int i = 0; i < 9; i++) {
            gfx_pixel(fb, x + i + 2, y + i, !black);
            gfx_pixel(fb, x + i + 1, y + i, black);
        }
    }
}

static bool s_gfx_charging = false;
void gfx_set_charging(bool charging) { s_gfx_charging = charging; }

void gfx_draw_battery(uint8_t *fb, int x, int y, uint8_t pct, bool black) {
    if (pct > 100) pct = 100;
    // 16x9 shell + 2x3 positive nub on right (exact center matches 5x7 text at y+1!)
    gfx_rect(fb, x, y, 16, 9, black, false);
    gfx_rect(fb, x + 16, y + 3, 2, 3, black, true);
    int fill = (12 * pct + 50) / 100;
    if (pct > 0 && fill == 0) fill = 1;
    if (fill > 0) gfx_rect(fb, x + 2, y + 2, fill, 5, black, true);
    if (s_gfx_charging) {
        // High-contrast 5x7 lightning bolt overlay centered in battery shell
        static const uint8_t BOLT[7] = {0x04, 0x0C, 0x18, 0x1F, 0x06, 0x0C, 0x08};
        for (int r = 0; r < 7; r++) {
            for (int c = 0; c < 5; c++) {
                if (BOLT[r] & (1U << (4 - c))) {
                    int px = x + 6 + c;
                    int py = y + 1 + r;
                    bool is_filled = (px >= x + 2 && px < x + 2 + fill && py >= y + 2 && py < y + 7);
                    gfx_pixel(fb, px, py, is_filled ? !black : black);
                }
            }
        }
    }
}

void gfx_topbar_status(uint8_t *fb, const char *hhmm, const char *mmdd, const char *weather_short, uint8_t bat_pct, net_icon_t net_state) {
    // Ultra-slim 18px solid black persistent status bar: "15:40 12/10 晴19° [WiFi/BLE] [███]86%"
    gfx_rect(fb, 0, 0, EPD_WIDTH, 18, true, true);
    gfx_text_ascii_bold(fb, 3, 5, hhmm, 1, false);
    if (mmdd && mmdd[0]) {
        gfx_text_ascii(fb, 36, 5, mmdd, 1, false);
    }
    if (weather_short && weather_short[0]) {
        gfx_text_ui(fb, 69, 3, weather_short, 12, false);
    }
    char bat_str[8];
    snprintf(bat_str, sizeof(bat_str), "%u%%", (unsigned)bat_pct);
    int bw = gfx_ascii_width(bat_str, 1);
    int bx = EPD_WIDTH - bw - 3;
    gfx_text_ascii_bold(fb, bx, 5, bat_str, 1, false);
    gfx_draw_battery(fb, bx - 21, 4, bat_pct, false);
    gfx_draw_net_icon(fb, bx - 35, 4, net_state, false);
}

void gfx_topbar_v2(uint8_t *fb, const char *tag, const char *title, const char *right_str) {
    // 22px solid black full-bleed header (supports Chinese 12px titles cleanly)
    gfx_rect(fb, 0, 0, EPD_WIDTH, 22, true, true);
    gfx_text_ascii_bold(fb, 5, 7, tag, 1, false);
    int tx = 5 + gfx_ascii_width(tag, 1) + 7;
    if (title && title[0]) {
        gfx_text_ui(fb, tx, 5, title, 12, false);
    }
    if (right_str && right_str[0]) {
        int rw = gfx_ui_width(right_str, 12);
        gfx_text_ui(fb, EPD_WIDTH - rw - 4, 5, right_str, 12, false);
    }
}

void gfx_topbar_v2_bat(uint8_t *fb, const char *tag, const char *title, uint8_t bat_pct, net_icon_t net_state) {
    gfx_topbar_v2(fb, tag, title, NULL);
    char bat_str[8];
    snprintf(bat_str, sizeof(bat_str), "%u%%", (unsigned)bat_pct);
    int bw = gfx_ascii_width(bat_str, 1);
    int bx = EPD_WIDTH - bw - 4;
    gfx_text_ascii_bold(fb, bx, 7, bat_str, 1, false);
    gfx_draw_battery(fb, bx - 22, 6, bat_pct, false);
    gfx_draw_net_icon(fb, bx - 36, 6, net_state, false);
}

void gfx_draw_toggle(uint8_t *fb, int x, int y, bool on, bool inverted) {
    const int w = 34, h = 18;
    bool fg = !inverted;
    bool bg = inverted;
    gfx_rect_thick(fb, x, y, w, h, 2, fg);
    if (on) {
        gfx_rect(fb, x + 2, y + 2, w - 4, h - 4, fg, true);
        gfx_rect(fb, x + w - 14, y + 4, 10, h - 8, bg, true);
    } else {
        gfx_rect(fb, x + 2, y + 2, w - 4, h - 4, bg, true);
        gfx_rect(fb, x + 4, y + 4, 10, h - 8, fg, true);
    }
}

void gfx_draw_pill(uint8_t *fb, int right_x, int y, const char *text, bool inverted) {
    int tw = gfx_ui_width(text, 12);
    int pw = tw + 10;
    int px = right_x - pw;
    bool fg = !inverted;
    gfx_rect_thick(fb, px, y, pw, 20, 2, fg);
    gfx_text_ui(fb, px + 5, y + 4, text, 12, fg);
}

void gfx_draw_qr(uint8_t *fb, int x, int y, int scale, const char *text) {
    uint8_t mod[29 * 29];
    if (!qr_v3_encode(text, mod)) return;
    int total = 29 * scale + 8;
    gfx_rect(fb, x - 4, y - 4, total, total, false, true);
    for (int r = 0; r < 29; r++) {
        for (int c = 0; c < 29; c++) {
            if (mod[r * 29 + c]) {
                gfx_rect(fb, x + c * scale, y + r * scale, scale, scale, true, true);
            }
        }
    }
}

void gfx_finalize_fb(const uint8_t *src, uint8_t *dst, uint8_t rotation, bool invert) {
    uint8_t rot = rotation & 3;
    if (rot == 0) {
        if (!invert) {
            memcpy(dst, src, EPD_BUF_SIZE);
        } else {
            for (int i = 0; i < EPD_BUF_SIZE; i++) dst[i] = (uint8_t)(~src[i]);
        }
        return;
    }

    memset(dst, invert ? 0x00 : 0xFF, EPD_BUF_SIZE);
    for (int y = 0; y < EPD_HEIGHT; y++) {
        for (int x = 0; x < EPD_WIDTH; x++) {
            bool is_black = ((src[y * 25 + (x >> 3)] & (0x80 >> (x & 7))) == 0);
            if (invert) is_black = !is_black;
            int px = x, py = y;
            if (rot == 1) { px = EPD_WIDTH - 1 - y; py = x; }
            else if (rot == 2) { px = EPD_WIDTH - 1 - x; py = EPD_HEIGHT - 1 - y; }
            else if (rot == 3) { px = y; py = EPD_HEIGHT - 1 - x; }
            if (is_black) {
                dst[py * 25 + (px >> 3)] &= (uint8_t)(~(0x80 >> (px & 7)));
            } else {
                dst[py * 25 + (px >> 3)] |= (uint8_t)(0x80 >> (px & 7));
            }
        }
    }
}
