#include "fw_utils.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    // 1. Safe path segment validation
    assert(fw_safe_segment("book_1.txt", 64));
    assert(fw_safe_segment("photo-01.epimg", 96));
    assert(!fw_safe_segment(NULL, 64));
    assert(!fw_safe_segment("", 64));
    assert(!fw_safe_segment(".", 64));
    assert(!fw_safe_segment("..", 64));
    assert(!fw_safe_segment("../etc", 64));
    assert(!fw_safe_segment("a/b", 64));
    assert(!fw_safe_segment("a\\b", 64));
    assert(!fw_safe_segment("bad\nname", 64));
    assert(!fw_safe_segment("abcdef", 4));

    // 2. SHTC3 CRC-8 official datasheet test vector: 0xBE 0xEF -> 0x92
    const uint8_t vec[2] = {0xBE, 0xEF};
    assert(fw_shtc3_crc8(vec, 2) == 0x92);
    const uint8_t vec2[2] = {0x00, 0x00};
    assert(fw_shtc3_crc8(vec2, 2) == 0x81);

    // 3. Li-ion OCV battery curve anchored at 3.40V cutoff = 0%
    assert(fw_battery_ocv_pct(3.30f) == 0);
    assert(fw_battery_ocv_pct(3.40f) == 0);
    assert(fw_battery_ocv_pct(3.82f) == 50);
    assert(fw_battery_ocv_pct(4.15f) == 100);
    assert(fw_battery_ocv_pct(4.25f) == 100);
    assert(fw_battery_ocv_pct(3.60f) < fw_battery_ocv_pct(3.90f));

    // 4. Clock sleep seconds must not skip a minute at :59
    assert(fw_clock_sleep_seconds(1, 0) == 61);
    assert(fw_clock_sleep_seconds(1, 30) == 31);
    assert(fw_clock_sleep_seconds(1, 58) == 3);
    assert(fw_clock_sleep_seconds(1, 59) == 2);
    assert(fw_clock_sleep_seconds(15, 59) == 900);

    // 5. Odd-byte TCP PCM stream framing preserves 16-bit sample alignment
    const int16_t expected[5] = {0x1234, -12345, 0x00FF, -1, 0x55AA};
    uint8_t raw[10];
    for (int i = 0; i < 5; ++i) {
        uint16_t u = (uint16_t)expected[i];
        raw[i * 2] = (uint8_t)(u & 0xFF);
        raw[i * 2 + 1] = (uint8_t)(u >> 8);
    }
    fw_pcm_carry_t carry = {0};
    int16_t got[8] = {0};
    size_t total = 0;
    // Feed chunks of size 3, 2, 1, 4 (mixing odd and even boundaries)
    const size_t splits[4] = {3, 2, 1, 4};
    size_t pos = 0;
    for (int s = 0; s < 4; ++s) {
        size_t n = fw_pcm_frame_bytes(&carry, raw + pos, splits[s], got + total, 8 - total);
        total += n;
        pos += splits[s];
    }
    assert(!carry.has_rem);
    assert(total == 5);
    for (int i = 0; i < 5; ++i) assert(got[i] == expected[i]);

    puts("PASS: path segments, SHTC3 CRC-8, OCV battery curve, :59 clock wake, and odd-byte PCM framing");
    return 0;
}
