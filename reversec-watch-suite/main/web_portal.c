#include "web_portal.h"

#include <stdio.h>
#include <string.h>
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"

static const char *TAG = "web_portal";
static web_portal_ctx_t *s_ctx = NULL;
static httpd_handle_t s_httpd = NULL;
static esp_netif_t *s_ap_netif = NULL;
static bool s_running = false;
static bool s_netif_inited = false;
static char s_ap_pass[16] = "RV-00000000";

static const char INDEX_HTML[] =
"<!doctype html><html><head><meta charset='utf-8'>"
"<meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>Reversec RF Suite</title>"
"<style>"
"body{margin:0;padding:14px;background:#1C0728;color:#E6D2FF;font-family:-apple-system,system-ui,sans-serif;}"
"h1{margin:0 0 8px;font-size:18px;color:#B6F528;letter-spacing:.5px;}"
".card{background:#2A1635;border:1px solid #911EF0;border-radius:10px;padding:12px;margin-bottom:12px;}"
".grid{display:grid;grid-template-columns:1fr 1fr;gap:8px;}"
".stat{background:#1C0728;border-radius:8px;padding:8px;}"
".lbl{font-size:11px;color:#A653FF;text-transform:uppercase;}"
".val{font-size:18px;font-weight:700;color:#fff;margin-top:2px;}"
".btn{display:inline-block;padding:10px 14px;border-radius:8px;background:#911EF0;color:#fff;text-decoration:none;font-weight:600;border:0;margin-right:8px;font-size:14px;}"
".btn.lime{background:#B6F528;color:#1C0728;}"
"table{width:100%;border-collapse:collapse;font-size:12px;}"
"th,td{text-align:left;padding:6px 4px;border-bottom:1px solid #3d224d;}"
"th{color:#A653FF;}"
".pill{display:inline-block;padding:2px 6px;border-radius:4px;font-size:10px;font-weight:700;margin:1px;background:#911EF0;color:#fff;}"
".pill.warn{background:#ff3b5c;}"
"</style></head><body>"
"<h1>REVERSEC // RF &amp; MED-BLE</h1>"
"<div class='card' id='meta'>Connecting...</div>"
"<div class='card'>"
"<a class='btn lime' href='/capture.pcap'>Download .pcap</a>"
"<button class='btn' onclick='clr()'>Clear</button>"
"</div>"
"<div class='card'><div class='lbl'>nRF Sniffer &amp; PCAP Buffer</div><div class='grid' id='sniff'></div></div>"
"<div class='card'><div class='lbl'>BLE Healthcare Security Audit</div>"
"<table><thead><tr><th>Type</th><th>Name / MAC</th><th>RSSI</th><th>Risk Flags</th></tr></thead>"
"<tbody id='med'></tbody></table></div>"
"<div class='card'><div class='lbl'>Recent RF Alerts</div><div id='alerts'></div></div>"
"<script>"
"function esc(s){return String(s).replace(/[&<>\"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','\"':'&quot;',\"'\":'&#39;'}[c]));}"
"async function clr(){await fetch('/api/clear',{method:'POST'});poll();}"
"async function poll(){"
"try{const r=await fetch('/api/status');const d=await r.json();"
"document.getElementById('meta').innerHTML='<b>'+esc(d.board)+'</b> &middot; Mode: <span style=\"color:#B6F528\">'+esc(d.mode)+'</span> &middot; APs: '+d.aps+' &middot; BLE Adv: '+d.ble_adv;"
"document.getElementById('sniff').innerHTML="
"'<div class=\"stat\"><div class=\"lbl\">PCAP Packets</div><div class=\"val\">'+d.pcap_pkts+'</div></div>'"
"+'<div class=\"stat\"><div class=\"lbl\">PCAP Size</div><div class=\"val\">'+(d.pcap_bytes/1024).toFixed(1)+' KB</div></div>'"
"+'<div class=\"stat\"><div class=\"lbl\">nRF BLE Pkts</div><div class=\"val\">'+d.nrf_pkts+'</div></div>'"
"+'<div class=\"stat\"><div class=\"lbl\">Last Ch / RSSI</div><div class=\"val\">'+d.nrf_ch+' / '+d.nrf_rssi+' dBm</div></div>';"
"let mh='';for(const m of d.health){let fl='';"
"if(m.flags&1)fl+='<span class=\"pill warn\">STATIC_MAC</span>';"
"if(m.flags&2)fl+='<span class=\"pill\">CONNECTABLE</span>';"
"if(m.flags&4)fl+='<span class=\"pill warn\">CLEAR_NAME</span>';"
"if(m.flags&8)fl+='<span class=\"pill warn\">CLEAR_DATA</span>';"
"mh+='<tr><td>'+esc(m.kind)+'</td><td>'+esc(m.name||m.mac)+'</td><td>'+m.rssi+'</td><td>'+fl+'</td></tr>';}"
"document.getElementById('med').innerHTML=mh||'<tr><td colspan=\"4\">No BLE healthcare devices seen yet</td></tr>';"
"let ah='';for(const a of d.alerts){ah+='<div style=\"font-size:12px;padding:3px 0;\"><span class=\"pill\">'+esc(a.tag)+'</span> '+esc(a.msg)+'</div>';}"
"document.getElementById('alerts').innerHTML=ah||'No alerts';"
"}catch(e){}}"
"poll();setInterval(poll,2000);"
"</script></body></html>";

