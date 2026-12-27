#include <errno.h>
#include "board_pins.h"
#include "asset_store.h"
#include "display_state.h"
#include "fw_utils.h"
#include "ble_bridge.h"
#include "status_reporting.h"
#include "bsp_audio.h"
#include "bsp_buttons.h"
#include "bsp_epd.h"
#include "bsp_power.h"
#include "bsp_sdcard.h"
#include "bsp_sensors.h"
#include "cJSON.h"
#include "diag_log.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "ota_updater.h"
#include "ui_gfx.h"
#include "wifi_portal.h"
#include <dirent.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

static const char *TAG __attribute__((unused)) = "epaper_hub";

#define L(zh, en) (s_net_cfg.lang == 0 ? (zh) : (en))
#define PARTIAL_REFRESH_LIMIT 11
#define CLOCK_PARTIAL_REFRESH_LIMIT 5

typedef enum {
    MODE_CLOCK = 0,
    MODE_DASHBOARD = 1, // 2A / 2B / 2C
    MODE_VOICE = 2,
    MODE_BOOK = 3,
    MODE_VOCAB = 4,
    MODE_PHOTO = 5,
    MODE_SETTINGS = 6,
    MODE_COUNT = 7,
} app_mode_t;

// Persisted across Deep Sleep cycles in ESP32-S3 RTC Slow RAM
RTC_DATA_ATTR static int s_mode = MODE_CLOCK;
RTC_DATA_ATTR static int s_dash_sub = 0;       // 0=2A, 1=2B, 2=2C
RTC_DATA_ATTR static int s_host_idx = 0;
RTC_DATA_ATTR static int s_book_idx = 0;
RTC_DATA_ATTR static bool s_book_restored = false;
RTC_DATA_ATTR static bool s_bookshelf_open = true;
RTC_DATA_ATTR static int s_shelf_cursor = -1;
RTC_DATA_ATTR static int s_vocab_idx = 0;
RTC_DATA_ATTR static bool s_vocab_masked = true;
RTC_DATA_ATTR static int s_photo_idx = 0;
RTC_DATA_ATTR static uint8_t s_rtc_standby_idx = 0;
RTC_DATA_ATTR static bool s_photo_overlay = true;
RTC_DATA_ATTR static int s_set_idx = 0;
RTC_DATA_ATTR static int s_group = -1;
RTC_DATA_ATTR static uint8_t s_focus[5];
RTC_DATA_ATTR static int s_refresh_count = 0; // Includes the full refresh. Zero forces a full refresh.
RTC_DATA_ATTR static sync_schedule_t s_clock_sync;
RTC_DATA_ATTR static sync_success_t s_last_sync;
RTC_DATA_ATTR static bool s_weather_valid = false;
RTC_DATA_ATTR static int s_weather_code = 0;
RTC_DATA_ATTR static char s_weather_city[24] = "上海";
RTC_DATA_ATTR static char s_weather_desc[24] = "晴";
RTC_DATA_ATTR static float s_weather_temp = 0.0f;
RTC_DATA_ATTR static float s_weather_min = 0.0f;
RTC_DATA_ATTR static float s_weather_max = 0.0f;
RTC_DATA_ATTR static float s_last_temp_c = 22.0f;
RTC_DATA_ATTR static float s_last_hum_pct = 45.0f;
RTC_DATA_ATTR static bool s_env_valid = false;
RTC_DATA_ATTR static uint8_t s_last_notable_rst = 0;
RTC_DATA_ATTR static uint16_t s_wdt_reset_cnt = 0;
RTC_DATA_ATTR static uint32_t s_idle_accum_s = 0;
RTC_DATA_ATTR static uint32_t s_planned_sleep_s = 0;
RTC_DATA_ATTR static bool s_report_only_wake = false;
RTC_DATA_ATTR static uint32_t s_normal_sleep_remaining_s = 0;
RTC_DATA_ATTR static bool s_is_locked = false;
RTC_DATA_ATTR static char s_ota_latest_ver[24] = "";
RTC_DATA_ATTR static char s_alert_banner[64] = "";
RTC_DATA_ATTR static char s_daily_cal_date[16] = "";
RTC_DATA_ATTR static bool s_daily_cal_enabled = true;

static int s_mijia_sel = 0;
static int s_mijia_cnt = 0;
static char s_mijia_dids[3][40];
static bool s_mijia_on[3];

static uint8_t s_fb[EPD_BUF_SIZE];
static uint8_t s_fb_out[EPD_BUF_SIZE];
static app_net_cfg_t s_net_cfg;
static char s_http_buf[16384];
static char s_dir_list[36][64];
static char s_book_chunk[1024];

static char s_voice_receipt[96] = "";
static char s_voice_reply[1024] = "";
static size_t s_voice_page_off = 0, s_voice_next = 0;

static int s_shelf_scroll_cp = 0;
static int s_shelf_max_scroll = 0;
static page_history_t s_book_history;
static size_t s_last_book_consumed = 0;

static bool s_sd_mount_tried = false;
static bool s_font_loaded = false;

typedef struct {
    char id[64];
    char title[64];
    uint8_t pct;
} shelf_item_t;
static shelf_item_t s_shelf_items[32];
static int s_shelf_count = -1;

#define DASH_CACHE_TTL_MS 60000LL
#define DASH_RETRY_MS 15000LL
typedef struct {
    char *json;
    int64_t refresh_at_ms;
    gw_query_result_t result;
} dashboard_cache_t;

static dashboard_cache_t s_dash_cache[2];
static struct {
    app_net_cfg_t cfg;
    char *body;
    unsigned cache_idx;
    bool allow_ble;
    gw_query_result_t result;
    atomic_bool running;
    atomic_bool cancelled;
} s_dash_job;

static int64_t app_now_ms(void) { return esp_timer_get_time() / 1000LL; }

static void ensure_sd_mounted(void) {
    if (!s_sd_mount_tried) {
        s_sd_mount_tried = true;
        diag_set_stage("SD_MOUNT");
        bsp_sdcard_mount();
    }
}

static void shelf_invalidate_cache(void) { s_shelf_count = -1; }

static void dash_cancel_fetch(void) {
    if (s_dash_job.body) atomic_store(&s_dash_job.cancelled, true);
}

static void dash_invalidate_cache(bool lan, bool mijia) {
    if (lan) s_dash_cache[0].refresh_at_ms = 0;
    if (mijia) s_dash_cache[1].refresh_at_ms = 0;
    if ((lan && s_dash_job.cache_idx == 0) || (mijia && s_dash_job.cache_idx == 1)) {
        dash_cancel_fetch();
    }
}

static const char *WEEKDAY_ZH[7] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};
static const char *WEEKDAY_EN[7] = {"Sun",  "Mon",  "Tue",  "Wed",  "Thu",  "Fri",  "Sat"};

// ============================================================================
// Helpers: Non-destructive EPD flush (rotation + dark mode), TF listing, Topbar
// ============================================================================

static bool flush_screen(bool force_full, bool allow_invert) {
    bool inv = allow_invert && (s_net_cfg.dark_mode != 0);
    gfx_finalize_fb(s_fb, s_fb_out, s_net_cfg.rotation, inv);
    bool full = force_full || s_refresh_count == 0 || !bsp_epd_has_rtc_prev_frame();
    if (!full) {
        if (bsp_epd_frame_matches(s_fb_out)) {
            diag_set_stage("IDLE");
            return true;
        }
        int limit = s_mode == MODE_CLOCK ? CLOCK_PARTIAL_REFRESH_LIMIT : PARTIAL_REFRESH_LIMIT;
        // Defer cleanup while scrolling long titles on the bookshelf, with an upper cap to avoid ghosting.
        bool browsing_shelf = s_mode == MODE_BOOK && s_bookshelf_open;
        full = browsing_shelf ? (s_refresh_count > 20) : (s_refresh_count > limit);
    }
    diag_set_stage(full ? "EPD_FULL" : "EPD_PART");
    bool ok = full ? bsp_epd_flush_full(s_fb_out) : bsp_epd_flush_partial(s_fb_out);
    if (!ok) s_refresh_count = 0;
    else if (full) s_refresh_count = 1;
    else if (s_refresh_count <= 24) s_refresh_count++;
    diag_set_stage("IDLE");
    return ok;
}

static int list_dir_entries(const char *dir_path, const char *ext_filter, char names[][64], int max_n, bool dirs_only) {
    DIR *d = opendir(dir_path);
    if (!d) return 0;
    int cnt = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && cnt < max_n) {
        if (ent->d_name[0] == '.') continue;
        if (dirs_only) {
            if (ent->d_type == DT_DIR) {
                strncpy(names[cnt], ent->d_name, 63);
                names[cnt][63] = 0;
                cnt++;
            }
        } else {
            if (ext_filter) {
                size_t nl = strlen(ent->d_name), el = strlen(ext_filter);
                if (nl < el || strcmp(ent->d_name + nl - el, ext_filter) != 0) continue;
            }
            if (strcmp(ent->d_name, "standby.epimg") == 0) continue;
            strncpy(names[cnt], ent->d_name, 63);
            names[cnt][63] = 0;
            cnt++;
        }
    }
    closedir(d);
    return cnt;
}

static void sort_name_list(char names[][64], int n) {
    for (int i = 0; i < n - 1; i++) {
        for (int j = i + 1; j < n; j++) {
            if (strcmp(names[i], names[j]) > 0) {
                char tmp[64];
                memcpy(tmp, names[i], 64);
                memcpy(names[i], names[j], 64);
                memcpy(names[j], tmp, 64);
            }
        }
    }
}

static void read_env_safe(float *temp_c, float *hum_pct) {
    float t = 0.0f, h = 0.0f;
    if (bsp_shtc3_read(&t, &h)) {
        s_last_temp_c = t;
        s_last_hum_pct = h;
        s_env_valid = true;
    }
    *temp_c = s_last_temp_c;
    *hum_pct = s_last_hum_pct;
}

static void extract_font_prefix(const char *path, char *out, size_t out_len) {
    if (!path || !path[0]) { out[0] = 0; return; }
    const char *base = strrchr(path, '/');
    base = base ? (base + 1) : path;
    strncpy(out, base, out_len - 1);
    out[out_len - 1] = 0;
    char *us = strrchr(out, '_');
    if (us) *us = 0;
    else {
        char *dot = strrchr(out, '.');
        if (dot) *dot = 0;
    }
}

static void format_font_label(const char *path, char *out, size_t out_len) {
    char pfx[48];
    extract_font_prefix(path, pfx, sizeof(pfx));
    if (!pfx[0]) { snprintf(out, out_len, "%s", L("默认", "Def")); return; }
    if (strstr(pfx, "wqy"))       { snprintf(out, out_len, "%s", L("微米黑", "WQY")); return; }
    if (strstr(pfx, "wenkai"))    { snprintf(out, out_len, "%s", L("文楷", "WenKai")); return; }
    if (strstr(pfx, "serif"))     { snprintf(out, out_len, "%s", L("宋体", "Serif")); return; }
    if (strstr(pfx, "noto-sans")) { snprintf(out, out_len, "%s", L("思源黑", "Sans")); return; }
    if (strstr(pfx, "neoxihei"))  { snprintf(out, out_len, "%s", L("新晰黑", "XiHei")); return; }
    if (strstr(pfx, "xiaowei"))   { snprintf(out, out_len, "%s", L("小薇", "XiaoWei")); return; }
    if (strstr(pfx, "huangyou"))  { snprintf(out, out_len, "%s", L("圆体", "Round")); return; }
    if (strstr(pfx, "zpix"))      { snprintf(out, out_len, "%s", L("像素", "Pixel")); return; }
    snprintf(out, out_len, "%.6s", pfx);
}

static void load_active_font(void) {
    gfx_set_pref_font_px(s_net_cfg.book_font_px);
    ensure_sd_mounted();
    s_font_loaded = true;
    if (!bsp_sdcard_is_mounted()) return;
    char pfx[48];
    extract_font_prefix(s_net_cfg.font_path, pfx, sizeof(pfx));
    if (pfx[0]) {
        char cand[128];
        snprintf(cand, sizeof(cand), "/sdcard/fonts/%s_%u.epf", pfx, (unsigned)s_net_cfg.book_font_px);
        struct stat st;
        if (stat(cand, &st) == 0 && gfx_load_epf_font(cand)) {
            strncpy(s_net_cfg.font_path, cand, sizeof(s_net_cfg.font_path) - 1);
            s_net_cfg.font_path[sizeof(s_net_cfg.font_path) - 1] = 0;
            return;
        }
    }
    char suffix[16];
    snprintf(suffix, sizeof(suffix), "_%u.epf", (unsigned)s_net_cfg.book_font_px);
    int nf = list_dir_entries("/sdcard/fonts", ".epf", s_dir_list, 36, false);
    sort_name_list(s_dir_list, nf);
    for (int i = 0; i < nf; i++) {
        if (strstr(s_dir_list[i], suffix)) {
            snprintf(s_net_cfg.font_path, sizeof(s_net_cfg.font_path), "/sdcard/fonts/%s", s_dir_list[i]);
            gfx_load_epf_font(s_net_cfg.font_path);
            return;
        }
    }
    if (s_net_cfg.font_path[0] && gfx_load_epf_font(s_net_cfg.font_path)) return;
    if (nf > 0) {
        snprintf(s_net_cfg.font_path, sizeof(s_net_cfg.font_path), "/sdcard/fonts/%s", s_dir_list[0]);
        gfx_load_epf_font(s_net_cfg.font_path);
    }
}

static void ensure_epf_font_loaded(void) {
    if (!s_font_loaded) {
        diag_set_stage("FONT_LOAD");
        load_active_font();
    }
}

static void cycle_font_family(void) {
    ensure_sd_mounted();
    if (!bsp_sdcard_is_mounted()) { diag_logf("FONT no SD"); return; }
    int nf = list_dir_entries("/sdcard/fonts", ".epf", s_dir_list, 36, false);
    if (nf == 0) { diag_logf("FONT dir empty"); return; }
    sort_name_list(s_dir_list, nf);

    // Only cycle through families that actually ship a file for the CURRENT size (16/20/24px),
    // otherwise the loader silently snaps back to the first family and the switch looks stuck.
    char suffix[16];
    snprintf(suffix, sizeof(suffix), "_%u.epf", (unsigned)s_net_cfg.book_font_px);
    size_t sl = strlen(suffix);
    char fams[16][48];
    int nfam = 0;
    for (int i = 0; i < nf && nfam < 16; i++) {
        size_t nl = strlen(s_dir_list[i]);
        if (nl <= sl || strcmp(s_dir_list[i] + nl - sl, suffix) != 0) continue;
        char pfx[48];
        extract_font_prefix(s_dir_list[i], pfx, sizeof(pfx));
        if (!pfx[0]) continue;
        bool seen = false;
        for (int k = 0; k < nfam; k++) {
            if (strcmp(fams[k], pfx) == 0) { seen = true; break; }
        }
        if (!seen) {
            strncpy(fams[nfam], pfx, 47);
            fams[nfam][47] = 0;
            nfam++;
        }
    }
    if (nfam == 0) { diag_logf("FONT none @%upx", (unsigned)s_net_cfg.book_font_px); return; }

    char cur_pfx[48];
    extract_font_prefix(s_net_cfg.font_path, cur_pfx, sizeof(cur_pfx));
    int cur = -1;
    for (int k = 0; k < nfam; k++) {
        if (strcmp(fams[k], cur_pfx) == 0) { cur = k; break; }
    }
    for (int step = 1; step <= nfam; step++) {
        int cand_i = (cur + step) % nfam;
        char cand[96];
        snprintf(cand, sizeof(cand), "/sdcard/fonts/%s_%u.epf", fams[cand_i], (unsigned)s_net_cfg.book_font_px);
        if (gfx_load_epf_font(cand)) {
            strncpy(s_net_cfg.font_path, cand, sizeof(s_net_cfg.font_path) - 1);
            s_net_cfg.font_path[sizeof(s_net_cfg.font_path) - 1] = 0;
            ESP_LOGI(TAG, "Font family -> %s (%d/%d)", cand, cand_i + 1, nfam);
            diag_logf("FONT %d/%d ok", cand_i + 1, nfam);
            return;
        }
        diag_logf("FONT bad %.20s", fams[cand_i]);
    }
    load_active_font(); // every candidate failed: restore a usable font
}

static void show_font_preview(void) {
    ensure_epf_font_loaded();
    // The EPF family only restyles CJK text in reading / bookshelf / voice replies, while system
    // UI uses the built-in font, so show an instant full-screen sample so the change is obvious.
    char lab[20];
    format_font_label(s_net_cfg.font_path, lab, sizeof(lab));
    gfx_clear(s_fb, true);
    gfx_topbar_v2(s_fb, "7", L("字体预览", "FONT"), lab);
    gfx_text_utf8_box(s_fb, 8, 32, 184, 140,
                      "红楼梦 三国演义\n水浒传 西游记\n汪淼觉得眼前的一切都显得那么不真实，闪烁的倒计时仍在视网膜上跳动。",
                      true);
    gfx_hline(s_fb, 0, 176, EPD_WIDTH, true);
    gfx_text_ui_center(s_fb, 182, L("任意键返回", "ANY KEY"), 12, true);
    flush_screen(false, true);
    bsp_buttons_poll(2500);
}

static void fmt_bat(char *out, size_t n, uint8_t pct) __attribute__((unused));
static void fmt_bat(char *out, size_t n, uint8_t pct) {
    snprintf(out, n, "%u%%", (unsigned)pct);
}

static void fmt_mode_tag(int mode_id, char *out, size_t n) {
    uint8_t cnt = (s_net_cfg.mode_count > 0 && s_net_cfg.mode_count <= MODE_COUNT) ? s_net_cfg.mode_count : MODE_COUNT;
    for (uint8_t i = 0; i < cnt; i++) {
        if ((int)s_net_cfg.mode_order[i] == mode_id) {
            snprintf(out, n, "%u/%u", (unsigned)(i + 1), (unsigned)cnt);
            return;
        }
    }
    snprintf(out, n, "%d/%u", mode_id + 1, (unsigned)cnt);
}

static const char *utf8_skip_chars(const char *s, int n) {
    while (*s && n > 0) {
        unsigned char c = (unsigned char)*s;
        int step = (c < 0x80) ? 1 : ((c & 0xE0) == 0xC0 ? 2 : ((c & 0xF0) == 0xE0 ? 3 : 4));
        while (step-- > 0 && *s) s++;
        n--;
    }
    return s;
}

static int utf8_visual_cols(const char *s) {
    int cols = 0;
    while (*s) {
        unsigned char c = (unsigned char)*s;
        if (c < 0x80) { cols += 1; s += 1; }
        else {
            cols += 2;
            int step = ((c & 0xE0) == 0xC0 ? 2 : ((c & 0xF0) == 0xE0 ? 3 : 4));
            while (step-- > 0 && *s) s++;
        }
    }
    return cols;
}

static int utf8_char_len(const char *s) {
    int cnt = 0;
    while (*s) {
        unsigned char c = (unsigned char)*s;
        int step = (c < 0x80) ? 1 : ((c & 0xE0) == 0xC0 ? 2 : ((c & 0xF0) == 0xE0 ? 3 : 4));
        while (step-- > 0 && *s) s++;
        cnt++;
    }
    return cnt;
}

