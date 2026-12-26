#include "wifi_portal.h"
#include "wifi_select.h"
#include "asset_store.h"
#include "fw_utils.h"
#include "media_sync.h"
#include "board_pins.h"
#include "ble_bridge.h"
#include "bsp_audio.h"
#include "bsp_power.h"
#include "bsp_sdcard.h"
#include "bsp_sensors.h"
#include "cJSON.h"
#include "diag_log.h"
#include "esp_attr.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "sdkconfig.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static const char *TAG = "wifi_portal";
static EventGroupHandle_t s_wifi_ev = NULL;
static bool s_netif_inited = false;
static char s_ip_str[20] = "";
static app_net_cfg_t *s_portal_cfg = NULL;
static volatile bool s_portal_saved = false;

// Cache only verified links across deep sleep. Credentials stay in the saved profile list.
RTC_DATA_ATTR static wifi_history_t s_history;
static bool s_wifi_active = false;

const char *wifi_active_ssid(void) {
    return s_history.ssid;
}

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1
#define WIFI_STOPPED_BIT   BIT2

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_STOP) {
        if (s_wifi_ev) xEventGroupSetBits(s_wifi_ev, WIFI_STOPPED_BIT);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_wifi_ev) xEventGroupSetBits(s_wifi_ev, WIFI_FAIL_BIT);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
        snprintf(s_ip_str, sizeof(s_ip_str), IPSTR, IP2STR(&ev->ip_info.ip));
        if (s_wifi_ev) xEventGroupSetBits(s_wifi_ev, WIFI_CONNECTED_BIT);
    }
}

static void ensure_netif_init(void) {
    if (s_netif_inited) return;
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL));
    s_wifi_ev = xEventGroupCreate();
    s_netif_inited = true;
}

bool wifi_last_link_ok(void) { return s_history.ssid[0] != 0; }
int8_t wifi_last_rssi(void) { return s_history.ap.rssi; }
bool ble_is_connected(void) { return ble_bridge_is_ready(); }
void wifi_network_changed(void) { s_history = (wifi_history_t){0}; }
void wifi_retry_now(void) { s_history.retry_s = 0; }

typedef struct {
    const app_net_cfg_t *cfg;
    int timeout_ms;
    bool allow_ble;
    bool (*cancelled)(void);
    char *health;
    size_t capacity;
} network_request_t;

static bool http_get_wifi(const app_net_cfg_t *cfg, const char *path, char *out_buf, size_t out_len,
                          bool (*cancelled)(void), bool probe);

static bool cancelled(const network_request_t *request) {
    return request->cancelled && request->cancelled();
}

void wifi_disconnect(void) {
    if (!s_wifi_active) return;
    s_wifi_active = false;
    // Drain disconnect events before a new profile starts waiting for DHCP.
    xEventGroupClearBits(s_wifi_ev, WIFI_STOPPED_BIT);
    if (esp_wifi_stop() == ESP_OK)
        xEventGroupWaitBits(s_wifi_ev, WIFI_STOPPED_BIT, pdTRUE, pdFALSE, pdMS_TO_TICKS(250));
}

static bool scan_profiles(void *ctx, const wifi_profile_t *profiles, int count, saved_ap_t *aps) {
    network_request_t *request = ctx;
    if (cancelled(request)) return false;
    ensure_netif_init();
    if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK || esp_wifi_start() != ESP_OK) return true;
    s_wifi_active = true;
    wifi_scan_config_t sc = {.show_hidden = false};
    (void)esp_task_wdt_reset();
    if (esp_wifi_scan_start(&sc, true) == ESP_OK) {
        // Consume every result, even on crowded networks, without an array of AP records.
        wifi_ap_record_t ap;
        while (!cancelled(request) && esp_wifi_scan_get_ap_record(&ap) == ESP_OK) {
            saved_ap_t seen = {.channel = ap.primary, .rssi = ap.rssi};
            memcpy(seen.bssid, ap.bssid, sizeof(seen.bssid));
            wifi_consider_ap(profiles, count, aps, (const char *)ap.ssid, seen);
        }
        esp_wifi_clear_ap_list();
    }
    (void)esp_task_wdt_reset();
    wifi_disconnect();
    return !cancelled(request);
}

static bool probe_gateway(network_request_t *request) {
    if (!request->health) {
        request->capacity = 16384;
        request->health = malloc(request->capacity);
    }
    if (!request->health || !http_get_wifi(request->cfg, "/api/v1/health", request->health,
                                            request->capacity, request->cancelled, true)) return false;
    cJSON *root = cJSON_Parse(request->health);
    bool ok = cJSON_IsTrue(cJSON_GetObjectItem(root, "ok")) &&
              cJSON_IsNumber(cJSON_GetObjectItem(root, "ts")) &&
              cJSON_IsString(cJSON_GetObjectItem(root, "version"));
    cJSON_Delete(root);
    return ok;
}

static ap_result_t connect_profile(void *ctx, const wifi_profile_t *profile, const saved_ap_t *hint,
                                   bool fast, saved_ap_t *connected) {
    network_request_t *request = ctx;
    if (cancelled(request)) return AP_CANCELLED;
    ensure_netif_init();
    wifi_config_t wcfg = {0};
    // ESP-IDF's arrays allow full-width 32-byte SSIDs and 64-byte keys.
    memcpy(wcfg.sta.ssid, profile->ssid, sizeof(wcfg.sta.ssid));
    memcpy(wcfg.sta.password, profile->password, sizeof(wcfg.sta.password));
    wcfg.sta.scan_method = WIFI_FAST_SCAN;
    if (hint) {
        wcfg.sta.bssid_set = true;
        memcpy(wcfg.sta.bssid, hint->bssid, 6);
        wcfg.sta.channel = hint->channel;
    }
    xEventGroupClearBits(s_wifi_ev, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT);
    if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK ||
        esp_wifi_set_config(WIFI_IF_STA, &wcfg) != ESP_OK || esp_wifi_start() != ESP_OK) return AP_FAILED;
    s_wifi_active = true;
    if (esp_wifi_connect() != ESP_OK) {
        wifi_disconnect();
        return AP_FAILED;
    }

    int timeout_ms = fast ? 1800 : (hint ? 3500 : request->timeout_ms);
    int64_t deadline = esp_timer_get_time() + timeout_ms * 1000LL;
    EventBits_t bits = 0;
    while (!cancelled(request)) {
        int left = (int)((deadline - esp_timer_get_time() + 999) / 1000);
        if (left <= 0) break;
        (void)esp_task_wdt_reset();
        bits = xEventGroupWaitBits(s_wifi_ev, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT, pdFALSE, pdFALSE,
                                   pdMS_TO_TICKS(left > 100 ? 100 : left));
        if (bits & (WIFI_CONNECTED_BIT | WIFI_FAIL_BIT)) break;
    }
    ap_result_t result = AP_FAILED;
    wifi_ap_record_t ap;
    if (!cancelled(request) && (bits & WIFI_CONNECTED_BIT) && !(bits & WIFI_FAIL_BIT) &&
        esp_wifi_sta_get_ap_info(&ap) == ESP_OK && !strcmp((char *)ap.ssid, profile->ssid)) {
        if (probe_gateway(request)) {
            if (!cancelled(request)) {
                memcpy(connected->bssid, ap.bssid, 6);
                connected->channel = ap.primary;
                connected->rssi = ap.rssi;
                ESP_LOGI(TAG, "Gateway verified via [%s], ch=%u RSSI=%d", profile->ssid, ap.primary, ap.rssi);
                return AP_VERIFIED;
            }
        } else if (!cancelled(request)) {
            ESP_LOGW(TAG, "Gateway unavailable via [%s]", profile->ssid);
            result = AP_NO_GATEWAY;
        }
    }
    wifi_disconnect();
    return cancelled(request) ? AP_CANCELLED : result;
}

