#include "wifi_portal.h"
#include "ble_bridge.h"
#include "bsp_audio.h"
#include "bsp_power.h"
#include "bsp_sdcard.h"
#include "bsp_sensors.h"
#include "cJSON.h"
#include "diag_log.h"
#include "esp_attr.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static const char *TAG = "wifi_portal";
static EventGroupHandle_t s_wifi_ev = NULL;
static bool s_netif_inited = false;
static char s_ip_str[20] = "";
static app_net_cfg_t *s_portal_cfg = NULL;
static volatile bool s_portal_saved = false;

// Fast-reconnect BSSID + channel cache in RTC Slow RAM (persists across Deep Sleep, zero Flash wear)
RTC_DATA_ATTR static uint8_t s_cached_bssid[6] = {0};
RTC_DATA_ATTR static uint8_t s_cached_channel = 0;
RTC_DATA_ATTR static char    s_cached_ssid[33] = "";
RTC_DATA_ATTR static bool    s_bssid_valid = false;
RTC_DATA_ATTR static bool    s_last_wifi_ok = false;
RTC_DATA_ATTR static int8_t  s_last_rssi = 0;
RTC_DATA_ATTR static uint8_t s_away_ble_hops = 0;
static bool s_wifi_active = false;
static bool s_allow_ble_fallback = true;
static volatile bool s_skip_auto_connect = false;

static void sync_primary_wifi_fields(app_net_cfg_t *cfg) {
    if (cfg->wifi_count > MAX_WIFI_PROFILES) cfg->wifi_count = MAX_WIFI_PROFILES;
    if (cfg->wifi_count > 0) {
        strncpy(cfg->ssid, cfg->wifi_list[0].ssid, sizeof(cfg->ssid) - 1);
        cfg->ssid[sizeof(cfg->ssid) - 1] = 0;
        strncpy(cfg->password, cfg->wifi_list[0].password, sizeof(cfg->password) - 1);
        cfg->password[sizeof(cfg->password) - 1] = 0;
    } else {
        cfg->ssid[0] = 0;
        cfg->password[0] = 0;
    }
}

bool net_cfg_wifi_upsert(app_net_cfg_t *cfg, const char *ssid, const char *password, bool update_pass, bool make_primary) {
    if (!cfg || !ssid || !ssid[0]) return false;
    int found = -1;
    for (int i = 0; i < (int)cfg->wifi_count && i < MAX_WIFI_PROFILES; i++) {
        if (strcmp(cfg->wifi_list[i].ssid, ssid) == 0) { found = i; break; }
    }
    if (found >= 0) {
        if (update_pass && password) {
            strncpy(cfg->wifi_list[found].password, password, sizeof(cfg->wifi_list[found].password) - 1);
            cfg->wifi_list[found].password[sizeof(cfg->wifi_list[found].password) - 1] = 0;
        }
        if (make_primary && found > 0) {
            wifi_profile_t tmp = cfg->wifi_list[found];
            for (int i = found; i > 0; i--) cfg->wifi_list[i] = cfg->wifi_list[i - 1];
            cfg->wifi_list[0] = tmp;
        }
    } else {
        wifi_profile_t item;
        memset(&item, 0, sizeof(item));
        strncpy(item.ssid, ssid, sizeof(item.ssid) - 1);
        if (password) strncpy(item.password, password, sizeof(item.password) - 1);
        if (make_primary) {
            int cnt = cfg->wifi_count < MAX_WIFI_PROFILES ? cfg->wifi_count : (MAX_WIFI_PROFILES - 1);
            for (int i = cnt; i > 0; i--) cfg->wifi_list[i] = cfg->wifi_list[i - 1];
            cfg->wifi_list[0] = item;
            if (cfg->wifi_count < MAX_WIFI_PROFILES) cfg->wifi_count++;
        } else {
            int idx = (cfg->wifi_count < MAX_WIFI_PROFILES) ? cfg->wifi_count++ : (MAX_WIFI_PROFILES - 1);
            cfg->wifi_list[idx] = item;
        }
    }
    sync_primary_wifi_fields(cfg);
    s_bssid_valid = false; // Force fresh connect/scan after profile edit
    s_away_ble_hops = 0;
    return true;
}

bool net_cfg_wifi_remove(app_net_cfg_t *cfg, const char *ssid) {
    if (!cfg || !ssid || !ssid[0]) return false;
    int found = -1;
    for (int i = 0; i < (int)cfg->wifi_count && i < MAX_WIFI_PROFILES; i++) {
        if (strcmp(cfg->wifi_list[i].ssid, ssid) == 0) { found = i; break; }
    }
    if (found < 0) return false;
    for (int i = found; i + 1 < (int)cfg->wifi_count; i++) {
        cfg->wifi_list[i] = cfg->wifi_list[i + 1];
    }
    cfg->wifi_count--;
    memset(&cfg->wifi_list[cfg->wifi_count], 0, sizeof(wifi_profile_t));
    sync_primary_wifi_fields(cfg);
    if (strcmp(s_cached_ssid, ssid) == 0) {
        s_bssid_valid = false;
        s_cached_ssid[0] = 0;
    }
    return true;
}

bool net_cfg_wifi_prioritize(app_net_cfg_t *cfg, const char *ssid) {
    if (!cfg || !ssid || !ssid[0]) return false;
    int found = -1;
    for (int i = 0; i < (int)cfg->wifi_count && i < MAX_WIFI_PROFILES; i++) {
        if (strcmp(cfg->wifi_list[i].ssid, ssid) == 0) { found = i; break; }
    }
    if (found < 0) return false;
    if (found > 0) {
        wifi_profile_t tmp = cfg->wifi_list[found];
        for (int i = found; i > 0; i--) cfg->wifi_list[i] = cfg->wifi_list[i - 1];
        cfg->wifi_list[0] = tmp;
    }
    sync_primary_wifi_fields(cfg);
    s_bssid_valid = false;
    s_away_ble_hops = 0;
    return true;
}

const char *wifi_active_ssid(void) {
    return (s_last_wifi_ok && s_cached_ssid[0]) ? s_cached_ssid : "";
}

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

static const char s_default_gateway_url[] = CONFIG_EPAPER_DEFAULT_GATEWAY_URL;
static const char s_example_gateway_url[] = "http://epaper-hub.local:8080";
_Static_assert(sizeof(s_default_gateway_url) <= sizeof(((app_net_cfg_t *)0)->gateway_url),
               "Default gateway URL exceeds the saved URL capacity");

