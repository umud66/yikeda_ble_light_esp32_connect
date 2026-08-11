#include "web_ui.h"
#include "coral_ble.h"
#include "app_config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_http_server.h"
#include "esp_log.h"

static const char *TAG = "web";

/* HTTP 服务器只有一个工作任务，状态响应缓冲区无需占用该任务的栈。 */
static char s_status_json[4096];

static const char INDEX_HTML[] =
"<!doctype html><html lang='zh-CN'><head>"
"<meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>珊瑚灯 ESP32 网关</title>"
"<style>body{font-family:system-ui,sans-serif;max-width:760px;margin:30px auto;padding:0 16px;background:#f6f7f9;color:#222}"
".card{background:#fff;border-radius:14px;padding:18px;margin:14px 0;box-shadow:0 2px 12px #0001}"
"button{font-size:18px;padding:12px 22px;margin:6px;border:0;border-radius:10px;cursor:pointer}"
".on{background:#18a558;color:#fff}.off{background:#d64545;color:#fff}.secondary{background:#e8ebef}"
"code,pre{font-family:ui-monospace,monospace;font-size:12px;word-break:break-all;white-space:pre-wrap}"
"input{box-sizing:border-box;width:100%;padding:12px;font-family:ui-monospace,monospace;border:1px solid #bbb;border-radius:8px}"
".ready{color:#168447;font-weight:700}.bad{color:#c33;font-weight:700}.grid{display:grid;grid-template-columns:140px 1fr;gap:7px}"
"</style></head><body>"
"<h2>珊瑚灯 ESP32 网关</h2>"
"<div class='card'><div class='grid'>"
"<div>BLE 状态</div><div id='state'>...</div><div>目标</div><div id='target'>...</div>"
"<div>设备地址</div><div id='addr'>...</div><div>RSSI</div><div id='rssi'>...</div>"
"<div>Passcode</div><div id='pass'>...</div><div>错误</div><div id='err'>-</div>"
"</div></div>"
"<div class='card'><h3>电源</h3>"
"<button class='on' onclick=power('on')>开灯</button>"
"<button class='off' onclick=power('off')>关灯</button>"
"<button class='secondary' onclick=reconnect()>重新连接</button>"
"<div id='action'></div></div>"
"<div class='card'><h3>原始 HEX（调试）</h3>"
"<input id='raw' placeholder='例如 0000000303000006'>"
"<button class='secondary' onclick=sendRaw()>发送 HEX</button></div>"
"<div class='card'><h3>最近数据</h3><b>TX</b><pre id='tx'>-</pre><b>RX</b><pre id='rx'>-</pre></div>"
"<script>async function api(u,opt={method:'POST'}){let r=await fetch(u,opt);let t=await r.text();document.getElementById('action').textContent=t;return r.ok;}"
"async function power(s){await api('/api/power?state='+s);setTimeout(status,250)}"
"async function reconnect(){await api('/api/reconnect');setTimeout(status,250)}"
"async function sendRaw(){let h=document.getElementById('raw').value.replace(/[^0-9a-fA-F]/g,'');if(!h)return;await api('/api/raw?hex='+h)}"
"async function status(){try{let s=await(await fetch('/api/status')).json();let el=document.getElementById('state');el.textContent=s.state+(s.ready?' / READY':'');el.className=s.ready?'ready':(s.state==='error'?'bad':'');"
"document.getElementById('target').textContent=s.target;document.getElementById('addr').textContent=s.addr||'-';document.getElementById('rssi').textContent=s.rssi;document.getElementById('pass').textContent=s.passcode||'-';document.getElementById('err').textContent=s.error||'-';document.getElementById('tx').textContent=s.last_tx||'-';document.getElementById('rx').textContent=s.last_rx||'-';}catch(e){}}"
"status();setInterval(status,1000);</script></body></html>";

