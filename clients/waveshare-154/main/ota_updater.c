#include "ota_updater.h"
#include "ble_bridge.h"
#include "cJSON.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "mbedtls/sha256.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "ota_updater";

const char *ota_current_version(void) {
    return esp_app_get_description()->version;
}

const char *ota_running_slot_label(void) {
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (!running) return "?";
    if (running->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0) return "A";
    if (running->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1) return "B";
    return "F";
}

void ota_confirm_boot_valid(void) {
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (!running) return;
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    if (esp_ota_get_state_partition(running, &state) == ESP_OK) {
        if (state == ESP_OTA_IMG_PENDING_VERIFY) {
            if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
                ESP_LOGI(TAG, "OTA boot verified on slot %s (%s) — rollback canceled!",
                         ota_running_slot_label(), running->label);
            } else {
                ESP_LOGE(TAG, "Failed to mark OTA app valid!");
            }
        }
    }
}

bool ota_check_latest(const app_net_cfg_t *cfg, ota_info_t *out) {
    if (!cfg || !out) return false;
    memset(out, 0, sizeof(*out));
    char buf[1024] = {0};
    if (!gw_http_get(cfg, "/api/v1/ota/latest", buf, sizeof(buf))) {
        return false;
    }
    cJSON *root = cJSON_Parse(buf);
    if (!root) return false;
    out->available = cJSON_IsTrue(cJSON_GetObjectItem(root, "available"));
    const char *ver = cJSON_GetStringValue(cJSON_GetObjectItem(root, "version"));
    const char *sha = cJSON_GetStringValue(cJSON_GetObjectItem(root, "sha256"));
    const char *notes = cJSON_GetStringValue(cJSON_GetObjectItem(root, "notes"));
    out->size = (size_t)cJSON_GetNumberValue(cJSON_GetObjectItem(root, "size"));
    if (ver) strncpy(out->version, ver, sizeof(out->version) - 1);
    if (sha) strncpy(out->sha256, sha, sizeof(out->sha256) - 1);
    if (notes) strncpy(out->notes, notes, sizeof(out->notes) - 1);
    cJSON_Delete(root);
    return true;
}

static bool sha256_hex_equal(const uint8_t digest[32], const char *expected_hex) {
    if (!expected_hex || strlen(expected_hex) != 64) return false;
    char actual[65];
    for (int i = 0; i < 32; i++) {
        snprintf(actual + i * 2, 3, "%02x", digest[i]);
    }
    for (int i = 0; i < 64; i++) {
        if (tolower((unsigned char)actual[i]) != tolower((unsigned char)expected_hex[i])) {
            return false;
        }
    }
    return true;
}

