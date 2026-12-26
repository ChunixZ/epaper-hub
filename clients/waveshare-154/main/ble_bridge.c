#include "ble_bridge.h"
#include "ble_transfer.h"
#include "asset_store.h"
#include "cJSON.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "ble_bridge";

// Service UUID: E9A90001-5343-4550-4150-455248554200 (little-endian for NimBLE)
static const ble_uuid128_t UUID_SVC =
    BLE_UUID128_INIT(0x00, 0x42, 0x55, 0x48, 0x52, 0x45, 0x50, 0x41,
                     0x50, 0x45, 0x43, 0x53, 0x01, 0x00, 0xa9, 0xe9);
// TX Notify (ESP32 -> iPhone): E9A90002-...
static const ble_uuid128_t UUID_CHR_TX =
    BLE_UUID128_INIT(0x00, 0x42, 0x55, 0x48, 0x52, 0x45, 0x50, 0x41,
                     0x50, 0x45, 0x43, 0x53, 0x02, 0x00, 0xa9, 0xe9);
// RX Write (iPhone -> ESP32): E9A90003-...
static const ble_uuid128_t UUID_CHR_RX =
    BLE_UUID128_INIT(0x00, 0x42, 0x55, 0x48, 0x52, 0x45, 0x50, 0x41,
                     0x50, 0x45, 0x43, 0x53, 0x03, 0x00, 0xa9, 0xe9);

#define FRAME_MAGIC       0xE5
#define FT_REQ_HEAD       0x01
#define FT_REQ_BODY       0x02
#define FT_REQ_END        0x03
#define FT_RSP_HEAD       0x11
#define FT_RSP_BODY       0x12
#define FT_RSP_END        0x13
#define FT_RSP_ERR        0x1F
#define FT_PUSH_PHOTO_BEG 0x20
#define FT_PUSH_PHOTO_DAT 0x21
#define FT_PUSH_PHOTO_END 0x22
#define FT_PUSH_CFG       0x23
#define FT_GET_STATUS     0x24
#define FT_STATUS_RSP     0x25
#define FT_CMD_ACK        0x26
#define FT_REMOTE_CMD     0x27
#define FT_GET_READING    0x28
#define FT_READING_RSP    0x29

#define EV_SYNCED_BIT      BIT0
#define EV_READY_BIT       BIT1
#define EV_RSP_DONE_BIT    BIT2
#define EV_RSP_ERR_BIT     BIT3
#define EV_HOST_EXITED_BIT BIT4

static EventGroupHandle_t s_ev = NULL;
static SemaphoreHandle_t s_mu = NULL;
static _Atomic bool s_started = false;
static uint8_t s_own_addr_type = 0;
static _Atomic uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_tx_val_handle = 0;
static _Atomic uint16_t s_mtu = 23;
static _Atomic bool s_tx_subscribed = false;
static uint16_t s_next_req_id = 1;

// Active HTTP response target (protected by s_mu)
static volatile uint16_t s_cur_req_id = 0;
static bool s_rsp_head_seen = false;
static int s_rsp_status = 0;
static ble_transfer_t s_response;
static size_t s_rsp_expected_len = 0;
static uint8_t *s_rsp_buf = NULL;
static size_t s_rsp_cap = 0;
static volatile size_t s_rsp_written = 0;
static FILE *s_rsp_file = NULL;
static char s_sd_io_buf[4096];

// Reverse-push buffers (iPhone -> ESP32)
static uint8_t s_photo_buf[5000];
static ble_transfer_t s_photo;
static bool s_photo_standby = false;
static bool s_photo_ready = false;

static config_slot_t s_config;

static ble_remote_cmd_t s_remote_cmd;
static bool s_remote_cmd_ready = false;
static portMUX_TYPE remote_mux = portMUX_INITIALIZER_UNLOCKED;

static ble_reading_t s_reading;
static char s_status_json[BLE_STATUS_CAP] = "{}";
static char s_status_core[192] = "{}";

static void ble_start_advertising_mode(bool relaxed);
static void ble_start_advertising(void) { ble_start_advertising_mode(false); }