static esp_err_t index_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, INDEX_HTML, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t status_handler(httpd_req_t *req)
{
    coral_ble_status_t s;
    coral_ble_get_status(&s);
    int n = snprintf(s_status_json, sizeof(s_status_json),
        "{\"state\":\"%s\",\"connected\":%s,\"ready\":%s,"
        "\"target\":\"%s\",\"addr\":\"%s\",\"rssi\":%d,"
        "\"passcode\":\"%s\",\"power_known\":%s,\"power_on\":%s,"
        "\"last_tx\":\"%s\",\"last_rx\":\"%s\",\"error\":\"%s\"}",
        coral_ble_state_name(s.state),
        s.connected ? "true" : "false",
        s.ready ? "true" : "false",
        s.target_name, s.peer_addr, s.rssi, s.passcode,
        s.power_known ? "true" : "false",
        s.power_on ? "true" : "false",
        s.last_tx, s.last_rx, s.last_error);
    if (n < 0 || n >= sizeof(s_status_json)) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "status too large");
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, s_status_json, n);
}

static esp_err_t power_handler(httpd_req_t *req)
{
    char query[64] = {0};
    char state[16] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "state", state, sizeof(state)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing state=on/off");
        return ESP_FAIL;
    }

    bool on;
    if (strcmp(state, "on") == 0) on = true;
    else if (strcmp(state, "off") == 0) on = false;
    else {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "state must be on/off");
        return ESP_FAIL;
    }

    esp_err_t err = coral_ble_set_power(on);
    if (err != ESP_OK) {
        httpd_resp_set_status(req, "409 Conflict");
        return httpd_resp_sendstr(req, "BLE 尚未完成 Bind/Login，请看状态和串口日志");
    }
    return httpd_resp_sendstr(req, on ? "已发送开灯命令" : "已发送关灯命令");
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static esp_err_t raw_handler(httpd_req_t *req)
{
    char query[1600] = {0};
    char hex[1550] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "hex", hex, sizeof(hex)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing hex");
        return ESP_FAIL;
    }

    size_t hlen = strlen(hex);
    if (hlen == 0 || (hlen & 1) || hlen / 2 > CORAL_MAX_TX_PACKET) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid hex length");
        return ESP_FAIL;
    }

    uint8_t data[CORAL_MAX_TX_PACKET];
    size_t len = hlen / 2;
    for (size_t i = 0; i < len; ++i) {
        int hi = hex_nibble(hex[i * 2]);
        int lo = hex_nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid hex");
            return ESP_FAIL;
        }
        data[i] = (uint8_t)((hi << 4) | lo);
    }

    esp_err_t err = coral_ble_send_raw(data, len);
    if (err != ESP_OK) {
        httpd_resp_set_status(req, "409 Conflict");
        return httpd_resp_sendstr(req, "BLE characteristic 尚未可写");
    }
    return httpd_resp_sendstr(req, "HEX 已加入发送队列");
}

static esp_err_t reconnect_handler(httpd_req_t *req)
{
    coral_ble_force_reconnect();
    return httpd_resp_sendstr(req, "已请求重新连接");
}

esp_err_t web_ui_start(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 8;
    /* 原始 6 KiB 栈不足以容纳状态与 RAW 请求的临时数据，保留充分余量。 */
    config.stack_size = 10240;

    httpd_handle_t server = NULL;
    esp_err_t err = httpd_start(&server, &config);
    if (err != ESP_OK) return err;

    const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = index_handler},
        {.uri = "/api/status", .method = HTTP_GET, .handler = status_handler},
        {.uri = "/api/power", .method = HTTP_POST, .handler = power_handler},
        {.uri = "/api/raw", .method = HTTP_POST, .handler = raw_handler},
        {.uri = "/api/reconnect", .method = HTTP_POST, .handler = reconnect_handler},
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); ++i) {
        ESP_ERROR_CHECK(httpd_register_uri_handler(server, &routes[i]));
    }

    ESP_LOGI(TAG, "HTTP server started on port 80");
    return ESP_OK;
}
