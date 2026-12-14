#include "diag_log.h"
#include "cJSON.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static const char *TAG = "diag_log";

#define DIAG_MAGIC    0xD1A6B056U
#define DIAG_RING_CAP 20
#define DIAG_LINE_LEN 44

typedef struct {
    uint32_t magic;
    uint32_t boot_seq;
    uint16_t wdt_count;
    uint16_t panic_count;
    uint8_t  pending_upload;
    uint8_t  upload_fail_cnt;
    uint32_t next_upload_seq;
    uint8_t  last_rst;
    uint8_t  last_wake;
    uint8_t  last_mode;
    char     last_stage[24];
    char     crash_stage[24];
    uint16_t write_idx;
    uint16_t count;
    char     entries[DIAG_RING_CAP][DIAG_LINE_LEN];
} diag_rtc_box_t;

// RTC_NOINIT_ATTR survives WDT resets, panics, and Deep Sleep (reset only on true cold power loss)
RTC_NOINIT_ATTR static diag_rtc_box_t s_box;

const char *diag_rst_name(esp_reset_reason_t rst) {
    switch (rst) {
        case ESP_RST_POWERON:   return "POWERON";
        case ESP_RST_SW:        return "SW";
        case ESP_RST_PANIC:     return "PANIC";
        case ESP_RST_INT_WDT:   return "INT_WDT";
        case ESP_RST_TASK_WDT:  return "TASK_WDT";
        case ESP_RST_WDT:       return "WDT";
        case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";
        case ESP_RST_BROWNOUT:  return "BROWNOUT";
        case ESP_RST_USB:       return "USB";
        default:                return "OTHER";
    }
}

static void ring_push(const char *msg) {
    if (!msg || !msg[0]) return;
    uint16_t idx = s_box.write_idx % DIAG_RING_CAP;
    snprintf(s_box.entries[idx], DIAG_LINE_LEN, "#%lu %s", (unsigned long)s_box.boot_seq, msg);
    s_box.write_idx = (uint16_t)((idx + 1) % DIAG_RING_CAP);
    if (s_box.count < DIAG_RING_CAP) s_box.count++;
}

void diag_init_on_boot(esp_reset_reason_t rst, esp_sleep_wakeup_cause_t wake, int mode) {
    bool cold = (s_box.magic != DIAG_MAGIC || rst == ESP_RST_POWERON);
    if (cold) {
        memset(&s_box, 0, sizeof(s_box));
        s_box.magic = DIAG_MAGIC;
        strncpy(s_box.last_stage, "COLD_BOOT", sizeof(s_box.last_stage) - 1);
    }
    s_box.boot_seq++;
    s_box.last_wake = (uint8_t)wake;
    s_box.last_mode = (uint8_t)mode;

    bool is_wdt = (rst == ESP_RST_TASK_WDT || rst == ESP_RST_INT_WDT || rst == ESP_RST_WDT);
    bool is_crash = (rst == ESP_RST_PANIC || rst == ESP_RST_BROWNOUT);
    if (is_wdt || is_crash) {
        if (is_wdt) s_box.wdt_count++;
        else        s_box.panic_count++;
        s_box.last_rst = (uint8_t)rst;
        strncpy(s_box.crash_stage, s_box.last_stage[0] ? s_box.last_stage : "UNKNOWN",
                sizeof(s_box.crash_stage) - 1);
        s_box.crash_stage[sizeof(s_box.crash_stage) - 1] = 0;
        s_box.pending_upload = 1;
        s_box.upload_fail_cnt = 0;
        s_box.next_upload_seq = 0;
        char buf[36];
        snprintf(buf, sizeof(buf), "CRASH %s @%s", diag_rst_name(rst), s_box.crash_stage);
        ring_push(buf);
        ESP_LOGW(TAG, "Recovered from %s at stage=%s (wdt=%u panic=%u)",
                 diag_rst_name(rst), s_box.crash_stage,
                 (unsigned)s_box.wdt_count, (unsigned)s_box.panic_count);
    } else {
        if (rst != ESP_RST_DEEPSLEEP) {
            s_box.last_rst = (uint8_t)rst;
        }
        char buf[36];
        snprintf(buf, sizeof(buf), "WAKE %s c=%d m=%d", diag_rst_name(rst), (int)wake, mode);
        ring_push(buf);
    }
    diag_set_stage("BOOT_INIT");
}

void diag_set_stage(const char *stage) {
    if (!stage || s_box.magic != DIAG_MAGIC) return;
    strncpy(s_box.last_stage, stage, sizeof(s_box.last_stage) - 1);
    s_box.last_stage[sizeof(s_box.last_stage) - 1] = 0;
}