static bool use_ble(void *ctx) {
    network_request_t *request = ctx;
    if (cancelled(request) || !request->allow_ble) return false;
    int wait_ms = request->cfg->net_mode == 2 ? request->timeout_ms : 2500;
    return ble_bridge_is_ready() || ble_bridge_wait_connected(wait_ms, request->cancelled);
}

static link_result_t select_link(network_request_t *request) {
    if (cancelled(request)) return LINK_CANCELLED;
    bool own_buffer = !request->health;
    wifi_driver_t driver = {.ctx = request, .scan = scan_profiles, .connect = connect_profile, .ble = use_ble};
    link_result_t result = wifi_select(request->cfg, &s_history, &driver, time(NULL));
    if (own_buffer) {
        free(request->health);
        request->health = NULL;
    }
    return result;
}

bool wifi_connect_sta(const app_net_cfg_t *cfg, int timeout_ms, char *ip_out, size_t ip_out_len) {
    network_request_t request = {.cfg = cfg, .timeout_ms = timeout_ms, .allow_ble = true};
    link_result_t result = select_link(&request);
    if (result != LINK_WIFI && result != LINK_BLE) return false;
    if (ip_out && ip_out_len) snprintf(ip_out, ip_out_len, "%s", result == LINK_WIFI ? s_ip_str : "BLE");
    return true;
}

bool wifi_connect_for_sync(const app_net_cfg_t *cfg, bool manual, char *health, size_t capacity) {
    if (manual) wifi_retry_now();
    network_request_t request = {.cfg = cfg, .timeout_ms = 5000, .allow_ble = manual,
                                 .health = health, .capacity = capacity};
    link_result_t result = select_link(&request);
    if (result == LINK_WIFI) return true;  // reuse the probe for clock, alerts and calendar
    return result == LINK_BLE && gw_http_get(cfg, "/api/v1/health", health, capacity);
}