static bool ble_send_frame(uint8_t ftype, uint16_t req_id, uint16_t seq, const uint8_t *payload, uint16_t len) {
    if (s_conn_handle == BLE_HS_CONN_HANDLE_NONE || !s_tx_subscribed) return false;
    uint16_t max_att = (s_mtu > 23) ? (s_mtu - 3) : 20;
    if (8 + len > max_att) return false;

    uint8_t pkt[512];
    if (8 + len > sizeof(pkt)) return false;
    pkt[0] = FRAME_MAGIC;
    pkt[1] = ftype;
    pkt[2] = (uint8_t)(req_id & 0xFF);
    pkt[3] = (uint8_t)((req_id >> 8) & 0xFF);
    pkt[4] = (uint8_t)(seq & 0xFF);
    pkt[5] = (uint8_t)((seq >> 8) & 0xFF);
    pkt[6] = (uint8_t)(len & 0xFF);
    pkt[7] = (uint8_t)((len >> 8) & 0xFF);
    if (len > 0 && payload) memcpy(pkt + 8, payload, len);

    for (int retry = 0; retry < 12; retry++) {
        if (s_conn_handle == BLE_HS_CONN_HANDLE_NONE || !s_tx_subscribed) return false;
        struct os_mbuf *om = ble_hs_mbuf_from_flat(pkt, 8 + len);
        if (!om) {
            vTaskDelay(pdMS_TO_TICKS(15));
            continue;
        }
        int rc = ble_gatts_notify_custom(s_conn_handle, s_tx_val_handle, om);
        if (rc == 0) return true;
        if (rc == BLE_HS_ENOMEM) {
            vTaskDelay(pdMS_TO_TICKS(15));
            continue;
        }
        ESP_LOGW(TAG, "notify rc=%d", rc);
        return false;
    }
    return false;
}

static bool send_status_frame(uint16_t id, uint16_t seq, const uint8_t *data, uint16_t size) {
    return ble_send_frame(FT_STATUS_RSP, id, seq, data, size);
}

static void send_config_ack(uint16_t id, bool ok, const char *phase) {
    char ack[88];
    int n = snprintf(ack, sizeof(ack), "{\"ok\":%s,\"cmd\":\"cfg\",\"phase\":\"%s\"}",
                     ok ? "true" : "false", phase);
    if (n > 0 && n < (int)sizeof(ack)) ble_send_frame(FT_CMD_ACK, id, 0, (const uint8_t *)ack, n);
}

static bool read_config_string(cJSON *root, const char *key, char *dest, size_t cap) {
    cJSON *field = cJSON_GetObjectItemCaseSensitive(root, key);
    if (!field) return true;
    const char *value = cJSON_GetStringValue(field);
    if (!value || strlen(value) >= cap) return false;
    strcpy(dest, value);
    return true;
}

static bool decode_config(ble_pushed_cfg_t *cfg, const uint8_t *payload, size_t len) {
    char buf[360];
    if (!len || len >= sizeof(buf) || memchr(payload, 0, len)) return false;
    memcpy(buf, payload, len);
    buf[len] = 0;
    if (strstr(buf, "\\u0000")) return false;
    cJSON *root = cJSON_ParseWithOpts(buf, NULL, true);
    bool valid = cJSON_IsObject(root) &&
        read_config_string(root, "act", cfg->action, sizeof(cfg->action)) &&
        read_config_string(root, "ssid", cfg->ssid, sizeof(cfg->ssid)) &&
        read_config_string(root, "pass", cfg->password, sizeof(cfg->password)) &&
        read_config_string(root, "gw", cfg->gateway_url, sizeof(cfg->gateway_url)) &&
        read_config_string(root, "tok", cfg->device_token, sizeof(cfg->device_token));
    cfg->has_ssid = cfg->ssid[0] != 0;
    cfg->has_gw = cfg->gateway_url[0] != 0;
    cfg->has_pass = cJSON_GetObjectItemCaseSensitive(root, "pass") != NULL;
    cfg->has_tok = cJSON_GetObjectItemCaseSensitive(root, "tok") != NULL;
    cJSON *mode = cJSON_GetObjectItemCaseSensitive(root, "nmod");
    if (mode) {
        valid = valid && cJSON_IsNumber(mode) && mode->valuedouble == mode->valueint &&
                mode->valueint >= 0 && mode->valueint <= 2;
        cfg->net_mode = mode->valueint;
    }
    cJSON_Delete(root);
    if (!valid || (cfg->has_pass && !cfg->has_ssid)) return false;
    if (!strcmp(cfg->action, "delete") || !strcmp(cfg->action, "prioritize"))
        return cfg->has_ssid && !cfg->has_pass && !cfg->has_gw && !cfg->has_tok && cfg->net_mode < 0;
    return (!cfg->action[0] || !strcmp(cfg->action, "upsert")) &&
           (cfg->has_ssid || cfg->has_gw || cfg->has_tok || cfg->net_mode >= 0);
}