void net_cfg_load(app_net_cfg_t *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    memcpy(cfg->gateway_url, s_default_gateway_url, sizeof(s_default_gateway_url));
    cfg->refresh_min = 1;
    cfg->volume_pct = 70;
    cfg->night_saver = 1;
    cfg->lang = 0;         // 默认中文
    cfg->topbar_on = 1;    // 默认开启顶部常驻栏
    cfg->dark_mode = 0;    // 默认浅色外观
    cfg->rotation = 0;     // 默认 0°
    cfg->sleep_sec = 30;   // 默认 30 秒无操作自动休眠
    cfg->lock_cover_min = 15; // 默认闲置 15 分钟自动切锁屏封面（0=关闭）
    cfg->led_en = 1;       // 默认开启板载指示灯
    cfg->book_font_px = 20; // 默认 20px 系统字号
    for (uint8_t i = 0; i < 7; i++) cfg->mode_order[i] = i;
    cfg->mode_count = 7;
    cfg->photo_interval_min = 0;
    cfg->standby_idx = 0;
    cfg->vocab_deck = 0; // default oxford
    cfg->net_mode = 0;   // 0=Auto (Wi-Fi -> BLE fallback)
    nvs_handle_t h;
    if (nvs_open("epaper_cfg", NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(cfg->ssid); nvs_get_str(h, "ssid", cfg->ssid, &len);
        len = sizeof(cfg->password); nvs_get_str(h, "pass", cfg->password, &len);
        char saved_gateway[sizeof(cfg->gateway_url)];
        len = sizeof(saved_gateway);
        if (nvs_get_str(h, "gw", saved_gateway, &len) == ESP_OK) {
            while (len > 1 && saved_gateway[len - 2] == '/') {
                len--;
                saved_gateway[len - 1] = '\0';
            }
            if (saved_gateway[0] && strcmp(saved_gateway, s_example_gateway_url) != 0 &&
                strcmp(saved_gateway, "epaper-hub.local:8080") != 0) {
                memcpy(cfg->gateway_url, saved_gateway, len);
            }
        }
        len = sizeof(cfg->device_token); nvs_get_str(h, "tok", cfg->device_token, &len);
        len = sizeof(cfg->font_path); nvs_get_str(h, "font", cfg->font_path, &len);
        nvs_get_u8(h, "rmin", &cfg->refresh_min);
        nvs_get_u8(h, "vol", &cfg->volume_pct);
        nvs_get_u8(h, "nsav", &cfg->night_saver);
        nvs_get_u8(h, "lang", &cfg->lang);
        nvs_get_u8(h, "tbar", &cfg->topbar_on);
        nvs_get_u8(h, "dark", &cfg->dark_mode);
        nvs_get_u8(h, "rot", &cfg->rotation);
        nvs_get_u8(h, "slps", &cfg->sleep_sec);
        nvs_get_u8(h, "lmin", &cfg->lock_cover_min);
        nvs_get_u8(h, "led", &cfg->led_en);
        nvs_get_u8(h, "fpx", &cfg->book_font_px);
        nvs_get_u8(h, "pint", &cfg->photo_interval_min);
        nvs_get_u8(h, "sbix", &cfg->standby_idx);
        nvs_get_u8(h, "vdck", &cfg->vocab_deck);
        nvs_get_u8(h, "nmod", &cfg->net_mode);
        uint8_t wcnt = 0;
        if (nvs_get_u8(h, "wcnt", &wcnt) == ESP_OK && wcnt > 0) {
            if (wcnt > MAX_WIFI_PROFILES) wcnt = MAX_WIFI_PROFILES;
            uint8_t valid = 0;
            for (uint8_t i = 0; i < wcnt; i++) {
                char ks[8], kp[8];
                snprintf(ks, sizeof(ks), "ws%u", (unsigned)i);
                snprintf(kp, sizeof(kp), "wp%u", (unsigned)i);
                char ts[33] = "", tp[65] = "";
                size_t ls = sizeof(ts), lp = sizeof(tp);
                if (nvs_get_str(h, ks, ts, &ls) == ESP_OK && ts[0]) {
                    nvs_get_str(h, kp, tp, &lp);
                    strncpy(cfg->wifi_list[valid].ssid, ts, sizeof(cfg->wifi_list[valid].ssid) - 1);
                    strncpy(cfg->wifi_list[valid].password, tp, sizeof(cfg->wifi_list[valid].password) - 1);
                    valid++;
                }
            }
            cfg->wifi_count = valid;
        }
        if (cfg->wifi_count == 0 && cfg->ssid[0]) {
            strncpy(cfg->wifi_list[0].ssid, cfg->ssid, sizeof(cfg->wifi_list[0].ssid) - 1);
            strncpy(cfg->wifi_list[0].password, cfg->password, sizeof(cfg->wifi_list[0].password) - 1);
            cfg->wifi_count = 1;
        }
        sync_primary_wifi_fields(cfg);
        char mord[16] = "";
        len = sizeof(mord);
        if (nvs_get_str(h, "mord", mord, &len) == ESP_OK && mord[0]) {
            uint8_t cnt = 0;
            bool seen[7] = {false};
            for (size_t i = 0; mord[i] && cnt < 7; i++) {
                if (mord[i] >= '0' && mord[i] <= '6') {
                    uint8_t m = (uint8_t)(mord[i] - '0');
                    if (!seen[m]) { seen[m] = true; cfg->mode_order[cnt++] = m; }
                }
            }
            if (cnt > 0) {
                if (!seen[6] && cnt < 7) cfg->mode_order[cnt++] = 6; // Always keep Settings accessible
                cfg->mode_count = cnt;
            }
        }
        nvs_close(h);
    }
    if (cfg->refresh_min == 0) cfg->refresh_min = 1;
    if (cfg->sleep_sec != 15 && cfg->sleep_sec != 30 && cfg->sleep_sec != 60 && cfg->sleep_sec != 180) cfg->sleep_sec = 30;
    if (cfg->lock_cover_min != 0 && cfg->lock_cover_min != 255 && cfg->lock_cover_min != 1 && cfg->lock_cover_min != 5 &&
        cfg->lock_cover_min != 15 && cfg->lock_cover_min != 30 && cfg->lock_cover_min != 60) cfg->lock_cover_min = 15;
    if (cfg->book_font_px != 16 && cfg->book_font_px != 20 && cfg->book_font_px != 24) cfg->book_font_px = 20;
    if (cfg->net_mode > 2) cfg->net_mode = 0;
    cfg->rotation %= 4;
}

void net_cfg_save(const app_net_cfg_t *cfg) {
    nvs_handle_t h;
    if (nvs_open("epaper_cfg", NVS_READWRITE, &h) == ESP_OK) {
        uint8_t wcnt = cfg->wifi_count;
        if (wcnt > MAX_WIFI_PROFILES) wcnt = MAX_WIFI_PROFILES;
        if (wcnt == 0 && cfg->ssid[0]) {
            nvs_set_str(h, "ssid", cfg->ssid);
            nvs_set_str(h, "pass", cfg->password);
            nvs_set_u8(h, "wcnt", 1);
            nvs_set_str(h, "ws0", cfg->ssid);
            nvs_set_str(h, "wp0", cfg->password);
            for (uint8_t i = 1; i < MAX_WIFI_PROFILES; i++) {
                char ks[8], kp[8];
                snprintf(ks, sizeof(ks), "ws%u", (unsigned)i);
                snprintf(kp, sizeof(kp), "wp%u", (unsigned)i);
                nvs_erase_key(h, ks);
                nvs_erase_key(h, kp);
            }
        } else {
            nvs_set_str(h, "ssid", wcnt > 0 ? cfg->wifi_list[0].ssid : "");
            nvs_set_str(h, "pass", wcnt > 0 ? cfg->wifi_list[0].password : "");
            nvs_set_u8(h, "wcnt", wcnt);
            for (uint8_t i = 0; i < MAX_WIFI_PROFILES; i++) {
                char ks[8], kp[8];
                snprintf(ks, sizeof(ks), "ws%u", (unsigned)i);
                snprintf(kp, sizeof(kp), "wp%u", (unsigned)i);
                if (i < wcnt && cfg->wifi_list[i].ssid[0]) {
                    nvs_set_str(h, ks, cfg->wifi_list[i].ssid);
                    nvs_set_str(h, kp, cfg->wifi_list[i].password);
                } else {
                    nvs_erase_key(h, ks);
                    nvs_erase_key(h, kp);
                }
            }
        }
        nvs_set_str(h, "gw", cfg->gateway_url);
        nvs_set_str(h, "tok", cfg->device_token);
        nvs_set_str(h, "font", cfg->font_path);
        nvs_set_u8(h, "rmin", cfg->refresh_min);
        nvs_set_u8(h, "vol", cfg->volume_pct);
        nvs_set_u8(h, "nsav", cfg->night_saver);
        nvs_set_u8(h, "lang", cfg->lang);
        nvs_set_u8(h, "tbar", cfg->topbar_on);
        nvs_set_u8(h, "dark", cfg->dark_mode);
        nvs_set_u8(h, "rot", cfg->rotation);
        nvs_set_u8(h, "slps", cfg->sleep_sec);
        nvs_set_u8(h, "lmin", cfg->lock_cover_min);
        nvs_set_u8(h, "led", cfg->led_en);
        nvs_set_u8(h, "fpx", cfg->book_font_px);
        nvs_set_u8(h, "pint", cfg->photo_interval_min);
        nvs_set_u8(h, "sbix", cfg->standby_idx);
        nvs_set_u8(h, "vdck", cfg->vocab_deck);
        nvs_set_u8(h, "nmod", cfg->net_mode);
        char mord[16] = "";
        uint8_t cnt = (cfg->mode_count > 0 && cfg->mode_count <= 7) ? cfg->mode_count : 7;
        for (uint8_t i = 0; i < cnt; i++) mord[i] = (char)('0' + (cfg->mode_order[i] % 7));
        mord[cnt] = 0;
        nvs_set_str(h, "mord", mord);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (!s_skip_auto_connect) esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_wifi_ev) xEventGroupSetBits(s_wifi_ev, WIFI_FAIL_BIT);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
        snprintf(s_ip_str, sizeof(s_ip_str), IPSTR, IP2STR(&ev->ip_info.ip));
        if (s_wifi_ev) xEventGroupSetBits(s_wifi_ev, WIFI_CONNECTED_BIT);
    }
}

static void ensure_netif_init(void) {
    if (s_netif_inited) return;
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL));
    s_wifi_ev = xEventGroupCreate();
    s_netif_inited = true;
}

bool wifi_last_link_ok(void) { return s_last_wifi_ok; }
int8_t wifi_last_rssi(void) { return s_last_rssi; }
bool ble_is_connected(void) { return ble_bridge_is_ready(); }
void wifi_reset_ble_fastpath(void) { s_away_ble_hops = 0; s_last_wifi_ok = true; }
void wifi_set_allow_ble_fallback(bool allow) { s_allow_ble_fallback = allow; }