// ImmortalWrt 24.10 Default LuCI (Bootstrap) Mobile Setup Portal (Zero External Dependencies)
static const char *PORTAL_HTML =
    "<!DOCTYPE html><html lang='zh-CN'><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1,maximum-scale=1'>"
    "<title>ePaper Hub - LuCI 配网控制台</title><style>"
    ":root{--bg:#f4f5f7;--card:#fff;--nav:#222;--bdr:#d9d9d9;--div:#e5e5e5;--ink:#333;--mut:#666;--pri:#0069d6;--pri-h:#0053ad;--ok:#28a745;--err:#c9302c;}"
    "@media(prefers-color-scheme:dark){:root{--bg:#181a1b;--card:#222526;--nav:#111314;--bdr:#383c3e;--div:#2f3335;--ink:#e8e6e3;--mut:#9e9a93;--pri:#2e8bff;--pri-h:#1a75e6;}}"
    "*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--ink);font:14px/1.5 -apple-system,BlinkMacSystemFont,'PingFang SC','Segoe UI',sans-serif;padding-bottom:32px}"
    "header{background:var(--nav);color:#fff;padding:0 14px;height:46px;display:flex;align-items:center;justify-content:space-between;box-shadow:0 2px 4px rgba(0,0,0,.25);position:sticky;top:0;z-index:10}"
    ".brand{font-size:16px;font-weight:700;letter-spacing:.3px;display:flex;align-items:center;gap:8px}"
    ".ver{font-size:11px;background:rgba(255,255,255,.15);padding:2px 6px;border-radius:3px;font-weight:500}"
    ".pill{font-size:11px;background:rgba(40,167,69,.2);color:#7ee29a;border:1px solid rgba(40,167,69,.45);padding:2px 8px;border-radius:12px;display:flex;align-items:center;gap:5px}"
    ".dot{width:7px;height:7px;border-radius:50%;background:#3ddc84}"
    ".wrap{max-width:680px;margin:14px auto;padding:0 12px}"
    ".cbi-section{background:var(--card);border:1px solid var(--bdr);border-radius:4px;margin-bottom:14px;box-shadow:0 1px 2px rgba(0,0,0,.04)}"
    ".cbi-section h3{margin:0;padding:10px 14px;font-size:14px;font-weight:700;border-bottom:1px solid var(--div);display:flex;justify-content:space-between;align-items:center}"
    ".cbi-desc{padding:8px 14px 0;font-size:12px;color:var(--mut)}"
    ".cbi-body{padding:12px 14px}"
    ".tbl{width:100%;border-collapse:collapse;font-size:13px}"
    ".tbl tr{border-bottom:1px solid var(--div)}.tbl tr:last-child{border-bottom:0}"
    ".tbl td{padding:7px 4px}.tbl td:first-child{color:var(--mut);width:38%;font-weight:600}"
    ".cbi-val{margin-bottom:12px}.cbi-val:last-child{margin-bottom:0}"
    ".cbi-val label{display:block;font-size:13px;font-weight:600;margin-bottom:4px}"
    ".hint{font-size:11px;color:var(--mut);margin-top:3px}"
    "input,select{width:100%;padding:8px 10px;border:1px solid var(--bdr);border-radius:3px;background:var(--card);color:var(--ink);font-size:14px}"
    "input:focus,select:focus{outline:none;border-color:var(--pri);box-shadow:0 0 0 2px rgba(0,105,214,.2)}"
    ".pwd-wrap{position:relative}.pwd-wrap input{padding-right:54px}"
    ".pwd-btn{position:absolute;right:6px;top:50%;transform:translateY(-50%);border:1px solid var(--bdr);background:var(--bg);color:var(--ink);font-size:11px;padding:3px 7px;border-radius:3px;cursor:pointer}"
    ".grid2{display:grid;grid-template-columns:1fr 1fr;gap:10px}"
    ".scan-list{max-height:210px;overflow-y:auto;border:1px solid var(--div);border-radius:3px;margin-top:8px}"
    ".scan-row{display:flex;justify-content:space-between;align-items:center;padding:9px 10px;border-bottom:1px solid var(--div);cursor:pointer;font-size:13px}"
    ".scan-row:last-child{border-bottom:0}.scan-row:active,.scan-row:hover{background:rgba(0,105,214,.09)}"
    ".rssi{font-size:11px;color:var(--mut);font-family:ui-monospace,monospace}"
    ".actions{display:flex;justify-content:flex-end;gap:8px;flex-wrap:wrap;padding:10px 14px;border-top:1px solid var(--div);background:rgba(0,0,0,.02)}"
    ".btn{border:1px solid var(--bdr);background:var(--card);color:var(--ink);padding:8px 14px;border-radius:3px;font-size:13px;font-weight:600;cursor:pointer}"
    ".btn-pri{background:var(--pri);border-color:var(--pri);color:#fff}.btn-pri:hover{background:var(--pri-h)}"
    ".btn-sm{padding:4px 10px;font-size:12px}.btn-dng{color:var(--err);border-color:rgba(201,48,44,.45)}"
    ".alert{padding:10px 14px;border-radius:4px;margin-bottom:12px;font-size:13px;display:none;background:rgba(0,105,214,.12);border:1px solid var(--pri);color:var(--ink)}"
    "</style></head><body>"
    "<header><div class='brand'>ePaper Hub <span class='ver'>Immortal-LuCI · v3.3</span></div>"
    "<div class='pill'><span class='dot'></span>AP 配网模式</div></header>"
    "<div class='wrap'><div id='msg' class='alert'></div>"
    "<div class='cbi-section'><h3><span>系统概览</span><span id='st-bat' style='font-size:12px;color:var(--mut)'>读取中...</span></h3>"
    "<div class='cbi-body' style='padding-top:4px;padding-bottom:4px'><table class='tbl'>"
    "<tr><td>硬件型号</td><td>Waveshare ESP32-S3-ePaper-1.54 V1</td></tr>"
    "<tr><td>MAC 地址</td><td id='st-mac'>--</td></tr>"
    "<tr><td>室内温湿度</td><td id='st-env'>--</td></tr>"
    "<tr><td>存储卡 / Wi-Fi</td><td id='st-sd'>--</td></tr>"
    "</table></div></div>"
    "<div class='cbi-section'><h3><span>附近 2.4GHz 无线网络</span>"
    "<button type='button' class='btn btn-sm' id='scan-btn' onclick='scanWifi()'>扫描 Wi-Fi</button></h3>"
    "<div class='cbi-desc'>ESP32-S3 仅支持 2.4GHz 频段；点击扫描结果可自动填入下方 SSID。</div>"
    "<div class='cbi-body'><div id='scan-box' class='scan-list'><div class='scan-row' style='color:var(--mut);cursor:default'>点击右上角「扫描 Wi-Fi」发现附近热点</div></div></div></div>"
    "<form method='POST' action='/save' onsubmit='return onSave(this)'>"
    "<div class='cbi-section'><h3><span>无线与树莓派网关配置</span></h3><div class='cbi-body'>"
    "<div class='cbi-val'><label>Wi-Fi 名称 (SSID)</label><input id='f-ssid' name='ssid' required placeholder='选择上方热点或手动输入 2.4G SSID'></div>"
    "<div class='cbi-val'><label>Wi-Fi 密码</label><div class='pwd-wrap'><input id='f-pass' name='pass' type='password' placeholder='留空则保持原密码（修改同 SSID 时）'>"
    "<button type='button' class='pwd-btn' onclick='togPwd()'>显示</button></div></div>"
    "<div class='cbi-val'><label>树莓派 Docker 网关地址</label><input id='f-gw' name='gw' required>"
    "<div class='hint'>局域网内树莓派后台地址，如 http://epaper-hub.local:8080</div></div>"
    "<div class='cbi-val'><label>设备鉴权 Token</label><input id='f-tok' name='tok' placeholder='在树莓派后台「概览」页复制'></div>"
    "</div></div>"
    "<div class='cbi-section'><h3><span>屏幕显示与休眠偏好</span></h3><div class='cbi-body'><div class='grid2'>"
    "<div class='cbi-val'><label>系统语言</label><select id='f-lang' name='lang'><option value='0'>中文（默认）</option><option value='1'>English</option></select></div>"
    "<div class='cbi-val'><label>阅读字号</label><select id='f-fpx' name='fpx'><option value='16'>16px</option><option value='20'>20px（推荐）</option><option value='24'>24px（大字）</option></select></div>"
    "<div class='cbi-val'><label>顶部常驻状态栏</label><select id='f-tbar' name='tbar'><option value='1'>开启（显示时间/天气）</option><option value='0'>隐藏（全屏内容）</option></select></div>"
    "<div class='cbi-val'><label>屏幕外观</label><select id='f-dark' name='dark'><option value='0'>浅色（白底黑字）</option><option value='1'>深色（黑底白字）</option></select></div>"
    "<div class='cbi-val'><label>自动休眠时长</label><select id='f-slps' name='slps'><option value='15'>15 秒</option><option value='30'>30 秒（推荐）</option><option value='60'>60 秒</option><option value='180'>3 分钟</option></select></div>"
    "<div class='cbi-val'><label>板载指示灯</label><select id='f-led' name='led'><option value='1'>开启</option><option value='0'>关闭（床头防打扰）</option></select></div>"
    "</div></div>"
    "<div class='actions'><button type='button' class='btn btn-dng' onclick='rebootDev()'>仅重启</button>"
    "<button type='submit' class='btn btn-pri' id='save-btn'>保存并应用</button></div></div>"
    "</form></div><script>"
    "function togPwd(){var i=document.getElementById('f-pass');i.type=i.type==='password'?'text':'password';}"
    "function pick(s){document.getElementById('f-ssid').value=s;document.getElementById('f-pass').focus();}"
    "async function loadSt(){try{var r=await fetch('/api/status');var d=await r.json();"
    "document.getElementById('st-mac').textContent=d.mac;"
    "document.getElementById('st-bat').textContent='电池 '+d.bat_pct+'% ('+d.bat_v+'V)';"
    "document.getElementById('st-env').textContent=d.temp_c+'°C · 湿度 '+d.hum_pct+'%';"
    "document.getElementById('st-sd').textContent=(d.sd_ok?'TF卡已挂载':'未插TF卡')+' / '+(d.ssid||'未配网');"
    "if(d.ssid)document.getElementById('f-ssid').value=d.ssid;"
    "if(d.gw)document.getElementById('f-gw').value=d.gw;"
    "if(d.tok_set)document.getElementById('f-tok').placeholder='已配置（留空保持不变）';"
    "document.getElementById('f-lang').value=String(d.lang);"
    "document.getElementById('f-fpx').value=String(d.fpx);"
    "document.getElementById('f-tbar').value=String(d.tbar);"
    "document.getElementById('f-dark').value=String(d.dark);"
    "document.getElementById('f-slps').value=String(d.slps);"
    "document.getElementById('f-led').value=String(d.led);}catch(e){}}"
    "async function scanWifi(){var b=document.getElementById('scan-btn'),box=document.getElementById('scan-box');"
    "b.disabled=true;b.textContent='扫描中...';box.textContent='正在扫描 2.4GHz 信号，请稍候 2 秒...';"
    "try{var r=await fetch('/api/scan');var arr=await r.json();box.textContent='';"
    "if(!arr.length){var e=document.createElement('div');e.className='scan-row';e.style.color='var(--mut)';e.textContent='未扫到 2.4G 热点，请重试';box.appendChild(e);}"
    "else{arr.forEach(function(x){var row=document.createElement('div');row.className='scan-row';row.addEventListener('click',function(){pick(x.ssid);});"
    "var bEl=document.createElement('b');bEl.textContent=x.ssid;var sp=document.createElement('span');sp.className='rssi';sp.textContent=x.auth+' · '+x.rssi+' dBm';"
    "row.appendChild(bEl);row.appendChild(sp);box.appendChild(row);});}}catch(e){box.textContent='扫描失败';}"
    "b.disabled=false;b.textContent='重新扫描';}"
    "function onSave(){var m=document.getElementById('msg');m.style.display='block';m.textContent='正在写入 NVS 并重启连接 Wi-Fi，请切回家庭 Wi-Fi...';document.getElementById('save-btn').disabled=true;return true;}"
    "async function rebootDev(){if(!confirm('确认重启设备？'))return;await fetch('/api/reboot',{method:'POST'});var m=document.getElementById('msg');m.style.display='block';m.textContent='设备正在重启...';}"
    "loadSt();</script></body></html>";

static const char *SAVED_HTML =
    "<!DOCTYPE html><html lang='zh-CN'><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'><title>已保存 - ePaper Hub</title>"
    "<style>body{margin:0;background:#f4f5f7;font:14px/1.6 -apple-system,sans-serif;color:#333}"
    "header{background:#222;color:#fff;padding:12px 16px;font-weight:700}"
    ".box{max-width:460px;margin:28px auto;background:#fff;border:1px solid #d9d9d9;border-radius:4px;padding:18px}"
    ".ok{color:#28a745;font-size:17px;font-weight:700;margin-bottom:8px}</style></head><body>"
    "<header>ePaper Hub · LuCI 配网控制台</header><div class='box'>"
    "<div class='ok'>✓ 配置已保存并应用</div>"
    "<p>设备正在重启，联网结果请在设备或网关中确认。</p>"
    "<p style='color:#666;font-size:12px'>现在可以将手机切回家庭 Wi-Fi，访问树莓派后台查看实机状态。</p></div></body></html>";