static int sys_ui_px(void) {
    return (s_net_cfg.book_font_px <= 16) ? 12 : 16;
}

static void on_sync_progress(const char *stage) {
    gfx_clear(s_fb, true);
    char mtag[12]; fmt_mode_tag(MODE_SETTINGS, mtag, sizeof(mtag));
    gfx_topbar_v2(s_fb, mtag, L("同步资源", "SYNC"), "Pi");
    gfx_text_ui_center(s_fb, 84, stage ? stage : L("同步中...", "SYNCING..."), 16, true);
    flush_screen(false, true);
}

// Both OTA transports invoke progress synchronously on the UI task.
static int s_remote_ota_id = -1;

static void report_ota(const char *phase, int pct, const char *error) {
    if (s_remote_ota_id >= 0) ble_bridge_report_ota((uint16_t)s_remote_ota_id, phase, pct, error);
}

static void on_ota_progress(int pct, const char *stage) {
    report_ota("progress", pct, NULL);
    gfx_clear(s_fb, true);
    gfx_topbar_v2(s_fb, "OTA", L("固件更新", "OTA UPDATE"), stage ? stage : "");
    bool flashing = stage && strncmp(stage, "FLASH ", 6) == 0;
    gfx_text_ui_center(s_fb, 46, flashing ? L("正在写入固件", "INSTALLING")
                                          : L("正在下载固件", "DOWNLOADING"), 16, true);
    gfx_progress(s_fb, 16, 86, 168, 22, pct);
    char pstr[16];
    snprintf(pstr, sizeof(pstr), "%d%%", pct);
    gfx_text_ui_center(s_fb, 122, pstr, 16, true);
    gfx_text_ui_center(s_fb, 154, L("请勿断电", "DO NOT POWER OFF"), 16, true);
    flush_screen(false, true);
}

static bool load_pinned_note(char *out, size_t cap) {
    ensure_sd_mounted();
    if (!out || cap < 2 || !bsp_sdcard_is_mounted()) return false;
    FILE *f = fopen("/sdcard/note.txt", "r");
    if (!f) return false;
    size_t n = fread(out, 1, cap - 1, f);
    fclose(f);
    out[n] = 0;
    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r' || out[n - 1] == ' ')) out[--n] = 0;
    return n > 0;
}

static bool save_pinned_note(const char *text) {
    ensure_sd_mounted();
    if (!bsp_sdcard_is_mounted()) return false;
    if (!text || !text[0]) return remove("/sdcard/note.txt") == 0 || errno == ENOENT;
    return asset_write("/sdcard/note.txt", text, strlen(text));
}

static bool load_next_standby_cover(void) {
    if (!bsp_sdcard_is_mounted()) return false;
    char files[21][64];
    int nsb = 0;
    // Slot 0: Daily Tear-Off Lunar Calendar cover when enabled & synced!
    if (s_daily_cal_enabled) {
        struct stat st_cal;
        if (stat("/sdcard/photos/daily_calendar.epimg", &st_cal) == 0 && st_cal.st_size == EPD_BUF_SIZE) {
            strncpy(files[nsb++], "daily_calendar.epimg", 63);
        }
    }
    FILE *lf = fopen("/sdcard/photos/standby_list.txt", "r");
    if (lf) {
        char line[80];
        while (nsb < 21 && fgets(line, sizeof(line), lf)) {
            size_t len = strlen(line);
            while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = 0;
            if (!len || strcmp(line, "daily_calendar.epimg") == 0) continue;
            char full[140];
            snprintf(full, sizeof(full), "/sdcard/photos/%s", line);
            struct stat st;
            if (stat(full, &st) == 0) {
                strncpy(files[nsb], line, 63);
                files[nsb][63] = 0;
                nsb++;
            }
        }
        fclose(lf);
    }
    char target[140] = "/sdcard/photos/standby.epimg";
    if (nsb > 0) {
        int pick = s_rtc_standby_idx % nsb;
        snprintf(target, sizeof(target), "/sdcard/photos/%s", files[pick]);
        s_rtc_standby_idx = (uint8_t)((pick + 1) % nsb);
    }
    FILE *sf = fopen(target, "rb");
    bool ok = (sf && fread(s_fb, 1, EPD_BUF_SIZE, sf) == EPD_BUF_SIZE);
    if (sf) fclose(sf);
    if (!ok) {
        int np = list_dir_entries("/sdcard/photos", ".epimg", s_dir_list, 30, false);
        if (np > 0) {
            sort_name_list(s_dir_list, np);
            int pick = s_rtc_standby_idx % np;
            snprintf(target, sizeof(target), "/sdcard/photos/%s", s_dir_list[pick]);
            s_rtc_standby_idx = (uint8_t)((pick + 1) % np);
            sf = fopen(target, "rb");
            ok = (sf && fread(s_fb, 1, EPD_BUF_SIZE, sf) == EPD_BUF_SIZE);
            if (sf) fclose(sf);
        }
    }
    return ok;
}

static bool show_standby_cover_screen(void) {
    ensure_sd_mounted();
    bool has_standby = load_next_standby_cover();
    if (!has_standby) {
        gfx_clear(s_fb, true);
        gfx_text_ui_center(s_fb, 76, L("休眠待机中", "ePaper Hub"), 16, true);
        gfx_text_ui_center(s_fb, 112, L("按电源键唤醒", "PWR TO WAKE"), 16, true);
    }
    // Overlay pinned persistent desktop sticky note at bottom of lock screen if present!
    char note[128] = "";
    if (load_pinned_note(note, sizeof(note))) {
        ensure_epf_font_loaded();
        gfx_rect(s_fb, 0, 174, EPD_WIDTH, 26, true, true);
        gfx_hline(s_fb, 0, 175, EPD_WIDTH, false);
        gfx_text_utf8_box(s_fb, 6, 179, 188, 20, note, false);
    }
    bool ok = flush_screen(true, !has_standby);
    if (!ok) diag_record_error("EPD", "LOCK_COVER");
    return ok;
}

static net_icon_t current_net_icon(void) {
    if (ble_is_connected()) return NET_ICON_BLE;
    if (!atomic_load(&s_dash_job.running) && s_net_cfg.ssid[0] && wifi_last_link_ok()) return NET_ICON_WIFI;
    return NET_ICON_OFF;
}

static const char *reset_reason_label(uint8_t rst) {
    switch ((esp_reset_reason_t)rst) {
        case ESP_RST_TASK_WDT:
        case ESP_RST_INT_WDT:
        case ESP_RST_WDT:      return L("看门狗重启", "WATCHDOG");
        case ESP_RST_BROWNOUT: return L("欠压保护", "BROWNOUT");
        case ESP_RST_PANIC:    return L("异常重启", "PANIC");
        case ESP_RST_POWERON:
        case ESP_RST_SW:
        default:               return L("正常", "NORMAL");
    }
}

// Persistent 18px status bar: "15:40 12/10 晴19° [WiFi/BLE] [███]86%" (toggleable in Settings)
static int draw_persistent_topbar(uint8_t bat_pct, const rtc_datetime_t *dt) {
    if (!s_net_cfg.topbar_on) return 0;
    char hhmm[16], mmdd[16], wshort[40];
    snprintf(hhmm, sizeof(hhmm), "%02d:%02d", dt->hour, dt->minute);
    snprintf(mmdd, sizeof(mmdd), "%02d/%02d", dt->month, dt->day);
    if (s_weather_valid) {
        if (s_net_cfg.lang == 0) {
            char desc_short[10] = "";
            strncpy(desc_short, s_weather_desc, 6);
            desc_short[6] = 0;
            snprintf(wshort, sizeof(wshort), "%s%.0f°", desc_short, s_weather_temp);
        } else {
            snprintf(wshort, sizeof(wshort), "%.0f°C", s_weather_temp);
        }
    } else {
        if (s_net_cfg.lang == 0) snprintf(wshort, sizeof(wshort), "室%.0f°", s_last_temp_c);
        else snprintf(wshort, sizeof(wshort), "IN %.0f°", s_last_temp_c);
    }
    gfx_topbar_status(s_fb, hhmm, mmdd, wshort, bat_pct, current_net_icon());
    return 18;
}

// ============================================================================
// Mode 1: BIG Full-Bleed Clock + Indoor SHTC3 + Outdoor Weather
// ============================================================================

static void draw_clock_footer(const char *message) {
    gfx_rect(s_fb, 0, 182, EPD_WIDTH, 18, false, true);
    gfx_hline(s_fb, 6, 182, EPD_WIDTH - 12, true);
    gfx_text_ui(s_fb, 6, 186, message, 12, true);
}

static void render_mode_clock(float temp_c, float hum_pct, uint8_t bat_pct, const rtc_datetime_t *dt) {
    gfx_clear(s_fb, true);
    char date_str[32];
    int wd = (dt->weekday >= 0 && dt->weekday < 7) ? dt->weekday : 0;
    snprintf(date_str, sizeof(date_str), "%02d/%02d %s", dt->month, dt->day,
             s_net_cfg.lang == 0 ? WEEKDAY_ZH[wd] : WEEKDAY_EN[wd]);

    int clock_y = 32;
    int div_y = 104;
    if (s_net_cfg.topbar_on) {
        char mtag[12]; fmt_mode_tag(MODE_CLOCK, mtag, sizeof(mtag));
        gfx_topbar_v2_bat(s_fb, mtag, date_str, bat_pct, current_net_icon());
    } else {
        clock_y = 18;
        div_y = 92;
    }

    char hhmm[16];
    snprintf(hhmm, sizeof(hhmm), "%02d:%02d", dt->hour, dt->minute);
    gfx_draw_giant_clock(s_fb, clock_y, hhmm);

    // Thick 2px full-bleed split dividers
    gfx_rect(s_fb, 0, div_y, EPD_WIDTH, 2, true, true);
    gfx_rect(s_fb, 99, div_y, 2, EPD_HEIGHT - div_y, true, true);

    // Left pane (x=0..98, strictly centered!): INDOOR SHTC3
    int py = div_y + 7;
    gfx_text_ui_center_in(s_fb, 0, 99, py, L("室内", "INDOOR"), 16, true);
    char tbuf[24];
    snprintf(tbuf, sizeof(tbuf), "%.1fo", temp_c);
    int tw_l = gfx_med_digits_width(tbuf);
    gfx_draw_med_digits(s_fb, (99 - tw_l) / 2, py + 24, tbuf, true);
    snprintf(tbuf, sizeof(tbuf), "%s%.0f%%", L("湿", "RH "), hum_pct);
    gfx_text_ui_center_in(s_fb, 0, 99, py + 55, tbuf, 16, true);

    // Right pane (x=101..199, strictly centered!): OUTDOOR Weather Icon + Temp + Range
    if (s_weather_valid) {
        const char *hdr = (s_net_cfg.lang == 0) ? s_weather_city : "OUT";
        int hw = gfx_ui_width(hdr, 16);
        int group_w = 20 + 3 + hw;
        int gx = 101 + (99 - group_w) / 2;
        if (gx < 103) gx = 103;
        gfx_draw_weather_icon(s_fb, gx, py, s_weather_code, true);
        gfx_text_ui(s_fb, gx + 23, py, hdr, 16, true);

        snprintf(tbuf, sizeof(tbuf), "%.0foC", s_weather_temp);
        int tw_r = gfx_med_digits_width(tbuf);
        gfx_draw_med_digits(s_fb, 101 + (99 - tw_r) / 2, py + 24, tbuf, true);

        snprintf(tbuf, sizeof(tbuf), "%.0f~%.0f°", s_weather_min, s_weather_max);
        gfx_text_ui_center_in(s_fb, 101, 99, py + 55, tbuf, 16, true);
    } else {
        gfx_draw_weather_icon(s_fb, 140, py, 1, true);
        gfx_text_ui_center_in(s_fb, 101, 99, py + 24, L("未配网", "NO WIFI"), 16, true);
        gfx_text_ui_center_in(s_fb, 101, 99, py + 55, L("设置扫码", "MODE 7"), 16, true);
    }

    if (s_alert_banner[0]) {
        char abuf[72];
        snprintf(abuf, sizeof(abuf), "! %s", s_alert_banner);
        draw_clock_footer(abuf);
    }
}

// ============================================================================
// Mode 2: 2A LAN Overview + AI Usage / 2B Single Host Detail / 2C Mi Home
// ============================================================================

static bool json_has_alert(cJSON *host_obj, const char *alert_name) {
    cJSON *arr = cJSON_GetObjectItem(host_obj, "alerts");
    if (!cJSON_IsArray(arr)) return false;
    int n = cJSON_GetArraySize(arr);
    for (int i = 0; i < n; i++) {
        const char *s = cJSON_GetStringValue(cJSON_GetArrayItem(arr, i));
        if (s && strcmp(s, alert_name) == 0) return true;
    }
    return false;
}

static bool dash_cancelled(void) {
    return atomic_load(&s_dash_job.cancelled);
}

static void dash_fetch_task(void *arg) {
    (void)arg;
    bool watched = esp_task_wdt_add(NULL) == ESP_OK;
    const char *api = s_dash_job.cache_idx ? "/api/v1/dashboard/mijia" : "/api/v1/dashboard/lan";
    s_dash_job.result = gw_query(&s_dash_job.cfg, api, s_dash_job.body, sizeof(s_http_buf),
                                 s_dash_job.allow_ble, dash_cancelled);
    if (watched) (void)esp_task_wdt_delete(NULL);
    atomic_store(&s_dash_job.running, false);
    vTaskDelete(NULL);
}

static bool dash_collect_result(void) {
    if (!s_dash_job.body || atomic_load(&s_dash_job.running)) return false;
    if (!dash_cancelled()) {
        dashboard_cache_t *cache = &s_dash_cache[s_dash_job.cache_idx];
        cache->result = s_dash_job.result;
        if (cache->result == GW_QUERY_OK && s_dash_job.body[0]) {
            free(cache->json);
            cache->json = s_dash_job.body;
            s_dash_job.body = NULL;
            cache->refresh_at_ms = app_now_ms() + DASH_CACHE_TTL_MS;
        } else {
            if (cache->result == GW_QUERY_OK) cache->result = GW_QUERY_FAILED;
            cache->refresh_at_ms = app_now_ms() + DASH_RETRY_MS;
        }
    }
    free(s_dash_job.body);
    s_dash_job.body = NULL;
    return true;
}

static bool dash_start_fetch(bool allow_ble) {
    unsigned idx = (s_dash_sub == 2);
    dashboard_cache_t *cache = &s_dash_cache[idx];
    if (s_dash_job.body || app_now_ms() < cache->refresh_at_ms) return true;

    s_dash_job.body = heap_caps_malloc(sizeof(s_http_buf), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_dash_job.body) s_dash_job.body = malloc(sizeof(s_http_buf));
    if (s_dash_job.body) {
        s_dash_job.body[0] = 0;
        s_dash_job.cfg = s_net_cfg;
        s_dash_job.cache_idx = idx;
        s_dash_job.allow_ble = allow_ble;
        atomic_store(&s_dash_job.cancelled, false);
        atomic_store(&s_dash_job.running, true);
        if (xTaskCreate(dash_fetch_task, "dashboard", 8192, NULL, 4, NULL) == pdPASS) return true;
        atomic_store(&s_dash_job.running, false);
        free(s_dash_job.body);
        s_dash_job.body = NULL;
    }
    diag_logf("DASH_NO_MEM");
    cache->result = GW_QUERY_FAILED;
    cache->refresh_at_ms = app_now_ms() + DASH_RETRY_MS;
    return false;
}