static void json_escape(char *dst, size_t dst_len, const char *src) {
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 2 < dst_len; i++) {
        char c = src[i];
        if (c == '"' || c == '\\') {
            if (j + 3 >= dst_len) break;
            dst[j++] = '\\';
            dst[j++] = c;
        } else if ((unsigned char)c >= 0x20 && (unsigned char)c <= 0x7E) {
            dst[j++] = c;
        }
    }
    dst[j] = '\0';
}

static esp_err_t index_get_handler(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, INDEX_HTML, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t status_get_handler(httpd_req_t *req) {
    if (!s_ctx || !s_ctx->lock) return httpd_resp_send_500(req);

    char *buf = malloc(4096);
    if (!buf) return httpd_resp_send_500(req);

    int pos = 0;
    xSemaphoreTake(s_ctx->lock, portMAX_DELAY);
    pos += snprintf(buf + pos, 4096 - pos,
        "{\"board\":\"%s\",\"mode\":\"%s\",\"aps\":%d,\"ble_adv\":%u,"
        "\"pcap_pkts\":%u,\"pcap_bytes\":%u,\"nrf_pkts\":%u,\"nrf_ch\":%u,\"nrf_rssi\":%d,\"health\":[",
        s_ctx->board_name ? s_ctx->board_name : "Watch",
        s_ctx->mode_name ? s_ctx->mode_name : "Suite",
        s_ctx->rf ? s_ctx->rf->ap_count : 0,
        s_ctx->rf ? (unsigned)s_ctx->rf->total_ble_adv : 0U,
        s_ctx->pcap ? (unsigned)s_ctx->pcap->packet_count : 0U,
        s_ctx->pcap ? (unsigned)pcap_buf_total_bytes(s_ctx->pcap) : 0U,
        s_ctx->sniffer ? (unsigned)s_ctx->sniffer->ble_packets : 0U,
        s_ctx->sniffer ? (unsigned)s_ctx->sniffer->last_channel : 0U,
        s_ctx->sniffer ? (int)s_ctx->sniffer->last_rssi : 0
    );

    if (s_ctx->rf) {
        for (int i = 0; i < s_ctx->rf->health_dev_count && pos < 3000; i++) {
            const rf_health_dev_entry_t *h = &s_ctx->rf->health_devs[i];
            char esc_name[48];
            json_escape(esc_name, sizeof(esc_name), h->name);
            pos += snprintf(buf + pos, 4096 - pos,
                "%s{\"kind\":\"%s\",\"uuid\":\"0x%04X\",\"mac\":\"%02X:%02X:%02X:%02X:%02X:%02X\","
                "\"name\":\"%s\",\"rssi\":%d,\"flags\":%u}",
                i > 0 ? "," : "",
                rf_health_kind_name(h->kind),
                (unsigned)h->uuid16,
                h->addr[5], h->addr[4], h->addr[3], h->addr[2], h->addr[1], h->addr[0],
                esc_name, (int)h->rssi, (unsigned)h->audit_flags
            );
        }
    }

    pos += snprintf(buf + pos, 4096 - pos, "],\"alerts\":[");
    if (s_ctx->rf) {
        int show = s_ctx->rf->alert_count < 8 ? s_ctx->rf->alert_count : 8;
        for (int i = 0; i < show && pos < 3950; i++) {
            char esc_msg[48];
            json_escape(esc_msg, sizeof(esc_msg), s_ctx->rf->alerts[i].summary);
            pos += snprintf(buf + pos, 4096 - pos,
                "%s{\"tag\":\"%s\",\"msg\":\"%s\"}",
                i > 0 ? "," : "",
                rf_alert_kind_tag(s_ctx->rf->alerts[i].kind),
                esc_msg
            );
        }
    }
    pos += snprintf(buf + pos, 4096 - pos, "]}");
    xSemaphoreGive(s_ctx->lock);

    httpd_resp_set_type(req, "application/json");
    esp_err_t err = httpd_resp_send(req, buf, pos);
    free(buf);
    return err;
}

static esp_err_t pcap_get_handler(httpd_req_t *req) {
    if (!s_ctx || !s_ctx->pcap || !s_ctx->lock) return httpd_resp_send_500(req);

    httpd_resp_set_type(req, "application/vnd.tcpdump.pcap");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"reversec-capture.pcap\"");

    /* Stream in 4 KB chunks under short locks so capture never stalls */
    uint8_t chunk[2048];
    size_t offset = 0;
    while (1) {
        xSemaphoreTake(s_ctx->lock, portMAX_DELAY);
        size_t total = pcap_buf_total_bytes(s_ctx->pcap);
        size_t n = 0;
        if (offset < total) {
            n = total - offset;
            if (n > sizeof(chunk)) n = sizeof(chunk);
            memcpy(chunk, s_ctx->pcap->data + offset, n);
        }
        xSemaphoreGive(s_ctx->lock);

        if (n == 0) break;
        esp_err_t err = httpd_resp_send_chunk(req, (const char *)chunk, (ssize_t)n);
        if (err != ESP_OK) return err;
        offset += n;
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t clear_post_handler(httpd_req_t *req) {
    if (s_ctx && s_ctx->lock) {
        xSemaphoreTake(s_ctx->lock, portMAX_DELAY);
        if (s_ctx->rf) rf_detectors_reset(s_ctx->rf);
        if (s_ctx->pcap) pcap_buf_reset(s_ctx->pcap, s_ctx->pcap->linktype);
        if (s_ctx->sniffer) nrf_sniffer_init(s_ctx->sniffer);
        xSemaphoreGive(s_ctx->lock);
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, "{\"ok\":true}", HTTPD_RESP_USE_STRLEN);
}

esp_err_t web_portal_start(web_portal_ctx_t *ctx) {
    if (s_running) {
        s_ctx = ctx;
        return ESP_OK;
    }
    s_ctx = ctx;

    if (!s_netif_inited) {
        ESP_ERROR_CHECK(esp_netif_init());
        esp_err_t err = esp_event_loop_create_default();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
        s_ap_netif = esp_netif_create_default_wifi_ap();
        wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
        esp_err_t werr = esp_wifi_init(&cfg);
        if (werr != ESP_OK && werr != ESP_ERR_INVALID_STATE) return werr;
        ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
        s_netif_inited = true;
    } else if (!s_ap_netif) {
        s_ap_netif = esp_netif_create_default_wifi_ap();
    }

    uint8_t mac[6] = {0};
    esp_wifi_get_mac(WIFI_IF_AP, mac);
    snprintf(s_ap_pass, sizeof(s_ap_pass), "RV-%02X%02X%02X%02X", mac[2], mac[3], mac[4], mac[5]);

    wifi_config_t ap_cfg = {0};
    strncpy((char *)ap_cfg.ap.ssid, WEB_PORTAL_SSID, sizeof(ap_cfg.ap.ssid) - 1);
    ap_cfg.ap.ssid_len = (uint8_t)strlen(WEB_PORTAL_SSID);
    strncpy((char *)ap_cfg.ap.password, s_ap_pass, sizeof(ap_cfg.ap.password) - 1);
    ap_cfg.ap.channel = 6;
    ap_cfg.ap.max_connection = 4;
    ap_cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    httpd_config_t hcfg = HTTPD_DEFAULT_CONFIG();
    hcfg.stack_size = 6144;
    esp_err_t herr = httpd_start(&s_httpd, &hcfg);
    if (herr != ESP_OK) return herr;

    const httpd_uri_t uris[] = {
        { .uri = "/",             .method = HTTP_GET,  .handler = index_get_handler },
        { .uri = "/api/status",   .method = HTTP_GET,  .handler = status_get_handler },
        { .uri = "/capture.pcap", .method = HTTP_GET,  .handler = pcap_get_handler },
        { .uri = "/api/clear",    .method = HTTP_POST, .handler = clear_post_handler },
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(s_httpd, &uris[i]);
    }

    s_running = true;
    ESP_LOGI(TAG, "iPhone Wi-Fi portal started: SSID=%s IP=192.168.4.1", WEB_PORTAL_SSID);
    return ESP_OK;
}

void web_portal_stop(void) {
    if (!s_running) return;
    if (s_httpd) {
        httpd_stop(s_httpd);
        s_httpd = NULL;
    }
    esp_wifi_stop();
    s_running = false;
    ESP_LOGI(TAG, "iPhone Wi-Fi portal stopped");
}

bool web_portal_is_running(void) {
    return s_running;
}

const char *web_portal_get_password(void) {
    return s_ap_pass;
}