// Decode directly from the form so percent-encoded UTF-8 is never truncated.
static bool parse_kv(const char *body, const char *key, char *out, size_t capacity) {
    size_t klen = strlen(key);
    for (const char *p = body; p && *p;) {
        if (!strncmp(p, key, klen) && p[klen] == '=') {
            size_t used = 0;
            p += klen + 1;
            while (*p && *p != '&') {
                if (used + 1 >= capacity) return false;
                char v = *p++;
                if (v == '+') v = ' ';
                else if (v == '%') {
                    if (!p[0] || !p[1] || !isxdigit((unsigned char)p[0]) || !isxdigit((unsigned char)p[1])) return false;
                    char hex[3] = {p[0], p[1], 0};
                    v = (char)strtol(hex, NULL, 16);
                    if (!v) return false;
                    p += 2;
                }
                out[used++] = v;
            }
            out[used] = 0;
            return true;
        }
        p = strchr(p, '&');
        if (p) ++p;
    }
    return false;
}

static esp_err_t portal_get(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, PORTAL_HTML, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t portal_redirect(httpd_req_t *req) {
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t portal_api_status(httpd_req_t *req) {
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    float tc = 0.0f, rh = 0.0f;
    bsp_shtc3_read(&tc, &rh);
    float bv = bsp_battery_voltage();
    uint8_t bp = bsp_battery_percent();
    cJSON *root = cJSON_CreateObject();
    char mstr[24];
    snprintf(mstr, sizeof(mstr), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]);
    cJSON_AddStringToObject(root, "mac", mstr);
    cJSON_AddNumberToObject(root, "bat_pct", bp);
    char bv_s[12], tc_s[12];
    snprintf(bv_s, sizeof(bv_s), "%.2f", bv);
    snprintf(tc_s, sizeof(tc_s), "%.1f", tc);
    cJSON_AddStringToObject(root, "bat_v", bv_s);
    cJSON_AddStringToObject(root, "temp_c", tc_s);
    cJSON_AddNumberToObject(root, "hum_pct", (int)(rh + 0.5f));
    cJSON_AddBoolToObject(root, "sd_ok", bsp_sdcard_is_mounted());
    if (s_portal_cfg) {
        cJSON_AddStringToObject(root, "ssid", s_portal_cfg->ssid);
        cJSON_AddStringToObject(root, "gw", s_portal_cfg->gateway_url);
        cJSON_AddBoolToObject(root, "tok_set", s_portal_cfg->device_token[0] != 0);
        cJSON_AddNumberToObject(root, "lang", s_portal_cfg->lang);
        cJSON_AddNumberToObject(root, "fpx", s_portal_cfg->book_font_px);
        cJSON_AddNumberToObject(root, "tbar", s_portal_cfg->topbar_on);
        cJSON_AddNumberToObject(root, "dark", s_portal_cfg->dark_mode);
        cJSON_AddNumberToObject(root, "slps", s_portal_cfg->sleep_sec);
        cJSON_AddNumberToObject(root, "led", s_portal_cfg->led_en);
    }
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    httpd_resp_set_type(req, "application/json");
    esp_err_t ret = httpd_resp_send(req, json ? json : "{}", HTTPD_RESP_USE_STRLEN);
    if (json) free(json);
    return ret;
}

static esp_err_t portal_api_scan(httpd_req_t *req) {
    wifi_scan_config_t sc = {.show_hidden = false};
    cJSON *arr = cJSON_CreateArray();
    if (esp_wifi_scan_start(&sc, true) == ESP_OK) {
        uint16_t num = 16;
        wifi_ap_record_t *recs = (wifi_ap_record_t *)malloc(num * sizeof(wifi_ap_record_t));
        if (recs && esp_wifi_scan_get_ap_records(&num, recs) == ESP_OK) {
            for (int i = 0; i < num; i++) {
                const char *ss = (const char *)recs[i].ssid;
                if (!ss[0]) continue;
                bool dup = false;
                for (int j = 0; j < i; j++) {
                    if (strcmp((const char *)recs[j].ssid, ss) == 0) { dup = true; break; }
                }
                if (dup) continue;
                cJSON *item = cJSON_CreateObject();
                cJSON_AddStringToObject(item, "ssid", ss);
                cJSON_AddNumberToObject(item, "rssi", recs[i].rssi);
                cJSON_AddStringToObject(item, "auth", recs[i].authmode == WIFI_AUTH_OPEN ? "开放" : "WPA2/3");
                cJSON_AddItemToArray(arr, item);
            }
        } else {
            esp_wifi_clear_ap_list();
        }
        if (recs) free(recs);
    }
    char *json = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    httpd_resp_set_type(req, "application/json");
    esp_err_t ret = httpd_resp_send(req, json ? json : "[]", HTTPD_RESP_USE_STRLEN);
    if (json) free(json);
    return ret;
}

static esp_err_t portal_api_reboot(httpd_req_t *req) {
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, "{\"ok\":true}", HTTPD_RESP_USE_STRLEN);
    s_portal_saved = true;
    return ESP_OK;
}

static esp_err_t portal_post(httpd_req_t *req) {
    char buf[1024] = {0};
    if (s_portal_saved) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Already saved");
    if (!s_portal_cfg || !req->content_len || req->content_len >= sizeof(buf))
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid configuration");
    size_t used = 0;
    while (used < req->content_len) {
        int n = httpd_req_recv(req, buf + used, req->content_len - used);
        if (n <= 0) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Incomplete configuration");
        used += n;
    }
    app_net_cfg_t next = *s_portal_cfg;
    char new_ssid[33] = {0}, new_pass[65] = {0}, new_tok[65] = {0}, num_s[16] = {0};
    if (memchr(buf, 0, used) ||
        !parse_kv(buf, "ssid", new_ssid, sizeof(new_ssid)) || !new_ssid[0] ||
        !parse_kv(buf, "pass", new_pass, sizeof(new_pass)) ||
        !parse_kv(buf, "gw", next.gateway_url, sizeof(next.gateway_url)) || !next.gateway_url[0] ||
        !parse_kv(buf, "tok", new_tok, sizeof(new_tok)))
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing, invalid or oversized field");
    if (new_tok[0]) {
        strncpy(next.device_token, new_tok, sizeof(next.device_token) - 1);
        next.device_token[sizeof(next.device_token) - 1] = 0;
    }
    net_cfg_wifi_upsert(&next, new_ssid, new_pass, new_pass[0] != 0, true);
    if (parse_kv(buf, "lang", num_s, sizeof(num_s))) {
        int v = atoi(num_s);
        if (v == 0 || v == 1) next.lang = (uint8_t)v;
    }
    if (parse_kv(buf, "fpx",  num_s, sizeof(num_s))) {
        int v = atoi(num_s);
        if (v == 16 || v == 20 || v == 24) next.book_font_px = (uint8_t)v;
    }
    if (parse_kv(buf, "tbar", num_s, sizeof(num_s))) next.topbar_on = atoi(num_s) ? 1 : 0;
    if (parse_kv(buf, "dark", num_s, sizeof(num_s))) next.dark_mode = atoi(num_s) ? 1 : 0;
    if (parse_kv(buf, "slps", num_s, sizeof(num_s))) {
        int v = atoi(num_s);
        if (v >= 10 && v <= 180) next.sleep_sec = (uint8_t)v;
    }
    if (parse_kv(buf, "led",  num_s, sizeof(num_s))) next.led_en = atoi(num_s) ? 1 : 0;
    if (!net_cfg_save(&next))
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Save failed. Please retry.");
    *s_portal_cfg = next;
    wifi_network_changed();
    s_portal_saved = true;
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, SAVED_HTML, HTTPD_RESP_USE_STRLEN);
}