// Foreground transport users and power transitions must own Wi-Fi and BLE exclusively.
static void dash_release_transport(void) {
    if (!s_dash_job.body) return;
    if (atomic_load(&s_dash_job.running)) dash_cancel_fetch();
    while (atomic_load(&s_dash_job.running)) {
        (void)esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    dash_collect_result();
}

static void render_mode_dashboard(uint8_t bat_pct, const rtc_datetime_t *dt) {
    ensure_epf_font_loaded();
    dashboard_cache_t *cache = &s_dash_cache[s_dash_sub == 2];
    const char *json = cache->json;

    gfx_clear(s_fb, true);
    char bat[12];
    fmt_bat(bat, sizeof(bat), bat_pct);
    int top_y = draw_persistent_topbar(bat_pct, dt);
    if (!json) {
        if (!top_y) { gfx_topbar_v2(s_fb, "2/7", L("状态监控", "MONITOR"), bat); top_y = 22; }
        if (app_now_ms() >= cache->refresh_at_ms) {
            gfx_text_ui_center(s_fb, top_y + 62, L("正在刷新数据...", "LOADING..."), 16, true);
        } else if (cache->result == GW_QUERY_NO_LINK) {
            gfx_text_ui_center(s_fb, top_y + 42, L("未连接网络", "NO WIFI"), 16, true);
            gfx_text_ui_center(s_fb, top_y + 76, L("请切至设置页", "Open Mode 7"), 16, true);
            gfx_text_ui_center(s_fb, top_y + 106, L("扫码配置WiFi", "Scan QR Setup"), 16, true);
        } else {
            gfx_text_ui_center(s_fb, top_y + 48, L("网关连接失败", "NO GATEWAY"), 16, true);
            gfx_text_ui_center(s_fb, top_y + 84, L("长按上键重试", "HOLD TOP RETRY"), 16, true);
        }
        return;
    }

    // Compact mode sub-strip
    int sub_h = 18;
    int content_y = top_y + sub_h;

    if (s_dash_sub == 2) {
        gfx_text_ui(s_fb, 6, top_y + 3, L("2C 米家 短按选长按开关", "2C MIHOME HOLD:TOGGLE"), 12, true);
        gfx_hline(s_fb, 0, content_y - 1, EPD_WIDTH, true);
        s_mijia_cnt = 0;
        {
            cJSON *root = cJSON_Parse(json);
            cJSON *devs = root ? cJSON_GetObjectItem(root, "devices") : NULL;
            int n = cJSON_IsArray(devs) ? cJSON_GetArraySize(devs) : 0;
            if (n == 0) {
                gfx_text_ui_center(s_fb, content_y + 44, L("暂无米家设备", "NO MIHOME"), 16, true);
                gfx_text_ui_center(s_fb, content_y + 74, L("请登录树莓派", "Login on Pi"), 16, true);
            }
            if (n > 3) n = 3;
            s_mijia_cnt = n;
            if (n > 0 && s_mijia_sel >= n) s_mijia_sel = 0;
            int card_h = (EPD_HEIGHT - content_y) / 3;
            for (int i = 0; i < n; i++) {
                cJSON *d = cJSON_GetArrayItem(devs, i);
                const char *did = cJSON_GetStringValue(cJSON_GetObjectItem(d, "did"));
                const char *nm = cJSON_GetStringValue(cJSON_GetObjectItem(d, "name"));
                const char *sm = cJSON_GetStringValue(cJSON_GetObjectItem(d, "summary"));
                bool is_on = cJSON_IsTrue(cJSON_GetObjectItem(d, "on"));
                strncpy(s_mijia_dids[i], did ? did : "", sizeof(s_mijia_dids[i]) - 1);
                s_mijia_dids[i][sizeof(s_mijia_dids[i]) - 1] = 0;
                s_mijia_on[i] = is_on;
                int y = content_y + i * card_h;
                bool sel = (i == s_mijia_sel);
                if (sel) {
                    gfx_rect(s_fb, 0, y + 4, 4, card_h - 10, true, true);
                }
                if (is_on) {
                    gfx_rect(s_fb, 8, y + 8, 34, 34, true, true);
                    gfx_text_ui(s_fb, 16, y + 17, L("开", "ON"), 16, false);
                } else {
                    gfx_rect_thick(s_fb, 8, y + 8, 34, 34, 2, true);
                    gfx_text_ui(s_fb, 16, y + 17, L("关", "OF"), 16, true);
                }
                gfx_text_utf8_box(s_fb, 48, y + 6, 148, 20, nm ? nm : "Dev", true);
                gfx_text_utf8_box(s_fb, 48, y + 28, 148, 18, sm ? sm : "--", true);
                if (i < 2) gfx_rect(s_fb, 0, y + card_h - 2, EPD_WIDTH, 2, true, true);
            }
            if (root) cJSON_Delete(root);
        }
    } else {
        cJSON *root = cJSON_Parse(json);
        cJSON *hosts = root ? cJSON_GetObjectItem(root, "hosts") : NULL;
        int n = cJSON_IsArray(hosts) ? cJSON_GetArraySize(hosts) : 0;

        if (s_dash_sub == 0) {
            cJSON *ai = root ? cJSON_GetObjectItem(root, "ai_usage") : NULL;
            const char *prov = ai ? cJSON_GetStringValue(cJSON_GetObjectItem(ai, "provider")) : NULL;
            const char *mdl  = ai ? cJSON_GetStringValue(cJSON_GetObjectItem(ai, "model")) : NULL;
            int d_calls = ai ? (int)cJSON_GetNumberValue(cJSON_GetObjectItem(ai, "today_calls")) : 0;
            int d_tok   = ai ? (int)cJSON_GetNumberValue(cJSON_GetObjectItem(ai, "today_tokens")) : 0;
            double d_usd = ai ? cJSON_GetNumberValue(cJSON_GetObjectItem(ai, "today_usd")) : 0.0;
            int m_calls = ai ? (int)cJSON_GetNumberValue(cJSON_GetObjectItem(ai, "month_calls")) : 0;
            int m_tok   = ai ? (int)cJSON_GetNumberValue(cJSON_GetObjectItem(ai, "month_tokens")) : 0;
            double m_usd = ai ? cJSON_GetNumberValue(cJSON_GetObjectItem(ai, "month_usd")) : 0.0;

            gfx_text_ui(s_fb, 6, top_y + 3, L("2A AI用量", "2A AI USAGE"), 12, true);
            const char *ptag = (prov && prov[0]) ? prov : "AI";
            int pw = gfx_ascii_width(ptag, 1);
            gfx_text_ascii_bold(s_fb, EPD_WIDTH - pw - 6, top_y + 5, ptag, 1, true);
            gfx_hline(s_fb, 0, content_y - 1, EPD_WIDTH, true);

            // Active model pill banner
            int y = content_y + 4;
            gfx_rect(s_fb, 4, y, 192, 24, true, true);
            char mbuf[32];
            snprintf(mbuf, sizeof(mbuf), "%.20s", (mdl && mdl[0]) ? mdl : "unknown");
            gfx_text_ui(s_fb, 10, y + 4, mbuf, 16, false);

            int ui_sz = sys_ui_px();
            char l[48];
            y += 30;
            snprintf(l, sizeof(l), "%s %d%s $%.3f", L("今日", "DAY"), d_calls, L("次", ""), d_usd);
            gfx_text_ui(s_fb, 6, y, l, ui_sz, true);
            snprintf(l, sizeof(l), "TOK %d", d_tok);
            gfx_text_ui(s_fb, 6, y + 20, l, ui_sz, true);

            y += 40;
            gfx_rect(s_fb, 4, y, 192, 2, true, true);
            y += 8;
            snprintf(l, sizeof(l), "%s %d%s $%.3f", L("本月", "MON"), m_calls, L("次", ""), m_usd);
            gfx_text_ui(s_fb, 6, y, l, ui_sz, true);
            snprintf(l, sizeof(l), "TOK %d", m_tok);
            gfx_text_ui(s_fb, 6, y + 20, l, ui_sz, true);

            gfx_rect(s_fb, 0, 178, EPD_WIDTH, 22, true, true);
            gfx_text_ascii_bold(s_fb, 12, 185, "DBL BOOT: 2A/2B/2C/2D", 1, false);
        } else if (s_dash_sub == 3) {
            gfx_text_ui(s_fb, 6, top_y + 3, L("2D 局域网 双击切2A AI", "2D LAN DBL:2A/B/C"), 12, true);
            gfx_hline(s_fb, 0, content_y - 1, EPD_WIDTH, true);
            int row_h = 37;
            for (int i = 0; i < n && i < 3; i++) {
                cJSON *h = cJSON_GetArrayItem(hosts, i);
                const char *nm = cJSON_GetStringValue(cJSON_GetObjectItem(h, "name"));
                double cpu = cJSON_GetNumberValue(cJSON_GetObjectItem(h, "cpu_pct"));
                double mem = cJSON_GetNumberValue(cJSON_GetObjectItem(h, "mem_pct"));
                cJSON *tj = cJSON_GetObjectItem(h, "temp_c");
                bool warn = json_has_alert(h, "temp") || json_has_alert(h, "disk") || json_has_alert(h, "cpu") || json_has_alert(h, "offline");
                int y = content_y + i * row_h;
                if (warn) gfx_rect(s_fb, 0, y, EPD_WIDTH, row_h - 1, true, true);
                gfx_text_utf8_box(s_fb, 6, y + 3, 188, 18, nm ? nm : "Host", !warn);
                char rstr[40];
                if (cJSON_IsNumber(tj))
                    snprintf(rstr, sizeof(rstr), "%.0f° CPU%.0f%% M%.0f%%", tj->valuedouble, cpu, mem);
                else
                    snprintf(rstr, sizeof(rstr), "CPU%.0f%% M%.0f%%", cpu, mem);
                gfx_text_ui(s_fb, 6, y + 20, rstr, sys_ui_px(), !warn);
                if (!warn) gfx_hline(s_fb, 0, y + row_h - 1, EPD_WIDTH, true);
            }
            int ai_y = content_y + 3 * row_h + 2;
            gfx_rect(s_fb, 0, ai_y, EPD_WIDTH, 2, true, true);
            cJSON *ai = root ? cJSON_GetObjectItem(root, "ai_usage") : NULL;
            if (ai) {
                char l[48];
                int ai_sz = sys_ui_px();
                snprintf(l, sizeof(l), "%s %d $%.2f", L("今日", "GPT"),
                         (int)cJSON_GetNumberValue(cJSON_GetObjectItem(ai, "today_calls")),
                         cJSON_GetNumberValue(cJSON_GetObjectItem(ai, "today_usd")));
                gfx_text_ui(s_fb, 6, ai_y + 6, l, ai_sz, true);
                snprintf(l, sizeof(l), "%s $%.2f", L("本月", "MON"),
                         cJSON_GetNumberValue(cJSON_GetObjectItem(ai, "month_usd")));
                gfx_text_ui(s_fb, 6, ai_y + 27, l, ai_sz, true);
            }
        } else if (n > 0) {
            if (s_host_idx >= n) s_host_idx = 0;
            cJSON *h = cJSON_GetArrayItem(hosts, s_host_idx);
            const char *nm = cJSON_GetStringValue(cJSON_GetObjectItem(h, "name"));
            char hdr[48], idx_s[24];
            snprintf(hdr, sizeof(hdr), "2B %.14s", nm ? nm : "HOST");
            snprintf(idx_s, sizeof(idx_s), "%d/%d", s_host_idx + 1, n);
            gfx_text_ui(s_fb, 6, top_y + 3, hdr, 12, true);
            int iw = gfx_ascii_width(idx_s, 1);
            gfx_text_ascii_bold(s_fb, EPD_WIDTH - iw - 4, top_y + 5, idx_s, 1, true);
            gfx_hline(s_fb, 0, content_y - 1, EPD_WIDTH, true);

            int cpu = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(h, "cpu_pct"));
            int mem = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(h, "mem_pct"));
            int dsk = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(h, "disk_pct"));
            double tmp = cJSON_GetNumberValue(cJSON_GetObjectItem(h, "temp_c"));
            double rx  = cJSON_GetNumberValue(cJSON_GetObjectItem(h, "net_rx_mbps"));
            double tx  = cJSON_GetNumberValue(cJSON_GetObjectItem(h, "net_tx_mbps"));
            double rxg = cJSON_GetNumberValue(cJSON_GetObjectItem(h, "net_rx_gb"));
            double txg = cJSON_GetNumberValue(cJSON_GetObjectItem(h, "net_tx_gb"));
            const char *up = cJSON_GetStringValue(cJSON_GetObjectItem(h, "uptime_str"));

            char l[48];
            int y0 = content_y + 6;
            gfx_text_ascii_bold(s_fb, 4, y0, "CPU", 2, true);
            gfx_progress(s_fb, 44, y0 - 1, 64, 17, cpu);
            snprintf(l, sizeof(l), "%d%% %.0fC", cpu, tmp);
            gfx_text_ascii_bold(s_fb, 114, y0 + 4, l, 1, true);

            gfx_text_ascii_bold(s_fb, 4, y0 + 25, "MEM", 2, true);
            gfx_progress(s_fb, 44, y0 + 24, 64, 17, mem);
            snprintf(l, sizeof(l), "%d%%", mem);
            gfx_text_ascii_bold(s_fb, 114, y0 + 25, l, 2, true);

            gfx_text_ascii_bold(s_fb, 4, y0 + 50, "DSK", 2, true);
            gfx_progress(s_fb, 44, y0 + 49, 64, 17, dsk);
            snprintf(l, sizeof(l), "%d%%", dsk);
            gfx_text_ascii_bold(s_fb, 114, y0 + 50, l, 2, true);

            int ny = y0 + 74;
            gfx_rect(s_fb, 0, ny, EPD_WIDTH, 2, true, true);
            snprintf(l, sizeof(l), "D:%.1fM U:%.1fM", rx, tx);
            gfx_text_ascii_bold(s_fb, 4, ny + 8, l, 2, true);
            snprintf(l, sizeof(l), "RX:%.0fG TX:%.0fG", rxg, txg);
            gfx_text_ascii_bold(s_fb, 4, ny + 30, l, 2, true);

            gfx_rect(s_fb, 0, 176, EPD_WIDTH, 24, true, true);
            int dok = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(h, "docker_ok"));
            int dtot = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(h, "docker_total"));
            snprintf(l, sizeof(l), "DK %d/%d  UP %.10s", dok, dtot, up ? up : "--");
            gfx_text_ascii_bold(s_fb, 8, 184, l, 1, false);
        }
        if (root) cJSON_Delete(root);
    }
}

// ============================================================================
// Mode 3: ChatGPT Voice Assistant (Bilingual)
// ============================================================================

static void render_mode_voice(uint8_t bat_pct, const rtc_datetime_t *dt, const char *status_override, const char *sub_hint) {
    if (!status_override && s_voice_reply[0]) ensure_epf_font_loaded();
    gfx_clear(s_fb, true);
    int top_y = draw_persistent_topbar(bat_pct, dt);
    char mtag[12]; fmt_mode_tag(MODE_VOICE, mtag, sizeof(mtag));
    if (!top_y) {
        char bat[12]; fmt_bat(bat, sizeof(bat), bat_pct);
        gfx_topbar_v2(s_fb, mtag, L("语音助手", "VOICE AI"), bat);
        top_y = 22;
    } else {
        gfx_text_ui(s_fb, 6, top_y + 3, L("语音助手", "VOICE AI"), 12, true);
        gfx_hline(s_fb, 0, top_y + 17, EPD_WIDTH, true);
        top_y += 18;
    }

    if (status_override) {
        gfx_rect(s_fb, 12, top_y + 28, 176, 52, true, true);
        gfx_text_ui_center(s_fb, top_y + 46, status_override, 16, false);
        const char *hint = sub_hint ? sub_hint : L("说完按上键发送", "TAP TOP TO SEND");
        gfx_text_ui_center(s_fb, top_y + 102, hint, 16, true);
    } else if (s_voice_reply[0]) {
        int y = top_y + 4;
        if (s_voice_receipt[0]) {
            gfx_rect(s_fb, 0, top_y, EPD_WIDTH, 22, true, true);
            gfx_text_utf8_box(s_fb, 6, top_y + 3, 188, 18, s_voice_receipt, false);
            y = top_y + 26;
        }
        if (s_voice_page_off >= strlen(s_voice_reply)) s_voice_page_off = 0;
        size_t used = gfx_text_utf8_box(s_fb, 6, y, 188, EPD_HEIGHT - y - 4,
                                        s_voice_reply + s_voice_page_off, true);
        s_voice_next = page_has_next(s_voice_page_off, used, strlen(s_voice_reply))
                           ? s_voice_page_off + used : 0;
    } else {
        // Strictly centered pure-Chinese / pure-English clean onboarding card
        int cy = top_y + 16;
        gfx_rect_thick(s_fb, 10, cy, 180, 122, 2, true);
        gfx_text_ui_center(s_fb, cy + 16, L("短按上键开始说话", "TAP TOP TO SPEAK"), 16, true);
        gfx_text_ui_center(s_fb, cy + 44, L("说完再按上键发送", "TAP AGAIN TO SEND"), 16, true);
        gfx_hline(s_fb, 22, cy + 72, 156, true);
        gfx_text_ui_center(s_fb, cy + 86, L("可问大模型控米家", "ASK AI OR MI HOME"), 16, true);
    }
}

static void handle_voice_ptt(uint8_t bat_pct, const rtc_datetime_t *dt, bool tap_mode) {
    s_voice_page_off = s_voice_next = 0;
    s_voice_receipt[0] = s_voice_reply[0] = 0;
    render_mode_voice(bat_pct, dt, L("正在聆听...", "LISTENING..."),
                      tap_mode ? L("说完按上键发送", "TAP TOP TO SEND") : L("松手自动发送", "RELEASE TO SEND"));
    flush_screen(false, true);

    size_t max_wav = 320 * 1024;
    uint8_t *wav = (uint8_t *)heap_caps_malloc(max_wav, MALLOC_CAP_SPIRAM);
    if (!wav) return;

    size_t wav_len = 0;
    if (bsp_audio_init(s_net_cfg.volume_pct)) {
        if (tap_mode) wav_len = bsp_audio_record_wav_tap(wav, max_wav, 6);
        else          wav_len = bsp_audio_record_wav_while_boot_held(wav, max_wav, 8);
        // Power down ES8311 & audio rail immediately while uploading/waiting for LLM.
        bsp_audio_deinit();
    }
    bsp_buttons_discard_boot_events();
    if (wav_len == 0) {
        free(wav);
        const char *aerr = bsp_audio_last_error();
        char dmsg[28];
        snprintf(dmsg, sizeof(dmsg), "%s pk:%d", (aerr && aerr[0]) ? aerr : "E0", bsp_audio_last_peak());
        diag_record_error("VOICE", dmsg);
        snprintf(s_voice_reply, sizeof(s_voice_reply),
                 "%s(%s pk:%d)",
                 L("无声音请重试", "No audio"),
                 (aerr && aerr[0]) ? aerr : "E0",
                 bsp_audio_last_peak());
        return;
    }

    render_mode_voice(bat_pct, dt, L("正在思考...", "THINKING..."), L("请稍候片刻", "PLEASE WAIT"));
    flush_screen(false, true);

    dash_release_transport();
    char ip[20] = "";
    if (wifi_connect_sta(&s_net_cfg, 6000, ip, sizeof(ip))) {
        if (gw_http_post_wav(&s_net_cfg, "/api/v1/voice/ask", wav, wav_len, s_http_buf, sizeof(s_http_buf))) {
            cJSON *r = cJSON_Parse(s_http_buf);
            if (r) {
                const char *rep = cJSON_GetStringValue(cJSON_GetObjectItem(r, "reply_text"));
                const char *aid = cJSON_GetStringValue(cJSON_GetObjectItem(r, "audio_id"));
                cJSON *acts = cJSON_GetObjectItem(r, "tool_actions");
                if (cJSON_IsArray(acts) && cJSON_GetArraySize(acts) > 0) {
                    const char *a0 = cJSON_GetStringValue(cJSON_GetArrayItem(acts, 0));
                    if (a0) snprintf(s_voice_receipt, sizeof(s_voice_receipt), "%s %.64s", L("已执行:", "OK:"), a0);
                }
                if (rep && rep[0]) {
                    size_t n = strnlen(rep, sizeof(s_voice_reply) - 1);
                    while (n && ((unsigned char)rep[n] & 0xc0) == 0x80) --n;
                    memcpy(s_voice_reply, rep, n);
                    s_voice_reply[n] = 0;
                }
                render_mode_voice(bat_pct, dt, NULL, NULL);
                flush_screen(false, true);
                if (aid && aid[0]) {
                    char apath[96];
                    snprintf(apath, sizeof(apath), "/api/v1/voice/audio/%s", aid);
                    gw_http_stream_play_pcm(&s_net_cfg, apath, s_net_cfg.volume_pct);
                }
                cJSON_Delete(r);
            }
        } else {
            strncpy(s_voice_reply, L("语音识别失败，请检查树莓派网关。", "Gateway error. Check Pi server."), sizeof(s_voice_reply) - 1);
        }
        wifi_disconnect();
    } else {
        strncpy(s_voice_reply, L("未配网，请双击下键进设置扫码。", "WiFi not set. Double-tap PWR."), sizeof(s_voice_reply) - 1);
    }
    free(wav);
    bsp_audio_deinit();
}

// ============================================================================
// Mode 4: Full-Bleed Big-Font e-Book Reader (Respects persistent top bar toggle!)
// ============================================================================

static long book_load_pos(const char *book_id) {
    char p[128];
    snprintf(p, sizeof(p), "/sdcard/books/%.63s/pos.txt", book_id);
    FILE *f = fopen(p, "r");
    if (!f) {
        // A power loss during a FAT replacement may leave only the backup.
        char backup[140];
        snprintf(backup, sizeof(backup), "/sdcard/books/%.63s/pos.txt.bak", book_id);
        f = fopen(backup, "r");
        if (!f) return 0;
    }
    long pos = 0;
    fscanf(f, "%ld", &pos);
    fclose(f);
    return pos > 0 ? pos : 0;
}

static int book_read_progress_pct(const char *book_id) {
    long pos = book_load_pos(book_id);
    if (pos <= 0) return 0;
    char p[140];
    snprintf(p, sizeof(p), "/sdcard/books/%.63s/content.txt", book_id);
    struct stat st;
    if (stat(p, &st) != 0 || st.st_size <= 0) return 0;
    int pct = (int)((pos * 100LL) / (long long)st.st_size);
    if (pct > 100) pct = 100;
    if (pct < 1 && pos > 0) pct = 1;
    return pct;
}

static bool book_save_pos(const char *book_id, long pos) {
    char p[128];
    snprintf(p, sizeof(p), "/sdcard/books/%.63s/pos.txt", book_id);
    char value[32];
    int n = snprintf(value, sizeof(value), "%ld\n", pos);
    if (asset_write(p, value, n)) return true;
    diag_record_error("SD", "BOOK_POS");
    return false;
}

