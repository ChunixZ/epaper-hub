#include "ble_bridge.h"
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

#define EV_SYNCED_BIT     BIT0
#define EV_READY_BIT      BIT1
#define EV_RSP_DONE_BIT   BIT2
#define EV_RSP_ERR_BIT    BIT3

static EventGroupHandle_t s_ev = NULL;
static SemaphoreHandle_t s_mu = NULL;
static bool s_started = false;
static uint8_t s_own_addr_type = 0;
static uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_tx_val_handle = 0;
static uint16_t s_mtu = 23;
static volatile bool s_tx_subscribed = false;
static uint16_t s_next_req_id = 1;

// Active HTTP response target (protected by s_mu)
static volatile uint16_t s_cur_req_id = 0;
static int s_rsp_status = 0;
static size_t s_rsp_expected_len = 0;
static uint8_t *s_rsp_buf = NULL;
static size_t s_rsp_cap = 0;
static volatile size_t s_rsp_written = 0;
static FILE *s_rsp_file = NULL;
static char s_sd_io_buf[4096];

// Reverse-push buffers (iPhone -> ESP32)
static uint8_t s_photo_buf[5000];
static size_t s_photo_pos = 0;
static bool s_photo_standby = false;
static volatile bool s_photo_ready = false;

static ble_pushed_cfg_t s_pushed_cfg;
static volatile bool s_cfg_ready = false;

static ble_remote_cmd_t s_remote_cmd;
static bool s_remote_cmd_ready = false;
static portMUX_TYPE remote_mux = portMUX_INITIALIZER_UNLOCKED;

static char s_status_json[460] = "{}";

static void ble_start_advertising(void);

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

static void handle_rx_frame(const uint8_t *data, uint16_t total_len) {
    if (total_len < 8 || data[0] != FRAME_MAGIC) return;
    uint8_t ftype = data[1];
    uint16_t req_id = (uint16_t)data[2] | ((uint16_t)data[3] << 8);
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
                if (r) {
                    s_rsp_status = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(r, "s"));
                    s_rsp_expected_len = (size_t)cJSON_GetNumberValue(cJSON_GetObjectItem(r, "len"));
                    cJSON_Delete(r);
                }
            } else if (ftype == FT_RSP_BODY) {
                if (s_rsp_file) {
                    fwrite(payload, 1, plen, s_rsp_file);
                    s_rsp_written += plen;
                } else if (s_rsp_buf && s_rsp_written < s_rsp_cap) {
                    size_t avail = s_rsp_cap - s_rsp_written;
                    size_t cp = (plen < avail) ? plen : avail;
                    memcpy(s_rsp_buf + s_rsp_written, payload, cp);
                    s_rsp_written += cp;
                }
            } else if (ftype == FT_RSP_END) {
                xEventGroupSetBits(s_ev, EV_RSP_DONE_BIT);
            } else if (ftype == FT_RSP_ERR) {
                xEventGroupSetBits(s_ev, EV_RSP_ERR_BIT);
            }
        }
        xSemaphoreGive(s_mu);
        return;
    }

    if (ftype == FT_PUSH_PHOTO_BEG) {
        s_photo_pos = 0;
        s_photo_standby = false;
        s_photo_ready = false;
        if (plen > 0) {
            char tmp[128];
            size_t cl = (plen < sizeof(tmp) - 1) ? plen : sizeof(tmp) - 1;
            memcpy(tmp, payload, cl);
            tmp[cl] = 0;
            cJSON *r = cJSON_Parse(tmp);
            if (r) {
                cJSON *sb = cJSON_GetObjectItem(r, "standby");
                s_photo_standby = (cJSON_IsTrue(sb) || (cJSON_IsNumber(sb) && sb->valueint != 0));
                cJSON_Delete(r);
            }
        }
    } else if (ftype == FT_PUSH_PHOTO_DAT) {
        if (s_photo_pos < sizeof(s_photo_buf)) {
            size_t avail = sizeof(s_photo_buf) - s_photo_pos;
            size_t cp = (plen < avail) ? plen : avail;
            memcpy(s_photo_buf + s_photo_pos, payload, cp);
            s_photo_pos += cp;
        }
    } else if (ftype == FT_PUSH_PHOTO_END) {
        if (s_photo_pos == sizeof(s_photo_buf)) {
            s_photo_ready = true;
            const char *ack = "{\"ok\":true,\"cmd\":\"photo\"}";
            ble_send_frame(FT_CMD_ACK, req_id, 0, (const uint8_t *)ack, (uint16_t)strlen(ack));
            ESP_LOGI(TAG, "Received 5000B BLE photo push (standby=%d)", (int)s_photo_standby);
        } else {
            const char *ack = "{\"ok\":false,\"cmd\":\"photo\"}";
            ble_send_frame(FT_CMD_ACK, req_id, 0, (const uint8_t *)ack, (uint16_t)strlen(ack));
        }
    } else if (ftype == FT_PUSH_CFG) {
        static char cfg_tmp[360];
        size_t cl = (plen < sizeof(cfg_tmp) - 1) ? plen : sizeof(cfg_tmp) - 1;
        memcpy(cfg_tmp, payload, cl);
        cfg_tmp[cl] = 0;
        cJSON *r = cJSON_Parse(cfg_tmp);
        if (r) {
            memset(&s_pushed_cfg, 0, sizeof(s_pushed_cfg));
            s_pushed_cfg.net_mode = -1;
            const char *a = cJSON_GetStringValue(cJSON_GetObjectItem(r, "act"));
            const char *s = cJSON_GetStringValue(cJSON_GetObjectItem(r, "ssid"));
            const char *p = cJSON_GetStringValue(cJSON_GetObjectItem(r, "pass"));
            const char *g = cJSON_GetStringValue(cJSON_GetObjectItem(r, "gw"));
            const char *t = cJSON_GetStringValue(cJSON_GetObjectItem(r, "tok"));
            cJSON *nm = cJSON_GetObjectItem(r, "nmod");
            if (a && a[0]) strncpy(s_pushed_cfg.action, a, sizeof(s_pushed_cfg.action) - 1);
            if (s && s[0]) { strncpy(s_pushed_cfg.ssid, s, sizeof(s_pushed_cfg.ssid) - 1); s_pushed_cfg.has_ssid = true; }
            if (p) { strncpy(s_pushed_cfg.password, p, sizeof(s_pushed_cfg.password) - 1); s_pushed_cfg.has_pass = true; }
            if (g && g[0]) { strncpy(s_pushed_cfg.gateway_url, g, sizeof(s_pushed_cfg.gateway_url) - 1); s_pushed_cfg.has_gw = true; }
            if (t) { strncpy(s_pushed_cfg.device_token, t, sizeof(s_pushed_cfg.device_token) - 1); s_pushed_cfg.has_tok = true; }
            if (cJSON_IsNumber(nm)) s_pushed_cfg.net_mode = nm->valueint;
            cJSON_Delete(r);
            s_cfg_ready = true;
            const char *ack = "{\"ok\":true,\"cmd\":\"cfg\"}";
            ble_send_frame(FT_CMD_ACK, req_id, 0, (const uint8_t *)ack, (uint16_t)strlen(ack));
            ESP_LOGI(TAG, "Received BLE Wi-Fi/Gateway config push (act=%s)", s_pushed_cfg.action[0] ? s_pushed_cfg.action : "upsert");
        }
    } else if (ftype == FT_GET_STATUS) {
        ble_send_frame(FT_STATUS_RSP, req_id, 0, (const uint8_t *)s_status_json, (uint16_t)strlen(s_status_json));
    } else if (ftype == FT_REMOTE_CMD) {
        static char rcmd_tmp[360];
        size_t cl = (plen < sizeof(rcmd_tmp) - 1) ? plen : sizeof(rcmd_tmp) - 1;
        memcpy(rcmd_tmp, payload, cl);
        rcmd_tmp[cl] = 0;
        cJSON *r = cJSON_Parse(rcmd_tmp);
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
            portENTER_CRITICAL(&remote_mux);
            s_remote_cmd_ready = false;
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
                ble_start_advertising();
            }
            break;
        default:
            break;
    }
    return 0;
}