void wifi_start_portal_blocking(app_net_cfg_t *cfg, int duration_sec) {
    ensure_netif_init();
    s_portal_cfg = cfg;
    s_portal_saved = false;

    wifi_config_t ap_cfg = {0};
    strcpy((char *)ap_cfg.ap.ssid, "ePaper-Setup");
    ap_cfg.ap.ssid_len = strlen("ePaper-Setup");
    ap_cfg.ap.channel = 1;
    ap_cfg.ap.max_connection = 4;
    ap_cfg.ap.authmode = WIFI_AUTH_OPEN;

    // AP+STA mode allows live 2.4GHz Wi-Fi scanning right from the phone portal!
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    httpd_handle_t srv = NULL;
    httpd_config_t hcfg = HTTPD_DEFAULT_CONFIG();
    hcfg.max_uri_handlers = 12;
    hcfg.stack_size = 8192;
    if (httpd_start(&srv, &hcfg) == ESP_OK) {
        httpd_uri_t uris[] = {
            {.uri = "/",                    .method = HTTP_GET,  .handler = portal_get},
            {.uri = "/save",                .method = HTTP_POST, .handler = portal_post},
            {.uri = "/api/status",          .method = HTTP_GET,  .handler = portal_api_status},
            {.uri = "/api/scan",            .method = HTTP_GET,  .handler = portal_api_scan},
            {.uri = "/api/reboot",          .method = HTTP_POST, .handler = portal_api_reboot},
            {.uri = "/generate_204",        .method = HTTP_GET,  .handler = portal_redirect},
            {.uri = "/hotspot-detect.html", .method = HTTP_GET,  .handler = portal_redirect},
            {.uri = "/connecttest.txt",     .method = HTTP_GET,  .handler = portal_redirect},
        };
        for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
            httpd_register_uri_handler(srv, &uris[i]);
        }
    }

    int elapsed = 0;
    while (!s_portal_saved && elapsed < duration_sec * 10) {
        (void)esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(100));
        elapsed++;
    }
    vTaskDelay(pdMS_TO_TICKS(400)); // let browser finish receiving SAVED_HTML before reboot
    if (srv) httpd_stop(srv);
    esp_wifi_stop();
}

static uint8_t pcm16_to_ulaw(int16_t pcm) {
    const int BIAS = 0x84;
    const int CLIP = 32635;
    int sign = (pcm < 0) ? 0x80 : 0;
    int mag = (pcm < 0) ? -pcm : pcm;
    if (mag > CLIP) mag = CLIP;
    mag += BIAS;
    int exp = 7;
    for (int mask = 0x4000; (mag & mask) == 0 && exp > 0; exp--, mask >>= 1) {}
    int mant = (mag >> (exp + 3)) & 0x0F;
    return (uint8_t)(~(sign | (exp << 4) | mant));
}

static uint8_t *compress_wav_for_ble(const uint8_t *wav_buf, size_t wav_len, size_t *out_len) {
    if (!wav_buf || wav_len <= 44) return NULL;
    size_t in_samples = (wav_len - 44) / 2;
    size_t out_samples = in_samples / 2; // 16kHz -> 8kHz mono G.711 u-law (4:1 smaller!)
    if (out_samples == 0) return NULL;
    size_t total = 44 + out_samples;
    uint8_t *out = malloc(total);
    if (!out) return NULL;
    uint32_t riff_sz = (uint32_t)(36 + out_samples);
    uint32_t fmt_sz = 16;
    uint16_t fmt_tag = 7; // WAVE_FORMAT_MULAW
    uint16_t ch = 1;
    uint32_t sr = 8000;
    uint32_t br = 8000;
    uint16_t ba = 1;
    uint16_t bps = 8;
    uint32_t data_sz = (uint32_t)out_samples;
    memcpy(out + 0, "RIFF", 4); memcpy(out + 4, &riff_sz, 4); memcpy(out + 8, "WAVE", 4);
    memcpy(out + 12, "fmt ", 4); memcpy(out + 16, &fmt_sz, 4); memcpy(out + 20, &fmt_tag, 2);
    memcpy(out + 22, &ch, 2); memcpy(out + 24, &sr, 4); memcpy(out + 28, &br, 4);
    memcpy(out + 32, &ba, 2); memcpy(out + 34, &bps, 2);
    memcpy(out + 36, "data", 4); memcpy(out + 40, &data_sz, 4);
    const int16_t *pcm = (const int16_t *)(wav_buf + 44);
    for (size_t i = 0; i < out_samples; i++) {
        int32_t avg = ((int32_t)pcm[i * 2] + (int32_t)pcm[i * 2 + 1]) / 2;
        out[44 + i] = pcm16_to_ulaw((int16_t)avg);
    }
    *out_len = total;
    return out;
}

static bool http_get(const app_net_cfg_t *cfg, const char *path, char *out_buf, size_t out_len,
                     bool (*cancelled)(void)) {
    if (cancelled && cancelled()) return false;
    if (!cancelled) diag_set_stage("HTTP_GET");
    (void)esp_task_wdt_reset();
    if (!s_wifi_active && ble_bridge_is_ready()) {
        size_t got = 0;
        bool ok = ble_bridge_http_request_ex("GET", path, "", NULL, 0,
                                             (uint8_t *)out_buf, out_len > 0 ? out_len - 1 : 0,
                                             &got, NULL, 12000, NULL, cancelled);
        if (out_buf && out_len > 0) out_buf[got < out_len ? got : out_len - 1] = 0;
        return ok;
    }
    return http_get_wifi(cfg, path, out_buf, out_len, cancelled, false);
}

static bool http_get_wifi(const app_net_cfg_t *cfg, const char *path, char *out_buf, size_t out_len,
                          bool (*cancelled)(void), bool probe) {
    if (!out_buf || out_len < 2) return false;
    char url[256];
    snprintf(url, sizeof(url), "%s%s", cfg->gateway_url, path);
    esp_http_client_config_t hcfg = {.url = url, .timeout_ms = probe ? 1800 : 5000,
                                     .disable_auto_redirect = true};
    esp_http_client_handle_t cli = esp_http_client_init(&hcfg);
    if (!cli) return false;
    // Health is public. Do not forward credentials to an unverified network.
    if (!probe && cfg->device_token[0]) esp_http_client_set_header(cli, "X-Device-Token", cfg->device_token);

    bool ok = false;
    int64_t deadline = esp_timer_get_time() + (probe ? 3000000LL : 12000000LL);
    (void)esp_task_wdt_reset();
    if (esp_http_client_open(cli, 0) == ESP_OK && (!cancelled || !cancelled())) {
        (void)esp_task_wdt_reset();
        esp_http_client_fetch_headers(cli);
        if (esp_http_client_get_status_code(cli) == 200) {
            int total = 0;
            while (total < (int)out_len - 1 && esp_timer_get_time() < deadline && (!cancelled || !cancelled())) {
                (void)esp_task_wdt_reset();
                int r = esp_http_client_read(cli, out_buf + total, (int)out_len - 1 - total);
                if (r <= 0) break;
                total += r;
            }
            out_buf[total] = 0;
            ok = total > 0 && esp_http_client_is_complete_data_received(cli);
        }
    }
    esp_http_client_close(cli);
    esp_http_client_cleanup(cli);
    (void)esp_task_wdt_reset();
    return ok;
}