static bool wifi_connect_profile(const char *ssid, const char *password,
                                 const uint8_t *opt_bssid, uint8_t opt_channel,
                                 int timeout_ms, char *ip_out, size_t ip_out_len,
                                 bool (*cancelled)(void)) {
    if (cancelled && cancelled()) return false;
    xEventGroupClearBits(s_wifi_ev, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT);

    wifi_config_t wcfg = {0};
    strncpy((char *)wcfg.sta.ssid, ssid, sizeof(wcfg.sta.ssid) - 1);
    if (password) strncpy((char *)wcfg.sta.password, password, sizeof(wcfg.sta.password) - 1);
    wcfg.sta.scan_method = WIFI_FAST_SCAN;
    if (opt_bssid && opt_channel >= 1 && opt_channel <= 14) {
        wcfg.sta.bssid_set = true;
        memcpy(wcfg.sta.bssid, opt_bssid, 6);
        wcfg.sta.channel = opt_channel;
    }

    s_skip_auto_connect = false;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wcfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    (void)esp_task_wdt_reset();
    EventBits_t bits = 0;
    int64_t deadline = esp_timer_get_time() + timeout_ms * 1000LL;
    while (!cancelled || !cancelled()) {
        int remaining_ms = (int)((deadline - esp_timer_get_time() + 999) / 1000);
        if (remaining_ms <= 0) break;
        int wait_ms = cancelled && remaining_ms > 100 ? 100 : remaining_ms;
        bits = xEventGroupWaitBits(s_wifi_ev, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
                                  pdFALSE, pdFALSE, pdMS_TO_TICKS(wait_ms));
        if (bits & (WIFI_CONNECTED_BIT | WIFI_FAIL_BIT)) break;
    }
    (void)esp_task_wdt_reset();
    if (bits & WIFI_CONNECTED_BIT) {
        if (ip_out && ip_out_len) strncpy(ip_out, s_ip_str, ip_out_len - 1);
        wifi_ap_record_t ap = {0};
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            memcpy(s_cached_bssid, ap.bssid, 6);
            s_cached_channel = ap.primary;
            strncpy(s_cached_ssid, ssid, sizeof(s_cached_ssid) - 1);
            s_cached_ssid[sizeof(s_cached_ssid) - 1] = 0;
            s_bssid_valid = true;
            s_last_rssi = ap.rssi;
        }
        s_last_wifi_ok = true;
        s_away_ble_hops = 0;
        s_wifi_active = true;
        ESP_LOGI(TAG, "Wi-Fi connected [%s] (%s, ch=%u, rssi=%d, IP=%s)",
                 ssid, opt_bssid ? "fast-bssid" : "scan", (unsigned)s_cached_channel, (int)s_last_rssi, s_ip_str);
        return true;
    }
    esp_wifi_disconnect();
    esp_wifi_stop();
    s_wifi_active = false;
    return false;
}

static bool wifi_connect(const app_net_cfg_t *cfg, int timeout_ms, char *ip_out, size_t ip_out_len,
                         bool allow_ble_fallback, bool (*cancelled)(void)) {
    if (cancelled && cancelled()) return false;
    // Mode 2: BLE-only (skip Wi-Fi completely, connect via iPhone Companion App)
    if (cfg->net_mode == 2) {
        if (!allow_ble_fallback && !ble_bridge_is_ready()) return false;
        if (ble_bridge_wait_connected(timeout_ms < 5000 ? 5000 : timeout_ms, cancelled)) {
            if (ip_out && ip_out_len) strncpy(ip_out, "BLE", ip_out_len - 1);
            return true;
        }
        return false;
    }

    // Mode 0 (Auto): Smart away-from-home short-circuit!
    // If last Wi-Fi attempt failed and iPhone BLE is ALREADY connected, skip Wi-Fi scan
    // (probes Wi-Fi once every 10 requests so returning home switches back to Wi-Fi automatically).
    if (cfg->net_mode == 0 && !s_last_wifi_ok && ble_bridge_is_ready() && s_away_ble_hops < 10) {
        s_away_ble_hops++;
        if (ip_out && ip_out_len) strncpy(ip_out, "BLE", ip_out_len - 1);
        ESP_LOGI(TAG, "Auto-BLE fast-path (hop %u/10, 0ms)", (unsigned)s_away_ble_hops);
        return true;
    }
    if (s_away_ble_hops >= 10) s_away_ble_hops = 0;

    // Build active Wi-Fi profile list (up to 5 saved profiles)
    wifi_profile_t profs[MAX_WIFI_PROFILES];
    int nprof = 0;
    for (int i = 0; i < (int)cfg->wifi_count && i < MAX_WIFI_PROFILES; i++) {
        if (cfg->wifi_list[i].ssid[0]) profs[nprof++] = cfg->wifi_list[i];
    }
    if (nprof == 0 && cfg->ssid[0]) {
        memset(&profs[0], 0, sizeof(profs[0]));
        strncpy(profs[0].ssid, cfg->ssid, sizeof(profs[0].ssid) - 1);
        strncpy(profs[0].password, cfg->password, sizeof(profs[0].password) - 1);
        nprof = 1;
    }

    // Mode 0 (Auto): if no Wi-Fi configured at all, use BLE immediately (only when fallback allowed)
    if (nprof == 0) {
        s_last_wifi_ok = false;
        s_bssid_valid = false;
        if (cfg->net_mode == 0 && (ble_bridge_is_ready() || (allow_ble_fallback && ble_bridge_wait_connected(2500, cancelled)))) {
            if (ip_out && ip_out_len) strncpy(ip_out, "BLE", ip_out_len - 1);
            return true;
        }
        return false;
    }
    ensure_netif_init();

    // 1. Try RTC-cached BSSID + channel first (~0.6s connect, zero scan overhead!)
    if (s_bssid_valid && s_cached_ssid[0]) {
        for (int i = 0; i < nprof; i++) {
            if (strcmp(profs[i].ssid, s_cached_ssid) == 0) {
                int fast_ms = timeout_ms / 2;
                if (fast_ms > 2800) fast_ms = 2800;
                if (fast_ms < 1500) fast_ms = 1500;
                if (wifi_connect_profile(profs[i].ssid, profs[i].password,
                                         s_cached_bssid, s_cached_channel,
                                         fast_ms, ip_out, ip_out_len, cancelled)) {
                    return true;
                }
                if (cancelled && cancelled()) return false;
                ESP_LOGW(TAG, "Cached AP [%s] unreachable, scanning saved networks...", profs[i].ssid);
                s_bssid_valid = false;
                break;
            }
        }
    }

    // 2. Single profile: standard connect directly
    int scan_ms = (timeout_ms < 3500) ? 3500 : timeout_ms;
    if (nprof == 1) {
        if (wifi_connect_profile(profs[0].ssid, profs[0].password, NULL, 0, scan_ms, ip_out, ip_out_len, cancelled)) {
            return true;
        }
    } else {
        // Multi-Wi-Fi Auto-Switch: scan once, rank matching saved networks by strongest RSSI!
        typedef struct {
            int prof_idx;
            int8_t rssi;
            uint8_t bssid[6];
            uint8_t channel;
        } match_t;
        match_t matches[MAX_WIFI_PROFILES];
        int nmatch = 0;

        s_skip_auto_connect = true;
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
        ESP_ERROR_CHECK(esp_wifi_start());
        wifi_scan_config_t sc = {.show_hidden = false};
        (void)esp_task_wdt_reset();
        if (esp_wifi_scan_start(&sc, true) == ESP_OK) {
            uint16_t ap_num = 24;
            wifi_ap_record_t *recs = (wifi_ap_record_t *)malloc(ap_num * sizeof(wifi_ap_record_t));
            if (recs && esp_wifi_scan_get_ap_records(&ap_num, recs) == ESP_OK) {
                for (int p = 0; p < nprof; p++) {
                    int best_r = -128;
                    int best_k = -1;
                    for (uint16_t k = 0; k < ap_num; k++) {
                        if (strcmp((const char *)recs[k].ssid, profs[p].ssid) == 0 && recs[k].rssi > best_r) {
                            best_r = recs[k].rssi;
                            best_k = (int)k;
                        }
                    }
                    if (best_k >= 0 && nmatch < MAX_WIFI_PROFILES) {
                        matches[nmatch].prof_idx = p;
                        matches[nmatch].rssi = recs[best_k].rssi;
                        memcpy(matches[nmatch].bssid, recs[best_k].bssid, 6);
                        matches[nmatch].channel = recs[best_k].primary;
                        nmatch++;
                    }
                }
            }
            if (recs) free(recs);
        }
        (void)esp_task_wdt_reset();
        esp_wifi_stop();
        s_skip_auto_connect = false;
        if (cancelled && cancelled()) return false;

        // Sort matched profiles by descending RSSI (strongest signal first)
        for (int i = 0; i < nmatch - 1; i++) {
            for (int j = i + 1; j < nmatch; j++) {
                if (matches[j].rssi > matches[i].rssi) {
                    match_t t = matches[i];
                    matches[i] = matches[j];
                    matches[j] = t;
                }
            }
        }

        if (nmatch > 0) {
            int per_try = (scan_ms > 4000) ? 4000 : scan_ms;
            for (int i = 0; i < nmatch; i++) {
                int p = matches[i].prof_idx;
                ESP_LOGI(TAG, "Auto-switch trying [%s] (rssi=%d, ch=%u)",
                         profs[p].ssid, (int)matches[i].rssi, (unsigned)matches[i].channel);
                if (wifi_connect_profile(profs[p].ssid, profs[p].password,
                                         matches[i].bssid, matches[i].channel,
                                         per_try, ip_out, ip_out_len, cancelled)) {
                    return true;
                }
                if (cancelled && cancelled()) return false;
            }
        } else {
            // Fallback for hidden primary SSID
            if (wifi_connect_profile(profs[0].ssid, profs[0].password, NULL, 0, 2800, ip_out, ip_out_len, cancelled)) {
                return true;
            }
        }
    }

    if (cancelled && cancelled()) return false;
    s_last_wifi_ok = false;
    ESP_LOGW(TAG, "All saved Wi-Fi networks unreachable");

    // 3. Mode 0 (Auto): seamlessly fall back to iPhone BLE + ZeroTier Bridge (skip on timer wake!)
    if (cfg->net_mode == 0 && (ble_bridge_is_ready() || allow_ble_fallback)) {
        ESP_LOGI(TAG, "Falling back to iPhone BLE Bridge...");
        if (ble_bridge_is_ready() || ble_bridge_wait_connected(2500, cancelled)) {
            if (ip_out && ip_out_len) strncpy(ip_out, "BLE", ip_out_len - 1);
            return true;
        }
    }
    return false;
}

