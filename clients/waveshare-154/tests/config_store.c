#include "config_request.h"
#include "nvs.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { OK, OPEN, WRITE, COMMIT, VERIFY, SELECT, FINAL_COMMIT };
static int fault, active = -1, staged = -1;
static app_net_cfg_t records[2];

int nvs_open(const char *name, int mode, nvs_handle_t *h) {
    *h = 1;
    return fault == OPEN ? -1 : ESP_OK;
}
void nvs_close(nvs_handle_t h) { staged = -1; }
int nvs_get_str(nvs_handle_t h, const char *key, char *out, size_t *n) {
    if (strcmp(key, "ssid")) return ESP_ERR_NVS_NOT_FOUND;
    strcpy(out, "legacy");
    *n = strlen(out) + 1;
    return ESP_OK;
}
int nvs_get_u8(nvs_handle_t h, const char *key, uint8_t *value) {
    if (active < 0 || strcmp(key, "active_v1")) return ESP_ERR_NVS_NOT_FOUND;
    *value = active;
    return ESP_OK;
}
int nvs_set_u8(nvs_handle_t h, const char *key, uint8_t value) {
    if (fault == SELECT) return -1;
    staged = value;
    return ESP_OK;
}
int nvs_commit(nvs_handle_t h) {
    if (fault == COMMIT || (fault == FINAL_COMMIT && staged >= 0)) return -1;
    if (staged >= 0) active = staged;
    return ESP_OK;
}
int nvs_set_blob(nvs_handle_t h, const char *key, const void *data, size_t n) {
    if (fault == WRITE) return -1;
    assert(n == sizeof(records[0]));
    memcpy(&records[!strcmp(key, "settings_b_v1")], data, n);
    return ESP_OK;
}
int nvs_get_blob(nvs_handle_t h, const char *key, void *data, size_t *n) {
    assert(*n == sizeof(records[0]));
    int slot = !strcmp(key, "settings_b_v1");
    memcpy(data, &records[slot], *n);
    if (fault == VERIFY && slot != active) ((char *)data)[0] ^= 1;
    return ESP_OK;
}

int main(void) {
    app_net_cfg_t current, reboot;
    net_cfg_load(&current);
    assert(current.wifi_count == 1 && !strcmp(current.ssid, "legacy"));
    ble_pushed_cfg_t first = {.request_id=2, .ssid="new", .has_ssid=true, .password="example",
                              .has_pass=true, .net_mode=0};
    ble_pushed_cfg_t second = {.request_id=3, .action="prioritize", .ssid="legacy", .has_ssid=true};
    config_slot_t slot = {0};
    ble_pushed_cfg_t request;
    assert(config_offer(&slot, &first) && !config_offer(&slot, &second));
    assert(config_take(&slot, &request) && !config_take(&slot, &request));
    assert(request.request_id == 2 && !config_reply(&slot, 3, true));
    assert(config_apply(&current, &request) == CONFIG_SAVED);
    assert(config_reply(&slot, 2, false) && !config_offer(&slot, &second));
    assert(config_reply(&slot, 2, true) && config_offer(&slot, &second));
    assert(config_take(&slot, &request));
    slot.disconnected = true;
    assert(!config_reply(&slot, 3, true) && !slot.running);
    for (int failure = OPEN; failure <= FINAL_COMMIT; failure++) {
        fault = failure;
        assert(config_apply(&current, &request) == CONFIG_WRITE_FAILED);
        fault = OK;
        net_cfg_load(&reboot);
        assert(!strcmp(current.ssid, "new") && !strcmp(reboot.ssid, "new"));
        assert(!strcmp(reboot.password, "example") && reboot.wifi_count == 2);
    }
    assert(config_apply(&current, &request) == CONFIG_SAVED);
    net_cfg_load(&reboot);
    assert(!strcmp(reboot.ssid, "legacy"));
    strcpy(request.action, "delete");
    assert(config_apply(&current, &request) == CONFIG_SAVED);
    assert(config_apply(&current, &request) == CONFIG_INVALID);
    strcpy(request.ssid, "new");
    assert(config_apply(&current, &request) == CONFIG_SAVED);
    net_cfg_load(&reboot);
    assert(!reboot.wifi_count && !reboot.ssid[0]);
    puts("PASS: config contention, legacy migration, staged writes, commit failures and reboot");
}