bool gw_http_get(const app_net_cfg_t *cfg, const char *path, char *out_buf, size_t out_len) {
    return http_get(cfg, path, out_buf, out_len, NULL);
}

gw_query_result_t gw_query(const app_net_cfg_t *cfg, const char *path, char *out_buf, size_t out_len,
                          bool allow_ble_fallback, bool (*cancelled)(void)) {
    network_request_t request = {.cfg = cfg, .timeout_ms = 5000, .allow_ble = allow_ble_fallback,
                                 .cancelled = cancelled};
    link_result_t result = select_link(&request);
    if (result == LINK_NO_GATEWAY) return GW_QUERY_FAILED;
    if (result != LINK_WIFI && result != LINK_BLE) return GW_QUERY_NO_LINK;
    bool ok = http_get(cfg, path, out_buf, out_len, cancelled);
    wifi_disconnect();
    return ok ? GW_QUERY_OK : GW_QUERY_FAILED;
}

bool gw_http_post_json(const app_net_cfg_t *cfg, const char *path, const char *json_body) {
    diag_set_stage("HTTP_POST");
    (void)esp_task_wdt_reset();
    if (!s_wifi_active && ble_bridge_is_ready()) {
        return ble_bridge_http_request("POST", path, "application/json",
                                       (const uint8_t *)json_body, json_body ? strlen(json_body) : 0,
                                       NULL, 0, NULL, NULL, 10000);
    }
    char url[256];
    snprintf(url, sizeof(url), "%s%s", cfg->gateway_url, path);
    esp_http_client_config_t hcfg = {.url = url, .method = HTTP_METHOD_POST, .timeout_ms = 4000};
    esp_http_client_handle_t cli = esp_http_client_init(&hcfg);
    if (!cli) return false;
    esp_http_client_set_header(cli, "Content-Type", "application/json");
    if (cfg->device_token[0]) esp_http_client_set_header(cli, "X-Device-Token", cfg->device_token);
    esp_http_client_set_post_field(cli, json_body, strlen(json_body));
    (void)esp_task_wdt_reset();
    bool ok = (esp_http_client_perform(cli) == ESP_OK && esp_http_client_get_status_code(cli) == 200);
    esp_http_client_cleanup(cli);
    (void)esp_task_wdt_reset();
    return ok;
}

bool gw_http_post_wav(const app_net_cfg_t *cfg, const char *path, const uint8_t *wav_buf, size_t wav_len, char *out_json, size_t out_len) {
    diag_set_stage("HTTP_VOICE");
    (void)esp_task_wdt_reset();
    if (!s_wifi_active && ble_bridge_is_ready()) {
        size_t comp_len = 0;
        uint8_t *comp = compress_wav_for_ble(wav_buf, wav_len, &comp_len);
        const uint8_t *send_ptr = comp ? comp : wav_buf;
        size_t send_len = comp ? comp_len : wav_len;
        size_t got = 0;
        bool ok = ble_bridge_http_request("POST", path, "audio/wav", send_ptr, send_len,
                                          (uint8_t *)out_json, out_len > 0 ? out_len - 1 : 0, &got, NULL, 25000);
        if (comp) free(comp);
        if (out_json && out_len > 0) out_json[got < out_len ? got : out_len - 1] = 0;
        return ok;
    }
    char url[256];
    snprintf(url, sizeof(url), "%s%s", cfg->gateway_url, path);
    // Keep socket timeout strictly below 30s TWDT (18s max wait per call) + feed WDT at every phase
    esp_http_client_config_t hcfg = {.url = url, .method = HTTP_METHOD_POST, .timeout_ms = 18000};
    esp_http_client_handle_t cli = esp_http_client_init(&hcfg);
    if (!cli) return false;
    esp_http_client_set_header(cli, "Content-Type", "audio/wav");
    if (cfg->device_token[0]) esp_http_client_set_header(cli, "X-Device-Token", cfg->device_token);

    bool ok = false;
    (void)esp_task_wdt_reset();
    if (esp_http_client_open(cli, (int)wav_len) == ESP_OK) {
        size_t sent = 0;
        while (sent < wav_len) {
            (void)esp_task_wdt_reset();
            size_t chunk = wav_len - sent;
            if (chunk > 4096) chunk = 4096;
            int w = esp_http_client_write(cli, (const char *)(wav_buf + sent), (int)chunk);
            if (w <= 0) break;
            sent += (size_t)w;
        }
        (void)esp_task_wdt_reset();
        esp_http_client_fetch_headers(cli);
        (void)esp_task_wdt_reset();
        if (esp_http_client_get_status_code(cli) == 200) {
            int total = 0;
            while (total < (int)out_len - 1) {
                (void)esp_task_wdt_reset();
                int r = esp_http_client_read(cli, out_json + total, (int)out_len - 1 - total);
                if (r <= 0) break;
                total += r;
            }
            out_json[total] = 0;
            ok = true;
        }
    }
    esp_http_client_close(cli);
    esp_http_client_cleanup(cli);
    (void)esp_task_wdt_reset();
    return ok;
}

bool gw_http_stream_play_pcm(const app_net_cfg_t *cfg, const char *path, uint8_t volume_pct) {
    if (volume_pct == 0) return true;
    diag_set_stage("AUDIO_PLAY");
    (void)esp_task_wdt_reset();
    if (!s_wifi_active && ble_bridge_is_ready()) {
        const size_t max_pcm = 320 * 1024; // Fits easily in 2MB PSRAM (~10s @ 16kHz 16-bit)
        uint8_t *pcm = malloc(max_pcm);
        if (!pcm) return false;
        size_t got = 0;
        bool ok = ble_bridge_http_request("GET", path, "", NULL, 0, pcm, max_pcm, &got, NULL, 25000);
        if (ok && got > 0 && bsp_audio_init(volume_pct)) {
            bsp_audio_pa_enable(true);
            vTaskDelay(pdMS_TO_TICKS(30));
            size_t off = 0;
            while (off < got) {
                (void)esp_task_wdt_reset();
                size_t chunk = got - off;
                if (chunk > 2048) chunk = 2048;
                bsp_audio_play_pcm_mono((const int16_t *)(pcm + off), chunk / 2);
                off += chunk;
            }
            vTaskDelay(pdMS_TO_TICKS(40));
            bsp_audio_pa_enable(false);
        }
        free(pcm);
        return ok;
    }
    char url[256];
    snprintf(url, sizeof(url), "%s%s", cfg->gateway_url, path);
    esp_http_client_config_t hcfg = {.url = url, .timeout_ms = 12000, .disable_auto_redirect = true};
    esp_http_client_handle_t cli = esp_http_client_init(&hcfg);
    if (!cli) return false;
    if (cfg->device_token[0]) esp_http_client_set_header(cli, "X-Device-Token", cfg->device_token);

    bool ok = false;
    (void)esp_task_wdt_reset();
    if (esp_http_client_open(cli, 0) == ESP_OK) {
        (void)esp_task_wdt_reset();
        esp_http_client_fetch_headers(cli);
        if (esp_http_client_get_status_code(cli) == 200 && bsp_audio_init(volume_pct)) {
            bsp_audio_pa_enable(true);
            vTaskDelay(pdMS_TO_TICKS(30));
            uint8_t buf[2048];
            int16_t pcm_out[1025];
            fw_pcm_carry_t carry = {0};
            while (1) {
                (void)esp_task_wdt_reset();
                int r = esp_http_client_read(cli, (char *)buf, sizeof(buf));
                if (r <= 0) break;
                size_t samples = fw_pcm_frame_bytes(&carry, buf, (size_t)r, pcm_out, 1025);
                if (samples > 0) bsp_audio_play_pcm_mono(pcm_out, samples);
            }
            vTaskDelay(pdMS_TO_TICKS(40));
            bsp_audio_pa_enable(false);
            ok = true;
        }
    }
    esp_http_client_close(cli);
    esp_http_client_cleanup(cli);
    (void)esp_task_wdt_reset();
    return ok;
}