static void book_save_last_id(const char *book_id) {
    char buf[72];
    int n = snprintf(buf, sizeof(buf), "%s\n", book_id);
    if (n > 0 && (size_t)n < sizeof(buf)) {
        (void)asset_write("/sdcard/books/last_book.txt", buf, (size_t)n);
    }
}

static void book_restore_last_idx(char names[][64], int nb) {
    if (s_book_restored || nb <= 0) return;
    s_book_restored = true;
    FILE *f = fopen("/sdcard/books/last_book.txt", "r");
    if (!f) return;
    char bid[64] = "";
    if (fgets(bid, sizeof(bid), f)) {
        size_t len = strlen(bid);
        while (len > 0 && (bid[len - 1] == '\n' || bid[len - 1] == '\r')) bid[--len] = 0;
        for (int i = 0; i < nb; i++) {
            if (strcmp(names[i], bid) == 0) { s_book_idx = i; break; }
        }
    }
    fclose(f);
}

static long book_prev_utf8_offset(const char *book_id, long cur_pos) {
    if (cur_pos <= 0) return 0;
    long approx = (s_net_cfg.book_font_px >= 24) ? 140 : ((s_net_cfg.book_font_px <= 16) ? 300 : 210);
    long target = (cur_pos > approx) ? (cur_pos - approx) : 0;
    if (target == 0) return 0;
    char path[160];
    snprintf(path, sizeof(path), "/sdcard/books/%.63s/content.txt", book_id);
    FILE *f = fopen(path, "rb");
    if (!f) return target;
    fseek(f, target, SEEK_SET);
    int ch;
    int guard = 0;
    while ((ch = fgetc(f)) != EOF && (ch & 0xC0) == 0x80 && guard++ < 4) target++;
    fclose(f);
    return target;
}

static void book_read_title(const char *book_id, char *out, size_t out_len) {
    char p[140];
    snprintf(p, sizeof(p), "/sdcard/books/%.63s/meta.json", book_id);
    FILE *f = fopen(p, "rb");
    if (f) {
        char mb[512];
        size_t n = fread(mb, 1, sizeof(mb) - 1, f);
        mb[n] = 0;
        fclose(f);
        cJSON *m = cJSON_Parse(mb);
        if (m) {
            const char *t = cJSON_GetStringValue(cJSON_GetObjectItem(m, "title"));
            if (t && t[0]) {
                strncpy(out, t, out_len - 1);
                out[out_len - 1] = 0;
                cJSON_Delete(m);
                return;
            }
            cJSON_Delete(m);
        }
    }
    strncpy(out, book_id, out_len - 1);
    out[out_len - 1] = 0;
}

static int shelf_ensure_loaded(void) {
    ensure_sd_mounted();
    if (!bsp_sdcard_is_mounted()) { s_shelf_count = 0; return 0; }
    if (s_shelf_count >= 0) return s_shelf_count;
    int nb = list_dir_entries("/sdcard/books", NULL, s_dir_list, 32, true);
    if (nb > 0) {
        sort_name_list(s_dir_list, nb);
        book_restore_last_idx(s_dir_list, nb);
        for (int i = 0; i < nb; i++) {
            strncpy(s_shelf_items[i].id, s_dir_list[i], sizeof(s_shelf_items[i].id) - 1);
            s_shelf_items[i].id[sizeof(s_shelf_items[i].id) - 1] = 0;
            book_read_title(s_dir_list[i], s_shelf_items[i].title, sizeof(s_shelf_items[i].title));
            s_shelf_items[i].pct = (uint8_t)book_read_progress_pct(s_dir_list[i]);
        }
    }
    s_shelf_count = nb;
    return nb;
}

typedef struct {
    const char *id;
    long pos, total;
    size_t used;
} displayed_book_t;

static void render_mode_book(uint8_t bat_pct, const rtc_datetime_t *dt, displayed_book_t *page) {
    s_shelf_max_scroll = 0;
    s_last_book_consumed = 0;
    ensure_sd_mounted();
    ensure_epf_font_loaded();
    gfx_clear(s_fb, true);
    int top_y = draw_persistent_topbar(bat_pct, dt);
    char bat[12]; fmt_bat(bat, sizeof(bat), bat_pct);

    if (!bsp_sdcard_is_mounted()) {
        if (!top_y) { gfx_topbar_v2(s_fb, "4/7", L("电子书", "BOOK"), bat); top_y = 22; }
        gfx_text_ui_center(s_fb, top_y + 46, L("未插入TF卡", "NO TF CARD"), 16, true);
        gfx_text_ui_center(s_fb, top_y + 78, L("请插入存储卡", "Insert FAT32"), 16, true);
        return;
    }
    int nb = shelf_ensure_loaded();
    if (nb == 0) {
        if (!top_y) { gfx_topbar_v2(s_fb, "4/7", L("电子书", "BOOK"), bat); top_y = 22; }
        gfx_text_ui_center(s_fb, top_y + 38, L("暂无电子书", "NO BOOKS"), 16, true);
        gfx_text_ui_center(s_fb, top_y + 68, L("树莓派上传后", "Upload on Pi"), 16, true);
        gfx_text_ui_center(s_fb, top_y + 98, L("设置页同步", "Mode 7 Sync"), 16, true);
        return;
    }
    if (s_book_idx >= nb) s_book_idx = 0;

    if (s_bookshelf_open) {
        if (s_shelf_cursor < 0) s_shelf_cursor = s_book_idx;
        if (s_shelf_cursor >= nb) s_shelf_cursor = 0;
        char prog[16], mtag[12];
        snprintf(prog, sizeof(prog), "%d/%d", s_shelf_cursor + 1, nb);
        fmt_mode_tag(MODE_BOOK, mtag, sizeof(mtag));
        if (!top_y) { gfx_topbar_v2(s_fb, mtag, L("书架", "SHELF"), prog); top_y = 22; }
        else {
            gfx_text_ui(s_fb, 6, top_y + 2, L("书架", "SHELF"), 12, true);
            int pw = gfx_ascii_width(prog, 1);
            gfx_text_ascii_bold(s_fb, EPD_WIDTH - pw - 8, top_y + 4, prog, 1, true);
            gfx_hline(s_fb, 0, top_y + 16, EPD_WIDTH, true);
            top_y += 17;
        }
        int vis = (s_net_cfg.book_font_px >= 24) ? 4 : ((s_net_cfg.book_font_px <= 16) ? 6 : 5);
        int start = s_shelf_cursor - (vis / 2);
        if (start < 0) start = 0;
        if (nb > vis && start > nb - vis) start = nb - vis;
        if (nb <= vis) start = 0;
        int rh = (EPD_HEIGHT - top_y) / vis;
        int max_cols = (150 * 2) / (s_net_cfg.book_font_px >= 16 ? s_net_cfg.book_font_px : 16);
        for (int row = 0; row < vis && (start + row) < nb; row++) {
            int idx = start + row;
            int y = top_y + row * rh;
            bool sel = (idx == s_shelf_cursor);
            if (sel) gfx_rect(s_fb, 0, y, 193, rh - 1, true, true);
            const char *title = s_shelf_items[idx].title;
            const char *disp_title = title;
            if (sel) {
                int vcols = utf8_visual_cols(title);
                if (vcols > max_cols) {
                    int total_cp = utf8_char_len(title);
                    int fit_cp = max_cols / 2;
                    s_shelf_max_scroll = (total_cp > fit_cp) ? (total_cp - fit_cp + 1) : 1;
                    int sc = (s_shelf_scroll_cp <= s_shelf_max_scroll) ? s_shelf_scroll_cp : s_shelf_max_scroll;
                    disp_title = utf8_skip_chars(title, sc);
                }
            }
            int line_h = s_net_cfg.book_font_px + 2;
            if (line_h > rh - 4) line_h = rh - 4;
            gfx_text_utf8_box(s_fb, 6, y + (rh - line_h) / 2, 152, line_h, disp_title, !sel);
            char pstr[8];
            snprintf(pstr, sizeof(pstr), "%u%%", (unsigned)s_shelf_items[idx].pct);
            int pw = gfx_ascii_width(pstr, 1);
            gfx_text_ascii_bold(s_fb, 190 - pw, y + (rh - 7) / 2, pstr, 1, !sel);
            if (!sel && row < vis - 1) gfx_hline(s_fb, 4, y + rh - 1, 188, true);
        }
        if (nb > vis) {
            int sb_h = EPD_HEIGHT - top_y - 2;
            gfx_vline(s_fb, 197, top_y + 1, sb_h, true);
            int thumb_h = (vis * sb_h) / nb;
            if (thumb_h < 16) thumb_h = 16;
            int thumb_y = top_y + 1 + (start * (sb_h - thumb_h)) / (nb - vis);
            gfx_rect(s_fb, 195, thumb_y, 4, thumb_h, true, true);
        }
        return;
    }

    char path[160];
    snprintf(path, sizeof(path), "/sdcard/books/%s/content.txt", s_shelf_items[s_book_idx].id);
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (!top_y) { gfx_topbar_v2(s_fb, "4/7", L("打开失败", "ERROR"), bat); top_y = 22; }
        gfx_text_ui_center(s_fb, top_y + 60, L("打开失败", "OPEN FAIL"), 16, true);
        return;
    }
    fseek(f, 0, SEEK_END);
    long total = ftell(f);
    long pos = book_load_pos(s_shelf_items[s_book_idx].id);
    if (total > 0 && pos >= total) {
        pos = 0;
        s_book_history = (page_history_t){0};
        if (!book_save_pos(s_shelf_items[s_book_idx].id, pos)) {
            fclose(f);
            gfx_text_ui_center(s_fb, 80, L("保存失败", "SAVE FAILED"), 16, true);
            return;
        }
    }
    fseek(f, pos, SEEK_SET);
    size_t n = fread(s_book_chunk, 1, sizeof(s_book_chunk) - 1, f);
    s_book_chunk[n] = 0;
    fclose(f);

    int text_y = top_y + 4;
    s_last_book_consumed = gfx_text_utf8_box(s_fb, 4, text_y, 192, 196 - text_y, s_book_chunk, true);
    *page = (displayed_book_t){s_shelf_items[s_book_idx].id, pos, total, s_last_book_consumed};
    bool last = s_last_book_consumed && !page_has_next(pos, s_last_book_consumed, total);
    if (last) s_last_book_consumed = 0;
    int fill_w = last ? EPD_WIDTH : (total > 0 ? (int)((pos * (int64_t)EPD_WIDTH) / total) : 0);
    if (fill_w < 2 && pos > 0) fill_w = 2;
    gfx_hline(s_fb, 0, 197, EPD_WIDTH, true);
    if (fill_w > 0) gfx_rect(s_fb, 0, 198, fill_w, 2, true, true);
}

// ============================================================================
// Mode 5: BIG-FONT Vocabulary Flashcard (Bilingual)
// ============================================================================

typedef struct {
    char word[32];
    char phon[96];
    char mean[64];
    char ex[96];
} vocab_card_t;

static const vocab_card_t BUILTIN_VOCAB[] = {
    {"ephemeral",  "/i'fem.er.el/",  "adj. 短暂的;瞬息的", "Fashion is ephemeral."},
    {"ubiquitous", "/ju:'bik.wi.tes/","adj. 无处不在的",   "Sensors are ubiquitous."},
    {"pragmatic",  "/prag'mat.ik/",  "adj. 务实的;实用的", "A pragmatic design."},
    {"resilient",  "/ri'zil.jent/",  "adj. 有韧性的",     "A resilient network."},
    {"concise",    "/ken'sais/",     "adj. 简洁明了的",   "Keep replies concise."},
};

static void copy_utf8_trunc(char *dst, size_t cap, const char *src) {
    if (!cap) return;
    if (!src) { dst[0] = 0; return; }
    size_t len = strnlen(src, cap - 1);
    while (len && ((uint8_t)src[len] & 0xC0) == 0x80) len--;
    memcpy(dst, src, len);
    dst[len] = 0;
}