static void handle_rx_frame(const uint8_t *data, uint16_t total_len) {
    if (total_len < 8 || data[0] != FRAME_MAGIC) return;
    uint8_t ftype = data[1];
    uint16_t req_id = (uint16_t)data[2] | ((uint16_t)data[3] << 8);
    uint16_t seq = (uint16_t)data[4] | ((uint16_t)data[5] << 8);
    uint16_t plen = (uint16_t)data[6] | ((uint16_t)data[7] << 8);
    if ((uint32_t)plen + 8U > (uint32_t)total_len) return;
    const uint8_t *payload = data + 8;

    if (ftype == FT_RSP_HEAD || ftype == FT_RSP_BODY || ftype == FT_RSP_END || ftype == FT_RSP_ERR) {
        if (xSemaphoreTake(s_mu, pdMS_TO_TICKS(100)) != pdTRUE) return;
        if (req_id == s_cur_req_id && s_cur_req_id != 0) {
            if (ftype == FT_RSP_HEAD) {
                char tmp[256];
                size_t cl = (plen < sizeof(tmp) - 1) ? plen : sizeof(tmp) - 1;
                memcpy(tmp, payload, cl);
                tmp[cl] = 0;
                cJSON *r = cJSON_Parse(tmp);
                cJSON *status = cJSON_GetObjectItem(r, "s");
                cJSON *length = cJSON_GetObjectItem(r, "len");
                if (!s_rsp_head_seen && cJSON_IsNumber(status) && cJSON_IsNumber(length) &&
                    status->valueint >= 100 && status->valueint <= 599 &&
                    length->valueint >= 0 && (!s_rsp_buf || (size_t)length->valueint <= s_rsp_cap)) {
                    s_rsp_head_seen = true;
                    s_rsp_status = status->valueint;
                    s_rsp_expected_len = (size_t)length->valueint;
                    transfer_begin(&s_response, req_id, s_rsp_expected_len);
                } else {
                    xEventGroupSetBits(s_ev, EV_RSP_ERR_BIT);
                }
                cJSON_Delete(r);
            } else if (ftype == FT_RSP_BODY) {
                if (!s_rsp_head_seen || !transfer_chunk(&s_response, req_id, seq, plen) ||
                    (s_rsp_buf && plen > s_rsp_cap - s_rsp_written) ||
                    (s_rsp_file && fwrite(payload, 1, plen, s_rsp_file) != plen)) {
                    s_response.active = false;
                    xEventGroupSetBits(s_ev, EV_RSP_ERR_BIT);
                } else {
                    if (s_rsp_buf) memcpy(s_rsp_buf + s_rsp_written, payload, plen);
                    if (s_rsp_file || s_rsp_buf) s_rsp_written += plen;
                }
            } else if (ftype == FT_RSP_END) {
                bool complete = transfer_end(&s_response, req_id, seq);
                xEventGroupSetBits(s_ev, complete ? EV_RSP_DONE_BIT : EV_RSP_ERR_BIT);
            } else if (ftype == FT_RSP_ERR) {
                xEventGroupSetBits(s_ev, EV_RSP_ERR_BIT);
            }
        }
        xSemaphoreGive(s_mu);
        return;
    }

    if (ftype == FT_PUSH_PHOTO_BEG || ftype == FT_PUSH_PHOTO_DAT || ftype == FT_PUSH_PHOTO_END) {
        bool rejected = false;
        if (xSemaphoreTake(s_mu, pdMS_TO_TICKS(100)) != pdTRUE) return;
        if (ftype == FT_PUSH_PHOTO_BEG) {
            if (s_photo_ready) {
                rejected = true;
            } else {
                char tmp[128];
                size_t cl = plen < sizeof(tmp) - 1 ? plen : sizeof(tmp) - 1;
                memcpy(tmp, payload, cl);
                tmp[cl] = 0;
                cJSON *r = cJSON_Parse(tmp);
                cJSON *sb = cJSON_GetObjectItem(r, "standby");
                s_photo_standby = cJSON_IsTrue(sb) || (cJSON_IsNumber(sb) && sb->valueint != 0);
                cJSON_Delete(r);
                transfer_begin(&s_photo, req_id, sizeof(s_photo_buf));
            }
        } else if (ftype == FT_PUSH_PHOTO_DAT) {
            size_t offset = sizeof(s_photo_buf) - s_photo.remaining;
            if (transfer_chunk(&s_photo, req_id, seq, plen)) memcpy(s_photo_buf + offset, payload, plen);
        } else if (transfer_end(&s_photo, req_id, seq)) {
            s_photo_ready = true;
        } else {
            rejected = true;
        }
        xSemaphoreGive(s_mu);
        if (rejected) ble_bridge_ack_photo(req_id, false);
    } else if (ftype == FT_PUSH_CFG) {
        ble_pushed_cfg_t request = {.request_id = req_id, .net_mode = -1};
        if (!decode_config(&request, payload, plen)) {
            send_config_ack(req_id, false, "invalid");
            return;
        }
        portENTER_CRITICAL(&remote_mux);
        bool accepted = config_offer(&s_config, &request);
        portEXIT_CRITICAL(&remote_mux);
        send_config_ack(req_id, accepted, accepted ? "received" : "busy");
    } else if (ftype == FT_GET_STATUS) {
        // Only the NimBLE host task uses these copies. Never block on notify under the lock.
        static char json[sizeof(s_status_json)], core[sizeof(s_status_core)];
        portENTER_CRITICAL(&remote_mux);
        strcpy(json, s_status_json);
        strcpy(core, s_status_core);
        portEXIT_CRITICAL(&remote_mux);
        if (!send_status(req_id, s_mtu, plen == 1 && payload[0] == 1, json, core, send_status_frame)) {
            ESP_LOGW(TAG, "Status reply failed, mtu=%u", (unsigned)s_mtu);
        }
    } else if (ftype == FT_GET_READING && plen == 0) {
        portENTER_CRITICAL(&remote_mux);
        ble_reading_t reading = s_reading;
        portEXIT_CRITICAL(&remote_mux);
        ble_send_frame(FT_READING_RSP, req_id, 0, reading.bytes, reading.len);
    } else if (ftype == FT_REMOTE_CMD) {
        static char rcmd_tmp[360];
        if (plen == 0 || plen >= sizeof(rcmd_tmp)) {
            ble_bridge_ack_remote(req_id, false, "rejected");
            return;
        }
        memcpy(rcmd_tmp, payload, plen);
        rcmd_tmp[plen] = 0;
        cJSON *r = cJSON_Parse(rcmd_tmp);
        if (!r) {
            ble_bridge_ack_remote(req_id, false, "rejected");
            return;
        }
        if (r) {
            static ble_remote_cmd_t cmd;
            memset(&cmd, 0, sizeof(cmd));
            cmd.request_id = req_id;
            cmd.mode = -1;
            const char *c = cJSON_GetStringValue(cJSON_GetObjectItem(r, "cmd"));
            const char *t = cJSON_GetStringValue(cJSON_GetObjectItem(r, "title"));
            const char *b = cJSON_GetStringValue(cJSON_GetObjectItem(r, "body"));
            cJSON *m = cJSON_GetObjectItem(r, "mode");
            cJSON *pin = cJSON_GetObjectItem(r, "pin");
            const char *version = cJSON_GetStringValue(cJSON_GetObjectItem(r, "version"));
            if (version) strncpy(cmd.version, version, sizeof(cmd.version) - 1);
            if (c) strncpy(cmd.cmd, c, sizeof(cmd.cmd) - 1);
            if (t) strncpy(cmd.title, t, sizeof(cmd.title) - 1);
            if (b) strncpy(cmd.body, b, sizeof(cmd.body) - 1);
            if (cJSON_IsNumber(m)) cmd.mode = m->valueint;
            cmd.pin = (cJSON_IsTrue(pin) || (cJSON_IsNumber(pin) && pin->valueint != 0));
            const bool fits = c && (!version || strlen(version) < sizeof(cmd.version)) && strlen(c) < sizeof(cmd.cmd) && (!b || strlen(b) < sizeof(cmd.body))
                              && (!t || strlen(t) < sizeof(cmd.title));
            cJSON_Delete(r);
            portENTER_CRITICAL(&remote_mux);
            const bool accepted = fits && !s_remote_cmd_ready;
            if (accepted) {
                s_remote_cmd = cmd;
                s_remote_cmd_ready = true;
            }
            portEXIT_CRITICAL(&remote_mux);
            ble_bridge_ack_remote(req_id, accepted, accepted ? "received" : "rejected");
        }
    }
}

