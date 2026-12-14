#pragma once
#include "esp_sleep.h"
#include "esp_system.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Lightweight RTC_NOINIT_ATTR crash & diagnostic blackbox (~1 KB in RTC Slow RAM).
// Survives Deep Sleep, Task/Interrupt WDT resets, and Software Panics!

void diag_init_on_boot(esp_reset_reason_t rst, esp_sleep_wakeup_cause_t wake, int mode);
void diag_set_stage(const char *stage);
void diag_logf(const char *fmt, ...);
void diag_record_error(const char *tag, const char *detail);

bool diag_has_pending_upload(void);
bool diag_should_upload_now(void);
void diag_note_upload_failed(void);
void diag_clear_pending_upload(void);
uint16_t diag_get_wdt_count(void);
uint16_t diag_get_panic_count(void);
const char *diag_get_crash_stage(void);
const char *diag_rst_name(esp_reset_reason_t rst);

// Builds compact JSON diagnostic payload (suitable for POST /api/v1/diag/report)
size_t diag_build_report_json(char *out, size_t out_cap, const char *fw_ver,
                              int mode, float bat_v, uint8_t bat_pct);