void diag_logf(const char *fmt, ...) {
    if (s_box.magic != DIAG_MAGIC) return;
    char buf[38];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    ring_push(buf);
}

void diag_record_error(const char *tag, const char *detail) {
    if (s_box.magic != DIAG_MAGIC) return;
    char buf[38];
    snprintf(buf, sizeof(buf), "ERR %s:%s", tag ? tag : "?", detail ? detail : "");
    ring_push(buf);
    s_box.pending_upload = 1;
    s_box.upload_fail_cnt = 0;
    s_box.next_upload_seq = 0;
}

bool diag_has_pending_upload(void) {
    return (s_box.magic == DIAG_MAGIC && s_box.pending_upload != 0);
}

bool diag_should_upload_now(void) {
    if (!diag_has_pending_upload()) return false;
    return s_box.boot_seq >= s_box.next_upload_seq;
}

void diag_note_upload_failed(void) {
    if (s_box.magic != DIAG_MAGIC) return;
    if (s_box.upload_fail_cnt < 255) s_box.upload_fail_cnt++;
    // Back off 15 wake cycles (or 30 after repeated failures) so offline/away never stalls every wake
    uint32_t backoff = (s_box.upload_fail_cnt >= 3) ? 30U : 15U;
    s_box.next_upload_seq = s_box.boot_seq + backoff;
}

void diag_clear_pending_upload(void) {
    if (s_box.magic == DIAG_MAGIC) {
        s_box.pending_upload = 0;
        s_box.upload_fail_cnt = 0;
        s_box.next_upload_seq = 0;
    }
}

uint16_t diag_get_wdt_count(void) {
    return (s_box.magic == DIAG_MAGIC) ? s_box.wdt_count : 0;
}

uint16_t diag_get_panic_count(void) {
    return (s_box.magic == DIAG_MAGIC) ? s_box.panic_count : 0;
}

const char *diag_get_crash_stage(void) {
    return (s_box.magic == DIAG_MAGIC) ? s_box.crash_stage : "";
}

size_t diag_build_report_json(char *out, size_t out_cap, const char *fw_ver,
                              int mode, float bat_v, uint8_t bat_pct) {
    if (!out || out_cap < 64) return 0;
    cJSON *root = cJSON_CreateObject();
    if (!root) return 0;

    cJSON_AddStringToObject(root, "fw_ver", fw_ver ? fw_ver : "unknown");
    cJSON_AddNumberToObject(root, "rst_reason", (int)s_box.last_rst);
    cJSON_AddStringToObject(root, "rst_name", diag_rst_name((esp_reset_reason_t)s_box.last_rst));
    cJSON_AddNumberToObject(root, "wake_cause", (int)s_box.last_wake);
    cJSON_AddNumberToObject(root, "boot_seq", (double)s_box.boot_seq);
    cJSON_AddNumberToObject(root, "wdt_count", (int)s_box.wdt_count);
    cJSON_AddNumberToObject(root, "panic_count", (int)s_box.panic_count);
    cJSON_AddStringToObject(root, "crash_stage", s_box.crash_stage);
    cJSON_AddStringToObject(root, "last_stage", s_box.last_stage);
    cJSON_AddNumberToObject(root, "mode", mode);
    cJSON_AddNumberToObject(root, "bat_v", (double)((int)(bat_v * 100.0f + 0.5f)) / 100.0);
    cJSON_AddNumberToObject(root, "bat_pct", (int)bat_pct);
    cJSON_AddNumberToObject(root, "heap_free", (double)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    cJSON_AddNumberToObject(root, "psram_free", (double)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    cJSON *arr = cJSON_AddArrayToObject(root, "events");
    if (arr && s_box.count > 0) {
        uint16_t cnt = (s_box.count > DIAG_RING_CAP) ? DIAG_RING_CAP : s_box.count;
        uint16_t start = (uint16_t)((s_box.write_idx + DIAG_RING_CAP - cnt) % DIAG_RING_CAP);
        for (uint16_t i = 0; i < cnt; i++) {
            uint16_t idx = (uint16_t)((start + i) % DIAG_RING_CAP);
            cJSON_AddItemToArray(arr, cJSON_CreateString(s_box.entries[idx]));
        }
    }

    bool ok = cJSON_PrintPreallocated(root, out, (int)out_cap, false);
    cJSON_Delete(root);
    return ok ? strlen(out) : 0;
}