bool wifi_connect_sta(const app_net_cfg_t *cfg, int timeout_ms, char *ip_out, size_t ip_out_len) {
    return wifi_connect(cfg, timeout_ms, ip_out, ip_out_len, s_allow_ble_fallback, NULL);
}

void wifi_disconnect(void) {
    s_wifi_active = false;
    if (!s_netif_inited) return;
    esp_wifi_disconnect();
    esp_wifi_stop();
}

// ImmortalWrt 24.10 Default LuCI (Bootstrap) Mobile Setup Portal (Zero External Dependencies)
static const char *PORTAL_HTML =
    "<!DOCTYPE html><html lang='zh-CN'><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1,maximum-scale=1'>"
    "<title>ePaper Hub - LuCI 配网控制台</title><style>"
    ":root{--bg:#f4f5f7;--card:#fff;--nav:#222;--bdr:#d9d9d9;--div:#e5e5e5;--ink:#333;--mut:#666;--pri:#0069d6;--pri-h:#0053ad;--ok:#28a745;--err:#c9302c;}"
    "@media(prefers-color-scheme:dark){:root{--bg:#181a1b;--card:#222526;--nav:#111314;--bdr:#383c3e;--div:#2f3335;--ink:#e8e6e3;--mut:#9e9a93;--pri:#2e8bff;--pri-h:#1a75e6;}}"
    "*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--ink);font:14px/1.5 -apple-system,BlinkMacSystemFont,'PingFang SC','Segoe UI',sans-serif;padding-bottom:32px}"
    "header{background:var(--nav);color:#fff;padding:0 14px;height:46px;display:flex;align-items:center;justify-content:space-between;box-shadow:0 2px 4px rgba(0,0,0,.25);position:sticky;top:0;z-index:10}"
    ".brand{font-size:16px;font-weight:700;letter-spacing:.3px;display:flex;align-items:center;gap:8px}"
    ".ver{font-size:11px;background:rgba(255,255,255,.15);padding:2px 6px;border-radius:3px;font-weight:500}"
    ".pill{font-size:11px;background:rgba(40,167,69,.2);color:#7ee29a;border:1px solid rgba(40,167,69,.45);padding:2px 8px;border-radius:12px;display:flex;align-items:center;gap:5px}"
    ".dot{width:7px;height:7px;border-radius:50%;background:#3ddc84}"
    ".wrap{max-width:680px;margin:14px auto;padding:0 12px}"
    ".cbi-section{background:var(--card);border:1px solid var(--bdr);border-radius:4px;margin-bottom:14px;box-shadow:0 1px 2px rgba(0,0,0,.04)}"
    ".cbi-section h3{margin:0;padding:10px 14px;font-size:14px;font-weight:700;border-bottom:1px solid var(--div);display:flex;justify-content:space-between;align-items:center}"
    ".cbi-desc{padding:8px 14px 0;font-size:12px;color:var(--mut)}"
    ".cbi-body{padding:12px 14px}"
    ".tbl{width:100%;border-collapse:collapse;font-size:13px}"
    ".tbl tr{border-bottom:1px solid var(--div)}.tbl tr:last-child{border-bottom:0}"
    ".tbl td{padding:7px 4px}.tbl td:first-child{color:var(--mut);width:38%;font-weight:600}"
    ".cbi-val{margin-bottom:12px}.cbi-val:last-child{margin-bottom:0}"
    ".cbi-val label{display:block;font-size:13px;font-weight:600;margin-bottom:4px}"
    ".hint{font-size:11px;color:var(--mut);margin-top:3px}"
    "input,select{width:100%;padding:8px 10px;border:1px solid var(--bdr);border-radius:3px;background:var(--card);color:var(--ink);font-size:14px}"
    "input:focus,select:focus{outline:none;border-color:var(--pri);box-shadow:0 0 0 2px rgba(0,105,214,.2)}"
    ".pwd-wrap{position:relative}.pwd-wrap input{padding-right:54px}"
    ".pwd-btn{position:absolute;right:6px;top:50%;transform:translateY(-50%);border:1px solid var(--bdr);background:var(--bg);color:var(--ink);font-size:11px;padding:3px 7px;border-radius:3px;cursor:pointer}"
    ".grid2{display:grid;grid-template-columns:1fr 1fr;gap:10px}"
    ".scan-list{max-height:210px;overflow-y:auto;border:1px solid var(--div);border-radius:3px;margin-top:8px}"
    ".scan-row{display:flex;justify-content:space-between;align-items:center;padding:9px 10px;border-bottom:1px solid var(--div);cursor:pointer;font-size:13px}"
    ".scan-row:last-child{border-bottom:0}.scan-row:active,.scan-row:hover{background:rgba(0,105,214,.09)}"
    ".rssi{font-size:11px;color:var(--mut);font-family:ui-monospace,monospace}"
    ".actions{display:flex;justify-content:flex-end;gap:8px;flex-wrap:wrap;padding:10px 14px;border-top:1px solid var(--div);background:rgba(0,0,0,.02)}"
    ".btn{border:1px solid var(--bdr);background:var(--card);color:var(--ink);padding:8px 14px;border-radius:3px;font-size:13px;font-weight:600;cursor:pointer}"
    ".btn-pri{background:var(--pri);border-color:var(--pri);color:#fff}.btn-pri:hover{background:var(--pri-h)}"
    ".btn-sm{padding:4px 10px;font-size:12px}.btn-dng{color:var(--err);border-color:rgba(201,48,44,.45)}"
    ".alert{padding:10px 14px;border-radius:4px;margin-bottom:12px;font-size:13px;display:none;background:rgba(0,105,214,.12);border:1px solid var(--pri);color:var(--ink)}"
    "</style></head><body>"
    "<header><div class='brand'>ePaper Hub <span class='ver'>Immortal-LuCI · v3.3</span></div>"
    "<div class='pill'><span class='dot'></span>AP 配网模式</div></header>"
    "<div class='wrap'><div id='msg' class='alert'></div>"
    "<div class='cbi-section'><h3><span>系统概览</span><span id='st-bat' style='font-size:12px;color:var(--mut)'>读取中...</span></h3>"
    "<div class='cbi-body' style='padding-top:4px;padding-bottom:4px'><table class='tbl'>"
    "<tr><td>硬件型号</td><td>Waveshare ESP32-S3-ePaper-1.54 V1</td></tr>"
    "<tr><td>MAC 地址</td><td id='st-mac'>--</td></tr>"
    "<tr><td>室内温湿度</td><td id='st-env'>--</td></tr>"
    "<tr><td>存储卡 / Wi-Fi</td><td id='st-sd'>--</td></tr>"
    "</table></div></div>"
    "<div class='cbi-section'><h3><span>附近 2.4GHz 无线网络</span>"
    "<button type='button' class='btn btn-sm' id='scan-btn' onclick='scanWifi()'>扫描 Wi-Fi</button></h3>"
    "<div class='cbi-desc'>ESP32-S3 仅支持 2.4GHz 频段；点击扫描结果可自动填入下方 SSID。</div>"
    "<div class='cbi-body'><div id='scan-box' class='scan-list'><div class='scan-row' style='color:var(--mut);cursor:default'>点击右上角「扫描 Wi-Fi」发现附近热点</div></div></div></div>"
    "<form method='POST' action='/save' onsubmit='return onSave(this)'>"
    "<div class='cbi-section'><h3><span>无线与树莓派网关配置</span></h3><div class='cbi-body'>"
    "<div class='cbi-val'><label>Wi-Fi 名称 (SSID)</label><input id='f-ssid' name='ssid' required placeholder='选择上方热点或手动输入 2.4G SSID'></div>"
    "<div class='cbi-val'><label>Wi-Fi 密码</label><div class='pwd-wrap'><input id='f-pass' name='pass' type='password' placeholder='留空则保持原密码（修改同 SSID 时）'>"
    "<button type='button' class='pwd-btn' onclick='togPwd()'>显示</button></div></div>"
    "<div class='cbi-val'><label>树莓派 Docker 网关地址</label><input id='f-gw' name='gw' required>"
    "<div class='hint'>局域网内树莓派后台地址，如 http://epaper-hub.local:8080</div></div>"
    "<div class='cbi-val'><label>设备鉴权 Token</label><input id='f-tok' name='tok' placeholder='在树莓派后台「概览」页复制'></div>"
    "</div></div>"
    "<div class='cbi-section'><h3><span>屏幕显示与休眠偏好</span></h3><div class='cbi-body'><div class='grid2'>"
    "<div class='cbi-val'><label>系统语言</label><select id='f-lang' name='lang'><option value='0'>中文（默认）</option><option value='1'>English</option></select></div>"
    "<div class='cbi-val'><label>阅读字号</label><select id='f-fpx' name='fpx'><option value='16'>16px</option><option value='20'>20px（推荐）</option><option value='24'>24px（大字）</option></select></div>"
    "<div class='cbi-val'><label>顶部常驻状态栏</label><select id='f-tbar' name='tbar'><option value='1'>开启（显示时间/天气）</option><option value='0'>隐藏（全屏内容）</option></select></div>"
    "<div class='cbi-val'><label>屏幕外观</label><select id='f-dark' name='dark'><option value='0'>浅色（白底黑字）</option><option value='1'>深色（黑底白字）</option></select></div>"
    "<div class='cbi-val'><label>自动休眠时长</label><select id='f-slps' name='slps'><option value='15'>15 秒</option><option value='30'>30 秒（推荐）</option><option value='60'>60 秒</option><option value='180'>3 分钟</option></select></div>"
    "<div class='cbi-val'><label>板载指示灯</label><select id='f-led' name='led'><option value='1'>开启</option><option value='0'>关闭（床头防打扰）</option></select></div>"
    "</div></div>"
    "<div class='actions'><button type='button' class='btn btn-dng' onclick='rebootDev()'>仅重启</button>"
    "<button type='submit' class='btn btn-pri' id='save-btn'>保存并应用</button></div></div>"
    "</form></div><script>"
    "function togPwd(){var i=document.getElementById('f-pass');i.type=i.type==='password'?'text':'password';}"
    "function pick(s){document.getElementById('f-ssid').value=s;document.getElementById('f-pass').focus();}"
    "async function loadSt(){try{var r=await fetch('/api/status');var d=await r.json();"
    "document.getElementById('st-mac').textContent=d.mac;"
    "document.getElementById('st-bat').textContent='电池 '+d.bat_pct+'% ('+d.bat_v+'V)';"
    "document.getElementById('st-env').textContent=d.temp_c+'°C · 湿度 '+d.hum_pct+'%';"
    "document.getElementById('st-sd').textContent=(d.sd_ok?'TF卡已挂载':'未插TF卡')+' / '+(d.ssid||'未配网');"
    "if(d.ssid)document.getElementById('f-ssid').value=d.ssid;"
    "if(d.gw)document.getElementById('f-gw').value=d.gw;"
    "if(d.tok)document.getElementById('f-tok').value=d.tok;"
    "document.getElementById('f-lang').value=String(d.lang);"
    "document.getElementById('f-fpx').value=String(d.fpx);"
    "document.getElementById('f-tbar').value=String(d.tbar);"
    "document.getElementById('f-dark').value=String(d.dark);"
    "document.getElementById('f-slps').value=String(d.slps);"
    "document.getElementById('f-led').value=String(d.led);}catch(e){}}"
    "async function scanWifi(){var b=document.getElementById('scan-btn'),box=document.getElementById('scan-box');"
    "b.disabled=true;b.textContent='扫描中...';box.innerHTML='<div class=\"scan-row\" style=\"color:var(--mut)\">正在扫描 2.4GHz 信号，请稍候 2 秒...</div>';"
    "try{var r=await fetch('/api/scan');var arr=await r.json();"
    "box.innerHTML=arr.length?arr.map(function(x){var s=x.ssid.replace(/&/g,'&amp;').replace(/</g,'&lt;');"
    "var q=x.ssid.replace(/\\\\/g,'\\\\\\\\').replace(/'/g,\"\\\\'\");"
    "return '<div class=\"scan-row\" onclick=\"pick(\\''+q+'\\')\"><b>'+s+'</b><span class=\"rssi\">'+x.auth+' · '+x.rssi+' dBm</span></div>';}).join(''):"
    "'<div class=\"scan-row\" style=\"color:var(--mut)\">未扫到 2.4G 热点，请重试</div>';}catch(e){box.innerHTML='<div class=\"scan-row\">扫描失败</div>';}"
    "b.disabled=false;b.textContent='重新扫描';}"
    "function onSave(){var m=document.getElementById('msg');m.style.display='block';m.textContent='正在写入 NVS 并重启连接 Wi-Fi，请切回家庭 Wi-Fi...';document.getElementById('save-btn').disabled=true;return true;}"
    "async function rebootDev(){if(!confirm('确认重启设备？'))return;await fetch('/api/reboot',{method:'POST'});var m=document.getElementById('msg');m.style.display='block';m.textContent='设备正在重启...';}"
    "loadSt();</script></body></html>";