bool ota_perform_update(const app_net_cfg_t *cfg, const ota_info_t *info,
                        ota_progress_cb_t progress_cb, char *err_out, size_t err_len) {
    if (err_out && err_len) err_out[0] = 0;
    const esp_partition_t *update_part = esp_ota_get_next_update_partition(NULL);
    if (!update_part) {
        if (err_out) snprintf(err_out, err_len, "NO OTA SLOT");
        return false;
    }
    if (info && info->size > update_part->size) {
        if (err_out) snprintf(err_out, err_len, "IMAGE TOO BIG");
        return false;
    }

    char url[192];
    snprintf(url, sizeof(url), "%s/api/v1/ota/firmware.bin", cfg->gateway_url);
    esp_http_client_config_t hcfg = {
        .url = url,
        .timeout_ms = 20000,
        .buffer_size = 4096,
        .disable_auto_redirect = true,
    };
    esp_http_client_handle_t cli = esp_http_client_init(&hcfg);
    if (!cli) {
        if (err_out) snprintf(err_out, err_len, "HTTP INIT ERR");
        return false;
    }
    if (cfg->device_token[0]) {
        esp_http_client_set_header(cli, "X-Device-Token", cfg->device_token);
    }

    (void)esp_task_wdt_reset();
    if (esp_http_client_open(cli, 0) != ESP_OK) {
        esp_http_client_cleanup(cli);
        if (err_out) snprintf(err_out, err_len, "HTTP OPEN ERR");
        return false;
    }

    int64_t content_len = esp_http_client_fetch_headers(cli);
    int status = esp_http_client_get_status_code(cli);
    if (status != 200) {
        esp_http_client_close(cli);
        esp_http_client_cleanup(cli);
        if (err_out) snprintf(err_out, err_len, "HTTP %d", status);
        return false;
    }
    size_t expected_len = (content_len > 0) ? (size_t)content_len : (info ? info->size : 0);
    if (expected_len > update_part->size) {
        esp_http_client_close(cli);
        esp_http_client_cleanup(cli);
        if (err_out) snprintf(err_out, err_len, "SIZE OVERFLOW");
        return false;
    }

    uint8_t *buf = malloc(4096);
    if (!buf) {
        esp_http_client_close(cli);
        esp_http_client_cleanup(cli);
        if (err_out) snprintf(err_out, err_len, "OUT OF RAM");
        return false;
    }

    esp_ota_handle_t ota_handle = 0;
    (void)esp_task_wdt_reset();
    esp_err_t err = esp_ota_begin(update_part, OTA_WITH_SEQUENTIAL_WRITES, &ota_handle);
    if (err != ESP_OK) {
        free(buf);
        esp_http_client_close(cli);
        esp_http_client_cleanup(cli);
        if (err_out) snprintf(err_out, err_len, "OTA BEGIN %d", (int)err);
        return false;
    }

    mbedtls_sha256_context sha_ctx;
    mbedtls_sha256_init(&sha_ctx);
    mbedtls_sha256_starts(&sha_ctx, 0);

    size_t written = 0;
    int last_pct = -10;
    int64_t deadline_us = esp_timer_get_time() + 180LL * 1000000LL;
    bool ok = true;

    if (progress_cb) progress_cb(0, "0%");

    while (true) {
        (void)esp_task_wdt_reset();
        if (esp_timer_get_time() >= deadline_us) {
            if (err_out) snprintf(err_out, err_len, "TIMEOUT");
            ok = false;
            break;
        }
        int r = esp_http_client_read(cli, (char *)buf, 4096);
        if (r < 0) {
            if (err_out) snprintf(err_out, err_len, "READ ERR");
            ok = false;
            break;
        }
        if (r == 0) {
            if (esp_http_client_is_complete_data_received(cli) ||
                (expected_len > 0 && written >= expected_len)) {
                break;
            }
            if (err_out) snprintf(err_out, err_len, "INCOMPLETE");
            ok = false;
            break;
        }
        if (written == 0 && buf[0] != 0xE9) {
            if (err_out) snprintf(err_out, err_len, "BAD MAGIC");
            ok = false;
            break;
        }
        if (esp_ota_write(ota_handle, buf, (size_t)r) != ESP_OK) {
            if (err_out) snprintf(err_out, err_len, "FLASH ERR");
            ok = false;
            break;
        }
        mbedtls_sha256_update(&sha_ctx, buf, (size_t)r);
        written += (size_t)r;

        if (expected_len > 0 && progress_cb) {
            int pct = (int)((written * 100ULL) / expected_len);
            if (pct > 100) pct = 100;
            if (pct - last_pct >= 10 || pct == 100) {
                last_pct = pct;
                char st[16];
                snprintf(st, sizeof(st), "%d%%", pct);
                progress_cb(pct, st);
            }
        }
    }

    uint8_t digest[32];
    mbedtls_sha256_finish(&sha_ctx, digest);
    mbedtls_sha256_free(&sha_ctx);
    free(buf);
    esp_http_client_close(cli);
    esp_http_client_cleanup(cli);

    if (ok && written < 65536) {
        if (err_out) snprintf(err_out, err_len, "TOO SMALL");
        ok = false;
    }
    if (ok && info && info->size > 0 && written != info->size) {
        if (err_out) snprintf(err_out, err_len, "SIZE MISMATCH");
        ok = false;
    }
    if (ok && (!info || !info->sha256[0] || !sha256_hex_equal(digest, info->sha256))) {
        if (err_out) snprintf(err_out, err_len, "SHA256 ERR");
        ok = false;
    }

    if (!ok) {
        esp_ota_abort(ota_handle);
        ESP_LOGE(TAG, "OTA failed: %s (written=%u)", err_out ? err_out : "?", (unsigned)written);
        return false;
    }

    (void)esp_task_wdt_reset();
    err = esp_ota_end(ota_handle);
    if (err != ESP_OK) {
        if (err_out) snprintf(err_out, err_len, "VERIFY %d", (int)err);
        return false;
    }

    err = esp_ota_set_boot_partition(update_part);
    if (err != ESP_OK) {
        if (err_out) snprintf(err_out, err_len, "BOOTSET %d", (int)err);
        return false;
    }

    ESP_LOGI(TAG, "OTA success! %u bytes flashed to slot %s", (unsigned)written, update_part->label);
    return true;
}

static ota_progress_cb_t s_ble_ota_cb = NULL;
static int s_ble_ota_last_pct = -10;

static void ble_ota_rx_progress(size_t received, size_t total) {
    if (!s_ble_ota_cb || total == 0) return;
    int pct = (int)((received * 85ULL) / total);
    if (pct > 85) pct = 85;
    if (pct - s_ble_ota_last_pct >= 10 || pct == 85) {
        s_ble_ota_last_pct = pct;
        char st[20];
        snprintf(st, sizeof(st), "BLE %d%%", pct);
        s_ble_ota_cb(pct, st);
    }
}