static cJSON *parse_vocab_deck_file(void) {
    if (!bsp_sdcard_is_mounted()) return NULL;
    FILE *f = fopen("/sdcard/vocab/deck.json", "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long fsz = ftell(f);
    if (fsz <= 0 || fsz > 65536L) { fclose(f); return NULL; }
    rewind(f);
    char *buf = (char *)heap_caps_malloc((size_t)fsz + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) { fclose(f); return NULL; }
    size_t n = fread(buf, 1, (size_t)fsz, f);
    fclose(f);
    buf[n] = 0;
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    return root;
}

static int load_vocab_card(int idx, vocab_card_t *out, int *total_out) {
    cJSON *root = parse_vocab_deck_file();
    if (root) {
        cJSON *arr = cJSON_GetObjectItem(root, "words");
        int cnt = cJSON_IsArray(arr) ? cJSON_GetArraySize(arr) : 0;
        if (cnt > 0) {
            int i = ((idx % cnt) + cnt) % cnt;
            cJSON *w = cJSON_GetArrayItem(arr, i);
            copy_utf8_trunc(out->word, sizeof(out->word), cJSON_GetStringValue(cJSON_GetObjectItem(w, "word")));
            copy_utf8_trunc(out->phon, sizeof(out->phon), cJSON_GetStringValue(cJSON_GetObjectItem(w, "phonetic")));
            copy_utf8_trunc(out->mean, sizeof(out->mean), cJSON_GetStringValue(cJSON_GetObjectItem(w, "meaning")));
            copy_utf8_trunc(out->ex,   sizeof(out->ex),   cJSON_GetStringValue(cJSON_GetObjectItem(w, "example")));
            *total_out = cnt;
            cJSON_Delete(root);
            return i;
        }
        cJSON_Delete(root);
    }
    int cnt = (int)(sizeof(BUILTIN_VOCAB) / sizeof(BUILTIN_VOCAB[0]));
    int i = ((idx % cnt) + cnt) % cnt;
    *out = BUILTIN_VOCAB[i];
    *total_out = cnt;
    return i;
}

static bool vocab_is_mastered(const char *word) {
    if (!word || !word[0] || !bsp_sdcard_is_mounted()) return false;
    FILE *f = fopen("/sdcard/vocab/mastered.txt", "r");
    if (!f) return false;
    char line[64];
    bool found = false;
    while (fgets(line, sizeof(line), f)) {
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;
        if (strcmp(line, word) == 0) { found = true; break; }
    }
    fclose(f);
    return found;
}

static void vocab_mark_mastered(const char *word) {
    if (!word || !word[0] || !bsp_sdcard_is_mounted() || vocab_is_mastered(word)) return;
    mkdir("/sdcard/vocab", 0755);
    FILE *f = fopen("/sdcard/vocab/mastered.txt", "a");
    if (f) { fprintf(f, "%s\n", word); fclose(f); }
}

static void vocab_advance_next(void) {
    cJSON *root = parse_vocab_deck_file();
    cJSON *arr = root ? cJSON_GetObjectItem(root, "words") : NULL;
    int cnt = cJSON_IsArray(arr) ? cJSON_GetArraySize(arr) : 0;
    if (cnt > 0) {
        for (int step = 1; step <= cnt && step <= 40; step++) {
            (void)esp_task_wdt_reset();
            int cand = (s_vocab_idx + step) % cnt;
            cJSON *w = cJSON_GetArrayItem(arr, cand);
            const char *word = cJSON_GetStringValue(cJSON_GetObjectItem(w, "word"));
            if (word && !vocab_is_mastered(word)) {
                s_vocab_idx = cand;
                cJSON_Delete(root);
                return;
            }
        }
        cJSON_Delete(root);
        s_vocab_idx = (s_vocab_idx + 1) % cnt;
        return;
    }
    if (root) cJSON_Delete(root);
    int bcnt = (int)(sizeof(BUILTIN_VOCAB) / sizeof(BUILTIN_VOCAB[0]));
    for (int step = 1; step <= bcnt; step++) {
        int cand = (s_vocab_idx + step) % bcnt;
        if (!vocab_is_mastered(BUILTIN_VOCAB[cand].word)) {
            s_vocab_idx = cand;
            return;
        }
    }
    s_vocab_idx = (s_vocab_idx + 1) % bcnt;
}

static void render_mode_vocab(uint8_t bat_pct, const rtc_datetime_t *dt) {
    ensure_sd_mounted();
    ensure_epf_font_loaded();
    vocab_card_t c = {0};
    int tot = 1;
    int idx = load_vocab_card(s_vocab_idx, &c, &tot);
    bool mast = vocab_is_mastered(c.word);
    char prog[24];
    snprintf(prog, sizeof(prog), "%s%d/%d", mast ? "* " : "", idx + 1, tot);
    gfx_clear(s_fb, true);

    int top_y = draw_persistent_topbar(bat_pct, dt);
    if (!top_y) {
        gfx_topbar_v2(s_fb, "5/7", L("背单词", "VOCAB"), prog);
        top_y = 22;
    } else {
        int pw = gfx_ascii_width(prog, 1);
        gfx_text_ascii_bold(s_fb, EPD_WIDTH - pw - 4, top_y + 4, prog, 1, true);
    }

    int sc = (strlen(c.word) <= 10) ? 3 : 2;
    int ww = gfx_ascii_width(c.word, sc);
    int wx = (EPD_WIDTH - ww) / 2;
    if (wx < 4) wx = 4;
    gfx_text_ascii_bold(s_fb, wx, top_y + 14, c.word, sc, true);

    int lines = gfx_text_ipa_center(s_fb, top_y + 45, c.phon, true);
    int divider_y = top_y + (lines > 1 ? 74 : 60);
    gfx_rect(s_fb, 8, divider_y, 184, 2, true, true);

    if (s_vocab_masked) {
        gfx_rect_thick(s_fb, 16, top_y + 84, 168, 50, 2, true);
        gfx_text_ui_center(s_fb, top_y + 101, L("点击显示释义", "TAP TO SHOW"), 16, true);
    } else {
        int meaning_y = divider_y + 10;
        gfx_text_utf8_box(s_fb, 8, meaning_y, 184, 162 - meaning_y, c.mean, true);
        gfx_rect(s_fb, 6, 162, 90, 32, true, true);
        gfx_text_ui(s_fb, s_net_cfg.lang == 0 ? 34 : 24, 170, L("认识", "KNOW"), 16, false);
        gfx_rect_thick(s_fb, 104, 162, 90, 32, 2, true);
        gfx_text_ui(s_fb, s_net_cfg.lang == 0 ? 132 : 118, 170, L("重背", "AGAIN"), 16, true);
    }
}

static void speak_current_vocab_word(void) {
    vocab_card_t c = {0};
    int tot = 1;
    load_vocab_card(s_vocab_idx, &c, &tot);
    dash_release_transport();
    char ip[20] = "";
    if (wifi_connect_sta(&s_net_cfg, 5000, ip, sizeof(ip))) {
        char path[80];
        snprintf(path, sizeof(path), "/api/v1/vocab/audio/%s", c.word);
        gw_http_stream_play_pcm(&s_net_cfg, path, s_net_cfg.volume_pct);
        bsp_audio_deinit();
        wifi_disconnect();
    }
}

// ============================================================================
// Mode 6: Full-Bleed 200x200 Photo Frame + Optional Clock Corner Overlay
// ============================================================================

static int next_enabled_mode(int cur_mode) {
    uint8_t cnt = (s_net_cfg.mode_count > 0 && s_net_cfg.mode_count <= MODE_COUNT) ? s_net_cfg.mode_count : MODE_COUNT;
    for (uint8_t i = 0; i < cnt; i++) {
        if ((int)s_net_cfg.mode_order[i] == cur_mode) {
            return (int)s_net_cfg.mode_order[(i + 1) % cnt];
        }
    }
    return (int)s_net_cfg.mode_order[0];
}

static int list_photos_ordered(char names[][64], int max_n) {
    int cnt = 0;
    FILE *f = fopen("/sdcard/photos/order.txt", "r");
    if (f) {
        char line[80];
        while (cnt < max_n && fgets(line, sizeof(line), f)) {
            size_t len = strlen(line);
            while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = 0;
            if (!len || strcmp(line, "standby.epimg") == 0) continue;
            char full[140];
            snprintf(full, sizeof(full), "/sdcard/photos/%s", line);
            struct stat st;
            if (stat(full, &st) == 0) {
                strncpy(names[cnt], line, 63);
                names[cnt][63] = 0;
                cnt++;
            }
        }
        fclose(f);
    }
    if (cnt > 0) return cnt;
    return list_dir_entries("/sdcard/photos", ".epimg", names, max_n, false);
}

static void render_mode_photo(uint8_t bat_pct, const rtc_datetime_t *dt) {
    ensure_sd_mounted();
    int np = bsp_sdcard_is_mounted() ? list_photos_ordered(s_dir_list, 32) : 0;
    if (np == 0) {
        char bat[12]; fmt_bat(bat, sizeof(bat), bat_pct);
        gfx_clear(s_fb, true);
        int top_y = draw_persistent_topbar(bat_pct, dt);
        if (!top_y) { gfx_topbar_v2(s_fb, "6/7", L("电子相框", "PHOTO"), bat); top_y = 22; }
        gfx_text_ui_center(s_fb, top_y + 42, L("暂无照片", "NO PHOTOS"), 16, true);
        gfx_text_ui_center(s_fb, top_y + 72, L("树莓派上传后", "Upload on Pi"), 16, true);
        gfx_text_ui_center(s_fb, top_y + 102, L("设置页同步", "Mode 7 Sync"), 16, true);
        return;
    }
    if (s_photo_idx >= np) s_photo_idx = 0;
    char path[128];
    snprintf(path, sizeof(path), "/sdcard/photos/%s", s_dir_list[s_photo_idx]);
    FILE *f = fopen(path, "rb");
    if (f) {
        fread(s_fb, 1, EPD_BUF_SIZE, f);
        fclose(f);
    }
    if (s_photo_overlay) {
        gfx_rect(s_fb, 114, 168, 82, 28, true, true);
        char hhmm[16];
        snprintf(hhmm, sizeof(hhmm), "%02d:%02d", dt->hour, dt->minute);
        gfx_text_ascii_bold(s_fb, 124, 175, hhmm, 2, false);
    }
}

// ============================================================================
// Mode 7: Hardware-Style 19-Item Bilingual Settings (Short=Down, Double=Up, Long=Edit)
// ============================================================================

#define SETTINGS_COUNT 19
#define GROUP_COUNT 5
// Preserve action IDs even when the visible order changes. Each list ends in Back.
static const int8_t setting_ids[GROUP_COUNT][7] = {
    {0, 1, 2, -1}, {3, 4, 5, 6, 7, 8, -1}, {10, 11, 12, 13, 15, -1},
    {9, 14, -1}, {16, 17, 18, -1},
};
static int setting_count(void) {
    if (s_group < 0 || s_group >= GROUP_COUNT) return GROUP_COUNT;
    int n = 0;
    while (setting_ids[s_group][n] >= 0) ++n;
    return n + 1;
}
static void move_setting(int delta) {
    int n = setting_count();
    s_set_idx = (s_set_idx + n + delta) % n;
}
static int selected_setting(void) {
    if (s_group < 0) {
        s_group = s_set_idx;
        s_set_idx = s_focus[s_group] % setting_count();
        return -1;
    }
    int id = setting_ids[s_group][s_set_idx];
    if (id < 0) {
        s_set_idx = s_group;
        s_group = -1;
    } else s_focus[s_group] = s_set_idx;
    return id;
}

static const char *VOCAB_DECK_IDS[8] = {"oxford", "ielts", "toefl", "cet4", "cet6", "kaoyan", "gre", "daily"};
static const char *VOCAB_DECK_ZH[8]  = {"牛津",   "雅思",  "托福",  "四级", "六级", "考研",   "GRE", "日常"};
static const char *VOCAB_DECK_EN[8]  = {"Oxford", "IELTS", "TOEFL", "CET4", "CET6", "KY",     "GRE", "Daily"};

static bool newer_version(const char *candidate) {
    unsigned a[3], b[3];
    char extra;
    if (sscanf(candidate, "v%6u.%6u.%6u%c", &a[0], &a[1], &a[2], &extra) != 3 ||
        sscanf(ota_current_version(), "v%6u.%6u.%6u%c", &b[0], &b[1], &b[2], &extra) != 3) return false;
    for (int i = 0; i < 3; ++i) {
        if (a[i] != b[i]) return a[i] > b[i];
    }
    return false;
}

static void render_mode_settings(uint8_t bat_pct, const rtc_datetime_t *dt) {
    gfx_clear(s_fb, true);
    static const char *groups_zh[] = {"网络与同步", "显示与字体", "休眠与电源", "内容与声音", "更新与维护"};
    static const char *groups_en[] = {"Network", "Display", "Power", "Content", "Maintenance"};
    const char **groups = s_net_cfg.lang == 0 ? groups_zh : groups_en;
    if (s_group >= GROUP_COUNT) s_group = -1;
    int count = setting_count();
    s_set_idx %= count;
    int cur = s_set_idx;
    const char *title = s_group < 0 ? L("系统设置", "SETTINGS") : groups[s_group];
    // System font size scales Settings density: 16px -> 6 compact rows, 20px -> 5 rows, 24px -> 4 big rows
    int vis = (s_net_cfg.book_font_px <= 16) ? 6 : ((s_net_cfg.book_font_px >= 24) ? 4 : 5);
    int ui_sz = (s_net_cfg.book_font_px <= 16) ? 12 : 16;
    if (vis > count) vis = count;
    int start = cur - (vis / 2);
    if (start < 0) start = 0;
    if (start > count - vis) start = count - vis;

    char pos_str[16], mtag[12];
    snprintf(pos_str, sizeof(pos_str), "%d/%d", cur + 1, count);
    fmt_mode_tag(MODE_SETTINGS, mtag, sizeof(mtag));

    int list_y = 24;
    if (s_net_cfg.topbar_on) {
        draw_persistent_topbar(bat_pct, dt);
        gfx_text_ui(s_fb, 6, 20, title, 12, true);
        int pw = gfx_ascii_width(pos_str, 1);
        gfx_text_ascii_bold(s_fb, EPD_WIDTH - pw - 8, 22, pos_str, 1, true);
        gfx_hline(s_fb, 0, 34, EPD_WIDTH, true);
        list_y = 35;
    } else {
        gfx_topbar_v2(s_fb, mtag, title, pos_str);
    }
    int row_h = (EPD_HEIGHT - 19 - list_y) / vis;

    static const char *LABELS_ZH[SETTINGS_COUNT] = {
        "配网后台", "同步资源", "联网方式", "系统语言",
        "顶部状态栏", "屏幕外观", "屏幕旋转", "系统字号",
        "字体样式", "单词词库", "时钟刷新", "夜间省电",
        "自动休眠", "自动锁屏", "语音音量", "板载指示灯",
        "清残影", "固件更新", "关于本机",
    };
    static const char *LABELS_EN[SETTINGS_COUNT] = {
        "WiFi QR",  "Sync Pi",  "Network",  "Language",
        "Top Bar",  "Theme",    "Rotate",   "Sys Font",
        "Typeface", "Vocab",    "Refresh",  "Night",
        "Sleep",    "AutoLock", "Volume",   "LED",
        "Clean",    "OTA FW",   "About",
    };
    const char **labels = (s_net_cfg.lang == 0) ? LABELS_ZH : LABELS_EN;

    for (int row = 0; row < vis; row++) {
        int slot = start + row;
        int idx = s_group < 0 ? -1 : setting_ids[s_group][slot];
        int y = list_y + row * row_h;
        bool sel = (slot == cur);
        if (sel) gfx_rect(s_fb, 0, y, 193, row_h - 1, true, true);

        if (idx < 0) {
            gfx_text_ui(s_fb, 6, y + (row_h - ui_sz) / 2,
                        s_group < 0 ? groups[slot] : L("返回", "Back"), ui_sz, !sel);
            gfx_text_ascii_bold(s_fb, 174, y + (row_h - 14) / 2, s_group < 0 ? ">" : "<", 2, !sel);
            continue;
        }
        gfx_text_ui(s_fb, 6, y + (row_h - ui_sz) / 2, labels[idx], ui_sz, !sel);

        int pill_y = y + (row_h - 20) / 2;
        int tog_y  = y + (row_h - 18) / 2;
        char v[20];

        if (idx == 0 || idx == 1 || idx == 16 || idx == 18) {
            gfx_text_ascii_bold(s_fb, 174, y + (row_h - 14) / 2, ">", 2, !sel);
        } else if (idx == 17) {
            if (newer_version(s_ota_latest_ver)) {
                gfx_draw_pill(s_fb, 188, pill_y, "NEW", sel);
            } else {
                gfx_text_ascii_bold(s_fb, 174, y + (row_h - 14) / 2, ">", 2, !sel);
            }
        } else if (idx == 2) {
            const char *nm = (s_net_cfg.net_mode == 1) ? L("仅WiFi", "WiFi")
                           : ((s_net_cfg.net_mode == 2) ? L("仅蓝牙", "BLE") : L("自动", "Auto"));
            gfx_draw_pill(s_fb, 188, pill_y, nm, sel);
        } else if (idx == 3) {
            gfx_draw_pill(s_fb, 188, pill_y, s_net_cfg.lang == 0 ? "中文" : "EN", sel);
        } else if (idx == 4) {
            gfx_draw_toggle(s_fb, 154, tog_y, s_net_cfg.topbar_on != 0, sel);
        } else if (idx == 5) {
            gfx_draw_pill(s_fb, 188, pill_y, s_net_cfg.dark_mode ? L("深色", "Dark") : L("浅色", "Light"), sel);
        } else if (idx == 6) {
            snprintf(v, sizeof(v), "%u°", (unsigned)(s_net_cfg.rotation * 90));
            gfx_draw_pill(s_fb, 188, pill_y, v, sel);
        } else if (idx == 7) {
            snprintf(v, sizeof(v), "%upx", (unsigned)s_net_cfg.book_font_px);
            gfx_draw_pill(s_fb, 188, pill_y, v, sel);
        } else if (idx == 8) {
            format_font_label(s_net_cfg.font_path, v, sizeof(v));
            gfx_draw_pill(s_fb, 188, pill_y, v, sel);
        } else if (idx == 9) {
            uint8_t dk = s_net_cfg.vocab_deck % 8;
            gfx_draw_pill(s_fb, 188, pill_y, s_net_cfg.lang == 0 ? VOCAB_DECK_ZH[dk] : VOCAB_DECK_EN[dk], sel);
        } else if (idx == 10) {
            snprintf(v, sizeof(v), "%u%s", (unsigned)s_net_cfg.refresh_min, L("分", "m"));
            gfx_draw_pill(s_fb, 188, pill_y, v, sel);
        } else if (idx == 11) {
            gfx_draw_toggle(s_fb, 154, tog_y, s_net_cfg.night_saver != 0, sel);
        } else if (idx == 12) {
            if (s_net_cfg.sleep_sec >= 60 && (s_net_cfg.sleep_sec % 60 == 0) && s_net_cfg.sleep_sec > 60)
                snprintf(v, sizeof(v), "%u%s", (unsigned)(s_net_cfg.sleep_sec / 60), L("分", "m"));
            else
                snprintf(v, sizeof(v), "%u%s", (unsigned)s_net_cfg.sleep_sec, L("秒", "s"));
            gfx_draw_pill(s_fb, 188, pill_y, v, sel);
        } else if (idx == 13) {
            if (s_net_cfg.lock_cover_min == 0) snprintf(v, sizeof(v), "%s", L("关闭", "OFF"));
            else if (s_net_cfg.lock_cover_min == 255) snprintf(v, sizeof(v), "%s", L("休眠锁屏", "SLEEP"));
            else snprintf(v, sizeof(v), "%u%s", (unsigned)s_net_cfg.lock_cover_min, L("分", "m"));
            gfx_draw_pill(s_fb, 188, pill_y, v, sel);
        } else if (idx == 14) {
            if (s_net_cfg.volume_pct == 0) strncpy(v, L("静音", "MUTE"), sizeof(v) - 1);
            else snprintf(v, sizeof(v), "%u%%", (unsigned)s_net_cfg.volume_pct);
            gfx_draw_pill(s_fb, 188, pill_y, v, sel);
        } else if (idx == 15) {
            gfx_draw_toggle(s_fb, 154, tog_y, s_net_cfg.led_en != 0, sel);
        }

        if (!sel && row < vis - 1) {
            gfx_hline(s_fb, 4, y + row_h - 1, 188, true);
        }
    }

    if (count > vis) {
        int sb_h = row_h * vis - 2;
        gfx_vline(s_fb, 197, list_y + 1, sb_h, true);
        int thumb_h = (vis * sb_h) / count;
        int thumb_y = list_y + 1 + (start * (sb_h - thumb_h)) / (count - vis);
        gfx_rect(s_fb, 195, thumb_y, 4, thumb_h, true, true);
    }
    gfx_hline(s_fb, 0, 181, EPD_WIDTH, true);
    const int action = s_group < 0 ? -1 : setting_ids[s_group][cur];
    const char *hint = s_group < 0 ? L("进入", "Open") :
        (action < 0 ? L("返回", "Back") : (action >= 2 && action <= 15 ? L("修改", "Edit") : L("确认", "OK")));
    char legend[64];
    snprintf(legend, sizeof(legend), L("短按下 双击上 长按%s", "Tap +  x2 -  Hold %s"), hint);
    gfx_text_ui_center(s_fb, 184, legend, 12, true);
}

static void render_qr_screen(const char *qr_text, const char *line1, const char *line2) {
    gfx_clear(s_fb, true);
    gfx_topbar_v2(s_fb, "7B", L("扫码配网", "QR SETUP"), "WiFi");
    // GIANT 116x116 QR code (29 * 4 = 116px) centered!
    gfx_draw_qr(s_fb, 42, 26, 4, qr_text);
    int sz1 = (line1 && strlen(line1) <= 18) ? 16 : 12;
    gfx_text_ui_center(s_fb, 150, line1, sz1, true);
    gfx_text_ui_center(s_fb, 174, line2, 16, true);
}

static bool sync_gateway_background(float temp_c, float hum_pct, float bat_v, uint8_t bat_pct,
                                    bool allow_ble_fallback, bool report_only) {
    dash_release_transport();
    diag_set_stage("GW_SYNC_WIFI");
    bool report = allow_ble_fallback || status_reporting_due(time(NULL));
    if (report) status_reporting_attempt(time(NULL));
    s_http_buf[0] = 0;
    bool connected = wifi_connect_for_sync(&s_net_cfg, allow_ble_fallback, s_http_buf, sizeof(s_http_buf));
    if (!connected) {
        if (diag_should_upload_now()) diag_note_upload_failed();
        if (s_mode == MODE_CLOCK) sync_finished(&s_clock_sync, time(NULL), false);
        return false;
    }

    // Fetch reporting interval & power-saving policy into a small stack buffer so the probed
    // /health response already stored in s_http_buf is preserved without a redundant second GET /health.
    char rep_buf[384] = {0};
    if (gw_http_get(&s_net_cfg, "/api/v1/devices/esp32-s3-epaper-154/reporting", rep_buf, sizeof(rep_buf))) {
        cJSON *config = cJSON_Parse(rep_buf);
        if (config) {
            cJSON *minutes = cJSON_GetObjectItemCaseSensitive(config, "interval_minutes");
            if (cJSON_IsNumber(minutes) && minutes->valuedouble == minutes->valueint && minutes->valueint >= 0 &&
                report_interval_valid((unsigned)minutes->valueint)) {
                unsigned previous = status_reporting_minutes();
                if (status_reporting_save((unsigned)minutes->valueint) && previous != status_reporting_minutes()) report = true;
            }
            report_power_cfg_t pcfg = status_reporting_power_cfg();
            bool saw_power = false;
            cJSON *qe = cJSON_GetObjectItemCaseSensitive(config, "quiet_enabled");
            if (cJSON_IsBool(qe)) { pcfg.quiet_enabled = cJSON_IsTrue(qe); saw_power = true; }
            cJSON *qs = cJSON_GetObjectItemCaseSensitive(config, "quiet_start_hour");
            if (cJSON_IsNumber(qs) && qs->valuedouble == qs->valueint && qs->valueint >= 0 && qs->valueint <= 23) {
                pcfg.quiet_start_hour = (uint8_t)qs->valueint;
                saw_power = true;
            }
            cJSON *qend = cJSON_GetObjectItemCaseSensitive(config, "quiet_end_hour");
            if (cJSON_IsNumber(qend) && qend->valuedouble == qend->valueint && qend->valueint >= 0 && qend->valueint <= 23) {
                pcfg.quiet_end_hour = (uint8_t)qend->valueint;
                saw_power = true;
            }
            cJSON *lbb = cJSON_GetObjectItemCaseSensitive(config, "low_bat_backoff");
            if (cJSON_IsBool(lbb)) { pcfg.low_bat_backoff = cJSON_IsTrue(lbb); saw_power = true; }
            if (saw_power) (void)status_reporting_save_power(pcfg);
            cJSON_Delete(config);
        }
    }
    bool have_health = (s_http_buf[0] != 0) || gw_http_get(&s_net_cfg, "/api/v1/health", s_http_buf, sizeof(s_http_buf));
    char body[320];
    int body_len = snprintf(body, sizeof(body),
             "{\"temp_c\":%.1f,\"hum_pct\":%.0f,\"bat_v\":%.2f,\"bat_pct\":%u,\"mode\":\"%s\",\"usb_powered\":%s,\"fw_ver\":\"%s\",\"wdt\":%u,\"heap_kb\":%u,\"report_interval_minutes\":%u}",
             temp_c, hum_pct, bat_v, (unsigned)bat_pct, telemetry_mode(s_mode),
             bsp_is_usb_powered() ? "true" : "false", ota_current_version(),
             (unsigned)diag_get_wdt_count(),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024U), status_reporting_minutes());
    if (report) status_reporting_attempt(time(NULL));
    bool posted = report && body_len > 0 && body_len < (int)sizeof(body) &&
                  gw_http_post_json(&s_net_cfg, "/api/v1/telemetry", body);
    if (report && !posted) diag_logf("TELEMETRY POST FAILED");

    uint32_t gateway_ts = 0;
    bool synced = false, diag_ok = false;
    if (have_health) {
        cJSON *r = cJSON_Parse(s_http_buf);
        double stamp = cJSON_GetNumberValue(cJSON_GetObjectItem(r, "ts"));
        if (stamp >= 946684800 && stamp < 4102444800.0) {
            gateway_ts = (uint32_t)stamp;
            time_t ts = (time_t)stamp + 8 * 3600;
            struct tm tm_now;
            gmtime_r(&ts, &tm_now);
            rtc_datetime_t dt = {
                .year = tm_now.tm_year + 1900, .month = tm_now.tm_mon + 1, .day = tm_now.tm_mday,
                .weekday = tm_now.tm_wday, .hour = tm_now.tm_hour, .minute = tm_now.tm_min, .second = tm_now.tm_sec,
            };
            synced = bsp_rtc_set_time(&dt);
            const char *ov = cJSON_GetStringValue(cJSON_GetObjectItem(r, "ota_ver"));
            if (ov) {
                strncpy(s_ota_latest_ver, ov, sizeof(s_ota_latest_ver) - 1);
                s_ota_latest_ver[sizeof(s_ota_latest_ver) - 1] = 0;
            }
            const char *ab = cJSON_GetStringValue(cJSON_GetObjectItem(r, "alert_banner"));
            strncpy(s_alert_banner, ab ? ab : "", sizeof(s_alert_banner) - 1);
            s_alert_banner[sizeof(s_alert_banner) - 1] = 0;

            cJSON *dce = cJSON_GetObjectItem(r, "daily_cal_enabled");
            if (cJSON_IsBool(dce)) s_daily_cal_enabled = cJSON_IsTrue(dce);
            const char *dcd = cJSON_GetStringValue(cJSON_GetObjectItem(r, "daily_cal_date"));
            bool need_daily_cal = (s_daily_cal_enabled && dcd && dcd[0] &&
                                   strcmp(dcd, s_daily_cal_date) != 0);
            char new_cal_date[16] = "";
            if (dcd) strncpy(new_cal_date, dcd, sizeof(new_cal_date) - 1);
            if (!report_only && need_daily_cal) {
                ensure_sd_mounted();
                if (bsp_sdcard_is_mounted()) {
                    mkdir("/sdcard/photos", 0755);
                    if (gw_http_download_file(&s_net_cfg, "/api/v1/daily/calendar.epimg", "/sdcard/photos/daily_calendar.epimg")) {
                        strncpy(s_daily_cal_date, new_cal_date, sizeof(s_daily_cal_date) - 1);
                        s_rtc_standby_idx = 0; // Show today's fresh tear-off calendar on next lock!
                    }
                }
            }
        }
        cJSON_Delete(r);
    }
    if (s_mode == MODE_CLOCK) sync_finished(&s_clock_sync, time(NULL), synced);

    if (diag_should_upload_now()) {
        diag_set_stage("DIAG_UPLOAD");
        size_t dlen = diag_build_report_json(s_http_buf, sizeof(s_http_buf),
                                             ota_current_version(), s_mode, bat_v, bat_pct);
        if (dlen > 0 && gw_http_post_json(&s_net_cfg, "/api/v1/diag/report", s_http_buf)) {
            diag_ok = true;
            diag_clear_pending_upload();
        } else {
            diag_note_upload_failed();
        }
    }

    record_sync(&s_last_sync, gateway_ts, synced, posted, diag_ok);
    if (!report_only && gw_http_get(&s_net_cfg, "/api/v1/weather", s_http_buf, sizeof(s_http_buf))) {
        cJSON *w = cJSON_Parse(s_http_buf);
        if (w && cJSON_IsTrue(cJSON_GetObjectItem(w, "ok"))) {
            const char *city = cJSON_GetStringValue(cJSON_GetObjectItem(w, "city"));
            const char *desc = cJSON_GetStringValue(cJSON_GetObjectItem(w, "weather_text"));
            if (city) strncpy(s_weather_city, city, sizeof(s_weather_city) - 1);
            if (desc) strncpy(s_weather_desc, desc, sizeof(s_weather_desc) - 1);
            s_weather_temp = (float)cJSON_GetNumberValue(cJSON_GetObjectItem(w, "temp_c"));
            s_weather_min  = (float)cJSON_GetNumberValue(cJSON_GetObjectItem(w, "temp_min"));
            s_weather_max  = (float)cJSON_GetNumberValue(cJSON_GetObjectItem(w, "temp_max"));
            s_weather_code = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(w, "weather_code"));
            s_weather_valid = true;
        }
        if (w) cJSON_Delete(w);
    }
    wifi_disconnect();
    return report ? posted : synced;
}