static int gatt_chr_access(uint16_t conn_handle, uint16_t attr_handle,
                           struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
        if (len > 0 && len <= 512) {
            static uint8_t rx_buf[512]; // Single NimBLE host task; keep large buffer off 6KB task stack
            uint16_t copied = 0;
            if (ble_hs_mbuf_to_flat(ctxt->om, rx_buf, len, &copied) == 0) {
                handle_rx_frame(rx_buf, copied);
            }
        }
        return 0;
    }
    return 0;
}

static const struct ble_gatt_svc_def s_gatt_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &UUID_SVC.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = &UUID_CHR_TX.u,
                .access_cb = gatt_chr_access,
                .val_handle = &s_tx_val_handle,
                .flags = BLE_GATT_CHR_F_NOTIFY,
            },
            {
                .uuid = &UUID_CHR_RX.u,
                .access_cb = gatt_chr_access,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
            },
            {0},
        },
    },
    {0},
};

static int ble_gap_event(struct ble_gap_event *event, void *arg) {
    (void)arg;
    switch (event->type) {
        case BLE_GAP_EVENT_CONNECT:
            if (event->connect.status == 0) {
                s_conn_handle = event->connect.conn_handle;
                s_tx_subscribed = false;
                s_mtu = 23;
                ESP_LOGI(TAG, "BLE connected (handle=%u)", (unsigned)s_conn_handle);
                ble_att_set_preferred_mtu(512);
            } else {
                s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
                ble_start_advertising();
            }
            break;
        case BLE_GAP_EVENT_DISCONNECT:
            if (s_mu && xSemaphoreTake(s_mu, pdMS_TO_TICKS(50)) == pdTRUE) {
                s_photo.active = false;
                xSemaphoreGive(s_mu);
            }
            portENTER_CRITICAL(&remote_mux);
            s_remote_cmd_ready = false;
            if (s_config.running) s_config.disconnected = true;
            else s_config = (config_slot_t){0};
            portEXIT_CRITICAL(&remote_mux);
            ESP_LOGI(TAG, "BLE disconnected (reason=%d)", event->disconnect.reason);
            s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
            s_tx_subscribed = false;
            xEventGroupClearBits(s_ev, EV_READY_BIT);
            xEventGroupSetBits(s_ev, EV_RSP_ERR_BIT);
            if (s_started) ble_start_advertising();
            break;
        case BLE_GAP_EVENT_MTU:
            s_mtu = event->mtu.value;
            ESP_LOGI(TAG, "BLE MTU updated: %u", (unsigned)s_mtu);
            break;
        case BLE_GAP_EVENT_SUBSCRIBE:
            if (event->subscribe.attr_handle == s_tx_val_handle) {
                s_tx_subscribed = (event->subscribe.cur_notify != 0);
                ESP_LOGI(TAG, "BLE TX notify subscribed=%d", (int)s_tx_subscribed);
                if (s_tx_subscribed) {
                    xEventGroupSetBits(s_ev, EV_READY_BIT);
                } else {
                    xEventGroupClearBits(s_ev, EV_READY_BIT);
                }
            }
            break;
        case BLE_GAP_EVENT_ADV_COMPLETE:
            if (s_started && s_conn_handle == BLE_HS_CONN_HANDLE_NONE) {
                // Transition from initial 15s fast burst to relaxed power-saving advertising.
                ble_start_advertising_mode(true);
            }
            break;
        default:
            break;
    }
    return 0;
}