static const char *SAVED_HTML =
    "<!DOCTYPE html><html lang='zh-CN'><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'><title>已保存 - ePaper Hub</title>"
    "<style>body{margin:0;background:#f4f5f7;font:14px/1.6 -apple-system,sans-serif;color:#333}"
    "header{background:#222;color:#fff;padding:12px 16px;font-weight:700}"
    ".box{max-width:460px;margin:28px auto;background:#fff;border:1px solid #d9d9d9;border-radius:4px;padding:18px}"
    ".ok{color:#28a745;font-size:17px;font-weight:700;margin-bottom:8px}</style></head><body>"
    "<header>ePaper Hub · LuCI 配网控制台</header><div class='box'>"
    "<div class='ok'>✓ 配置已保存并应用</div>"
    "<p>ESP32-S3 正在重启并连接你设置的 2.4GHz Wi-Fi，几秒后将自动同步树莓派时间与天气。</p>"
    "<p style='color:#666;font-size:12px'>现在可以将手机切回家庭 Wi-Fi，访问树莓派后台查看实机状态。</p></div></body></html>";

static void url_decode(char *dst, const char *src, size_t max_len) {
    size_t i = 0;
    while (*src && i + 1 < max_len) {
        if (*src == '+') { dst[i++] = ' '; src++; }
        else if (*src == '%' && src[1] && src[2]) {
            char hex[3] = {src[1], src[2], 0};
            dst[i++] = (char)strtol(hex, NULL, 16);
            src += 3;
        } else { dst[i++] = *src++; }
    }
    dst[i] = 0;
}

static bool parse_kv(const char *body, const char *key, char *out, size_t out_len) {
    size_t klen = strlen(key);
    const char *p = body;
    while (p && *p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            const char *v = p + klen + 1;
            const char *amp = strchr(v, '&');
            char tmp[128] = {0};
            size_t n = amp ? (size_t)(amp - v) : strlen(v);
            if (n >= sizeof(tmp)) n = sizeof(tmp) - 1;
            memcpy(tmp, v, n);
            url_decode(out, tmp, out_len);
            return true;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
    return false;
}

static esp_err_t portal_get(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, PORTAL_HTML, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t portal_redirect(httpd_req_t *req) {
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t portal_api_status(httpd_req_t *req) {
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    float tc = 0.0f, rh = 0.0f;
    bsp_shtc3_read(&tc, &rh);
    float bv = bsp_battery_voltage();
    uint8_t bp = bsp_battery_percent();
    cJSON *root = cJSON_CreateObject();
    char mstr[24];
    snprintf(mstr, sizeof(mstr), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]);
    cJSON_AddStringToObject(root, "mac", mstr);
    cJSON_AddNumberToObject(root, "bat_pct", bp);
    char bv_s[12], tc_s[12];
    snprintf(bv_s, sizeof(bv_s), "%.2f", bv);
    snprintf(tc_s, sizeof(tc_s), "%.1f", tc);
    cJSON_AddStringToObject(root, "bat_v", bv_s);
    cJSON_AddStringToObject(root, "temp_c", tc_s);
    cJSON_AddNumberToObject(root, "hum_pct", (int)(rh + 0.5f));
    cJSON_AddBoolToObject(root, "sd_ok", bsp_sdcard_is_mounted());
    if (s_portal_cfg) {
        cJSON_AddStringToObject(root, "ssid", s_portal_cfg->ssid);
        cJSON_AddStringToObject(root, "gw", s_portal_cfg->gateway_url);
        cJSON_AddStringToObject(root, "tok", s_portal_cfg->device_token);
        cJSON_AddNumberToObject(root, "lang", s_portal_cfg->lang);
        cJSON_AddNumberToObject(root, "fpx", s_portal_cfg->book_font_px);
        cJSON_AddNumberToObject(root, "tbar", s_portal_cfg->topbar_on);
        cJSON_AddNumberToObject(root, "dark", s_portal_cfg->dark_mode);
        cJSON_AddNumberToObject(root, "slps", s_portal_cfg->sleep_sec);
        cJSON_AddNumberToObject(root, "led", s_portal_cfg->led_en);
    }
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    httpd_resp_set_type(req, "application/json");
    esp_err_t ret = httpd_resp_send(req, json ? json : "{}", HTTPD_RESP_USE_STRLEN);
    if (json) free(json);
    return ret;
}

static esp_err_t portal_api_scan(httpd_req_t *req) {
    wifi_scan_config_t sc = {.show_hidden = false};
    cJSON *arr = cJSON_CreateArray();
    if (esp_wifi_scan_start(&sc, true) == ESP_OK) {
        uint16_t num = 16;
        wifi_ap_record_t *recs = (wifi_ap_record_t *)malloc(num * sizeof(wifi_ap_record_t));
        if (recs && esp_wifi_scan_get_ap_records(&num, recs) == ESP_OK) {
            for (int i = 0; i < num; i++) {
                const char *ss = (const char *)recs[i].ssid;
                if (!ss[0]) continue;
                bool dup = false;
                for (int j = 0; j < i; j++) {
                    if (strcmp((const char *)recs[j].ssid, ss) == 0) { dup = true; break; }
                }
                if (dup) continue;
                cJSON *item = cJSON_CreateObject();
                cJSON_AddStringToObject(item, "ssid", ss);
                cJSON_AddNumberToObject(item, "rssi", recs[i].rssi);
                cJSON_AddStringToObject(item, "auth", recs[i].authmode == WIFI_AUTH_OPEN ? "开放" : "WPA2/3");
                cJSON_AddItemToArray(arr, item);
            }
        }
        if (recs) free(recs);
    }
    char *json = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    httpd_resp_set_type(req, "application/json");
    esp_err_t ret = httpd_resp_send(req, json ? json : "[]", HTTPD_RESP_USE_STRLEN);
    if (json) free(json);
    return ret;
}

static esp_err_t portal_api_reboot(httpd_req_t *req) {
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, "{\"ok\":true}", HTTPD_RESP_USE_STRLEN);
    s_portal_saved = true;
    return ESP_OK;
}

static esp_err_t portal_post(httpd_req_t *req) {
    char buf[768] = {0};
    int len = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (len > 0 && s_portal_cfg) {
        char new_ssid[33] = {0}, new_pass[65] = {0}, num_s[16] = {0};
        bool got_ssid = parse_kv(buf, "ssid", new_ssid, sizeof(new_ssid));
        bool got_pass = parse_kv(buf, "pass", new_pass, sizeof(new_pass));
        if (got_ssid && new_ssid[0]) {
            bool same_ssid = (strcmp(new_ssid, s_portal_cfg->ssid) == 0);
            bool upd_pass = (got_pass && (new_pass[0] || !same_ssid));
            net_cfg_wifi_upsert(s_portal_cfg, new_ssid, new_pass, upd_pass, true);
        }
        parse_kv(buf, "gw", s_portal_cfg->gateway_url, sizeof(s_portal_cfg->gateway_url));
        parse_kv(buf, "tok", s_portal_cfg->device_token, sizeof(s_portal_cfg->device_token));
        if (parse_kv(buf, "lang", num_s, sizeof(num_s))) s_portal_cfg->lang = (uint8_t)atoi(num_s);
        if (parse_kv(buf, "fpx",  num_s, sizeof(num_s))) s_portal_cfg->book_font_px = (uint8_t)atoi(num_s);
        if (parse_kv(buf, "tbar", num_s, sizeof(num_s))) s_portal_cfg->topbar_on = (uint8_t)atoi(num_s);
        if (parse_kv(buf, "dark", num_s, sizeof(num_s))) s_portal_cfg->dark_mode = (uint8_t)atoi(num_s);
        if (parse_kv(buf, "slps", num_s, sizeof(num_s))) s_portal_cfg->sleep_sec = (uint8_t)atoi(num_s);
        if (parse_kv(buf, "led",  num_s, sizeof(num_s))) s_portal_cfg->led_en = (uint8_t)atoi(num_s);
        net_cfg_save(s_portal_cfg);
        s_portal_saved = true;
    }
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, SAVED_HTML, HTTPD_RESP_USE_STRLEN);
}