static void ble_start_advertising(void) {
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
    adv_params.itvl_min = 0x0040; // 40ms fast discovery when waking up
    adv_params.itvl_max = 0x0080; // 80ms
    int rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &adv_params, ble_gap_event, NULL);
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
}

bool ble_bridge_start(void) {
    if (s_started) return true;
    if (!s_ev) s_ev = xEventGroupCreate();
    if (!s_mu) s_mu = xSemaphoreCreateMutex();
    xEventGroupClearBits(s_ev, EV_SYNCED_BIT | EV_READY_BIT | EV_RSP_DONE_BIT | EV_RSP_ERR_BIT);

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
        // Give ble_host_task time to complete nimble_port_freertos_deinit() cleanly before deinit!
        vTaskDelay(pdMS_TO_TICKS(100));
        nimble_port_deinit();
    }
    s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
    s_tx_subscribed = false;
    ESP_LOGI(TAG, "NimBLE Bridge stopped");
}

bool ble_bridge_is_ready(void) {
    return s_started && (s_conn_handle != BLE_HS_CONN_HANDLE_NONE) && s_tx_subscribed;
}

void ble_bridge_set_status_snapshot(const char *status_json) {
    if (!status_json) return;
    strncpy(s_status_json, status_json, sizeof(s_status_json) - 1);
    s_status_json[sizeof(s_status_json) - 1] = 0;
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
    s_rsp_status = 0;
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
                size_t cur_w = s_rsp_written;
                size_t exp_l = s_rsp_expected_len;
                if (cur_w != last_cb_bytes && exp_l > 0) {
                    last_cb_bytes = cur_w;
                    progress_cb(cur_w, exp_l);
                }
            }
            if (b & EV_RSP_DONE_BIT) {
                ok = (s_rsp_status == 200);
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

    if (fp) {
        fflush(fp);
        fclose(fp);
    }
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

bool ble_bridge_take_pushed_photo(uint8_t *out_5000, bool *set_standby_out) {
    if (!s_photo_ready) return false;
    if (out_5000) memcpy(out_5000, s_photo_buf, sizeof(s_photo_buf));
    if (set_standby_out) *set_standby_out = s_photo_standby;
    s_photo_ready = false;
    return true;
}

bool ble_bridge_take_pushed_cfg(ble_pushed_cfg_t *out_cfg) {
    if (!s_cfg_ready) return false;
    if (out_cfg) memcpy(out_cfg, &s_pushed_cfg, sizeof(s_pushed_cfg));
    s_cfg_ready = false;
    return true;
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