static void ble_start_advertising_mode(bool relaxed) {
    struct ble_hs_adv_fields adv = {0};
    adv.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    adv.uuids128 = (ble_uuid128_t *)&UUID_SVC;
    adv.num_uuids128 = 1;
    adv.uuids128_is_complete = 1;
    ble_gap_adv_set_fields(&adv);

    struct ble_hs_adv_fields rsp = {0};
    const char *name = "ePaperHub";
    rsp.name = (uint8_t *)name;
    rsp.name_len = (uint8_t)strlen(name);
    rsp.name_is_complete = 1;
    ble_gap_adv_rsp_set_fields(&rsp);

    struct ble_gap_adv_params adv_params = {0};
    adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    if (relaxed) {
        adv_params.itvl_min = 0x0140; // 200ms relaxed interval to save radio power
        adv_params.itvl_max = 0x0200; // 320ms
    } else {
        adv_params.itvl_min = 0x0040; // 40ms fast discovery burst on wake
        adv_params.itvl_max = 0x0080; // 80ms
    }
    int32_t duration_ms = relaxed ? BLE_HS_FOREVER : 15000;
    int rc = ble_gap_adv_start(s_own_addr_type, NULL, duration_ms, &adv_params, ble_gap_event, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGW(TAG, "adv_start rc=%d", rc);
    }
}

