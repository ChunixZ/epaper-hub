#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// FT_READING_RSP is a single percentage byte and a non-NUL-terminated book ID.
// A zero-length payload means no readable page is currently displayed.
typedef struct {
    uint8_t bytes[64];
    uint16_t len;
} ble_reading_t;

static inline ble_reading_t reading_snapshot(const char *id, long pos, long total, size_t used) {
    ble_reading_t value = {0};
    if (!id || !*id || !used || pos < 0 || pos >= total) return value;
    size_t len = strlen(id);
    if (len >= sizeof(value.bytes)) return value;
    int pct = used >= (size_t)(total - pos) ? 100 : (int)((int64_t)pos * 100 / total);
    value.bytes[0] = (uint8_t)(pos && !pct ? 1 : pct);
    memcpy(value.bytes + 1, id, len);
    value.len = (uint16_t)(len + 1);
    return value;
}

// iOS numbers both HTTP response chunks and direct photo chunks from zero.
// The END sequence is the number of chunks (modulo 65536).
typedef struct {
    uint16_t id;
    uint16_t next;
    size_t remaining;
    bool active;
} ble_transfer_t;

static inline void transfer_begin(ble_transfer_t *rx, uint16_t id, size_t length) {
    *rx = (ble_transfer_t){.id = id, .remaining = length, .active = true};
}

static inline bool transfer_chunk(ble_transfer_t *rx, uint16_t id, uint16_t seq, size_t len) {
    if (!rx->active || rx->id != id) return false;
    if (seq != rx->next || !len || len > rx->remaining) {
        rx->active = false;
        return false;
    }
    rx->next++;
    rx->remaining -= len;
    return true;
}

static inline bool transfer_end(ble_transfer_t *rx, uint16_t id, uint16_t seq) {
    if (!rx->active || rx->id != id) return false;
    rx->active = false;
    return rx->remaining == 0 && rx->next == seq;
}

// 0x24 payload 01 opts into multi-frame status. In a 0x25 reply, bit 15
// means more bytes follow. A single reply keeps the original sequence 0.
#define BLE_STATUS_CAP 1536
typedef bool (*status_sender_t)(uint16_t id, uint16_t seq, const uint8_t *data, uint16_t size);

static inline bool send_status(uint16_t id, uint16_t mtu, bool fragments, const char *json,
                               const char *core, status_sender_t send) {
    size_t limit = mtu > 23 ? mtu - 11 : 12;
    if (limit > 504) limit = 504;
    if (!fragments && strlen(json) > limit) json = core;
    size_t remaining = strlen(json);
    if (!remaining || remaining >= BLE_STATUS_CAP || (!fragments && remaining > limit)) return false;
    uint16_t index = 0;
    while (remaining) {
        uint16_t n = remaining > limit ? limit : remaining;
        uint16_t seq = index++ | (remaining > n ? 0x8000 : 0);
        if (!send(id, seq, (const uint8_t *)json, n)) return false;
        json += n;
        remaining -= n;
    }
    return true;
}