void wifi_start_portal_blocking(app_net_cfg_t *cfg, int duration_sec) {
    ensure_netif_init();
    s_portal_cfg = cfg;
    s_portal_saved = false;

    wifi_config_t ap_cfg = {0};
    strcpy((char *)ap_cfg.ap.ssid, "ePaper-Setup");
    ap_cfg.ap.ssid_len = strlen("ePaper-Setup");
    ap_cfg.ap.channel = 1;
    ap_cfg.ap.max_connection = 4;
    ap_cfg.ap.authmode = WIFI_AUTH_OPEN;

    // AP+STA mode allows live 2.4GHz Wi-Fi scanning right from the phone portal!
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    httpd_handle_t srv = NULL;
    httpd_config_t hcfg = HTTPD_DEFAULT_CONFIG();
    hcfg.max_uri_handlers = 12;
    hcfg.stack_size = 8192;
    if (httpd_start(&srv, &hcfg) == ESP_OK) {
        httpd_uri_t uris[] = {
            {.uri = "/",                    .method = HTTP_GET,  .handler = portal_get},
            {.uri = "/save",                .method = HTTP_POST, .handler = portal_post},
            {.uri = "/api/status",          .method = HTTP_GET,  .handler = portal_api_status},
            {.uri = "/api/scan",            .method = HTTP_GET,  .handler = portal_api_scan},
            {.uri = "/api/reboot",          .method = HTTP_POST, .handler = portal_api_reboot},
            {.uri = "/generate_204",        .method = HTTP_GET,  .handler = portal_redirect},
            {.uri = "/hotspot-detect.html", .method = HTTP_GET,  .handler = portal_redirect},
            {.uri = "/connecttest.txt",     .method = HTTP_GET,  .handler = portal_redirect},
        };
        for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
            httpd_register_uri_handler(srv, &uris[i]);
        }
    }

    int elapsed = 0;
    while (!s_portal_saved && elapsed < duration_sec * 10) {
        (void)esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(100));
        elapsed++;
    }
    vTaskDelay(pdMS_TO_TICKS(400)); // let browser finish receiving SAVED_HTML before reboot
    if (srv) httpd_stop(srv);
    esp_wifi_stop();
}

static uint8_t pcm16_to_ulaw(int16_t pcm) {
    const int BIAS = 0x84;
    const int CLIP = 32635;
    int sign = (pcm < 0) ? 0x80 : 0;
    int mag = (pcm < 0) ? -pcm : pcm;
    if (mag > CLIP) mag = CLIP;
    mag += BIAS;
    int exp = 7;
    for (int mask = 0x4000; (mag & mask) == 0 && exp > 0; exp--, mask >>= 1) {}
    int mant = (mag >> (exp + 3)) & 0x0F;
    return (uint8_t)(~(sign | (exp << 4) | mant));
}

static uint8_t *compress_wav_for_ble(const uint8_t *wav_buf, size_t wav_len, size_t *out_len) {
    if (!wav_buf || wav_len <= 44) return NULL;
    size_t in_samples = (wav_len - 44) / 2;
    size_t out_samples = in_samples / 2; // 16kHz -> 8kHz mono G.711 u-law (4:1 smaller!)
    if (out_samples == 0) return NULL;
    size_t total = 44 + out_samples;
    uint8_t *out = malloc(total);
    if (!out) return NULL;
    uint32_t riff_sz = (uint32_t)(36 + out_samples);
    uint32_t fmt_sz = 16;
    uint16_t fmt_tag = 7; // WAVE_FORMAT_MULAW
    uint16_t ch = 1;
    uint32_t sr = 8000;
    uint32_t br = 8000;
    uint16_t ba = 1;
    uint16_t bps = 8;
    uint32_t data_sz = (uint32_t)out_samples;
    memcpy(out + 0, "RIFF", 4); memcpy(out + 4, &riff_sz, 4); memcpy(out + 8, "WAVE", 4);
    memcpy(out + 12, "fmt ", 4); memcpy(out + 16, &fmt_sz, 4); memcpy(out + 20, &fmt_tag, 2);
    memcpy(out + 22, &ch, 2); memcpy(out + 24, &sr, 4); memcpy(out + 28, &br, 4);
    memcpy(out + 32, &ba, 2); memcpy(out + 34, &bps, 2);
    memcpy(out + 36, "data", 4); memcpy(out + 40, &data_sz, 4);
    const int16_t *pcm = (const int16_t *)(wav_buf + 44);
    for (size_t i = 0; i < out_samples; i++) {
        int32_t avg = ((int32_t)pcm[i * 2] + (int32_t)pcm[i * 2 + 1]) / 2;
        out[44 + i] = pcm16_to_ulaw((int16_t)avg);
    }
    *out_len = total;
    return out;
}

static bool http_get(const app_net_cfg_t *cfg, const char *path, char *out_buf, size_t out_len,
                     bool (*cancelled)(void)) {
    if (cancelled && cancelled()) return false;
    if (!cancelled) diag_set_stage("HTTP_GET");
    (void)esp_task_wdt_reset();
    if (!s_wifi_active && ble_bridge_is_ready()) {
        size_t got = 0;
        bool ok = ble_bridge_http_request_ex("GET", path, "", NULL, 0,
                                             (uint8_t *)out_buf, out_len > 0 ? out_len - 1 : 0,
                                             &got, NULL, 12000, NULL, cancelled);
        if (out_buf && out_len > 0) out_buf[got < out_len ? got : out_len - 1] = 0;
        return ok;
    }
    char url[256];
    snprintf(url, sizeof(url), "%s%s", cfg->gateway_url, path);
    esp_http_client_config_t hcfg = {.url = url, .timeout_ms = 5000};
    esp_http_client_handle_t cli = esp_http_client_init(&hcfg);
    if (!cli) return false;
    if (cfg->device_token[0]) esp_http_client_set_header(cli, "X-Device-Token", cfg->device_token);

    bool ok = false;
    (void)esp_task_wdt_reset();
    if (esp_http_client_open(cli, 0) == ESP_OK && (!cancelled || !cancelled())) {
        (void)esp_task_wdt_reset();
        esp_http_client_fetch_headers(cli);
        if (esp_http_client_get_status_code(cli) == 200) {
            int total = 0;
            while (total < (int)out_len - 1 && (!cancelled || !cancelled())) {
                (void)esp_task_wdt_reset();
                int r = esp_http_client_read(cli, out_buf + total, (int)out_len - 1 - total);
                if (r <= 0) break;
                total += r;
            }
            out_buf[total] = 0;
            ok = true;
        }
    }
    esp_http_client_close(cli);
    esp_http_client_cleanup(cli);
    (void)esp_task_wdt_reset();
    return ok;
}

bool gw_http_get(const app_net_cfg_t *cfg, const char *path, char *out_buf, size_t out_len) {
    return http_get(cfg, path, out_buf, out_len, NULL);
}