static void ble_on_sync(void) {
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &s_own_addr_type);
    xEventGroupSetBits(s_ev, EV_SYNCED_BIT);
    ble_start_advertising();
}

static void ble_host_task(void *param) {
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
    if (s_ev) xEventGroupSetBits(s_ev, EV_HOST_EXITED_BIT);
}

bool ble_bridge_start(void) {
    if (s_started) return true;
    if (!s_ev) s_ev = xEventGroupCreate();
    if (!s_mu) s_mu = xSemaphoreCreateMutex();
    xEventGroupClearBits(s_ev, EV_SYNCED_BIT | EV_READY_BIT | EV_RSP_DONE_BIT | EV_RSP_ERR_BIT | EV_HOST_EXITED_BIT);

    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init failed: %d", (int)err);
        return false;
    }
    ble_hs_cfg.sync_cb = ble_on_sync;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_svc_gap_device_name_set("ePaperHub");
    ble_att_set_preferred_mtu(512);
    if (ble_gatts_count_cfg(s_gatt_svcs) != 0 || ble_gatts_add_svcs(s_gatt_svcs) != 0) {
        ESP_LOGE(TAG, "ble_gatts_add_svcs failed");
        return false;
    }
    s_started = true;
    nimble_port_freertos_init(ble_host_task);
    // NimBLE syncs asynchronously in ~30-60ms and starts advertising in ble_on_sync();
    // cap synchronous wait to 350ms so interactive wake never stalls UI!
    xEventGroupWaitBits(s_ev, EV_SYNCED_BIT, pdFALSE, pdTRUE, pdMS_TO_TICKS(350));
    ESP_LOGI(TAG, "NimBLE Bridge started & advertising as ePaperHub");
    return true;
}

bool ble_bridge_wait_connected(int timeout_ms, bool (*cancelled)(void)) {
    if (cancelled && cancelled()) return false;
    if (!s_started && !ble_bridge_start()) return false;
    if (s_conn_handle != BLE_HS_CONN_HANDLE_NONE && s_tx_subscribed) return true;
    int elapsed = 0;
    while (elapsed < timeout_ms) {
        if (cancelled && cancelled()) return false;
        (void)esp_task_wdt_reset();
        EventBits_t b = xEventGroupWaitBits(s_ev, EV_READY_BIT, pdFALSE, pdTRUE, pdMS_TO_TICKS(250));
        if (b & EV_READY_BIT) {
            // Brief settle for MTU exchange to complete
            vTaskDelay(pdMS_TO_TICKS(120));
            return true;
        }
        elapsed += 250;
    }
    return (s_conn_handle != BLE_HS_CONN_HANDLE_NONE && s_tx_subscribed);
}

