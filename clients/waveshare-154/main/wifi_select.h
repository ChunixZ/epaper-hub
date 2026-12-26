#pragma once
#include "wifi_portal.h"
#include <time.h>

typedef struct {
    uint8_t bssid[6];
    uint8_t channel;
    int8_t rssi;
} saved_ap_t;

typedef struct {
    char ssid[33];
    saved_ap_t ap;
    time_t scanned_at;
    time_t failed_at;
    uint16_t retry_s;
    bool gateway_failed;
} wifi_history_t;

typedef enum { AP_FAILED, AP_NO_GATEWAY, AP_VERIFIED, AP_CANCELLED } ap_result_t;
typedef enum { LINK_NONE, LINK_NO_GATEWAY, LINK_WIFI, LINK_BLE, LINK_CANCELLED } link_result_t;

// The driver fills one strongest visible AP per saved network. Channel 0 means absent.
typedef struct {
    void *ctx;
    bool (*scan)(void *ctx, const wifi_profile_t *profiles, int count, saved_ap_t *aps);
    ap_result_t (*connect)(void *ctx, const wifi_profile_t *profile, const saved_ap_t *hint,
                           bool fast, saved_ap_t *connected);
    bool (*ble)(void *ctx);
} wifi_driver_t;

void wifi_consider_ap(const wifi_profile_t *profiles, int count, saved_ap_t *aps,
                      const char *ssid, saved_ap_t seen);
link_result_t wifi_select(const app_net_cfg_t *cfg, wifi_history_t *history,
                          const wifi_driver_t *driver, time_t now);