static bool download_part(const void *context, const char *path, const char *dst_filepath) {
    const app_net_cfg_t *cfg = context;
    diag_set_stage("HTTP_DL");
    (void)esp_task_wdt_reset();
    if (!s_wifi_active && ble_bridge_is_ready()) {
        return ble_bridge_http_request("GET", path, "", NULL, 0, NULL, 0, NULL, dst_filepath, 45000);
    }
    char url[256];
    snprintf(url, sizeof(url), "%s%s", cfg->gateway_url, path);
    // CRITICAL: Keep single read timeout (12s) strictly below 30s TWDT (was 35s!)
    esp_http_client_config_t hcfg = {.url = url, .timeout_ms = 12000, .disable_auto_redirect = true};
    esp_http_client_handle_t cli = esp_http_client_init(&hcfg);
    if (!cli) return false;
    if (cfg->device_token[0]) esp_http_client_set_header(cli, "X-Device-Token", cfg->device_token);

    bool ok = false;
    (void)esp_task_wdt_reset();
    if (esp_http_client_open(cli, 0) == ESP_OK) {
        (void)esp_task_wdt_reset();
        int64_t length = esp_http_client_fetch_headers(cli);
        if (length >= 0 && esp_http_client_get_status_code(cli) == 200) {
            FILE *f = fopen(dst_filepath, "wb");
            if (f) {
                char buf[4096];
                int64_t dl_deadline = esp_timer_get_time() + 45000000LL;
                int64_t written = 0;
                while (esp_timer_get_time() < dl_deadline) {
                    (void)esp_task_wdt_reset();
                    int r = esp_http_client_read(cli, buf, sizeof(buf));
                    if (r < 0 || (r > 0 && fwrite(buf, 1, (size_t)r, f) != (size_t)r)) break;
                    written += r;
                    if ((r == 0 || written == length) && esp_http_client_is_complete_data_received(cli)) {
                        ok = written > 0 && (length == 0 || written == length);
                        break;
                    }
                    if (r == 0) break;
                }
                if (!asset_close(f)) ok = false;
            }
        }
    }
    esp_http_client_close(cli);
    esp_http_client_cleanup(cli);
    (void)esp_task_wdt_reset();
    return ok;
}

static bool download_asset(const app_net_cfg_t *cfg, const char *api, const char *dst,
                           size_t expected, bool reuse, int *synced) {
    asset_path_t path;
    if (!asset_prepare(&path, dst)) return false;
    if (reuse && asset_matches(dst, expected)) return true;
    if (!download_part(cfg, api, path.part) || !asset_matches(path.part, expected) || !asset_commit(&path)) {
        remove(path.part);
        ESP_LOGW(TAG, "Incomplete asset: %s", dst);
        return false;
    }
    if (synced) ++*synced;
    return true;
}

bool gw_http_download_file(const app_net_cfg_t *cfg, const char *api, const char *dst) {
    const char *ext = strrchr(dst, '.');
    size_t expected = ext && strcmp(ext, ".epimg") == 0 ? EPD_BUF_SIZE : 0;
    return download_asset(cfg, api, dst, expected, false, NULL);
}

static size_t manifest_size(cJSON *item, const char *key) {
    cJSON *field = cJSON_GetObjectItem(item, key);
    return cJSON_IsNumber(field) && field->valueint > 0 ? (size_t)field->valueint : 0;
}

static const char *manifest_digest(cJSON *item) {
    cJSON *value = cJSON_GetObjectItem(item, "sha256");
    if (!value) return NULL;
    return cJSON_IsString(value) ? value->valuestring : "";
}

static bool sync_photo(const app_net_cfg_t *cfg, cJSON *photos, const char *fn, const char *dst, int *synced) {
    if (!fw_safe_segment(fn, 96)) return false;
    media_item_t photo = {.dst = dst, .size = EPD_BUF_SIZE};
    cJSON *entry;
    cJSON_ArrayForEach(entry, photos) {
        const char *file = cJSON_GetStringValue(cJSON_GetObjectItem(entry, "file"));
        if (file && strcmp(fn, file) == 0) {
            photo.sha256 = manifest_digest(entry);
            break;
        }
    }
    char api[160];
    int n = snprintf(api, sizeof(api), "/api/v1/sync/photo/%s", fn);
    if (n <= 0 || (size_t)n >= sizeof(api)) return false;
    return media_sync(&photo, download_part, cfg, api, synced);
}

static bool sync_photo_list(const app_net_cfg_t *cfg, cJSON *photos, cJSON *items, bool standby, int *synced) {
    if (!cJSON_IsArray(items)) return items == NULL;
    asset_path_t path;
    if (!asset_prepare(&path, standby ? "/sdcard/photos/standby_list.txt" : "/sdcard/photos/order.txt")) return false;
    FILE *list = fopen(path.part, "w");
    if (!list) return false;
    bool ok = true;
    int count = cJSON_GetArraySize(items);
    for (int i = 0; i < count && i < (standby ? 20 : 30); ++i) {
        cJSON *item = cJSON_GetArrayItem(items, i);
        const char *fn = cJSON_GetStringValue(standby ? item : cJSON_GetObjectItem(item, "file"));
        if (!fw_safe_segment(fn, 96)) { ok = false; continue; }
        char dst[160];
        int dn = snprintf(dst, sizeof(dst), "/sdcard/photos/%s", fn);
        if (dn <= 0 || (size_t)dn >= sizeof(dst) ||
            !sync_photo(cfg, photos, fn, dst, synced) || fprintf(list, "%s\n", fn) < 0) ok = false;
    }
    if (asset_close(list) && ok && asset_commit(&path)) return true;
    remove(path.part);
    return false;
}