void ble_bridge_stop(void) {
    if (!s_started) return;
    s_started = false;
    ble_gap_adv_stop();
    if (s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        vTaskDelay(pdMS_TO_TICKS(60));
    }
    if (nimble_port_stop() == 0) {
        if (s_ev) {
            xEventGroupWaitBits(s_ev, EV_HOST_EXITED_BIT, pdFALSE, pdTRUE, pdMS_TO_TICKS(500));
        } else {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        nimble_port_deinit();
    }
    s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
    s_tx_subscribed = false;
    ESP_LOGI(TAG, "NimBLE Bridge stopped");
}

bool ble_bridge_is_ready(void) {
    return s_started && (s_conn_handle != BLE_HS_CONN_HANDLE_NONE) && s_tx_subscribed;
}

void ble_bridge_set_reading(const char *id, long pos, long total, size_t used) {
    ble_reading_t reading = reading_snapshot(id, pos, total, used);
    portENTER_CRITICAL(&remote_mux);
    s_reading = reading;
    portEXIT_CRITICAL(&remote_mux);
}

void ble_bridge_set_status_snapshot(const char *status_json, const char *core_json) {
    if (!core_json || strlen(core_json) >= sizeof(s_status_core)) return;
    if (!status_json || strlen(status_json) >= sizeof(s_status_json)) status_json = core_json;
    portENTER_CRITICAL(&remote_mux);
    strcpy(s_status_core, core_json);
    strcpy(s_status_json, status_json);
    portEXIT_CRITICAL(&remote_mux);
}

bool ble_bridge_http_request_ex(const char *method, const char *path, const char *content_type,
                                const uint8_t *req_body, size_t req_len,
                                uint8_t *out_buf, size_t out_cap, size_t *out_len_actual,
                                const char *dst_file, int timeout_ms,
                                ble_rx_progress_cb_t progress_cb, bool (*cancelled)(void)) {
    if ((cancelled && cancelled()) || !ble_bridge_is_ready()) return false;
    if (out_len_actual) *out_len_actual = 0;

    FILE *fp = NULL;
    if (dst_file) {
        fp = fopen(dst_file, "wb");
        if (!fp) return false;
        setvbuf(fp, s_sd_io_buf, _IOFBF, sizeof(s_sd_io_buf));
    }

    uint16_t rid = s_next_req_id++;
    if (s_next_req_id == 0) s_next_req_id = 1;

    xSemaphoreTake(s_mu, portMAX_DELAY);
    s_cur_req_id = rid;
    s_rsp_head_seen = false;
    s_rsp_status = 0;
    s_response = (ble_transfer_t){0};
    s_rsp_expected_len = 0;
    s_rsp_buf = out_buf;
    s_rsp_cap = out_buf ? (out_cap > 0 ? out_cap : 0) : 0;
    s_rsp_written = 0;
    s_rsp_file = fp;
    xEventGroupClearBits(s_ev, EV_RSP_DONE_BIT | EV_RSP_ERR_BIT);
    xSemaphoreGive(s_mu);

    char hdr[320];
    snprintf(hdr, sizeof(hdr), "{\"m\":\"%s\",\"p\":\"%s\",\"ct\":\"%s\"}",
             method ? method : "GET",
             path ? path : "/",
             content_type ? content_type : "");

    bool sent_ok = ble_send_frame(FT_REQ_HEAD, rid, 0, (const uint8_t *)hdr, (uint16_t)strlen(hdr));
    if (sent_ok && req_body && req_len > 0) {
        uint16_t max_payload = (s_mtu > 23) ? (s_mtu - 3 - 8) : 12;
        if (max_payload > 480) max_payload = 480;
        size_t off = 0;
        uint16_t seq = 0;
        while (off < req_len && sent_ok) {
            (void)esp_task_wdt_reset();
            size_t chunk = req_len - off;
            if (chunk > max_payload) chunk = max_payload;
            sent_ok = ble_send_frame(FT_REQ_BODY, rid, seq++, req_body + off, (uint16_t)chunk);
            off += chunk;
            if ((seq % 8) == 0) vTaskDelay(pdMS_TO_TICKS(8));
        }
    }
    if (sent_ok) {
        sent_ok = ble_send_frame(FT_REQ_END, rid, 0, NULL, 0);
    }

    bool ok = false;
    if (sent_ok) {
        int elapsed = 0;
        size_t last_cb_bytes = 0;
        while (elapsed < timeout_ms) {
            if (cancelled && cancelled()) break;
            (void)esp_task_wdt_reset();
            EventBits_t b = xEventGroupWaitBits(s_ev, EV_RSP_DONE_BIT | EV_RSP_ERR_BIT,
                                                pdFALSE, pdFALSE, pdMS_TO_TICKS(250));
            if (progress_cb) {
                size_t cur_w = 0, exp_l = 0;
                if (xSemaphoreTake(s_mu, pdMS_TO_TICKS(20)) == pdTRUE) {
                    cur_w = s_rsp_written;
                    exp_l = s_rsp_expected_len;
                    xSemaphoreGive(s_mu);
                }
                if (cur_w != last_cb_bytes && exp_l > 0) {
                    last_cb_bytes = cur_w;
                    progress_cb(cur_w, exp_l);
                }
            }
            if (b & EV_RSP_DONE_BIT) {
                int st = 0;
                if (xSemaphoreTake(s_mu, pdMS_TO_TICKS(50)) == pdTRUE) {
                    st = s_rsp_status;
                    xSemaphoreGive(s_mu);
                }
                ok = !(b & EV_RSP_ERR_BIT) && st == 200;
                break;
            }
            if (b & EV_RSP_ERR_BIT) {
                ok = false;
                break;
            }
            elapsed += 250;
        }
    }

    xSemaphoreTake(s_mu, portMAX_DELAY);
    size_t got = s_rsp_written;
    s_cur_req_id = 0;
    s_rsp_buf = NULL;
    s_rsp_file = NULL;
    xSemaphoreGive(s_mu);

    if (fp && !asset_close(fp)) ok = false;
    if (out_len_actual) *out_len_actual = got;
    return ok;
}

bool ble_bridge_http_request(const char *method, const char *path, const char *content_type,
                             const uint8_t *req_body, size_t req_len,
                             uint8_t *out_buf, size_t out_cap, size_t *out_len_actual,
                             const char *dst_file, int timeout_ms) {
    return ble_bridge_http_request_ex(method, path, content_type, req_body, req_len,
                                      out_buf, out_cap, out_len_actual, dst_file, timeout_ms, NULL, NULL);
}

bool ble_bridge_take_pushed_photo(uint8_t *out_5000, bool *set_standby_out, uint16_t *request_id) {
    if (!s_mu || xSemaphoreTake(s_mu, 0) != pdTRUE) return false;
    bool ready = s_photo_ready;
    if (ready) {
        memcpy(out_5000, s_photo_buf, sizeof(s_photo_buf));
        *set_standby_out = s_photo_standby;
        *request_id = s_photo.id;
        s_photo_ready = false;
    }
    xSemaphoreGive(s_mu);
    return ready;
}

void ble_bridge_ack_photo(uint16_t request_id, bool ok) {
    const char *ack = ok ? "{\"ok\":true,\"cmd\":\"photo\"}" : "{\"ok\":false,\"cmd\":\"photo\"}";
    ble_send_frame(FT_CMD_ACK, request_id, 0, (const uint8_t *)ack, (uint16_t)strlen(ack));
}

bool ble_bridge_take_pushed_cfg(ble_pushed_cfg_t *out_cfg) {
    portENTER_CRITICAL(&remote_mux);
    bool ready = config_take(&s_config, out_cfg);
    portEXIT_CRITICAL(&remote_mux);
    return ready;
}

void ble_bridge_cfg_result(uint16_t id, bool ok, const char *phase, bool final) {
    portENTER_CRITICAL(&remote_mux);
    bool send = config_reply(&s_config, id, final);
    portEXIT_CRITICAL(&remote_mux);
    if (send) send_config_ack(id, ok, phase);
}

bool ble_bridge_take_remote_cmd(ble_remote_cmd_t *out_cmd) {
    portENTER_CRITICAL(&remote_mux);
    const bool ready = s_remote_cmd_ready;
    if (ready && out_cmd) *out_cmd = s_remote_cmd;
    s_remote_cmd_ready = false;
    portEXIT_CRITICAL(&remote_mux);
    return ready;
}

void ble_bridge_ack_remote(uint16_t request_id, bool ok, const char *phase) {
    char ack[80];
    snprintf(ack, sizeof(ack), "{\"ok\":%s,\"cmd\":\"remote\",\"phase\":\"%s\"}",
             ok ? "true" : "false", phase);
    ble_send_frame(FT_CMD_ACK, request_id, 0, (const uint8_t *)ack, (uint16_t)strlen(ack));
}

void ble_bridge_report_ota(uint16_t request_id, const char *phase, int pct, const char *error) {
    // Only firmware-defined error codes, never remote text.
    if (!error) error = "";
    if (error[strspn(error, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 -_")]) error = "UPDATE FAILED";
    char ack[144];
    int n = snprintf(ack, sizeof(ack),
                     "{\"ok\":%s,\"cmd\":\"ota\",\"phase\":\"%s\",\"pct\":%d,\"reason\":\"%s\"}",
                     *error ? "false" : "true", phase, pct, error);
    if (n <= 0 || n >= (int)sizeof(ack) ||
        !ble_send_frame(FT_CMD_ACK, request_id, 0, (const uint8_t *)ack, n)) {
        ESP_LOGW(TAG, "OTA reply failed: %s", phase);
    }
}
