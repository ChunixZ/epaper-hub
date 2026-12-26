#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config_request.h"

// Initialize NimBLE peripheral & start advertising "ePaperHub" with our 128-bit GATT service UUID.
// Safe to call multiple times.
bool ble_bridge_start(void);

// Wait up to timeout_ms for iPhone Companion App to connect and subscribe to TX notifications.
bool ble_bridge_wait_connected(int timeout_ms, bool (*cancelled)(void));

// Stop advertising/connection cleanly before Deep Sleep.
void ble_bridge_stop(void);

// Returns true when iPhone Companion App is connected & subscribed to TX notifications.
bool ble_bridge_is_ready(void);

// Update telemetry snapshot returned to iPhone on GET_STATUS (0x24).
void ble_bridge_set_status_snapshot(const char *status_json, const char *core_json);
void ble_bridge_set_reading(const char *id, long pos, long total, size_t used);

typedef void (*ble_rx_progress_cb_t)(size_t received, size_t total);

// Perform an HTTP request tunneled through iPhone Companion App -> ZeroTier -> Pi Gateway.
// If out_buf != NULL, stores response body (NUL-terminated if text fits) and sets *out_len_actual.
// If dst_file != NULL, streams response body directly into dst_file on TF card.
bool ble_bridge_http_request(const char *method, const char *path, const char *content_type,
                             const uint8_t *req_body, size_t req_len,
                             uint8_t *out_buf, size_t out_cap, size_t *out_len_actual,
                             const char *dst_file, int timeout_ms);

bool ble_bridge_http_request_ex(const char *method, const char *path, const char *content_type,
                                const uint8_t *req_body, size_t req_len,
                                uint8_t *out_buf, size_t out_cap, size_t *out_len_actual,
                                const char *dst_file, int timeout_ms,
                                ble_rx_progress_cb_t progress_cb, bool (*cancelled)(void));

// Check if iPhone pushed a 5000-byte 1-bit 200x200 photo directly over BLE.
// Copies into out_5000 if ready and clears the pending flag.
bool ble_bridge_take_pushed_photo(uint8_t *out_5000, bool *set_standby_out, uint16_t *request_id);
void ble_bridge_ack_photo(uint16_t request_id, bool ok);

typedef struct {
    uint16_t request_id;
    char version[24]; // expected OTA version, empty requires local confirmation
    char cmd[16];     // "lock", "mode", "note", "clear_note"
    int  mode;        // 0..6 for "mode"
    bool pin;         // for "note": persist to /sdcard/note.txt & overlay on standby cover
    char title[48];   // for "note"
    char body[256];   // for "note"
} ble_remote_cmd_t;

// Check if iPhone pushed new Wi-Fi / Gateway configuration over BLE.
bool ble_bridge_take_pushed_cfg(ble_pushed_cfg_t *out_cfg);
void ble_bridge_cfg_result(uint16_t id, bool ok, const char *phase, bool final);

// Check if iPhone sent a reverse remote command (lock / switch mode / desktop sticky note).
bool ble_bridge_take_remote_cmd(ble_remote_cmd_t *out_cmd);
void ble_bridge_ack_remote(uint16_t request_id, bool ok, const char *phase);
void ble_bridge_report_ota(uint16_t request_id, const char *phase, int pct, const char *error);