gw_query_result_t gw_query(const app_net_cfg_t *cfg, const char *path, char *out_buf, size_t out_len,
                          bool allow_ble_fallback, bool (*cancelled)(void)) {
    if (!wifi_connect(cfg, 5000, NULL, 0, allow_ble_fallback, cancelled)) return GW_QUERY_NO_LINK;
    bool ok = http_get(cfg, path, out_buf, out_len, cancelled);
    wifi_disconnect();
    return ok ? GW_QUERY_OK : GW_QUERY_FAILED;
}

bool gw_http_post_json(const app_net_cfg_t *cfg, const char *path, const char *json_body) {
    diag_set_stage("HTTP_POST");
    (void)esp_task_wdt_reset();
    if (!s_wifi_active && ble_bridge_is_ready()) {
        return ble_bridge_http_request("POST", path, "application/json",
                                       (const uint8_t *)json_body, json_body ? strlen(json_body) : 0,
                                       NULL, 0, NULL, NULL, 10000);
    }
    char url[256];
    snprintf(url, sizeof(url), "%s%s", cfg->gateway_url, path);
    esp_http_client_config_t hcfg = {.url = url, .method = HTTP_METHOD_POST, .timeout_ms = 4000};
    esp_http_client_handle_t cli = esp_http_client_init(&hcfg);
    if (!cli) return false;
    esp_http_client_set_header(cli, "Content-Type", "application/json");
    if (cfg->device_token[0]) esp_http_client_set_header(cli, "X-Device-Token", cfg->device_token);
    esp_http_client_set_post_field(cli, json_body, strlen(json_body));
    (void)esp_task_wdt_reset();
    bool ok = (esp_http_client_perform(cli) == ESP_OK && esp_http_client_get_status_code(cli) == 200);
    esp_http_client_cleanup(cli);
    (void)esp_task_wdt_reset();
    return ok;
}

bool gw_http_post_wav(const app_net_cfg_t *cfg, const char *path, const uint8_t *wav_buf, size_t wav_len, char *out_json, size_t out_len) {
    diag_set_stage("HTTP_VOICE");
    (void)esp_task_wdt_reset();
    if (!s_wifi_active && ble_bridge_is_ready()) {
        size_t comp_len = 0;
        uint8_t *comp = compress_wav_for_ble(wav_buf, wav_len, &comp_len);
        const uint8_t *send_ptr = comp ? comp : wav_buf;
        size_t send_len = comp ? comp_len : wav_len;
        size_t got = 0;
        bool ok = ble_bridge_http_request("POST", path, "audio/wav", send_ptr, send_len,
                                          (uint8_t *)out_json, out_len > 0 ? out_len - 1 : 0, &got, NULL, 25000);
        if (comp) free(comp);
        if (out_json && out_len > 0) out_json[got < out_len ? got : out_len - 1] = 0;
        return ok;
    }
    char url[256];
    snprintf(url, sizeof(url), "%s%s", cfg->gateway_url, path);
    // Keep socket timeout strictly below 30s TWDT (18s max wait per call) + feed WDT at every phase
    esp_http_client_config_t hcfg = {.url = url, .method = HTTP_METHOD_POST, .timeout_ms = 18000};
    esp_http_client_handle_t cli = esp_http_client_init(&hcfg);
    if (!cli) return false;
    esp_http_client_set_header(cli, "Content-Type", "audio/wav");
    if (cfg->device_token[0]) esp_http_client_set_header(cli, "X-Device-Token", cfg->device_token);

    bool ok = false;
    (void)esp_task_wdt_reset();
    if (esp_http_client_open(cli, (int)wav_len) == ESP_OK) {
        size_t sent = 0;
        while (sent < wav_len) {
            (void)esp_task_wdt_reset();
            size_t chunk = wav_len - sent;
            if (chunk > 4096) chunk = 4096;
            int w = esp_http_client_write(cli, (const char *)(wav_buf + sent), (int)chunk);
            if (w <= 0) break;
            sent += (size_t)w;
        }
        (void)esp_task_wdt_reset();
        esp_http_client_fetch_headers(cli);
        (void)esp_task_wdt_reset();
        if (esp_http_client_get_status_code(cli) == 200) {
            int total = 0;
            while (total < (int)out_len - 1) {
                (void)esp_task_wdt_reset();
                int r = esp_http_client_read(cli, out_json + total, (int)out_len - 1 - total);
                if (r <= 0) break;
                total += r;
            }
            out_json[total] = 0;
            ok = true;
        }
    }
    esp_http_client_close(cli);
    esp_http_client_cleanup(cli);
    (void)esp_task_wdt_reset();
    return ok;
}

bool gw_http_stream_play_pcm(const app_net_cfg_t *cfg, const char *path, uint8_t volume_pct) {
    if (volume_pct == 0) return true;
    diag_set_stage("AUDIO_PLAY");
    (void)esp_task_wdt_reset();
    if (!s_wifi_active && ble_bridge_is_ready()) {
        const size_t max_pcm = 320 * 1024; // Fits easily in 2MB PSRAM (~10s @ 16kHz 16-bit)
        uint8_t *pcm = malloc(max_pcm);
        if (!pcm) return false;
        size_t got = 0;
        bool ok = ble_bridge_http_request("GET", path, "", NULL, 0, pcm, max_pcm, &got, NULL, 25000);
        if (ok && got > 0 && bsp_audio_init(volume_pct)) {
            bsp_audio_pa_enable(true);
            vTaskDelay(pdMS_TO_TICKS(30));
            size_t off = 0;
            while (off < got) {
                (void)esp_task_wdt_reset();
                size_t chunk = got - off;
                if (chunk > 2048) chunk = 2048;
                bsp_audio_play_pcm_mono((const int16_t *)(pcm + off), chunk / 2);
                off += chunk;
            }
            vTaskDelay(pdMS_TO_TICKS(40));
            bsp_audio_pa_enable(false);
        }
        free(pcm);
        return ok;
    }
    char url[256];
    snprintf(url, sizeof(url), "%s%s", cfg->gateway_url, path);
    esp_http_client_config_t hcfg = {.url = url, .timeout_ms = 12000};
    esp_http_client_handle_t cli = esp_http_client_init(&hcfg);
    if (!cli) return false;
    if (cfg->device_token[0]) esp_http_client_set_header(cli, "X-Device-Token", cfg->device_token);

    bool ok = false;
    (void)esp_task_wdt_reset();
    if (esp_http_client_open(cli, 0) == ESP_OK) {
        (void)esp_task_wdt_reset();
        esp_http_client_fetch_headers(cli);
        if (esp_http_client_get_status_code(cli) == 200 && bsp_audio_init(volume_pct)) {
            bsp_audio_pa_enable(true);
            vTaskDelay(pdMS_TO_TICKS(30));
            uint8_t buf[2048];
            while (1) {
                (void)esp_task_wdt_reset();
                int r = esp_http_client_read(cli, (char *)buf, sizeof(buf));
                if (r <= 0) break;
                bsp_audio_play_pcm_mono((const int16_t *)buf, (size_t)(r / 2));
            }
            vTaskDelay(pdMS_TO_TICKS(40));
            bsp_audio_pa_enable(false);
            ok = true;
        }
    }
    esp_http_client_close(cli);
    esp_http_client_cleanup(cli);
    (void)esp_task_wdt_reset();
    return ok;
}

bool gw_http_download_file(const app_net_cfg_t *cfg, const char *path, const char *dst_filepath) {
    diag_set_stage("HTTP_DL");
    (void)esp_task_wdt_reset();
    if (!s_wifi_active && ble_bridge_is_ready()) {
        return ble_bridge_http_request("GET", path, "", NULL, 0, NULL, 0, NULL, dst_filepath, 45000);
    }
    char url[256];
    snprintf(url, sizeof(url), "%s%s", cfg->gateway_url, path);
    // CRITICAL: Keep single read timeout (12s) strictly below 30s TWDT (was 35s!)
    esp_http_client_config_t hcfg = {.url = url, .timeout_ms = 12000};
    esp_http_client_handle_t cli = esp_http_client_init(&hcfg);
    if (!cli) return false;
    if (cfg->device_token[0]) esp_http_client_set_header(cli, "X-Device-Token", cfg->device_token);

    bool ok = false;
    (void)esp_task_wdt_reset();
    if (esp_http_client_open(cli, 0) == ESP_OK) {
        (void)esp_task_wdt_reset();
        esp_http_client_fetch_headers(cli);
        if (esp_http_client_get_status_code(cli) == 200) {
            FILE *f = fopen(dst_filepath, "wb");
            if (f) {
                char buf[4096];
                int64_t dl_deadline = esp_timer_get_time() + 45000000LL;
                while (esp_timer_get_time() < dl_deadline) {
                    (void)esp_task_wdt_reset();
                    int r = esp_http_client_read(cli, buf, sizeof(buf));
                    if (r <= 0) break;
                    fwrite(buf, 1, (size_t)r, f);
                }
                fclose(f);
                ok = true;
            }
        }
    }
    esp_http_client_close(cli);
    esp_http_client_cleanup(cli);
    (void)esp_task_wdt_reset();
    return ok;
}