static void update_ble_status_snapshot(float bat_v, uint8_t bat_pct, float temp_c, float hum_pct) {
    if (atomic_load(&s_dash_job.running)) return;
    cJSON *root = cJSON_CreateObject();
    if (!root) return;
    cJSON_AddStringToObject(root, "ver", ota_current_version());
    cJSON_AddStringToObject(root, "slot", ota_running_slot_label());
    cJSON_AddNumberToObject(root, "bat_v", (double)((int)(bat_v * 100.0f + 0.5f)) / 100.0);
    cJSON_AddNumberToObject(root, "bat_pct", (double)bat_pct);
    cJSON_AddBoolToObject(root, "chg", bsp_is_usb_powered());
    cJSON_AddNumberToObject(root, "temp_c", (double)((int)(temp_c * 10.0f + (temp_c >= 0 ? 0.5f : -0.5f))) / 10.0);
    cJSON_AddNumberToObject(root, "hum_pct", (double)((int)(hum_pct + 0.5f)));
    cJSON_AddNumberToObject(root, "mode", (double)s_mode);
    cJSON_AddNumberToObject(root, "nmod", (double)s_net_cfg.net_mode);
    cJSON_AddNumberToObject(root, "report_interval_minutes", status_reporting_minutes());
    char *core = cJSON_PrintUnformatted(root);
    if (s_last_sync.clock_ts) cJSON_AddNumberToObject(root, "clock_ts", s_last_sync.clock_ts);
    if (s_last_sync.telemetry_ts) cJSON_AddNumberToObject(root, "telemetry_ts", s_last_sync.telemetry_ts);
    if (s_last_sync.diag_ts) cJSON_AddNumberToObject(root, "diag_ts", s_last_sync.diag_ts);
    const char *act_ssid = wifi_active_ssid();
    cJSON_AddStringToObject(root, "ssid", act_ssid);
    cJSON *arr = cJSON_AddArrayToObject(root, "wifi_list");
    if (arr) {
        for (int i = 0; i < (int)s_net_cfg.wifi_count && i < MAX_WIFI_PROFILES; i++) {
            if (s_net_cfg.wifi_list[i].ssid[0]) {
                cJSON_AddItemToArray(arr, cJSON_CreateString(s_net_cfg.wifi_list[i].ssid));
            }
        }
    }
    char *js = cJSON_PrintUnformatted(root);
    ble_bridge_set_status_snapshot(js, core);
    cJSON_free(js);
    cJSON_free(core);
    cJSON_Delete(root);
}

static bool run_sync_assets_ui(void) {
    ensure_sd_mounted();
    char msg[48] = "";
    on_sync_progress(L("连接网关同步中...", "CONNECTING..."));
    dash_release_transport();
    int n_synced = gw_sync_all_assets(&s_net_cfg, msg, sizeof(msg), on_sync_progress);
    load_active_font();
    shelf_invalidate_cache();
    // Replaced text or a different font invalidates the previous page boundaries.
    s_book_history = (page_history_t){0};
    s_last_book_consumed = 0;
    dash_invalidate_cache(true, true);
    gfx_clear(s_fb, true);
    char mtag[12]; fmt_mode_tag(MODE_SETTINGS, mtag, sizeof(mtag));
    gfx_topbar_v2(s_fb, mtag, n_synced >= 0 ? L("同步完成", "SYNC OK") : L("同步失败", "SYNC FAIL"), n_synced >= 0 ? "OK" : "ERR");
    char done_s[48];
    if (n_synced >= 0) {
        snprintf(done_s, sizeof(done_s), L("已同步 %d 项", "Synced %d"), n_synced);
        gfx_text_ui_center(s_fb, 76, L("同步成功", "SYNC OK"), 16, true);
        gfx_text_ui_center(s_fb, 110, done_s, 16, true);
    } else {
        gfx_text_ui_center(s_fb, 76, L("同步失败", "SYNC FAIL"), 16, true);
        gfx_text_ui_center(s_fb, 110, msg, 16, true);
    }
    flush_screen(false, true);
    bsp_buttons_poll(2500);
    return n_synced >= 0;
}

static void run_ota_update_ui(float bat_v, uint8_t bat_pct, const char *expected) {
    ensure_sd_mounted();
    if (bat_v > 2.50f && bat_pct < 30 && !bsp_is_usb_powered()) {
        report_ota("failed", 0, "LOW BATTERY");
        gfx_clear(s_fb, true);
        gfx_topbar_v2(s_fb, "OTA", L("固件更新", "OTA UPDATE"), "LOW");
        gfx_text_ui_center(s_fb, 72, L("电量低于30%", "BAT < 30%"), 16, true);
        gfx_text_ui_center(s_fb, 108, L("请先充电升级", "CHARGE FIRST"), 16, true);
        flush_screen(false, true);
        bsp_buttons_poll(4000);
        return;
    }
    gfx_clear(s_fb, true);
    gfx_topbar_v2(s_fb, "OTA", L("固件更新", "OTA UPDATE"), ota_current_version());
    gfx_text_ui_center(s_fb, 84, L("检查新版本...", "CHECKING..."), 16, true);
    flush_screen(false, true);

    dash_release_transport();
    char ip[20] = "";
    ota_info_t info;
    wifi_retry_now();
    bool net_ok = wifi_connect_sta(&s_net_cfg, 8000, ip, sizeof(ip));
    bool via_ble = (net_ok && strcmp(ip, "BLE") == 0);
    if (!net_ok) {
        report_ota("failed", 0, "NETWORK");
        wifi_disconnect();
        gfx_clear(s_fb, true);
        gfx_topbar_v2(s_fb, "OTA", L("固件更新", "OTA UPDATE"), "NET");
        gfx_text_ui_center(s_fb, 84, L("请连接WiFi或蓝牙", "NEED WIFI/BLE"), 16, true);
        flush_screen(false, true);
        bsp_buttons_poll(3000);
        return;
    }
    if (via_ble && !bsp_sdcard_is_mounted()) {
        report_ota("failed", 0, "NO TF");
        wifi_disconnect();
        gfx_clear(s_fb, true);
        gfx_topbar_v2(s_fb, "OTA", L("固件更新", "OTA UPDATE"), "TF");
        gfx_text_ui_center(s_fb, 84, L("蓝牙升级需插TF卡", "BLE OTA NEED TF"), 16, true);
        flush_screen(false, true);
        bsp_buttons_poll(3000);
        return;
    }
    bool checked = ota_check_latest(&s_net_cfg, &info);
    if (!checked || !info.available) {
        report_ota("failed", 0, checked ? "NO FIRMWARE" : "CHECK FAILED");
        wifi_disconnect();
        gfx_clear(s_fb, true);
        gfx_topbar_v2(s_fb, "OTA", L("固件更新", "OTA UPDATE"), ota_current_version());
        gfx_text_ui_center(s_fb, 72, L("无可用固件", "NO OTA FILE"), 16, true);
        gfx_text_ui_center(s_fb, 106, L("树莓派上传", "Upload on Pi"), 16, true);
        flush_screen(false, true);
        bsp_buttons_poll(4000);
        return;
    }

    bool auto_confirm = expected && expected[0] && !strcmp(expected, info.version) && newer_version(info.version);
    if (expected && expected[0] && !auto_confirm) {
        report_ota("failed", 0, "VERSION CHANGED");
        wifi_disconnect();
        gfx_clear(s_fb, true);
        gfx_text_ui_center(s_fb, 86, L("请检查固件版本", "CHECK VERSION"), 16, true);
        flush_screen(false, true);
        bsp_buttons_poll(2500);
        return;
    }
    bool proceed = auto_confirm;
    if (!auto_confirm) {
        bool is_same = (strcmp(info.version, ota_current_version()) == 0);
        gfx_clear(s_fb, true);
        gfx_topbar_v2(s_fb, "OTA", L("固件更新", "OTA UPDATE"), via_ble ? "BLE" : ota_running_slot_label());
        char l1[40], l2[40], l3[40];
        snprintf(l1, sizeof(l1), "%s %s", L("当前", "CUR"), ota_current_version());
        snprintf(l2, sizeof(l2), "%s %s", L("最新", "NEW"), info.version);
        snprintf(l3, sizeof(l3), "%s %u KB", via_ble ? "BLE" : "WiFi", (unsigned)(info.size / 1024));
        gfx_text_ui_center(s_fb, 38, l1, 16, true);
        gfx_text_ui_center(s_fb, 66, l2, 16, true);
        gfx_text_ui_center(s_fb, 94, l3, 16, true);
        gfx_rect(s_fb, 12, 128, 176, 2, true, true);
        gfx_text_ui_center(s_fb, 142,
            is_same ? L("已是最新 长按重刷", "SAME: LONG FLASH")
                    : L("长按上键开始升级", "LONG BOOT: START"), 16, true);
        gfx_text_ui_center(s_fb, 170, via_ble ? L("蓝牙升级约1分钟", "BLE ~1 MIN") : L("短按取消", "SHORT: CANCEL"), 12, true);
        flush_screen(false, true);
        bsp_buttons_discard_boot_events();
        btn_event_t cev = bsp_buttons_poll(20000);
        if (cev == BTN_EV_BOOT_LONG) {
            bsp_buttons_wait_boot_release();
            proceed = true;
        }
    }
    if (!proceed) {
        report_ota("failed", 0, "CANCELLED");
        wifi_disconnect();
        return;
    }
    char ota_err[40] = "";
    bool ota_ok = via_ble
        ? ota_perform_update_ble(&s_net_cfg, &info, on_ota_progress, ota_err, sizeof(ota_err))
        : ota_perform_update(&s_net_cfg, &info, on_ota_progress, ota_err, sizeof(ota_err));
    wifi_disconnect();
    if (ota_ok) {
        report_ota("rebooting", 100, NULL);
        gfx_clear(s_fb, true);
        gfx_topbar_v2(s_fb, "OTA", L("升级成功", "OTA OK"), info.version);
        gfx_text_ui_center(s_fb, 76, L("校验成功", "VERIFIED OK"), 16, true);
        gfx_text_ui_center(s_fb, 110, L("正在重启...", "REBOOTING..."), 16, true);
        flush_screen(true, false);
        vTaskDelay(pdMS_TO_TICKS(800));
        bsp_sdcard_unmount();
        esp_restart();
    } else {
        report_ota("failed", 0, ota_err[0] ? ota_err : "UPDATE FAILED");
        diag_record_error("OTA", ota_err[0] ? ota_err : "FAIL");
        gfx_clear(s_fb, true);
        gfx_topbar_v2(s_fb, "OTA", L("升级失败", "OTA FAIL"), "ERR");
        gfx_text_ui_center(s_fb, 76, L("校验失败", "UPDATE FAIL"), 16, true);
        gfx_text_ui_center(s_fb, 110, ota_err[0] ? ota_err : "ERROR", 16, true);
        flush_screen(false, true);
        bsp_buttons_poll(5000);
    }
}

// ============================================================================
// Main Entry & 7-Mode Event Loop
// ============================================================================

static bool navigate_power_button(btn_event_t ev) {
    int prev_mode = s_mode;
    if (ev == BTN_EV_PWR_SHORT) {
        s_mode = next_enabled_mode(s_mode);
        s_bookshelf_open = (s_mode == MODE_BOOK);
        s_shelf_cursor = -1;
    } else if (ev == BTN_EV_PWR_DOUBLE || ev == BTN_EV_PWR_LONG) {
        s_mode = (ev == BTN_EV_PWR_LONG || s_mode == MODE_SETTINGS) ? MODE_CLOCK : MODE_SETTINGS;
        s_bookshelf_open = false;
    } else {
        return false;
    }
    s_shelf_scroll_cp = 0;
    if (prev_mode == MODE_DASHBOARD && s_mode != MODE_DASHBOARD) dash_cancel_fetch();
    if (prev_mode == MODE_PHOTO || s_mode == MODE_PHOTO) s_refresh_count = 0;
    return true;
}

static void enter_scheduled_sleep(uint64_t normal_seconds);

