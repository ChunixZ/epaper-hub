#include "config_request.h"
#include "nvs.h"
#include "sdkconfig.h"
#include <stdio.h>
#include <string.h>

// This NVS record contains only byte fields. Use a new key and a migration
// when the layout changes. Older installations are read from their original keys.
#define ACTIVE_KEY "active_v1"
static const char *const records[] = {"settings_a_v1", "settings_b_v1"};
_Static_assert(sizeof(app_net_cfg_t) == 852, "Migrate the settings record before changing layout");

static void sync_primary_wifi_fields(app_net_cfg_t *cfg) {
    if (cfg->wifi_count > MAX_WIFI_PROFILES) cfg->wifi_count = MAX_WIFI_PROFILES;
    if (cfg->wifi_count > 0) {
        strncpy(cfg->ssid, cfg->wifi_list[0].ssid, sizeof(cfg->ssid) - 1);
        cfg->ssid[sizeof(cfg->ssid) - 1] = 0;
        strncpy(cfg->password, cfg->wifi_list[0].password, sizeof(cfg->password) - 1);
        cfg->password[sizeof(cfg->password) - 1] = 0;
    } else {
        memset(cfg->ssid, 0, sizeof(cfg->ssid));
        memset(cfg->password, 0, sizeof(cfg->password));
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
    return true;
}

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
        app_net_cfg_t saved;
        size_t saved_len = sizeof(saved);
        uint8_t active;
        if (nvs_get_u8(h, ACTIVE_KEY, &active) == ESP_OK && active < 2 &&
            nvs_get_blob(h, records[active], &saved, &saved_len) == ESP_OK && saved_len == sizeof(saved) &&
            saved.wifi_count <= MAX_WIFI_PROFILES && saved.mode_count > 0 && saved.mode_count <= 7) {
            *cfg = saved;
            sync_primary_wifi_fields(cfg);
            nvs_close(h);
            goto normalize;
        }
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
normalize:
    if (cfg->refresh_min == 0) cfg->refresh_min = 1;
    if (cfg->sleep_sec != 15 && cfg->sleep_sec != 30 && cfg->sleep_sec != 60 && cfg->sleep_sec != 180) cfg->sleep_sec = 30;
    if (cfg->lock_cover_min != 0 && cfg->lock_cover_min != 255 && cfg->lock_cover_min != 1 && cfg->lock_cover_min != 5 &&
        cfg->lock_cover_min != 15 && cfg->lock_cover_min != 30 && cfg->lock_cover_min != 60) cfg->lock_cover_min = 15;
    if (cfg->book_font_px != 16 && cfg->book_font_px != 20 && cfg->book_font_px != 24) cfg->book_font_px = 20;
    if (cfg->net_mode > 2) cfg->net_mode = 0;
    cfg->rotation %= 4;
}

bool net_cfg_save(const app_net_cfg_t *cfg) {
    nvs_handle_t h;
    if (nvs_open("epaper_cfg", NVS_READWRITE, &h) != ESP_OK) return false;
    // Only select the new record after writing, committing and reading it back.
    // If staging fails, even a reboot still reads the previous profile set.
    uint8_t active = 1;
    esp_err_t rc = nvs_get_u8(h, ACTIVE_KEY, &active);
    if ((rc != ESP_OK && rc != ESP_ERR_NVS_NOT_FOUND) || active > 1) {
        nvs_close(h);
        return false;
    }
    app_net_cfg_t check;
    size_t n = sizeof(check);
    if (rc == ESP_OK && nvs_get_blob(h, records[active], &check, &n) == ESP_OK &&
        n == sizeof(check) && !memcmp(cfg, &check, n)) {
        nvs_close(h);
        return true;
    }
    uint8_t next = active ^ 1;
    n = sizeof(check);
    bool ok = nvs_set_blob(h, records[next], cfg, sizeof(*cfg)) == ESP_OK &&
              nvs_commit(h) == ESP_OK &&
              nvs_get_blob(h, records[next], &check, &n) == ESP_OK &&
              n == sizeof(check) && memcmp(cfg, &check, n) == 0 &&
              nvs_set_u8(h, ACTIVE_KEY, next) == ESP_OK &&
              nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

config_result_t config_apply(app_net_cfg_t *current, const ble_pushed_cfg_t *request) {
    app_net_cfg_t next = *current;
    if (!strcmp(request->action, "delete")) {
        if (!net_cfg_wifi_remove(&next, request->ssid)) return CONFIG_INVALID;
    } else if (!strcmp(request->action, "prioritize")) {
        if (!net_cfg_wifi_prioritize(&next, request->ssid)) return CONFIG_INVALID;
    } else if (!request->action[0] || !strcmp(request->action, "upsert")) {
        if (request->has_ssid && !net_cfg_wifi_upsert(&next, request->ssid, request->password,
                                                      request->has_pass, true)) return CONFIG_INVALID;
        if (request->has_gw) strcpy(next.gateway_url, request->gateway_url);
        if (request->has_tok) strcpy(next.device_token, request->device_token);
        if (request->net_mode >= 0) next.net_mode = (uint8_t)request->net_mode;
    } else return CONFIG_INVALID;
    if (!net_cfg_save(&next)) return CONFIG_WRITE_FAILED;
    *current = next;
    return CONFIG_SAVED;
}
