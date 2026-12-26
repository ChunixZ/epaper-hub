#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MAX_WIFI_PROFILES 5

typedef struct {
    char ssid[33];
    char password[65];
} wifi_profile_t;

typedef struct {
    char ssid[33];         // Primary SSID (synced with wifi_list[0])
    char password[65];     // Primary password (synced with wifi_list[0])
    wifi_profile_t wifi_list[MAX_WIFI_PROFILES];
    uint8_t wifi_count;
    char gateway_url[96];
    char device_token[48];
    char font_path[96];
    uint8_t refresh_min;   // 1, 5, 15
    uint8_t volume_pct;    // 0, 40, 70, 100
    uint8_t night_saver;   // 1=enabled (00:00-07:00 -> 15m)
    uint8_t lang;          // 0=中文 (default), 1=EN
    uint8_t topbar_on;     // 1=persistent 18px time/date/weather topbar (default), 0=hidden
    uint8_t dark_mode;     // 0=Light (default), 1=Dark (inverted B&W)
    uint8_t rotation;      // 0=0°, 1=90°, 2=180°, 3=270°
    uint8_t sleep_sec;     // 15, 30, 60, 180 (interactive auto-sleep timeout)
    uint8_t lock_cover_min;// 0=off, 5, 15, 30, 60 (idle minutes before switching to standby lock cover)
    uint8_t led_en;        // 1=onboard LED enabled (default), 0=off
    uint8_t book_font_px;      // 16, 20, 24 (system font size, default 20)
    uint8_t mode_order[7];     // Custom PWR cycle order of mode IDs (0..6)
    uint8_t mode_count;        // Active count in mode_order (1..7, default 7)
    uint8_t photo_interval_min;// 0=manual, 5/15/30/60 auto-slideshow interval in Mode 6
    uint8_t standby_idx;       // Next standby cover index (rotates on each power-off)
    uint8_t vocab_deck;        // 0=oxford,1=ielts,2=toefl,3=cet4,4=cet6,5=kaoyan,6=gre,7=daily
    uint8_t net_mode;          // 0=Auto (Wi-Fi -> BLE fallback), 1=Wi-Fi only, 2=BLE only
} app_net_cfg_t;

void net_cfg_load(app_net_cfg_t *cfg);
bool net_cfg_save(const app_net_cfg_t *cfg);
bool net_cfg_wifi_upsert(app_net_cfg_t *cfg, const char *ssid, const char *password, bool update_pass, bool make_primary);
bool net_cfg_wifi_remove(app_net_cfg_t *cfg, const char *ssid);
bool net_cfg_wifi_prioritize(app_net_cfg_t *cfg, const char *ssid);
const char *wifi_active_ssid(void);

bool wifi_connect_sta(const app_net_cfg_t *cfg, int timeout_ms, char *ip_out, size_t ip_out_len);
void wifi_disconnect(void);
bool wifi_last_link_ok(void);
int8_t wifi_last_rssi(void);
bool ble_is_connected(void);
void wifi_retry_now(void);
void wifi_network_changed(void);
bool wifi_connect_for_sync(const app_net_cfg_t *cfg, bool manual, char *health, size_t capacity);

// Start SoftAP Captive Portal ("ePaper-Setup") for mobile Wi-Fi/Gateway configuration
void wifi_start_portal_blocking(app_net_cfg_t *cfg, int duration_sec);

// Gateway HTTP helpers
typedef enum {
    GW_QUERY_OK,
    GW_QUERY_NO_LINK,
    GW_QUERY_FAILED,
} gw_query_result_t;

gw_query_result_t gw_query(const app_net_cfg_t *cfg, const char *path, char *out_buf, size_t out_len,
                          bool allow_ble_fallback, bool (*cancelled)(void));
bool gw_http_get(const app_net_cfg_t *cfg, const char *path, char *out_buf, size_t out_len);
bool gw_http_post_json(const app_net_cfg_t *cfg, const char *path, const char *json_body);
bool gw_http_post_wav(const app_net_cfg_t *cfg, const char *path, const uint8_t *wav_buf, size_t wav_len, char *out_json, size_t out_len);
bool gw_http_stream_play_pcm(const app_net_cfg_t *cfg, const char *path, uint8_t volume_pct);
bool gw_http_download_file(const app_net_cfg_t *cfg, const char *path, const char *dst_filepath);

// Incremental sync of Books, Fonts (.epf), Photos (.epimg), and Vocab deck from Pi Gateway to TF card
// Returns total files synced, or -1 if Wi-Fi/TF unavailable.
typedef void (*sync_progress_cb_t)(const char *stage);
int gw_sync_all_assets(app_net_cfg_t *cfg, char *status_msg, size_t status_len, sync_progress_cb_t progress_cb);
