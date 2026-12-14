#pragma once
#include "wifi_portal.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    bool available;
    char version[24];
    size_t size;
    char sha256[65];
    char notes[96];
} ota_info_t;

typedef void (*ota_progress_cb_t)(int pct, const char *stage);

const char *ota_current_version(void);
const char *ota_running_slot_label(void);
void ota_confirm_boot_valid(void);

bool ota_check_latest(const app_net_cfg_t *cfg, ota_info_t *out);
bool ota_perform_update(const app_net_cfg_t *cfg, const ota_info_t *info,
                        ota_progress_cb_t progress_cb, char *err_out, size_t err_len);
bool ota_perform_update_ble(const app_net_cfg_t *cfg, const ota_info_t *info,
                            ota_progress_cb_t progress_cb, char *err_out, size_t err_len);