int gw_sync_all_assets(app_net_cfg_t *cfg, char *status_msg, size_t status_len, sync_progress_cb_t progress_cb) {
    if (!bsp_sdcard_is_mounted()) {
        snprintf(status_msg, status_len, "No TF Card mounted");
        return -1;
    }
    char ip[20] = "";
    wifi_retry_now();
    if (!wifi_connect_sta(cfg, 8000, ip, sizeof(ip))) {
        snprintf(status_msg, status_len, "WiFi connect failed");
        return -1;
    }

    mkdir("/sdcard/books", 0755);
    mkdir("/sdcard/fonts", 0755);
    mkdir("/sdcard/photos", 0755);
    mkdir("/sdcard/vocab", 0755);

    char *manifest_buf = (char *)malloc(32768);
    if (!manifest_buf) { wifi_disconnect(); return -1; }
    int synced = 0, failures = 0;
    bool manifest_ok = false;

    if (gw_http_get(cfg, "/api/v1/sync/manifest", manifest_buf, 32768)) {
        cJSON *root = cJSON_Parse(manifest_buf);
        manifest_ok = cJSON_IsObject(root) && cJSON_IsArray(cJSON_GetObjectItem(root, "books")) &&
                      cJSON_IsArray(cJSON_GetObjectItem(root, "fonts")) && cJSON_IsArray(cJSON_GetObjectItem(root, "photos"));
        if (manifest_ok) {
            // Sync system font size & photo slideshow interval
            cJSON *sfpx = cJSON_GetObjectItem(root, "system_font_px");
            if (cJSON_IsNumber(sfpx)) {
                int px = (int)sfpx->valuedouble;
                if (px == 16 || px == 20 || px == 24) cfg->book_font_px = (uint8_t)px;
            }
            cJSON *pint = cJSON_GetObjectItem(root, "photo_interval_min");
            if (cJSON_IsNumber(pint)) {
                int pm = (int)pint->valuedouble;
                if (pm >= 0 && pm <= 180) cfg->photo_interval_min = (uint8_t)pm;
            }

            // 1. Sync Books (always refresh small meta.json so renamed titles update!)
            if (progress_cb) progress_cb("1/4 同步电子书...");
            cJSON *books = cJSON_GetObjectItem(root, "books");
            int nb = cJSON_IsArray(books) ? cJSON_GetArraySize(books) : 0;
            for (int i = 0; i < nb && i < 30; i++) {
                cJSON *b = cJSON_GetArrayItem(books, i);
                const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(b, "id"));
                if (!fw_safe_segment(id, 64)) { failures++; continue; }
                char dir[128], dst[160], api[160], meta[160];
                int n1 = snprintf(dir, sizeof(dir), "/sdcard/books/%s", id);
                int n2 = snprintf(dst, sizeof(dst), "%s/content.txt", dir);
                int n3 = snprintf(api, sizeof(api), "/api/v1/sync/book/%s/content.txt", id);
                int n4 = snprintf(meta, sizeof(meta), "%s/meta.json", dir);
                if (n1 <= 0 || (size_t)n1 >= sizeof(dir) || n2 <= 0 || (size_t)n2 >= sizeof(dst) ||
                    n3 <= 0 || (size_t)n3 >= sizeof(api) || n4 <= 0 || (size_t)n4 >= sizeof(meta)) {
                    failures++;
                    continue;
                }
                mkdir(dir, 0755);
                // The manifest contains the complete meta.json for this exact revision.
                char *json = cJSON_PrintUnformatted(b);
                media_item_t book = {.dst = dst, .size = manifest_size(b, "size_bytes"),
                                     .sha256 = manifest_digest(b), .meta_path = meta, .meta_json = json};
                if (!media_sync(&book, download_part, cfg, api, &synced)) failures++;
                cJSON_free(json);
            }
            // 2. Sync Fonts (all 16/20/24px .epf families)
            if (progress_cb) progress_cb("2/4 同步字体库...");
            cJSON *fonts = cJSON_GetObjectItem(root, "fonts");
            int nf = cJSON_IsArray(fonts) ? cJSON_GetArraySize(fonts) : 0;
            for (int i = 0; i < nf && i < 12; i++) {
                cJSON *f = cJSON_GetArrayItem(fonts, i);
                const char *fid = cJSON_GetStringValue(cJSON_GetObjectItem(f, "id"));
                cJSON *sizes = cJSON_GetObjectItem(f, "sizes");
                int ns = cJSON_IsArray(sizes) ? cJSON_GetArraySize(sizes) : 0;
                for (int j = 0; j < ns; j++) {
                    cJSON *sz = cJSON_GetArrayItem(sizes, j);
                    const char *fn = cJSON_GetStringValue(cJSON_GetObjectItem(sz, "file"));
                    if (!fw_safe_segment(fid, 64) || !fw_safe_segment(fn, 96)) { failures++; continue; }
                    char dst[160], api[160];
                    int dn = snprintf(dst, sizeof(dst), "/sdcard/fonts/%s", fn);
                    int an = snprintf(api, sizeof(api), "/api/v1/sync/font/%s/%s", fid, fn);
                    if (dn <= 0 || (size_t)dn >= sizeof(dst) || an <= 0 || (size_t)an >= sizeof(api)) {
                        failures++;
                        continue;
                    }
                    if (!download_asset(cfg, api, dst, manifest_size(sz, "bytes"), true, &synced)) failures++;
                }
            }
            // Sync preferred active font from Web Admin if set
            // Apply the Web-Admin default font ONLY when the device has no usable local pick yet;
            // otherwise every "Sync Pi" would silently revert the typeface chosen on the device.
            const char *af = cJSON_GetStringValue(cJSON_GetObjectItem(root, "active_font"));
            struct stat font_cur_st;
            bool have_local_font = cfg->font_path[0] && stat(cfg->font_path, &font_cur_st) == 0;
            if (!have_local_font && af && af[0] && strcmp(af, "default") != 0) {
                char cand[128];
                snprintf(cand, sizeof(cand), "/sdcard/fonts/%s_%u.epf", af, (unsigned)cfg->book_font_px);
                struct stat st;
                if (stat(cand, &st) == 0) {
                    strncpy(cfg->font_path, cand, sizeof(cfg->font_path) - 1);
                    cfg->font_path[sizeof(cfg->font_path) - 1] = 0;
                }
            }
            // 3. Sync Photos (.epimg + multi-standby rotation list + custom order.txt)
            if (progress_cb) progress_cb("3/4 同步电子相框...");
            cJSON *photos = cJSON_GetObjectItem(root, "photos");
            if (!sync_photo_list(cfg, photos, photos, false, &synced)) failures++;
            if (!sync_photo_list(cfg, photos, cJSON_GetObjectItem(root, "standby_photos"), true, &synced)) failures++;

            const char *standby = cJSON_GetStringValue(cJSON_GetObjectItem(root, "standby_photo"));
            if (standby && standby[0]) {
                if (!sync_photo(cfg, photos, standby, "/sdcard/photos/standby.epimg", &synced)) failures++;
            }
            if (!cJSON_IsFalse(cJSON_GetObjectItem(root, "daily_calendar_enabled")) &&
                !download_asset(cfg, "/api/v1/daily/calendar.epimg", "/sdcard/photos/daily_calendar.epimg",
                                EPD_BUF_SIZE, false, &synced)) failures++;
            // 4. Sync Custom Mode Order & Enabled Flags
            cJSON *modes = cJSON_GetObjectItem(root, "modes");
            if (cJSON_IsArray(modes)) {
                static const char *MODE_NAMES[7] = {"clock", "dashboard", "voice", "book", "vocab", "photo", "settings"};
                uint8_t cnt = 0;
                bool seen[7] = {false};
                int nm = cJSON_GetArraySize(modes);
                for (int i = 0; i < nm && cnt < 7; i++) {
                    const char *mid = cJSON_GetStringValue(cJSON_GetArrayItem(modes, i));
                    if (!mid) continue;
                    for (uint8_t k = 0; k < 7; k++) {
                        if (strcmp(mid, MODE_NAMES[k]) == 0 && !seen[k]) {
                            seen[k] = true;
                            cfg->mode_order[cnt++] = k;
                            break;
                        }
                    }
                }
                if (cnt > 0) {
                    if (!seen[6] && cnt < 7) cfg->mode_order[cnt++] = 6;
                    cfg->mode_count = cnt;
                }
            }
            if (!net_cfg_save(cfg)) failures++;
        }
        cJSON_Delete(root);
    }
    if (!manifest_ok) {
        failures++;
    } else {
        // 5. Refresh vocab deck JSON (honors on-device vocab_deck selection!)
        if (progress_cb) progress_cb("4/4 同步单词本...");
        static const char *DECK_IDS[8] = {"oxford", "ielts", "toefl", "cet4", "cet6", "kaoyan", "gre", "daily"};
        char vapi[64];
        snprintf(vapi, sizeof(vapi), "/api/v1/vocab/deck?deck=%s", DECK_IDS[cfg->vocab_deck % 8]);
        if (!download_asset(cfg, vapi, "/sdcard/vocab/deck.json", 0, false, &synced)) failures++;
    }

    free(manifest_buf);
    wifi_disconnect();
    if (failures) {
        snprintf(status_msg, status_len, "OK %d / ERR %d", synced, failures);
        return -1;
    }
    snprintf(status_msg, status_len, "Synced %d items OK", synced);
    return synced;
}
