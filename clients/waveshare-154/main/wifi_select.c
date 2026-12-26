#include "wifi_select.h"
#include <string.h>

enum { PRIMARY_RECHECK_S = 300, MAX_RETRY_S = 300 };

void wifi_consider_ap(const wifi_profile_t *profiles, int count, saved_ap_t *aps,
                      const char *ssid, saved_ap_t seen) {
    for (int i = 0; i < count; ++i) {
        if (profiles[i].ssid[0] && !strcmp(profiles[i].ssid, ssid)) {
            if (!aps[i].channel || seen.rssi > aps[i].rssi) aps[i] = seen;
            return;
        }
    }
}

static int next_visible(const saved_ap_t *aps, int count) {
    if (aps[0].channel) return 0;  // user-selected primary
    int best = -1;
    for (int i = 1; i < count; ++i) {
        if (aps[i].channel && (best < 0 || aps[i].rssi > aps[best].rssi)) best = i;
    }
    return best;
}

static ap_result_t attempt(const wifi_driver_t *driver, wifi_history_t *history,
                           const wifi_profile_t *profile, const saved_ap_t *hint, bool fast,
                           time_t now, bool *no_gateway) {
    saved_ap_t connected = {0};
    ap_result_t result = driver->connect(driver->ctx, profile, hint, fast, &connected);
    if (result == AP_NO_GATEWAY) *no_gateway = true;
    if (result == AP_VERIFIED) {
        memcpy(history->ssid, profile->ssid, sizeof(history->ssid));
        history->ap = connected;
        history->retry_s = 0;
        history->gateway_failed = false;
        // Successful quick reconnects must not postpone checking for the primary.
        if (!fast) history->scanned_at = now;
    }
    return result;
}

static link_result_t fallback(const app_net_cfg_t *cfg, const wifi_history_t *history,
                              const wifi_driver_t *driver) {
    if (cfg->net_mode == 0 && driver->ble(driver->ctx)) return LINK_BLE;
    return history->gateway_failed ? LINK_NO_GATEWAY : LINK_NONE;
}

link_result_t wifi_select(const app_net_cfg_t *cfg, wifi_history_t *history,
                          const wifi_driver_t *driver, time_t now) {
    if (cfg->net_mode == 2) return driver->ble(driver->ctx) ? LINK_BLE : LINK_NONE;
    const wifi_profile_t *profiles = cfg->wifi_list;
    int count = cfg->wifi_count > MAX_WIFI_PROFILES ? MAX_WIFI_PROFILES : cfg->wifi_count;
    wifi_profile_t legacy;
    if (!count && cfg->ssid[0]) {
        memcpy(legacy.ssid, cfg->ssid, sizeof(legacy.ssid));
        memcpy(legacy.password, cfg->password, sizeof(legacy.password));
        profiles = &legacy;
        count = 1;
    }
    if (!count) {
        *history = (wifi_history_t){0};
        return fallback(cfg, history, driver);
    }
    if (history->retry_s && now >= history->failed_at && now - history->failed_at < history->retry_s)
        return fallback(cfg, history, driver);

    bool no_gateway = false;
    int failed_probe = -1;
    if (history->ap.channel) {
        for (int i = 0; i < count; ++i) {
            if (strcmp(history->ssid, profiles[i].ssid)) continue;
            if (i && (now < history->scanned_at || now - history->scanned_at >= PRIMARY_RECHECK_S)) break;
            ap_result_t r = attempt(driver, history, &profiles[i], &history->ap, true, now, &no_gateway);
            if (r == AP_VERIFIED) return LINK_WIFI;
            if (r == AP_CANCELLED) return LINK_CANCELLED;
            if (r == AP_NO_GATEWAY) failed_probe = i;
            break;
        }
    }

    saved_ap_t aps[MAX_WIFI_PROFILES] = {0};
    // For a single profile a normal SSID association already performs a scan.
    if (count > 1) {
        if (!driver->scan(driver->ctx, profiles, count, aps)) return LINK_CANCELLED;
        bool primary_visible = aps[0].channel != 0;
        for (int i; (i = next_visible(aps, count)) >= 0;) {
            saved_ap_t hint = aps[i];
            aps[i].channel = 0;
            if (i == failed_probe && !memcmp(hint.bssid, history->ap.bssid, sizeof(hint.bssid))) continue;
            ap_result_t r = attempt(driver, history, &profiles[i], &hint, false, now, &no_gateway);
            if (r == AP_VERIFIED) return LINK_WIFI;
            if (r == AP_CANCELLED) return LINK_CANCELLED;
        }
        // Allow a directed attempt for a hidden primary, but never retry a known bad gateway.
        if (primary_visible) failed_probe = 0;
    }
    if (failed_probe != 0) {
        ap_result_t r = attempt(driver, history, &profiles[0], NULL, false, now, &no_gateway);
        if (r == AP_VERIFIED) return LINK_WIFI;
        if (r == AP_CANCELLED) return LINK_CANCELLED;
    }
    unsigned delay = history->retry_s ? history->retry_s * 2 : 30;
    *history = (wifi_history_t){.failed_at = now, .retry_s = delay > MAX_RETRY_S ? MAX_RETRY_S : delay,
                                .gateway_failed = no_gateway};
    return fallback(cfg, history, driver);
}
