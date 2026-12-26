#include "wifi_select.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    saved_ap_t visible[5];
    ap_result_t results[5];
    int attempts[20], tried;
    int scans, ble_calls;
    bool ble_ready, cancel;
    app_net_cfg_t cfg;
} fixture_t;

static int index_of(const wifi_profile_t *p) { return p->ssid[0] - 'A'; }
static bool scan(void *ctx, const wifi_profile_t *profiles, int count, saved_ap_t *aps) {
    fixture_t *f = ctx;
    f->scans++;
    for (int i = 0; i < count; ++i) aps[i] = f->visible[index_of(&profiles[i])];
    return !f->cancel;
}
static ap_result_t connect_ap(void *ctx, const wifi_profile_t *p, const saved_ap_t *hint,
                              bool fast, saved_ap_t *connected) {
    fixture_t *f = ctx;
    (void)fast;
    int i = index_of(p);
    assert(f->tried < 20);
    f->attempts[f->tried++] = i;
    if (f->cancel) return AP_CANCELLED;
    *connected = hint ? *hint : (saved_ap_t){.channel = 1, .rssi = -60};
    return f->results[i];
}
static bool ble(void *ctx) {
    fixture_t *f = ctx;
    f->ble_calls++;
    return f->ble_ready;
}
static fixture_t fixture(void) {
    fixture_t f = {.cfg.wifi_count = 3};
    for (int i = 0; i < 3; ++i) {
        f.cfg.wifi_list[i].ssid[0] = 'A' + i;
        f.visible[i] = (saved_ap_t){.channel = 1, .rssi = -70 + i * 10, .bssid = {i}};
        f.results[i] = AP_VERIFIED;
    }
    return f;
}
static link_result_t select_network(fixture_t *f, wifi_history_t *h, time_t now) {
    wifi_driver_t driver = {.ctx = f, .scan = scan, .connect = connect_ap, .ble = ble};
    return wifi_select(&f->cfg, h, &driver, now);
}
int main(void) {
    fixture_t f = fixture();
    wifi_history_t h = {0};
    assert(select_network(&f, &h, 100) == LINK_WIFI);
    assert(f.attempts[0] == 0 && f.tried == 1 && !strcmp(h.ssid, "A"));
    assert(select_network(&f, &h, 150) == LINK_WIFI && f.scans == 1);

    f = fixture(); h = (wifi_history_t){0};
    f.results[0] = AP_NO_GATEWAY;  // DHCP succeeded, server unavailable.
    assert(select_network(&f, &h, 100) == LINK_WIFI);
    assert(f.tried == 2 && f.attempts[0] == 0 && f.attempts[1] == 2);
    assert(!strcmp(h.ssid, "C") && !h.retry_s);
    assert(select_network(&f, &h, 399) == LINK_WIFI && f.scans == 1);
    f.results[0] = AP_VERIFIED;
    assert(select_network(&f, &h, 400) == LINK_WIFI && f.scans == 2);
    assert(!strcmp(h.ssid, "A"));  // primary reappeared after 5 min

    f = fixture(); h = (wifi_history_t){0};
    f.ble_ready = true;
    for (int i = 0; i < 3; ++i) f.results[i] = AP_NO_GATEWAY;
    assert(select_network(&f, &h, 1000) == LINK_BLE && h.retry_s == 30);
    int scans = f.scans;
    for (int i = 0; i < 11; i++) assert(select_network(&f, &h, 1001) == LINK_BLE);
    assert(f.scans == scans); // request count cannot force a scan
    f.tried = 0;
    assert(select_network(&f, &h, 1030) == LINK_BLE && h.retry_s == 60);
    f.results[0] = AP_VERIFIED;
    assert(select_network(&f, &h, 1089) == LINK_BLE);
    assert(select_network(&f, &h, 1090) == LINK_WIFI && !h.retry_s);

    f = fixture(); h = (wifi_history_t){0}; f.cfg.net_mode = 1;
    for (int i = 0; i < 3; ++i) f.results[i] = AP_FAILED;
    assert(select_network(&f, &h, 1000) == LINK_NONE && f.ble_calls == 0);
    h.retry_s = 0; f.results[1] = AP_VERIFIED;
    assert(select_network(&f, &h, 1001) == LINK_WIFI); // manual retry bypass

    f = fixture(); h = (wifi_history_t){0};
    for (int i = 0; i < 3; ++i) f.results[i] = AP_FAILED;
    time_t now = 2000;
    int retry[] = {30, 60, 120, 240, 300, 300};
    for (unsigned i = 0; i < sizeof(retry) / sizeof(*retry); ++i) {
        f.tried = 0;
        assert(select_network(&f, &h, now) == LINK_NONE && h.retry_s == retry[i]);
        int tries = f.tried;
        assert(select_network(&f, &h, now + retry[i] - 1) == LINK_NONE && tries == f.tried);
        now += retry[i];
    }
    f.results[0] = AP_VERIFIED;
    assert(select_network(&f, &h, 1) == LINK_WIFI); // clock moving back cannot block recovery

    f = fixture(); h = (wifi_history_t){0}; f.cfg.net_mode = 2; f.ble_ready = true;
    assert(select_network(&f, &h, 1) == LINK_BLE && !f.scans && !f.tried);
    f = fixture(); h = (wifi_history_t){0}; f.cancel = true;
    assert(select_network(&f, &h, 1) == LINK_CANCELLED && !h.retry_s);

    f = fixture(); h = (wifi_history_t){0}; f.visible[0].channel = 0;
    f.results[1] = f.results[2] = AP_FAILED;
    assert(select_network(&f, &h, 10) == LINK_WIFI);
    assert(f.tried == 3 && f.attempts[2] == 0); // hidden primary directed attempt
    f = fixture(); h = (wifi_history_t){0}; f.cfg.wifi_count = 0;
    strcpy(f.cfg.ssid, "A");
    assert(select_network(&f, &h, 10) == LINK_WIFI && !f.scans);

    f = fixture(); h = (wifi_history_t){0};
    saved_ap_t aps[5] = {0};
    for (int i = 0; i < 80; i++) {
        char name[10]; snprintf(name, sizeof(name), "OTHER%d", i);
        wifi_consider_ap(f.cfg.wifi_list, 3, aps, name, (saved_ap_t){.channel = 1, .rssi = -20});
    }
    wifi_consider_ap(f.cfg.wifi_list, 3, aps, "A", (saved_ap_t){.channel = 6, .rssi = -80});
    wifi_consider_ap(f.cfg.wifi_list, 3, aps, "A", (saved_ap_t){.channel = 11, .rssi = -50});
    assert(aps[0].channel == 11 && aps[0].rssi == -50 && !aps[1].channel);
    puts("PASS: primary priority, gateway failover, time-based Wi-Fi return, backoff, manual retry, modes, hidden SSID, legacy config, crowded scan");
}