bool ota_perform_update_ble(const app_net_cfg_t *cfg, const ota_info_t *info,
                            ota_progress_cb_t progress_cb, char *err_out, size_t err_len) {
    (void)cfg;
    if (err_out && err_len) err_out[0] = 0;
    if (!ble_bridge_is_ready()) {
        if (err_out) snprintf(err_out, err_len, "NO BLE");
        return false;
    }
    const esp_partition_t *update_part = esp_ota_get_next_update_partition(NULL);
    if (!update_part) {
        if (err_out) snprintf(err_out, err_len, "NO OTA SLOT");
        return false;
    }
    if (info && info->size > update_part->size) {
        if (err_out) snprintf(err_out, err_len, "IMAGE TOO BIG");
        return false;
    }

    const char *tmp_path = "/sdcard/ota.bin";
    remove(tmp_path);
    s_ble_ota_cb = progress_cb;
    s_ble_ota_last_pct = -10;
    if (progress_cb) progress_cb(0, "BLE 0%");

    size_t got = 0;
    bool dl_ok = ble_bridge_http_request_ex("GET", "/api/v1/ota/firmware.bin", NULL, NULL, 0,
                                            NULL, 0, &got, tmp_path, 300000, ble_ota_rx_progress, NULL);
    s_ble_ota_cb = NULL;
    if (!dl_ok || got < 65536) {
        remove(tmp_path);
        if (err_out) snprintf(err_out, err_len, "BLE DL FAIL");
        return false;
    }
    if (info && info->size > 0 && got != info->size) {
        remove(tmp_path);
        if (err_out) snprintf(err_out, err_len, "SIZE MISMATCH");
        return false;
    }

    FILE *f = fopen(tmp_path, "rb");
    if (!f) {
        if (err_out) snprintf(err_out, err_len, "TF READ ERR");
        return false;
    }

    uint8_t *buf = malloc(4096);
    if (!buf) {
        fclose(f);
        remove(tmp_path);
        if (err_out) snprintf(err_out, err_len, "OUT OF RAM");
        return false;
    }

    if (progress_cb) progress_cb(90, "FLASH 90%");
    esp_ota_handle_t ota_handle = 0;
    (void)esp_task_wdt_reset();
    esp_err_t err = esp_ota_begin(update_part, OTA_WITH_SEQUENTIAL_WRITES, &ota_handle);
    if (err != ESP_OK) {
        free(buf);
        fclose(f);
        remove(tmp_path);
        if (err_out) snprintf(err_out, err_len, "OTA BEGIN %d", (int)err);
        return false;
    }

    mbedtls_sha256_context sha_ctx;
    mbedtls_sha256_init(&sha_ctx);
    mbedtls_sha256_starts(&sha_ctx, 0);

    size_t written = 0;
    bool ok = true;
    while (true) {
        (void)esp_task_wdt_reset();
        size_t n = fread(buf, 1, 4096, f);
        if (n == 0) break;
        if (written == 0 && buf[0] != 0xE9) {
            if (err_out) snprintf(err_out, err_len, "BAD MAGIC");
            ok = false;
            break;
        }
        if (esp_ota_write(ota_handle, buf, n) != ESP_OK) {
            if (err_out) snprintf(err_out, err_len, "FLASH ERR");
            ok = false;
            break;
        }
        mbedtls_sha256_update(&sha_ctx, buf, n);
        written += n;
    }

    uint8_t digest[32];
    mbedtls_sha256_finish(&sha_ctx, digest);
    mbedtls_sha256_free(&sha_ctx);
    free(buf);
    fclose(f);
    remove(tmp_path);

    if (ok && written != got) {
        if (err_out) snprintf(err_out, err_len, "READ MISMATCH");
        ok = false;
    }
    if (ok && (!info || !info->sha256[0] || !sha256_hex_equal(digest, info->sha256))) {
        if (err_out) snprintf(err_out, err_len, "SHA256 ERR");
        ok = false;
    }
    if (!ok) {
        esp_ota_abort(ota_handle);
        ESP_LOGE(TAG, "BLE OTA failed: %s", err_out ? err_out : "?");
        return false;
    }

    if (progress_cb) progress_cb(100, "100%");
    (void)esp_task_wdt_reset();
    err = esp_ota_end(ota_handle);
    if (err != ESP_OK) {
        if (err_out) snprintf(err_out, err_len, "VERIFY %d", (int)err);
        return false;
    }
    err = esp_ota_set_boot_partition(update_part);
    if (err != ESP_OK) {
        if (err_out) snprintf(err_out, err_len, "BOOTSET %d", (int)err);
        return false;
    }
    ESP_LOGI(TAG, "BLE OTA success! %u bytes flashed to slot %s", (unsigned)written, update_part->label);
    return true;
}