static void power_off_with_cover(bool local_button, uint16_t request_id) {
    s_is_locked = true;
    s_planned_sleep_s = 0;
    dash_cancel_fetch();
    bool cover_ok = show_standby_cover_screen();
    if (local_button) {
        bsp_buttons_wait_all_release();
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    dash_release_transport();
    if (!local_button) ble_bridge_ack_remote(request_id, cover_ok, cover_ok ? "applied" : "failed");
    ble_bridge_stop();
    // App "lock" is standby; the physical key combo remains an explicit power-off.
    if (!local_button) enter_scheduled_sleep(0);
    bsp_hard_power_off();
}

// Status wakes share the RTC timer with clock, slideshow and auto-lock deadlines.
// Preserve the remaining normal deadline when the report needs an earlier wake.
static void enter_scheduled_sleep(uint64_t normal_seconds) {
    bool wifi_reporting = s_net_cfg.net_mode != 2 && s_net_cfg.wifi_count > 0;
    unsigned report_seconds = wifi_reporting ? status_reporting_wait(time(NULL)) : 0;
    report_sleep_plan_t plan = report_sleep_plan((unsigned)normal_seconds, report_seconds, s_is_locked);
    s_report_only_wake = plan.report_only;
    s_normal_sleep_remaining_s = plan.normal_remaining;
    s_planned_sleep_s = plan.seconds;
    bsp_enter_deep_sleep(plan.seconds);
}

void app_main(void) {
    bsp_power_init(); // Latch VBAT (GPIO17 HIGH) immediately!
    (void)esp_task_wdt_add(NULL); // Subscribe main task to hardware 30s Watchdog!
    esp_reset_reason_t rst_reason = esp_reset_reason();
    esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    diag_init_on_boot(rst_reason, cause, s_mode);
    uint64_t wake_buttons = cause == ESP_SLEEP_WAKEUP_EXT1 ? esp_sleep_get_ext1_wakeup_status() : 0;
    bsp_buttons_init(wake_buttons, s_is_locked);
    if (rst_reason != ESP_RST_DEEPSLEEP) {
        s_last_notable_rst = (uint8_t)rst_reason;
        if (rst_reason == ESP_RST_TASK_WDT || rst_reason == ESP_RST_INT_WDT || rst_reason == ESP_RST_WDT) {
            s_wdt_reset_cnt++;
        }
    }
    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err == ESP_ERR_NVS_NO_FREE_PAGES || nvs_err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "Erasing NVS due to %s", esp_err_to_name(nvs_err));
        diag_logf("NVS_ERASE %d", (int)nvs_err);
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs_err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(nvs_err);
    diag_set_stage("SENSORS_INIT");
    bsp_sensors_init();
    net_cfg_load(&s_net_cfg);
    status_reporting_load();
    // Keep LED off during silent timer wakes to avoid unnecessary power drain and bedroom glare.
    bsp_led_set((cause != ESP_SLEEP_WAKEUP_TIMER) && s_net_cfg.led_en != 0);
    gfx_set_pref_font_px(s_net_cfg.book_font_px);

    float bat_v = bsp_battery_voltage();
    uint8_t bat_pct = fw_battery_ocv_pct(bat_v);
    status_reporting_set_battery(bat_pct, bsp_is_usb_powered());
    gfx_set_charging(bsp_is_usb_powered());
    if (bat_v > 2.50f && bat_v < 3.40f) {
        ESP_LOGW(TAG, "Battery critically low (%.2fV < 3.40V), graceful power-off", bat_v);
        gfx_clear(s_fb, true);
        gfx_topbar_v2(s_fb, "LOW", L("电量保护", "LOW BAT"), "0%");
        gfx_rect_thick(s_fb, 66, 40, 62, 32, 3, true);
        gfx_rect(s_fb, 128, 50, 6, 12, true, true);
        gfx_rect(s_fb, 73, 47, 6, 18, true, true);
        gfx_text_ui_center(s_fb, 86, L("电量过低 请充电", "LOW BATTERY"), 16, true);
        char vbuf[24];
        snprintf(vbuf, sizeof(vbuf), "%.2fV", bat_v);
        gfx_text_ui_center(s_fb, 114, vbuf, 16, true);
        gfx_text_ui_center(s_fb, 146, L("自动关机保护", "AUTO POWER OFF"), 16, true);
        flush_screen(true, false);
        vTaskDelay(pdMS_TO_TICKS(200));
        bsp_hard_power_off();
    }

    bool user_woke = (cause != ESP_SLEEP_WAKEUP_TIMER);
    btn_event_t wake_event = BTN_EV_NONE;
    ESP_LOGI(TAG, "Wake cause=%d rst=%d mode=%d idle=%lus/%um planned=%lus locked=%d",
             (int)cause, (int)rst_reason, s_mode, (unsigned long)s_idle_accum_s,
             (unsigned)s_net_cfg.lock_cover_min, (unsigned long)s_planned_sleep_s, (int)s_is_locked);
    if (cause == ESP_SLEEP_WAKEUP_TIMER && s_report_only_wake) {
        // Keep the retained e-paper image and reading state untouched during background reports.
        s_idle_accum_s += s_planned_sleep_s;
        if (status_reporting_due(time(NULL))) {
            float report_temp = 22.0f, report_humidity = 45.0f;
            read_env_safe(&report_temp, &report_humidity);
            sync_gateway_background(report_temp, report_humidity, bat_v, bat_pct, false, true);
        }
        wake_event = bsp_buttons_poll(0);
        if (wake_event == BTN_EV_NONE && !bsp_buttons_has_activity()) {
            enter_scheduled_sleep(s_is_locked ? 0 : s_normal_sleep_remaining_s);
        }
        // A real key press during a report becomes an ordinary interactive wake.
        user_woke = true;
        cause = ESP_SLEEP_WAKEUP_EXT1;
        wake_buttons = 0;
    }
    if (cause == ESP_SLEEP_WAKEUP_TIMER) {
        s_idle_accum_s += (s_planned_sleep_s > 0 ? s_planned_sleep_s : 60U);
        if (s_net_cfg.lock_cover_min > 0 && s_net_cfg.lock_cover_min != 255 && !s_is_locked &&
            s_idle_accum_s >= (uint32_t)s_net_cfg.lock_cover_min * 60U) {
            ESP_LOGI(TAG, "Idle %lus >= %um, auto-switching to standby lock cover",
                     (unsigned long)s_idle_accum_s, (unsigned)s_net_cfg.lock_cover_min);
            show_standby_cover_screen();
            s_is_locked = true;
            s_planned_sleep_s = 0;
            enter_scheduled_sleep(0);
        }
        if (s_mode == MODE_PHOTO && s_net_cfg.photo_interval_min > 0) {
            s_photo_idx++;
        }
    } else if (cause == ESP_SLEEP_WAKEUP_EXT1) {
        s_idle_accum_s = 0;
        bool was_locked = s_is_locked;
        s_is_locked = false;
        if (was_locked) s_refresh_count = 0;
        else if (wake_buttons & (1ULL << PIN_BTN_PWR)) {
            // Resolve the wake press before drawing or starting a dashboard request.
            wake_event = bsp_buttons_poll(50);
            if (navigate_power_button(wake_event)) {
                wake_event = BTN_EV_NONE;
            } else if (wake_event == BTN_EV_COMBO_LONG) {
                power_off_with_cover(true, 0);
            }
        }
    } else {
        s_idle_accum_s = 0;
        s_planned_sleep_s = 0;
        s_is_locked = false;
    }

    float temp_c = 22.0f, hum_pct = 45.0f;
    read_env_safe(&temp_c, &hum_pct);
    rtc_datetime_t dt = {.year = 2026, .month = 12, .day = 10, .weekday = 4, .hour = 15, .minute = 40, .second = 0};
    bsp_rtc_get_time(&dt);

    bool clock_sync_due = s_mode == MODE_CLOCK && sync_due(s_clock_sync, time(NULL));
    bool scheduled_sync = !user_woke && (s_net_cfg.ssid[0] || s_net_cfg.net_mode != 1) &&
                          (clock_sync_due || diag_should_upload_now() || status_reporting_due(time(NULL)));

    bool ble_started = false;
    uint16_t mode_receipt = 0;
    bool stay_awake = true;
    int idle_rounds = 0;
    uint32_t idle_wait_ms = 0;
    bool prev_ble_ready = ble_is_connected();
    while (stay_awake) {
        (void)esp_task_wdt_reset();
        bsp_rtc_get_time(&dt);
        dash_collect_result();

        // Keep telemetry + saved Wi-Fi list snapshot fresh for iPhone GET_STATUS queries
        update_ble_status_snapshot(bat_v, bat_pct, temp_c, hum_pct);

        bool browsing_shelf = s_mode == MODE_BOOK && s_bookshelf_open;
        displayed_book_t page = {0};
        switch (s_mode) {
            case MODE_CLOCK:     render_mode_clock(temp_c, hum_pct, bat_pct, &dt); break;
            case MODE_DASHBOARD: render_mode_dashboard(bat_pct, &dt); break;
            case MODE_VOICE:     render_mode_voice(bat_pct, &dt, NULL, NULL); break;
            case MODE_BOOK:      render_mode_book(bat_pct, &dt, &page); break;
            case MODE_VOCAB:     render_mode_vocab(bat_pct, &dt); break;
            case MODE_PHOTO:     render_mode_photo(bat_pct, &dt); break;
            case MODE_SETTINGS:  render_mode_settings(bat_pct, &dt); break;
        }

        bool photo_mode = s_mode == MODE_PHOTO;
        bool frame_ok = flush_screen(photo_mode, !photo_mode);
        ble_bridge_set_reading(frame_ok ? page.id : NULL, page.pos, page.total, page.used);
        if (mode_receipt) {
            ble_bridge_ack_remote(mode_receipt, frame_ok, frame_ok ? "applied" : "failed");
            mode_receipt = 0;
        }
        if (frame_ok) ota_confirm_boot_valid();
        // Start BLE before running any interactive due report so cold boot / user wake is responsive.
        if (user_woke && !ble_started && s_net_cfg.net_mode != 1 && !atomic_load(&s_dash_job.running)) {
            ble_started = ble_bridge_start();
            update_ble_status_snapshot(bat_v, bat_pct, temp_c, hum_pct);
        }
        // Active reading or a long USB/BLE session must not postpone a due report indefinitely,
        // but skip blocking the very first interactive frame right after cold boot.
        if ((!user_woke || idle_rounds > 0) &&
            s_net_cfg.net_mode != 2 && s_net_cfg.wifi_count && status_reporting_due(time(NULL)) &&
            !atomic_load(&s_dash_job.running)) {
            read_env_safe(&temp_c, &hum_pct);
            bat_v = bsp_battery_voltage();
            bat_pct = fw_battery_ocv_pct(bat_v);
            scheduled_sync = true;
        }
        // On a quiet wake, update the visible clock before attempting network I/O.
        if (scheduled_sync) {
            scheduled_sync = false;
            wake_event = bsp_buttons_poll(0);
            if (wake_event == BTN_EV_NONE && !bsp_buttons_has_activity()) {
                bool connected = sync_gateway_background(temp_c, hum_pct, bat_v, bat_pct, false, false);
                if (connected && s_mode == MODE_CLOCK) continue;
            }
        }
        if (s_mode == MODE_DASHBOARD && !dash_start_fetch(user_woke)) continue;

        // Short 120ms settle window on automatic timer wake (buttons wake immediately via EXT1);
        // smooth 1.1s horizontal scroll tick on long bookshelf titles;
        // 400ms BLE reverse-push polling slice while interactive BLE is enabled!
        uint32_t max_idle_ms = ((s_mode == MODE_CLOCK || s_mode == MODE_PHOTO) && !user_woke)
                               ? 120U : ((uint32_t)s_net_cfg.sleep_sec * 1000U);
        bool scrolling_shelf = browsing_shelf && s_shelf_scroll_cp < s_shelf_max_scroll;
        bool ble_listen = (user_woke && s_net_cfg.net_mode != 1);

        btn_event_t ev = wake_event;
        wake_event = BTN_EV_NONE;
        if (ev == BTN_EV_NONE && ((ble_listen && !scrolling_shelf) || s_mode == MODE_DASHBOARD)) {
            while (idle_wait_ms < max_idle_ms) {
                uint32_t slice = max_idle_ms - idle_wait_ms;
                if (slice > 400U) slice = 400U;
                ev = bsp_buttons_poll(slice);
                if (ev != BTN_EV_NONE) break;
                idle_wait_ms += slice;
                if (s_mode == MODE_DASHBOARD && dash_collect_result()) break;
                if (s_net_cfg.net_mode != 2 && s_net_cfg.wifi_count && status_reporting_due(time(NULL)) &&
                    !atomic_load(&s_dash_job.running)) break;
                if (!ble_listen) continue;

                // 1. Handle direct 0.5s BLE photo push from iPhone!
                bool set_sb = false;
                uint16_t photo_id;
                if (ble_bridge_take_pushed_photo(s_fb, &set_sb, &photo_id)) {
                    idle_wait_ms = 0;
                    s_idle_accum_s = 0;
                    ensure_sd_mounted();
                    bool saved = !set_sb;  // Display-only pushes also work without a card.
                    if (bsp_sdcard_is_mounted()) {
                        mkdir("/sdcard/photos", 0755);
                        if (!asset_write("/sdcard/photos/ble_push.epimg", s_fb, EPD_BUF_SIZE)) {
                            diag_record_error("SD", "BLE_PHOTO");
                        }
                        if (set_sb) saved = asset_write("/sdcard/photos/standby.epimg", s_fb, EPD_BUF_SIZE);
                    }
                    bool shown = flush_screen(true, false);
                    ble_bridge_ack_photo(photo_id, saved && shown);
                    continue;
                }

                // 2. Handle direct BLE Multi-Wi-Fi / Gateway config push (zero-hotspot setup!)
                ble_pushed_cfg_t pcfg;
                if (ble_bridge_take_pushed_cfg(&pcfg)) {
                    dash_release_transport();
                    idle_wait_ms = 0;
                    s_idle_accum_s = 0;
                    config_result_t result = config_apply(&s_net_cfg, &pcfg);
                    bool saved = result == CONFIG_SAVED;
                    const char *tip_hdr = L("保存失败", "SAVE FAILED");
                    const char *tip_sub = L("请重试", "RETRY");
                    if (!saved) {
                        ble_bridge_cfg_result(pcfg.request_id, false,
                                              result == CONFIG_INVALID ? "invalid" : "save_failed", true);
                    } else {
                        wifi_network_changed();
                        for (unsigned i = 0; i < sizeof(s_dash_cache) / sizeof(s_dash_cache[0]); i++) {
                            free(s_dash_cache[i].json);
                            s_dash_cache[i] = (dashboard_cache_t){0};
                        }
                        update_ble_status_snapshot(bat_v, bat_pct, temp_c, hum_pct);
                        ble_bridge_cfg_result(pcfg.request_id, true, "saved", false);
                        tip_hdr = L("配置已保存", "CONFIG SAVED");
                        tip_sub = s_net_cfg.ssid[0] ? s_net_cfg.ssid : "BLE";
                        const char *phase = "unverified";
                        bool ok = true;
                        if (s_net_cfg.net_mode != 2 && s_net_cfg.wifi_count) {
                            // Do not confirm a wrong password via another saved SSID or BLE.
                            app_net_cfg_t primary = s_net_cfg;
                            primary.wifi_count = 1;
                            primary.net_mode = 1;
                            ok = wifi_connect_for_sync(&primary, false, s_http_buf, sizeof(s_http_buf));
                            wifi_disconnect();
                            if (!ok) wifi_network_changed(); // normal selection may try fallback profiles
                            phase = ok ? "verified" : "unreachable";
                            tip_sub = ok ? L("网关连接成功", "GATEWAY OK") : L("网关连接失败", "CHECK NETWORK");
                            update_ble_status_snapshot(bat_v, bat_pct, temp_c, hum_pct);
                        }
                        ble_bridge_cfg_result(pcfg.request_id, ok, phase, true);
                    }
                    gfx_clear(s_fb, true);
                    gfx_topbar_v2(s_fb, "BLE", L("蓝牙配网", "BLE SETUP"), saved ? "OK" : "ERR");
                    gfx_text_ui_center(s_fb, 72, tip_hdr, 16, true);
                    gfx_text_ui_center(s_fb, 108, tip_sub, 16, true);
                    flush_screen(false, true);
                    vTaskDelay(pdMS_TO_TICKS(1400));
                    break;
                }

                // 3. Handle BLE reverse remote command from iPhone (lock / mode / desktop sticky note!)
                ble_remote_cmd_t rcmd;
                if (ble_bridge_take_remote_cmd(&rcmd)) {
                    idle_wait_ms = 0;
                    s_idle_accum_s = 0;
                    if (strcmp(rcmd.cmd, "lock") == 0) {
                        power_off_with_cover(false, rcmd.request_id);
                    } else if (strcmp(rcmd.cmd, "mode") == 0) {
                        if (rcmd.mode < 0 || rcmd.mode >= MODE_COUNT) {
                            ble_bridge_ack_remote(rcmd.request_id, false, "rejected");
                            continue;
                        }
                        int prev_mode = s_mode;
                        s_mode = rcmd.mode;
                        if (prev_mode == MODE_DASHBOARD && s_mode != MODE_DASHBOARD) dash_cancel_fetch();
                        mode_receipt = rcmd.request_id;
                        s_bookshelf_open = (s_mode == MODE_BOOK);
                        s_shelf_cursor = -1;
                        s_shelf_scroll_cp = 0;
                        if (prev_mode == MODE_PHOTO || s_mode == MODE_PHOTO) s_refresh_count = 0;
                        break;
                    } else if (strcmp(rcmd.cmd, "note") == 0) {
                        if (rcmd.pin && !save_pinned_note(rcmd.body)) {
                            ble_bridge_ack_remote(rcmd.request_id, false, "failed");
                            continue;
                        }
                        ensure_epf_font_loaded();
                        gfx_clear(s_fb, true);
                        gfx_topbar_v2(s_fb, "MSG", rcmd.title[0] ? rcmd.title : L("桌面便签", "NOTE"), rcmd.pin ? "PIN" : "BLE");
                        gfx_text_utf8_box(s_fb, 10, 30, 180, 146, rcmd.body[0] ? rcmd.body : "...", true);
                        gfx_hline(s_fb, 0, 180, EPD_WIDTH, true);
                        gfx_text_ui_center(s_fb, 184, rcmd.pin ? L("已固定至锁屏", "PINNED TO LOCK") : L("按任意键返回", "PRESS ANY KEY"), 12, true);
                        bool shown = flush_screen(true, true);
                        ble_bridge_ack_remote(rcmd.request_id, shown, shown ? "applied" : "failed");
                        continue;
                    } else if (strcmp(rcmd.cmd, "clear_note") == 0) {
                        if (!save_pinned_note("")) {
                            ble_bridge_ack_remote(rcmd.request_id, false, "failed");
                            continue;
                        }
                        gfx_clear(s_fb, true);
                        gfx_topbar_v2(s_fb, "MSG", L("桌面便签", "NOTE"), "OK");
                        gfx_text_ui_center(s_fb, 86, L("便签已清除", "NOTE CLEARED"), 16, true);
                        bool shown = flush_screen(false, true);
                        ble_bridge_ack_remote(rcmd.request_id, shown, shown ? "applied" : "failed");
                        vTaskDelay(pdMS_TO_TICKS(1000));
                        break;
                    } else if (strcmp(rcmd.cmd, "sync_status") == 0) {
                        read_env_safe(&temp_c, &hum_pct);
                        bat_v = bsp_battery_voltage();
                        bat_pct = bsp_battery_percent();
                        bool ok = sync_gateway_background(temp_c, hum_pct, bat_v, bat_pct, true, false);
                        update_ble_status_snapshot(bat_v, bat_pct, temp_c, hum_pct);
                        ble_bridge_ack_remote(rcmd.request_id, ok, ok ? "applied" : "failed");
                        continue;
                    } else if (strcmp(rcmd.cmd, "sync") == 0) {
                        bool ok = run_sync_assets_ui();
                        ble_bridge_ack_remote(rcmd.request_id, ok, ok ? "applied" : "failed");
                        s_refresh_count = 0;
                        break;
                    } else if (strcmp(rcmd.cmd, "ota") == 0) {
                        ble_bridge_ack_remote(rcmd.request_id, true, "checking");
                        s_remote_ota_id = rcmd.request_id;
                        run_ota_update_ui(bat_v, bat_pct, rcmd.version);
                        s_remote_ota_id = -1;
                        s_refresh_count = 0;
                        break;
                    } else {
                        ble_bridge_ack_remote(rcmd.request_id, false, "rejected");
                    }
                }

                // 4. Refresh topbar icon right when iPhone BLE connects/disconnects!
                bool cur_ble_ready = ble_is_connected();
                if (cur_ble_ready != prev_ble_ready) {
                    prev_ble_ready = cur_ble_ready;
                    idle_wait_ms = 0;
                    break;
                }
            }
            if (ev == BTN_EV_NONE && idle_wait_ms >= max_idle_ms) {
                s_idle_accum_s += (uint32_t)(max_idle_ms / 1000U);
                stay_awake = false;
            }
        } else if (ev == BTN_EV_NONE) {
            uint32_t wait_ms = idle_wait_ms < max_idle_ms ? max_idle_ms - idle_wait_ms : 0;
            if (scrolling_shelf && wait_ms > 1100U) wait_ms = 1100U;
            if (s_net_cfg.net_mode != 2 && s_net_cfg.wifi_count && !atomic_load(&s_dash_job.running)) {
                uint32_t report_wait_ms = status_reporting_wait(time(NULL)) * 1000U;
                if (report_wait_ms && report_wait_ms < wait_ms) wait_ms = report_wait_ms;
            }
            ev = bsp_buttons_poll(wait_ms);
            if (ev == BTN_EV_NONE) {
                idle_wait_ms += wait_ms;
                if (idle_wait_ms >= max_idle_ms) {
                    s_idle_accum_s += (uint32_t)(max_idle_ms / 1000U);
                    stay_awake = false;
                } else if (scrolling_shelf) {
                    s_shelf_scroll_cp += 2;
                    if (s_shelf_scroll_cp > s_shelf_max_scroll) s_shelf_scroll_cp = s_shelf_max_scroll;
                    continue;
                }
            }
        }
        if (ev != BTN_EV_NONE) {
            idle_rounds = 0;
            user_woke = true;
            idle_wait_ms = 0;
            s_idle_accum_s = 0;
        }
        if (ev == BTN_EV_NONE || navigate_power_button(ev)) {
            // Navigation and idle handling are complete.
        } else if (ev == BTN_EV_COMBO_LONG) {
            power_off_with_cover(true, 0);
        } else if (s_mode == MODE_CLOCK) {
            if (ev == BTN_EV_BOOT_DOUBLE) s_refresh_count = 0;
            else if (ev == BTN_EV_BOOT_LONG) {
                draw_clock_footer(L("正在同步天气时间...", "SYNCING..."));
                flush_screen(false, true);
                sync_gateway_background(temp_c, hum_pct, bat_v, bat_pct, true, false);
                continue;
            } else { read_env_safe(&temp_c, &hum_pct); bsp_rtc_get_time(&dt); }
        } else if (s_mode == MODE_DASHBOARD) {
            if (ev == BTN_EV_BOOT_DOUBLE) {
                bool was_mijia = s_dash_sub == 2;
                s_dash_sub = (s_dash_sub + 1) % 4;
                if (was_mijia != (s_dash_sub == 2)) dash_cancel_fetch();
            } else if (ev == BTN_EV_BOOT_SHORT && s_dash_sub == 1) s_host_idx++;
            else if (ev == BTN_EV_BOOT_SHORT && s_dash_sub == 2 && s_mijia_cnt > 0) {
                s_mijia_sel = (s_mijia_sel + 1) % s_mijia_cnt;
            } else if (ev == BTN_EV_BOOT_LONG && s_dash_sub != 2) {
                dash_release_transport();
                wifi_retry_now();
                dash_invalidate_cache(true, false);
            } else if (ev == BTN_EV_BOOT_LONG && s_dash_sub == 2 && s_mijia_cnt > 0 && s_mijia_dids[s_mijia_sel][0]) {
                dash_release_transport();
                char ip[20] = "";
                if (wifi_connect_sta(&s_net_cfg, 5000, ip, sizeof(ip))) {
                    char payload[96];
                    snprintf(payload, sizeof(payload), "{\"did\":\"%s\",\"power\":%s}",
                             s_mijia_dids[s_mijia_sel], s_mijia_on[s_mijia_sel] ? "false" : "true");
                    gw_http_post_json(&s_net_cfg, "/api/v1/dashboard/mijia/toggle", payload);
                    wifi_disconnect();
                }
                dash_invalidate_cache(false, true);
            }
        } else if (s_mode == MODE_VOICE) {
            if (ev == BTN_EV_BOOT_SHORT) handle_voice_ptt(bat_pct, &dt, true);
            else if (ev == BTN_EV_BOOT_LONG) handle_voice_ptt(bat_pct, &dt, false);
            else if (ev == BTN_EV_BOOT_DOUBLE) {
                s_voice_page_off = s_voice_next;
            }
        } else if (s_mode == MODE_BOOK) {
            int nb = shelf_ensure_loaded();
            if (nb > 0) {
                if (s_book_idx >= nb) s_book_idx = 0;
                if (s_bookshelf_open) {
                    if (s_shelf_cursor < 0) s_shelf_cursor = s_book_idx;
                    if (s_shelf_cursor >= nb) s_shelf_cursor = 0;
                    if (ev == BTN_EV_BOOT_SHORT || ev == BTN_EV_BOOT_DOUBLE) {
                        int step = ev == BTN_EV_BOOT_SHORT ? 1 : -1;
                        s_shelf_cursor = (s_shelf_cursor + nb + step) % nb;
                        s_shelf_scroll_cp = 0;
                    } else if (ev == BTN_EV_BOOT_LONG) {
                        s_book_idx = s_shelf_cursor;
                        book_save_last_id(s_shelf_items[s_book_idx].id);
                        s_bookshelf_open = false;
                        s_shelf_scroll_cp = 0;
                        s_book_history = (page_history_t){0};
                    }
                } else {
                    const char *bid = s_shelf_items[s_book_idx].id;
                    long pos = book_load_pos(bid);
                    if (ev == BTN_EV_BOOT_SHORT && s_last_book_consumed > 0) {
                        if (book_save_pos(bid, pos + (long)s_last_book_consumed)) {
                            page_remember(&s_book_history, pos);
                        }
                    } else if (ev == BTN_EV_BOOT_DOUBLE) {
                        long prev = page_previous(&s_book_history);
                        if (prev >= 0) {
                            if (!book_save_pos(bid, prev)) page_remember(&s_book_history, prev);
                        } else if (pos > 0) {
                            book_save_pos(bid, book_prev_utf8_offset(bid, pos));
                        }
                    } else if (ev == BTN_EV_BOOT_LONG) {
                        s_shelf_cursor = s_book_idx;
                        s_shelf_scroll_cp = 0;
                        s_bookshelf_open = true;
                        shelf_invalidate_cache(); // Refresh reading % on bookshelf
                    }
                }
            }
        } else if (s_mode == MODE_VOCAB) {
            if (ev == BTN_EV_BOOT_LONG) speak_current_vocab_word();
            else if (ev == BTN_EV_BOOT_SHORT) {
                if (s_vocab_masked) s_vocab_masked = false;
                else { vocab_advance_next(); s_vocab_masked = true; }
            } else if (ev == BTN_EV_BOOT_DOUBLE) {
                vocab_card_t vc = {0};
                int vtot = 1;
                load_vocab_card(s_vocab_idx, &vc, &vtot);
                vocab_mark_mastered(vc.word);
                vocab_advance_next();
                s_vocab_masked = true;
            }
        } else if (s_mode == MODE_PHOTO) {
            if (ev == BTN_EV_BOOT_SHORT) s_photo_idx++;
            else if (ev == BTN_EV_BOOT_DOUBLE) s_photo_overlay = !s_photo_overlay;
            else if (ev == BTN_EV_BOOT_LONG && bsp_sdcard_is_mounted()) {
                if (!asset_write("/sdcard/photos/standby.epimg", s_fb, EPD_BUF_SIZE)) {
                    diag_record_error("SD", "STANDBY");
                }
            }
        } else if (s_mode == MODE_SETTINGS) {
            if (ev == BTN_EV_BOOT_SHORT) {
                move_setting(1);
            } else if (ev == BTN_EV_BOOT_DOUBLE) {
                move_setting(-1);
            } else if (ev == BTN_EV_BOOT_LONG) {
                dash_release_transport();
                int idx = selected_setting();
                if (idx == 0) {
                    // Never invert QR code so mobile cameras scan reliably!
                    if (!s_net_cfg.ssid[0]) {
                        render_qr_screen("WIFI:T:nopass;S:ePaper-Setup;;", "AP: ePaper-Setup", "http://192.168.4.1");
                        flush_screen(true, false);
                        wifi_start_portal_blocking(&s_net_cfg, 300);
                        bsp_sdcard_unmount();
                        esp_restart();
                    } else {
                        render_qr_screen(s_net_cfg.gateway_url, s_net_cfg.gateway_url, L("长按BOOT重配网", "Long BOOT: Re-WiFi"));
                        flush_screen(true, false);
                        bsp_buttons_discard_boot_events();
                        if (bsp_buttons_poll(20000) == BTN_EV_BOOT_LONG) {
                            render_qr_screen("WIFI:T:nopass;S:ePaper-Setup;;", "AP: ePaper-Setup", "http://192.168.4.1");
                            flush_screen(true, false);
                            wifi_start_portal_blocking(&s_net_cfg, 300);
                            bsp_sdcard_unmount();
                            esp_restart();
                        }
                    }
                } else if (idx == 1) {
                    run_sync_assets_ui();
                } else if (idx == 2) {
                    app_net_cfg_t prev_cfg = s_net_cfg;
                    s_net_cfg.net_mode = (prev_cfg.net_mode + 1) % 3;
                    if (!net_cfg_save(&s_net_cfg)) {
                        s_net_cfg = prev_cfg;
                        diag_record_error("NVS", "NET_MODE");
                        continue;
                    }
                    wifi_network_changed();
                    if (s_net_cfg.net_mode == 1) ble_bridge_stop();
                    else ble_bridge_start();
                } else if (idx == 3) {
                    app_net_cfg_t prev_cfg = s_net_cfg;
                    s_net_cfg.lang = s_net_cfg.lang ? 0 : 1;
                    if (!net_cfg_save(&s_net_cfg)) { s_net_cfg = prev_cfg; diag_record_error("NVS", "LANG"); continue; }
                } else if (idx == 4) {
                    app_net_cfg_t prev_cfg = s_net_cfg;
                    s_net_cfg.topbar_on = s_net_cfg.topbar_on ? 0 : 1;
                    if (!net_cfg_save(&s_net_cfg)) { s_net_cfg = prev_cfg; diag_record_error("NVS", "TOPBAR"); continue; }
                } else if (idx == 5) {
                    app_net_cfg_t prev_cfg = s_net_cfg;
                    s_net_cfg.dark_mode = s_net_cfg.dark_mode ? 0 : 1;
                    if (!net_cfg_save(&s_net_cfg)) { s_net_cfg = prev_cfg; diag_record_error("NVS", "DARK"); continue; }
                    s_refresh_count = 0; // Full refresh for clean polarity switch
                } else if (idx == 6) {
                    app_net_cfg_t prev_cfg = s_net_cfg;
                    s_net_cfg.rotation = (s_net_cfg.rotation + 1) % 4;
                    if (!net_cfg_save(&s_net_cfg)) { s_net_cfg = prev_cfg; diag_record_error("NVS", "ROT"); continue; }
                    s_refresh_count = 0; // Full refresh on rotation change
                } else if (idx == 7) {
                    app_net_cfg_t prev_cfg = s_net_cfg;
                    s_net_cfg.book_font_px = (s_net_cfg.book_font_px == 16) ? 20 : ((s_net_cfg.book_font_px == 20) ? 24 : 16);
                    if (!net_cfg_save(&s_net_cfg)) { s_net_cfg = prev_cfg; diag_record_error("NVS", "FONT_PX"); continue; }
                    load_active_font();
                } else if (idx == 8) {
                    app_net_cfg_t prev_cfg = s_net_cfg;
                    cycle_font_family();
                    if (!net_cfg_save(&s_net_cfg)) {
                        s_net_cfg = prev_cfg;
                        load_active_font();
                        diag_record_error("NVS", "FONT_FAM");
                        continue;
                    }
                    show_font_preview();
                } else if (idx == 9) {
                    app_net_cfg_t prev_cfg = s_net_cfg;
                    s_net_cfg.vocab_deck = (s_net_cfg.vocab_deck + 1) % 8;
                    if (!net_cfg_save(&s_net_cfg)) { s_net_cfg = prev_cfg; diag_record_error("NVS", "VOCAB"); continue; }
                    s_vocab_idx = 0;
                    s_vocab_masked = true;
                    // Immediately fetch the newly selected vocab deck (~1.5s) if TF card & net available!
                    ensure_sd_mounted();
                    if (bsp_sdcard_is_mounted() && (s_net_cfg.ssid[0] || s_net_cfg.net_mode != 1)) {
                        char stage[40];
                        snprintf(stage, sizeof(stage), "%s %s...", L("同步词库", "SYNC"),
                                 s_net_cfg.lang == 0 ? VOCAB_DECK_ZH[s_net_cfg.vocab_deck] : VOCAB_DECK_EN[s_net_cfg.vocab_deck]);
                        on_sync_progress(stage);
                        char ip[20] = "";
                        if (wifi_connect_sta(&s_net_cfg, 6000, ip, sizeof(ip))) {
                            mkdir("/sdcard/vocab", 0755);
                            char vapi[64];
                            snprintf(vapi, sizeof(vapi), "/api/v1/vocab/deck?deck=%s", VOCAB_DECK_IDS[s_net_cfg.vocab_deck]);
                            gw_http_download_file(&s_net_cfg, vapi, "/sdcard/vocab/deck.json");
                            wifi_disconnect();
                        }
                    }
                } else if (idx == 10) {
                    app_net_cfg_t prev_cfg = s_net_cfg;
                    s_net_cfg.refresh_min = (s_net_cfg.refresh_min == 1) ? 5 : ((s_net_cfg.refresh_min == 5) ? 15 : 1);
                    if (!net_cfg_save(&s_net_cfg)) { s_net_cfg = prev_cfg; diag_record_error("NVS", "REF_MIN"); continue; }
                } else if (idx == 11) {
                    app_net_cfg_t prev_cfg = s_net_cfg;
                    s_net_cfg.night_saver = s_net_cfg.night_saver ? 0 : 1;
                    if (!net_cfg_save(&s_net_cfg)) { s_net_cfg = prev_cfg; diag_record_error("NVS", "NIGHT"); continue; }
                } else if (idx == 12) {
                    app_net_cfg_t prev_cfg = s_net_cfg;
                    s_net_cfg.sleep_sec = (s_net_cfg.sleep_sec == 15) ? 30 : ((s_net_cfg.sleep_sec == 30) ? 60 : ((s_net_cfg.sleep_sec == 60) ? 180 : 15));
                    if (!net_cfg_save(&s_net_cfg)) { s_net_cfg = prev_cfg; diag_record_error("NVS", "SLEEP_S"); continue; }
                } else if (idx == 13) {
                    app_net_cfg_t prev_cfg = s_net_cfg;
                    s_net_cfg.lock_cover_min = (s_net_cfg.lock_cover_min == 0) ? 255 :
                                               ((s_net_cfg.lock_cover_min == 255) ? 1 :
                                               ((s_net_cfg.lock_cover_min == 1) ? 5 :
                                               ((s_net_cfg.lock_cover_min == 5) ? 15 :
                                               ((s_net_cfg.lock_cover_min == 15) ? 30 :
                                               ((s_net_cfg.lock_cover_min == 30) ? 60 : 0)))));
                    if (!net_cfg_save(&s_net_cfg)) { s_net_cfg = prev_cfg; diag_record_error("NVS", "LOCK_M"); continue; }
                } else if (idx == 14) {
                    app_net_cfg_t prev_cfg = s_net_cfg;
                    s_net_cfg.volume_pct = (s_net_cfg.volume_pct == 0) ? 40 : ((s_net_cfg.volume_pct == 40) ? 70 : ((s_net_cfg.volume_pct == 70) ? 100 : 0));
                    if (!net_cfg_save(&s_net_cfg)) { s_net_cfg = prev_cfg; diag_record_error("NVS", "VOL"); continue; }
                    if (s_net_cfg.volume_pct > 0) bsp_audio_play_test_beep(s_net_cfg.volume_pct);
                } else if (idx == 15) {
                    app_net_cfg_t prev_cfg = s_net_cfg;
                    s_net_cfg.led_en = s_net_cfg.led_en ? 0 : 1;
                    if (!net_cfg_save(&s_net_cfg)) { s_net_cfg = prev_cfg; diag_record_error("NVS", "LED"); continue; }
                    bsp_led_set(s_net_cfg.led_en != 0);
                } else if (idx == 16) {
                    s_refresh_count = 0;
                } else if (idx == 17) {
                    run_ota_update_ui(bat_v, bat_pct, NULL);
                } else if (idx == 18) {
                    ensure_sd_mounted();
                    uint8_t mac[6]; esp_read_mac(mac, ESP_MAC_WIFI_STA);
                    gfx_clear(s_fb, true);
                    gfx_topbar_v2(s_fb, "INF", L("关于本机", "ABOUT"), ota_current_version());
                    char l[64];
                    if (wifi_last_link_ok() && wifi_last_rssi() < 0) {
                        snprintf(l, sizeof(l), "%s %.2fV %u%% %ddB", L("电池", "BAT"), bat_v, (unsigned)bat_pct, (int)wifi_last_rssi());
                    } else {
                        snprintf(l, sizeof(l), "%s %.2fV %u%%", L("电池", "BAT"), bat_v, (unsigned)bat_pct);
                    }
                    gfx_text_ui(s_fb, 6, 28, l, 16, true);
                    if (s_wdt_reset_cnt > 0) {
                        snprintf(l, sizeof(l), "%s %s(%u)", L("重启", "RST"), reset_reason_label(s_last_notable_rst), (unsigned)s_wdt_reset_cnt);
                    } else {
                        snprintf(l, sizeof(l), "%s %s", L("重启", "RST"), reset_reason_label(s_last_notable_rst));
                    }
                    gfx_text_ui(s_fb, 6, 52, l, 16, true);
                    snprintf(l, sizeof(l), "%s %uK TF:%s", L("内存", "RAM"),
                             (unsigned)(esp_get_free_heap_size() / 1024),
                             bsp_sdcard_is_mounted() ? L("已挂载", "OK") : L("未插入", "NO"));
                    gfx_text_ui(s_fb, 6, 76, l, 16, true);
                    snprintf(l, sizeof(l), "MAC %02X:%02X:%02X:%02X:%02X:%02X", mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]);
                    gfx_text_ui(s_fb, 6, 106, l, 12, true);
                    gfx_text_ui(s_fb, 6, 128, s_net_cfg.gateway_url, 12, true);
                    snprintf(l, sizeof(l), "%s %s[%s] WDT30s", L("固件", "FW"), ota_current_version(), ota_running_slot_label());
                    gfx_text_ui(s_fb, 6, 156, l, 16, true);
                    flush_screen(false, true);
                    bsp_buttons_poll(8000);
                }
            }
        }
        if (++idle_rounds > 200) stay_awake = false;
    }

    bsp_rtc_get_time(&dt);
    uint64_t sleep_s = 0;
    if (s_mode == MODE_CLOCK) {
        int interval_m = s_net_cfg.refresh_min;
        if (s_net_cfg.night_saver && dt.hour >= 0 && dt.hour < 7 && interval_m < 15) {
            interval_m = 15;
        }
        sleep_s = fw_clock_sleep_seconds(interval_m, dt.second);
    } else if (s_mode == MODE_PHOTO && s_net_cfg.photo_interval_min > 0) {
        sleep_s = (uint64_t)s_net_cfg.photo_interval_min * 60ULL;
    }

    dash_cancel_fetch();
    // Idle N minutes (or immediate on sleep when lock_cover_min == 255) auto-switch to standby lock cover.
    // Always honor user's explicit AutoLock setting (set AutoLock=OFF if you want desk clock forever).
    if (s_net_cfg.lock_cover_min == 255 && !s_is_locked) {
        show_standby_cover_screen();
        s_is_locked = true;
        s_planned_sleep_s = 0;
        dash_release_transport();
        ble_bridge_stop();
        enter_scheduled_sleep(0);
    } else if (s_net_cfg.lock_cover_min > 0 && s_net_cfg.lock_cover_min != 255 && !s_is_locked) {
        uint64_t lock_target_s = (uint64_t)s_net_cfg.lock_cover_min * 60ULL;
        if (s_idle_accum_s >= lock_target_s) {
            show_standby_cover_screen();
            s_is_locked = true;
            s_planned_sleep_s = 0;
            dash_release_transport();
            ble_bridge_stop();
            enter_scheduled_sleep(0);
        }
        uint64_t remain_s = lock_target_s - s_idle_accum_s;
        if (sleep_s == 0 || sleep_s > remain_s) {
            sleep_s = remain_s;
        }
    }
    s_planned_sleep_s = (uint32_t)sleep_s;
    diag_set_stage("DEEP_SLEEP");
    diag_logf("SLEEP %us idle=%us", (unsigned)sleep_s, (unsigned)s_idle_accum_s);
    dash_release_transport();
    ble_bridge_stop();
    enter_scheduled_sleep(sleep_s);
}
