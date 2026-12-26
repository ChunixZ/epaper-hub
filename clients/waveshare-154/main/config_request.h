#pragma once
#include "wifi_portal.h"

typedef struct {
    uint16_t request_id;
    char action[16]; // "", "upsert", "delete", "prioritize"
    char ssid[33];
    char password[65];
    char gateway_url[96];
    char device_token[48];
    bool has_ssid;
    bool has_pass;
    bool has_gw;
    bool has_tok;
    int  net_mode; // -1 if unchanged, else 0/1/2
} ble_pushed_cfg_t;

// Caller holds remote_mux. Taking the request leaves the slot busy until
// the UI task finishes verifying the saved network.
typedef struct {
    ble_pushed_cfg_t request;
    bool pending, running, disconnected;
} config_slot_t;

static inline bool config_offer(config_slot_t *slot, const ble_pushed_cfg_t *request) {
    if (slot->pending || slot->running) return false;
    *slot = (config_slot_t){.request = *request, .pending = true};
    return true;
}

static inline bool config_take(config_slot_t *slot, ble_pushed_cfg_t *out) {
    if (!slot->pending) return false;
    *out = slot->request;
    slot->pending = false;
    slot->running = true;
    return true;
}

static inline bool config_reply(config_slot_t *slot, uint16_t id, bool final) {
    if (!slot->running || slot->request.request_id != id) return false;
    bool send = !slot->disconnected;
    if (final) *slot = (config_slot_t){0};
    return send;
}

typedef enum { CONFIG_SAVED, CONFIG_INVALID, CONFIG_WRITE_FAILED } config_result_t;
config_result_t config_apply(app_net_cfg_t *current, const ble_pushed_cfg_t *request);
