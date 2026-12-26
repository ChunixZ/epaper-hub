#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Reject path traversal, path separators, control chars, or empty segments.
static inline bool fw_safe_segment(const char *s, size_t max_len) {
    if (!s || !s[0]) return false;
    if (strcmp(s, ".") == 0 || strcmp(s, "..") == 0) return false;
    size_t len = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p, ++len) {
        if (len >= max_len) return false;
        unsigned char c = *p;
        if (c == '/' || c == '\\' || c < 0x20 || c == 0x7f) return false;
    }
    return len > 0;
}

// SHTC3 CRC-8 (polynomial 0x31, initial value 0xFF).
static inline uint8_t fw_shtc3_crc8(const uint8_t *data, size_t len) {
    uint8_t crc = 0xFF;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

// Piecewise Li-ion OCV battery percentage anchored at 3.40V (hard-cutoff) .. 4.15V (full).
static inline uint8_t fw_battery_ocv_pct(float v) {
    static const float volts[] = {3.40f, 3.55f, 3.68f, 3.74f, 3.82f, 3.92f, 4.02f, 4.15f};
    static const uint8_t pcts[] = {0, 5, 15, 30, 50, 70, 88, 100};
    if (v <= volts[0]) return 0;
    const size_t n = sizeof(volts) / sizeof(volts[0]);
    if (v >= volts[n - 1]) return 100;
    for (size_t i = 0; i + 1 < n; ++i) {
        if (v <= volts[i + 1]) {
            float frac = (v - volts[i]) / (volts[i + 1] - volts[i]);
            float out = (float)pcts[i] + frac * (float)(pcts[i + 1] - pcts[i]) + 0.5f;
            if (out < 0.0f) return 0;
            if (out > 100.0f) return 100;
            return (uint8_t)out;
        }
    }
    return 100;
}

// Wake cleanly at :01 of the next minute without skipping a minute at :59.
static inline uint64_t fw_clock_sleep_seconds(int interval_min, int second) {
    if (interval_min <= 1) {
        int sec = second % 60;
        if (sec < 0) sec += 60;
        return (uint64_t)(60 - sec) + 1ULL;
    }
    return (uint64_t)interval_min * 60ULL;
}

// 1-byte carryover state so odd-sized TCP reads never byte-swap 16-bit PCM audio.
typedef struct {
    bool has_rem;
    uint8_t rem;
} fw_pcm_carry_t;

// Frame raw bytes into aligned 16-bit little-endian PCM samples.
// Returns number of complete int16 samples written to out_samples (cap >= (in_len + 1) / 2).
static inline size_t fw_pcm_frame_bytes(fw_pcm_carry_t *carry, const uint8_t *in, size_t in_len,
                                        int16_t *out_samples, size_t out_cap_samples) {
    if (!carry || !in || in_len == 0 || !out_samples || out_cap_samples == 0) return 0;
    size_t produced = 0;
    size_t i = 0;
    if (carry->has_rem) {
        uint16_t lo = carry->rem;
        uint16_t hi = in[0];
        out_samples[produced++] = (int16_t)(lo | (hi << 8));
        carry->has_rem = false;
        i = 1;
    }
    while (i + 1 < in_len && produced < out_cap_samples) {
        uint16_t lo = in[i];
        uint16_t hi = in[i + 1];
        out_samples[produced++] = (int16_t)(lo | (hi << 8));
        i += 2;
    }
    if (i < in_len) {
        carry->rem = in[i];
        carry->has_rem = true;
    }
    return produced;
}