int gw_sync_all_assets(app_net_cfg_t *cfg, char *status_msg, size_t status_len, sync_progress_cb_t progress_cb) {
    if (!bsp_sdcard_is_mounted()) {
        snprintf(status_msg, status_len, "No TF Card mounted");
        return -1;
    }
    char ip[20] = "";
    if (!wifi_connect_sta(cfg, 8000, ip, sizeof(ip))) {
        snprintf(status_msg, status_len, "WiFi connect failed");
        return -1;
    }

    mkdir("/sdcard/books", 0755);
    mkdir("/sdcard/fonts", 0755);
    mkdir("/sdcard/photos", 0755);
    mkdir("/sdcard/vocab", 0755);

    char *manifest_buf = (char *)malloc(32768);
    if (!manifest_buf) { wifi_disconnect(); return -1; }
    int synced = 0;

    if (gw_http_get(cfg, "/api/v1/sync/manifest", manifest_buf, 32768)) {
        cJSON *root = cJSON_Parse(manifest_buf);
        if (root) {
            // Sync system font size & photo slideshow interval
            cJSON *sfpx = cJSON_GetObjectItem(root, "system_font_px");
            if (cJSON_IsNumber(sfpx)) {
                int px = (int)sfpx->valuedouble;
                if (px == 16 || px == 20 || px == 24) cfg->book_font_px = (uint8_t)px;
            }
            cJSON *pint = cJSON_GetObjectItem(root, "photo_interval_min");
            if (cJSON_IsNumber(pint)) {
                int pm = (int)pint->valuedouble;
                if (pm >= 0 && pm <= 180) cfg->photo_interval_min = (uint8_t)pm;
            }

            // 1. Sync Books (always refresh small meta.json so renamed titles update!)
            if (progress_cb) progress_cb("1/4 同步电子书...");
            cJSON *books = cJSON_GetObjectItem(root, "books");
            int nb = cJSON_IsArray(books) ? cJSON_GetArraySize(books) : 0;
            for (int i = 0; i < nb && i < 30; i++) {
                cJSON *b = cJSON_GetArrayItem(books, i);
                const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(b, "id"));
                if (!id) continue;
                char dir[128], dst[160], api[160];
                snprintf(dir, sizeof(dir), "/sdcard/books/%s", id);
                mkdir(dir, 0755);
                snprintf(dst, sizeof(dst), "%s/content.txt", dir);
                struct stat st;
                if (stat(dst, &st) != 0) {
                    snprintf(api, sizeof(api), "/api/v1/sync/book/%s/content.txt", id);
                    if (gw_http_download_file(cfg, api, dst)) synced++;
                }
                snprintf(dst, sizeof(dst), "%s/meta.json", dir);
                snprintf(api, sizeof(api), "/api/v1/sync/book/%s/meta.json", id);
                gw_http_download_file(cfg, api, dst);
            }
            // 2. Sync Fonts (all 16/20/24px .epf families)
            if (progress_cb) progress_cb("2/4 同步字体库...");
            cJSON *fonts = cJSON_GetObjectItem(root, "fonts");
            int nf = cJSON_IsArray(fonts) ? cJSON_GetArraySize(fonts) : 0;
            for (int i = 0; i < nf && i < 12; i++) {
                cJSON *f = cJSON_GetArrayItem(fonts, i);
                const char *fid = cJSON_GetStringValue(cJSON_GetObjectItem(f, "id"));
                cJSON *sizes = cJSON_GetObjectItem(f, "sizes");
                int ns = cJSON_IsArray(sizes) ? cJSON_GetArraySize(sizes) : 0;
                for (int j = 0; j < ns; j++) {
                    cJSON *sz = cJSON_GetArrayItem(sizes, j);
                    const char *fn = cJSON_GetStringValue(cJSON_GetObjectItem(sz, "file"));
                    if (!fid || !fn) continue;
                    char dst[160], api[160];
                    snprintf(dst, sizeof(dst), "/sdcard/fonts/%s", fn);
                    struct stat st;
                    if (stat(dst, &st) != 0) {
                        snprintf(api, sizeof(api), "/api/v1/sync/font/%s/%s", fid, fn);
                        if (gw_http_download_file(cfg, api, dst)) synced++;
                    }
                }
            }
            // Sync preferred active font from Web Admin if set
            // Apply the Web-Admin default font ONLY when the device has no usable local pick yet;
            // otherwise every "Sync Pi" would silently revert the typeface chosen on the device.
            const char *af = cJSON_GetStringValue(cJSON_GetObjectItem(root, "active_font"));
            struct stat font_cur_st;
            bool have_local_font = cfg->font_path[0] && stat(cfg->font_path, &font_cur_st) == 0;
            if (!have_local_font && af && af[0] && strcmp(af, "default") != 0) {
                char cand[128];
                snprintf(cand, sizeof(cand), "/sdcard/fonts/%s_%u.epf", af, (unsigned)cfg->book_font_px);
                struct stat st;
                if (stat(cand, &st) == 0) {
                    strncpy(cfg->font_path, cand, sizeof(cfg->font_path) - 1);
                    cfg->font_path[sizeof(cfg->font_path) - 1] = 0;
                }
            }
            // 3. Sync Photos (.epimg + multi-standby rotation list + custom order.txt)
            if (progress_cb) progress_cb("3/4 同步电子相框...");
            cJSON *photos = cJSON_GetObjectItem(root, "photos");
            int np = cJSON_IsArray(photos) ? cJSON_GetArraySize(photos) : 0;
            FILE *ord_f = fopen("/sdcard/photos/order.txt", "w");
            for (int i = 0; i < np && i < 30; i++) {
                cJSON *p = cJSON_GetArrayItem(photos, i);
                const char *fn = cJSON_GetStringValue(cJSON_GetObjectItem(p, "file"));
                if (!fn) continue;
                if (ord_f) fprintf(ord_f, "%s\n", fn);
                char dst[160], api[160];
                snprintf(dst, sizeof(dst), "/sdcard/photos/%s", fn);
                struct stat st;
                if (stat(dst, &st) != 0) {
                    snprintf(api, sizeof(api), "/api/v1/sync/photo/%s", fn);
                    if (gw_http_download_file(cfg, api, dst)) synced++;
                }
            }
            if (ord_f) fclose(ord_f);

            cJSON *sblist = cJSON_GetObjectItem(root, "standby_photos");
            FILE *sb_f = fopen("/sdcard/photos/standby_list.txt", "w");
            if (cJSON_IsArray(sblist)) {
                int nsb = cJSON_GetArraySize(sblist);
                for (int i = 0; i < nsb && i < 20; i++) {
                    const char *fn = cJSON_GetStringValue(cJSON_GetArrayItem(sblist, i));
                    if (!fn || !fn[0]) continue;
                    if (sb_f) fprintf(sb_f, "%s\n", fn);
                    char dst[160], api[160];
                    snprintf(dst, sizeof(dst), "/sdcard/photos/%s", fn);
                    struct stat st;
                    if (stat(dst, &st) != 0) {
                        snprintf(api, sizeof(api), "/api/v1/sync/photo/%s", fn);
                        if (gw_http_download_file(cfg, api, dst)) synced++;
                    }
                }
            }
            if (sb_f) fclose(sb_f);

            const char *standby = cJSON_GetStringValue(cJSON_GetObjectItem(root, "standby_photo"));
            if (standby && standby[0]) {
                char api[160];
                snprintf(api, sizeof(api), "/api/v1/sync/photo/%s", standby);
                if (gw_http_download_file(cfg, api, "/sdcard/photos/standby.epimg")) synced++;
            }
            if (gw_http_download_file(cfg, "/api/v1/daily/calendar.epimg", "/sdcard/photos/daily_calendar.epimg")) {
                synced++;
            }
            // 4. Sync Custom Mode Order & Enabled Flags
            cJSON *modes = cJSON_GetObjectItem(root, "modes");
            if (cJSON_IsArray(modes)) {
                static const char *MODE_NAMES[7] = {"clock", "dashboard", "voice", "book", "vocab", "photo", "settings"};
                uint8_t cnt = 0;
                bool seen[7] = {false};
                int nm = cJSON_GetArraySize(modes);
                for (int i = 0; i < nm && cnt < 7; i++) {
                    const char *mid = cJSON_GetStringValue(cJSON_GetArrayItem(modes, i));
                    if (!mid) continue;
                    for (uint8_t k = 0; k < 7; k++) {
                        if (strcmp(mid, MODE_NAMES[k]) == 0 && !seen[k]) {
                            seen[k] = true;
                            cfg->mode_order[cnt++] = k;
                            break;
                        }
                    }
                }
                if (cnt > 0) {
                    if (!seen[6] && cnt < 7) cfg->mode_order[cnt++] = 6;
                    cfg->mode_count = cnt;
                }
            }
            net_cfg_save(cfg);
            cJSON_Delete(root);
        }
    }

    // 5. Always refresh vocab deck JSON (honors on-device vocab_deck selection!)
    if (progress_cb) progress_cb("4/4 同步单词本...");
    static const char *DECK_IDS[8] = {"oxford", "ielts", "toefl", "cet4", "cet6", "kaoyan", "gre", "daily"};
    char vapi[64];
    snprintf(vapi, sizeof(vapi), "/api/v1/vocab/deck?deck=%s", DECK_IDS[cfg->vocab_deck % 8]);
    if (gw_http_download_file(cfg, vapi, "/sdcard/vocab/deck.json")) {
        synced++;
    }

    free(manifest_buf);
    wifi_disconnect();
    snprintf(status_msg, status_len, "Synced %d items OK", synced);
    return synced;
}
