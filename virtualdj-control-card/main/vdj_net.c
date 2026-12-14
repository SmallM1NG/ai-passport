// main/vdj_net.c — Wi-Fi STA, SoftAP captive portal, VirtualDJ HTTP client & cover fetcher.
#include "vdj_net.h"

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "vdj_net";

#define WIFI_CONNECTED_BIT   BIT0
#define WIFI_FAIL_BIT        BIT1
#define CMD_QUEUE_DEPTH      6
#define PORTAL_FORM_MAX_LEN  1024
#define VDJ_QUERY_RESP_MAX   1536
#define VDJ_POLL_PERIOD_MS   350
#define COVER_BACKOFF_US     (15LL * 1000 * 1000)

typedef struct {
    vdj_deck_target_t target;
    vdj_remote_cmd_t cmd;
} pending_cmd_t;

static SemaphoreHandle_t s_state_mux;
static EventGroupHandle_t s_wifi_ev;
static QueueHandle_t s_cmd_queue;
static vdj_cover_cb_t s_cover_cb;

static esp_netif_t *s_sta_netif;
static esp_netif_t *s_ap_netif;
static httpd_handle_t s_httpd;
static TaskHandle_t s_dns_task;
static volatile bool s_dns_stop;

static vdj_config_t s_cfg;
static vdj_net_snapshot_t s_snap;
static volatile bool s_want_portal;
static volatile bool s_portal_running;
static volatile bool s_sta_got_ip;
static volatile int s_sta_retry_count;
static volatile bool s_portal_testing_sta;
static volatile bool s_portal_saved_ok;

// Single static receive buffer; UI owns the display copy and updates under bsp_lvgl_lock().
static uint8_t s_cover_rx[VDJ_COVER_BYTES];
static uint32_t s_last_cover_hash;
static vdj_deck_target_t s_last_cover_deck;
static int64_t s_cover_retry_after_us;

static char s_query_resp[VDJ_QUERY_RESP_MAX];

static void copy_wifi_cred(uint8_t *dst, size_t dst_size, const char *src)
{
    memset(dst, 0, dst_size);
    if (!src) return;
    size_t n = strlen(src);
    if (n > dst_size) n = dst_size;
    memcpy(dst, src, n);
}

static void log_heap_watermark(const char *stage)
{
    ESP_LOGI(TAG, "[%s] free_heap=%lu largest_block=%lu",
             stage,
             (unsigned long)esp_get_free_heap_size(),
             (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
}

static void set_status_note(vdj_link_state_t st, const char *note)
{
    if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(100)) == pdTRUE) {
        s_snap.link_state = st;
        if (note) {
            snprintf(s_snap.status_note, sizeof(s_snap.status_note), "%s", note);
        }
        xSemaphoreGive(s_state_mux);
    }
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_STA_START) {
            if (s_cfg.wifi_ssid[0] != '\0' && !s_portal_running) {
                esp_wifi_connect();
            }
        } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
            s_sta_got_ip = false;
            if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(50)) == pdTRUE) {
                s_snap.device_ip[0] = '\0';
                s_snap.wifi_rssi = 0;
                xSemaphoreGive(s_state_mux);
            }
            if (s_portal_testing_sta) {
                s_sta_retry_count++;
                if (s_sta_retry_count < 3) {
                    esp_wifi_connect();
                } else {
                    xEventGroupSetBits(s_wifi_ev, WIFI_FAIL_BIT);
                }
            } else if (!s_portal_running && s_cfg.wifi_ssid[0] != '\0') {
                set_status_note(VDJ_LINK_WIFI_CONNECTING, "Reconnecting Wi-Fi...");
                esp_wifi_connect();
            }
        } else if (id == WIFI_EVENT_AP_STACONNECTED) {
            ESP_LOGI(TAG, "SoftAP client associated");
            if (s_portal_running && !s_portal_testing_sta) {
                set_status_note(VDJ_LINK_PORTAL_CLIENT, "Phone joined AP...");
            }
        } else if (id == WIFI_EVENT_AP_STADISCONNECTED) {
            ESP_LOGI(TAG, "SoftAP client disconnected");
            if (s_portal_running && !s_portal_testing_sta) {
                set_status_note(VDJ_LINK_PORTAL_WAIT, "Join Wi-Fi: " VDJ_SOFTAP_SSID);
            }
        }
    } else if (base == IP_EVENT) {
        if (id == IP_EVENT_STA_GOT_IP) {
            const ip_event_got_ip_t *ev = (const ip_event_got_ip_t *)data;
            s_sta_got_ip = true;
            s_sta_retry_count = 0;
            char ip_buf[20];
            snprintf(ip_buf, sizeof(ip_buf), IPSTR, IP2STR(&ev->ip_info.ip));
            ESP_LOGI(TAG, "STA got IP: %s", ip_buf);
            if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(50)) == pdTRUE) {
                snprintf(s_snap.device_ip, sizeof(s_snap.device_ip), "%s", ip_buf);
                xSemaphoreGive(s_state_mux);
            }
            xEventGroupSetBits(s_wifi_ev, WIFI_CONNECTED_BIT);
        } else if (id == IP_EVENT_AP_STAIPASSIGNED) {
            const ip_event_ap_staipassigned_t *ev = (const ip_event_ap_staipassigned_t *)data;
            ESP_LOGI(TAG, "SoftAP DHCP assigned " IPSTR, IP2STR(&ev->ip));
            if (s_portal_running && !s_portal_testing_sta) {
                set_status_note(VDJ_LINK_PORTAL_DHCP, "Open http://" VDJ_SOFTAP_IP);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Minimal Captive-Portal UDP DNS Responder (returns 192.168.4.1 for A queries)
// ---------------------------------------------------------------------------
static void dns_responder_task(void *arg)
{
    (void)arg;
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGW(TAG, "DNS socket create failed");
        s_dns_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    struct sockaddr_in bind_addr = { 0 };
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_port = htons(53);
    bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sock, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) < 0) {
        ESP_LOGW(TAG, "DNS bind :53 failed");
        close(sock);
        s_dns_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    uint8_t buf[256];
    while (!s_dns_stop) {
        struct sockaddr_in client = { 0 };
        socklen_t clen = sizeof(client);
        int len = recvfrom(sock, buf, sizeof(buf) - 16, 0, (struct sockaddr *)&client, &clen);
        if (len < 12) continue;

        // Parse end of QNAME safely
        int pos = 12;
        while (pos < len && buf[pos] != 0) {
            uint8_t lab = buf[pos];
            if (lab > 63 || pos + 1 + lab >= len) {
                pos = -1;
                break;
            }
            pos += 1 + lab;
        }
        if (pos < 0 || pos + 5 > len) continue;
        int q_end = pos + 5; // zero label + QTYPE(2) + QCLASS(2)
        if (q_end + 16 > (int)sizeof(buf)) continue;

        // Standard DNS response header: QR=1, AA=1, QDCOUNT=1, ANCOUNT=1
        buf[2] = 0x81;
        buf[3] = 0x80;
        buf[6] = 0x00;
        buf[7] = 0x01;
        buf[8] = 0x00;
        buf[9] = 0x00;
        buf[10] = 0x00;
        buf[11] = 0x00;

        // Append answer: pointer to 0x0C, TYPE=A, CLASS=IN, TTL=30, RDLENGTH=4, 192.168.4.1
        static const uint8_t ans[16] = {
            0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01,
            0x00, 0x00, 0x00, 0x1E, 0x00, 0x04,
            192, 168, 4, 1,
        };
        memcpy(buf + q_end, ans, sizeof(ans));
        sendto(sock, buf, (size_t)(q_end + 16), 0, (struct sockaddr *)&client, clen);
    }

    close(sock);
    s_dns_task = NULL;
    vTaskDelete(NULL);
}

// ---------------------------------------------------------------------------
// Minimal Monochrome SoftAP Web Setup Portal
// ---------------------------------------------------------------------------
static void html_escape_copy(char *dst, size_t dst_size, const char *src)
{
    size_t o = 0;
    for (size_t i = 0; src && src[i] && o + 6 < dst_size; i++) {
        switch (src[i]) {
        case '&': memcpy(dst + o, "&amp;", 5); o += 5; break;
        case '"': memcpy(dst + o, "&quot;", 6); o += 6; break;
        case '<': memcpy(dst + o, "&lt;", 4); o += 4; break;
        case '>': memcpy(dst + o, "&gt;", 4); o += 4; break;
        default: dst[o++] = src[i]; break;
        }
    }
    if (dst_size > 0) dst[o] = '\0';
}

static esp_err_t portal_root_get(httpd_req_t *req)
{
    vdj_config_t cfg;
    if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(100)) == pdTRUE) {
        cfg = s_cfg;
        xSemaphoreGive(s_state_mux);
    } else {
        vdj_config_set_defaults(&cfg);
    }

    char esc_ssid[96];
    char esc_host[128];
    html_escape_copy(esc_ssid, sizeof(esc_ssid), cfg.wifi_ssid);
    html_escape_copy(esc_host, sizeof(esc_host), cfg.vdj_host);

    char page[1700];
    int len = snprintf(
        page, sizeof(page),
        "<!doctype html><html><head><meta charset='utf-8'>"
        "<meta name='viewport' content='width=device-width,initial-scale=1'>"
        "<title>Passport VDJ Setup</title>"
        "<style>body{background:#000;color:#fff;font-family:system-ui,monospace;max-width:420px;margin:24px auto;padding:0 16px}"
        "h1{font-size:18px;letter-spacing:2px;border-bottom:1px solid #444;padding-bottom:8px}"
        "label{display:block;font-size:12px;color:#aaa;margin-top:14px;text-transform:uppercase;letter-spacing:1px}"
        "input{width:100%%;box-sizing:border-box;padding:10px;margin-top:4px;background:#111;color:#fff;border:1px solid #555;font-size:15px}"
        "button{width:100%%;margin-top:20px;padding:12px;background:#fff;color:#000;border:0;font-weight:700;letter-spacing:2px;font-size:14px}"
        ".hint{font-size:12px;color:#777;margin-top:12px;line-height:1.5}</style></head><body>"
        "<h1>PASSPORT · VDJ MONITOR</h1>"
        "<form method='POST' action='/save'>"
        "<label>2.4 GHz Wi-Fi SSID</label><input name='ssid' maxlength='32' required value='%s'>"
        "<label>Wi-Fi Password</label><input name='pass' type='password' maxlength='64' placeholder='%s'>"
        "<label>VirtualDJ PC IP / Host</label><input name='host' maxlength='63' required placeholder='192.168.1.100' value='%s'>"
        "<label>VirtualDJ Network Port</label><input name='port' type='number' min='1' max='65535' value='%u'>"
        "<label>VDJ Bearer Password (Optional)</label><input name='token' type='password' maxlength='64' placeholder='%s'>"
        "<label>Cover Bridge Port (0 = Off)</label><input name='cport' type='number' min='0' max='65535' value='%u'>"
        "<button type='submit'>TEST &amp; SAVE</button>"
        "</form><p class='hint'>ESP32-C3 supports 2.4 GHz Wi-Fi only. Previous settings stay intact if Wi-Fi test fails.</p>"
        "</body></html>",
        esc_ssid,
        cfg.wifi_ssid[0] ? "(leave blank to keep saved)" : "(open network if blank)",
        esc_host,
        (unsigned)cfg.vdj_port,
        cfg.vdj_token[0] ? "(leave blank to keep saved)" : "(optional)",
        (unsigned)cfg.cover_port);
    if (len < 0) len = 0;

    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, page, len < (int)sizeof(page) ? len : (int)sizeof(page) - 1);
}

static esp_err_t portal_favicon_get(httpd_req_t *req)
{
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t portal_redirect_get(httpd_req_t *req)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://" VDJ_SOFTAP_IP "/");
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t portal_save_post(httpd_req_t *req)
{
    if (req->content_len <= 0 || req->content_len > PORTAL_FORM_MAX_LEN) {
        httpd_resp_set_status(req, "400 Bad Request");
        return httpd_resp_sendstr(req, "Invalid form size (max 1024 bytes).");
    }

    char body[PORTAL_FORM_MAX_LEN + 1];
    int remaining = req->content_len;
    int offset = 0;
    while (remaining > 0) {
        int r = httpd_req_recv(req, body + offset, remaining);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            httpd_resp_set_status(req, "408 Request Timeout");
            return httpd_resp_sendstr(req, "Receive timed out.");
        }
        offset += r;
        remaining -= r;
    }
    body[offset] = '\0';

    vdj_config_t next_cfg;
    if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(100)) == pdTRUE) {
        next_cfg = s_cfg;
        xSemaphoreGive(s_state_mux);
    } else {
        vdj_config_set_defaults(&next_cfg);
    }

    char ssid[VDJ_WIFI_SSID_MAX] = { 0 };
    char pass[VDJ_WIFI_PASS_MAX] = { 0 };
    char host[VDJ_HOST_MAX] = { 0 };
    char port_str[16] = { 0 };
    char token[VDJ_TOKEN_MAX] = { 0 };
    char cport_str[16] = { 0 };

    if (!vdj_parse_form_field(body, "ssid", ssid, sizeof(ssid)) || ssid[0] == '\0') {
        httpd_resp_set_status(req, "400 Bad Request");
        return httpd_resp_sendstr(req, "Wi-Fi SSID is required.");
    }
    if (!vdj_parse_form_field(body, "host", host, sizeof(host)) || !vdj_validate_host(host)) {
        httpd_resp_set_status(req, "400 Bad Request");
        return httpd_resp_sendstr(req, "Invalid VirtualDJ IP or hostname.");
    }
    uint16_t port = VDJ_DEFAULT_PORT;
    if (vdj_parse_form_field(body, "port", port_str, sizeof(port_str)) && port_str[0] != '\0') {
        if (!vdj_parse_u16_port(port_str, &port, false)) {
            httpd_resp_set_status(req, "400 Bad Request");
            return httpd_resp_sendstr(req, "Invalid VirtualDJ port (1..65535).");
        }
    }
    uint16_t cport = VDJ_DEFAULT_COVER_PORT;
    if (vdj_parse_form_field(body, "cport", cport_str, sizeof(cport_str)) && cport_str[0] != '\0') {
        if (!vdj_parse_u16_port(cport_str, &cport, true)) {
            httpd_resp_set_status(req, "400 Bad Request");
            return httpd_resp_sendstr(req, "Invalid Cover Bridge port (0..65535).");
        }
    }

    bool pass_present = vdj_parse_form_field(body, "pass", pass, sizeof(pass));
    bool token_present = vdj_parse_form_field(body, "token", token, sizeof(token));

    // Preserve previous password/token only if SSID unchanged and user left field blank.
    if (strcmp(ssid, next_cfg.wifi_ssid) != 0) {
        snprintf(next_cfg.wifi_pass, sizeof(next_cfg.wifi_pass), "%s", pass_present ? pass : "");
    } else if (pass_present && pass[0] != '\0') {
        snprintf(next_cfg.wifi_pass, sizeof(next_cfg.wifi_pass), "%s", pass);
    }
    if (token_present && token[0] != '\0') {
        snprintf(next_cfg.vdj_token, sizeof(next_cfg.vdj_token), "%s", token);
    }

    snprintf(next_cfg.wifi_ssid, sizeof(next_cfg.wifi_ssid), "%s", ssid);
    snprintf(next_cfg.vdj_host, sizeof(next_cfg.vdj_host), "%s", host);
    next_cfg.vdj_port = port;
    next_cfg.cover_port = cport;

    // Verify STA Wi-Fi connection before committing to NVS.
    set_status_note(VDJ_LINK_PORTAL_TESTING, "Testing 2.4 GHz Wi-Fi...");
    wifi_config_t sta_cfg = { 0 };
    copy_wifi_cred(sta_cfg.sta.ssid, sizeof(sta_cfg.sta.ssid), next_cfg.wifi_ssid);
    copy_wifi_cred(sta_cfg.sta.password, sizeof(sta_cfg.sta.password), next_cfg.wifi_pass);
    sta_cfg.sta.threshold.authmode = next_cfg.wifi_pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;

    xEventGroupClearBits(s_wifi_ev, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT);
    s_sta_retry_count = 0;
    s_portal_testing_sta = true;
    esp_wifi_disconnect();
    esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
    esp_wifi_connect();

    EventBits_t bits = xEventGroupWaitBits(
        s_wifi_ev, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
        pdFALSE, pdFALSE, pdMS_TO_TICKS(12000));
    s_portal_testing_sta = false;

    if ((bits & WIFI_CONNECTED_BIT) == 0) {
        esp_wifi_disconnect();
        set_status_note(VDJ_LINK_PORTAL_DHCP, "Wi-Fi failed. Check password.");
        httpd_resp_set_type(req, "text/html; charset=utf-8");
        return httpd_resp_sendstr(
            req,
            "<!doctype html><html><body style='background:#000;color:#fff;font-family:monospace;padding:24px'>"
            "<h2>WI-FI TEST FAILED</h2><p>Could not join 2.4 GHz network. Previous settings kept.</p>"
            "<a style='color:#fff' href='/'>&larr; BACK TO SETUP</a></body></html>");
    }

    if (vdj_config_save(&next_cfg) != ESP_OK) {
        httpd_resp_set_status(req, "500 Internal Server Error");
        return httpd_resp_sendstr(req, "Failed to save NVS configuration.");
    }

    if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(100)) == pdTRUE) {
        s_cfg = next_cfg;
        s_snap.setup_done_seq++;
        xSemaphoreGive(s_state_mux);
    }

    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr(
        req,
        "<!doctype html><html><body style='background:#000;color:#fff;font-family:monospace;padding:24px'>"
        "<h2>SAVED &amp; CONNECTED</h2><p>Closing setup hotspot and connecting to VirtualDJ...</p>"
        "</body></html>");

    // Signal worker to tear down portal cleanly after response flushes
    s_portal_saved_ok = true;
    s_want_portal = false;
    return ESP_OK;
}

static esp_err_t portal_404_handler(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    return portal_redirect_get(req);
}

static void stop_portal_services(void)
{
    if (s_httpd) {
        httpd_stop(s_httpd);
        s_httpd = NULL;
    }
    if (s_dns_task) {
        s_dns_stop = true;
        for (int i = 0; i < 20 && s_dns_task != NULL; i++) {
            vTaskDelay(pdMS_TO_TICKS(25));
        }
        s_dns_stop = false;
    }
    s_portal_running = false;
    if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(100)) == pdTRUE) {
        s_snap.portal_running = false;
        xSemaphoreGive(s_state_mux);
    }

    // Switch back to STA-only to free AP buffers and radio airtime
    esp_wifi_set_mode(WIFI_MODE_STA);
    if (s_cfg.wifi_ssid[0] != '\0') {
        wifi_config_t sta_cfg = { 0 };
        copy_wifi_cred(sta_cfg.sta.ssid, sizeof(sta_cfg.sta.ssid), s_cfg.wifi_ssid);
        copy_wifi_cred(sta_cfg.sta.password, sizeof(sta_cfg.sta.password), s_cfg.wifi_pass);
        sta_cfg.sta.threshold.authmode = s_cfg.wifi_pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
        esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
        if (!s_sta_got_ip) {
            set_status_note(VDJ_LINK_WIFI_CONNECTING, "Connecting Wi-Fi...");
            esp_wifi_connect();
        } else {
            set_status_note(VDJ_LINK_VDJ_CONNECTING, "Connecting VirtualDJ...");
        }
    } else {
        set_status_note(VDJ_LINK_UNCONFIGURED, "Press OK for SoftAP Setup");
    }
    log_heap_watermark("portal_stopped");
}

static void start_portal_services(void)
{
    if (s_portal_running) return;
    log_heap_watermark("portal_pre_start");

    wifi_config_t ap_cfg = { 0 };
    snprintf((char *)ap_cfg.ap.ssid, sizeof(ap_cfg.ap.ssid), "%s", VDJ_SOFTAP_SSID);
    ap_cfg.ap.ssid_len = (uint8_t)strlen(VDJ_SOFTAP_SSID);
    ap_cfg.ap.channel = 6;
    ap_cfg.ap.max_connection = 1;
    ap_cfg.ap.authmode = WIFI_AUTH_OPEN;

    esp_wifi_set_mode(WIFI_MODE_APSTA);
    esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);

    httpd_config_t hcfg = HTTPD_DEFAULT_CONFIG();
    hcfg.max_open_sockets = 3;
    hcfg.backlog_conn = 2;
    hcfg.lru_purge_enable = true;
    hcfg.stack_size = 6144;
    hcfg.recv_wait_timeout = 4;
    hcfg.send_wait_timeout = 4;

    if (httpd_start(&s_httpd, &hcfg) == ESP_OK) {
        static const httpd_uri_t root_uri = {
            .uri = "/", .method = HTTP_GET, .handler = portal_root_get,
        };
        static const httpd_uri_t save_uri = {
            .uri = "/save", .method = HTTP_POST, .handler = portal_save_post,
        };
        static const httpd_uri_t favicon_uri = {
            .uri = "/favicon.ico", .method = HTTP_GET, .handler = portal_favicon_get,
        };
        static const httpd_uri_t gen204_uri = {
            .uri = "/generate_204", .method = HTTP_GET, .handler = portal_redirect_get,
        };
        static const httpd_uri_t hotspot_uri = {
            .uri = "/hotspot-detect.html", .method = HTTP_GET, .handler = portal_redirect_get,
        };
        httpd_register_uri_handler(s_httpd, &root_uri);
        httpd_register_uri_handler(s_httpd, &save_uri);
        httpd_register_uri_handler(s_httpd, &favicon_uri);
        httpd_register_uri_handler(s_httpd, &gen204_uri);
        httpd_register_uri_handler(s_httpd, &hotspot_uri);
        httpd_register_err_handler(s_httpd, HTTPD_404_NOT_FOUND, portal_404_handler);
    } else {
        ESP_LOGE(TAG, "Portal httpd_start failed");
    }

    s_dns_stop = false;
    if (!s_dns_task) {
        xTaskCreate(dns_responder_task, "vdj_dns", 3072, NULL, 3, &s_dns_task);
    }

    s_portal_running = true;
    s_portal_saved_ok = false;
    if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(100)) == pdTRUE) {
        s_snap.portal_running = true;
        xSemaphoreGive(s_state_mux);
    }
    set_status_note(VDJ_LINK_PORTAL_WAIT, "Join Wi-Fi: " VDJ_SOFTAP_SSID);
    log_heap_watermark("portal_started");
}

// ---------------------------------------------------------------------------
// VirtualDJ HTTP Client (/query, /execute, and /cover)
// ---------------------------------------------------------------------------
// VirtualDJ Network Control returns HTTP/1.0 WITHOUT Content-Length (read-until-EOF).
// A direct LwIP TCP client handles HTTP/1.0 EOF cleanly with zero per-poll heap churn.
static bool vdj_http_post_text(const vdj_config_t *cfg, const char *path,
                               const char *body, char *out_buf, size_t out_size,
                               int *out_status)
{
    if (out_status) *out_status = 0;
    if (out_buf && out_size > 0) out_buf[0] = '\0';

    char port_str[8];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned)cfg->vdj_port);
    struct addrinfo hints = {
        .ai_family = AF_INET,
        .ai_socktype = SOCK_STREAM,
    };
    struct addrinfo *res = NULL;
    if (getaddrinfo(cfg->vdj_host, port_str, &hints, &res) != 0 || !res) {
        return false;
    }

    int sock = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (sock < 0) {
        freeaddrinfo(res);
        return false;
    }

    struct timeval tv = { .tv_sec = 1, .tv_usec = 500000 };
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    if (connect(sock, res->ai_addr, res->ai_addrlen) != 0) {
        freeaddrinfo(res);
        close(sock);
        return false;
    }
    freeaddrinfo(res);

    // VirtualDJ's embedded HTTP server reads a single recv() call and returns
    // HTTP 400 if headers and body arrive in separate TCP segments. Pack both
    // into one contiguous buffer (<1460 B MSS) and transmit in a single send().
    static char tx_raw[1400];
    size_t body_len = strlen(body);
    int tx_len = 0;
    if (cfg->vdj_token[0] != '\0') {
        tx_len = snprintf(
            tx_raw, sizeof(tx_raw),
            "POST %s HTTP/1.0\r\n"
            "Host: %s:%u\r\n"
            "Content-Type: text/plain\r\n"
            "Authorization: Bearer %s\r\n"
            "Content-Length: %u\r\n"
            "Connection: close\r\n\r\n%s",
            path, cfg->vdj_host, (unsigned)cfg->vdj_port,
            cfg->vdj_token, (unsigned)body_len, body);
    } else {
        tx_len = snprintf(
            tx_raw, sizeof(tx_raw),
            "POST %s HTTP/1.0\r\n"
            "Host: %s:%u\r\n"
            "Content-Type: text/plain\r\n"
            "Content-Length: %u\r\n"
            "Connection: close\r\n\r\n%s",
            path, cfg->vdj_host, (unsigned)cfg->vdj_port,
            (unsigned)body_len, body);
    }
    if (tx_len <= 0 || (size_t)tx_len >= sizeof(tx_raw)) {
        close(sock);
        return false;
    }

    size_t sent = 0;
    while (sent < (size_t)tx_len) {
        int w = send(sock, tx_raw + sent, (size_t)tx_len - sent, 0);
        if (w <= 0) {
            close(sock);
            return false;
        }
        sent += (size_t)w;
    }

    // Receive full HTTP/1.0 response until peer closes or buffer fills
    static char rx_raw[VDJ_QUERY_RESP_MAX + 384];
    size_t rx_len = 0;
    while (rx_len + 1 < sizeof(rx_raw)) {
        int r = recv(sock, rx_raw + rx_len, sizeof(rx_raw) - 1 - rx_len, 0);
        if (r <= 0) break;
        rx_len += (size_t)r;
    }
    rx_raw[rx_len] = '\0';
    close(sock);

    // Parse "HTTP/1.x NNN ..."
    int status = 0;
    if (rx_len >= 12 && strncmp(rx_raw, "HTTP/", 5) == 0) {
        const char *sp = strchr(rx_raw, ' ');
        if (sp) status = atoi(sp + 1);
    }
    if (out_status) *out_status = status;

    const char *body_start = strstr(rx_raw, "\r\n\r\n");
    if (body_start) {
        body_start += 4;
    } else {
        body_start = strstr(rx_raw, "\n\n");
        if (body_start) body_start += 2;
    }
    if (body_start && out_buf && out_size > 1) {
        size_t blen = rx_len - (size_t)(body_start - rx_raw);
        if (blen >= out_size) blen = out_size - 1;
        memcpy(out_buf, body_start, blen);
        out_buf[blen] = '\0';
    }
    return status == 200;
}

static void notify_cover(const uint8_t *pixels, bool valid, vdj_cover_state_t st)
{
    if (s_cover_cb) {
        s_cover_cb(pixels, valid);
    }
    if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(100)) == pdTRUE) {
        s_snap.cover_state = st;
        s_snap.cover_gen++;
        xSemaphoreGive(s_state_mux);
    }
}

static void fetch_cover_art(const vdj_config_t *cfg, vdj_deck_target_t deck)
{
    if (cfg->cover_port == 0 || cfg->vdj_host[0] == '\0') {
        notify_cover(NULL, false, VDJ_COVER_NONE);
        return;
    }

    char url[160];
    snprintf(url, sizeof(url),
             "http://%s:%u/cover?deck=%s&w=%d&h=%d&fmt=rgb565",
             cfg->vdj_host, (unsigned)cfg->cover_port,
             vdj_deck_target_query_slug(deck), VDJ_COVER_W, VDJ_COVER_H);

    esp_http_client_config_t hcfg = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = 750,
        .buffer_size = 1024,
        .disable_auto_redirect = true,
    };
    esp_http_client_handle_t client = esp_http_client_init(&hcfg);
    if (!client) return;

    esp_err_t err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        esp_http_client_cleanup(client);
        s_cover_retry_after_us = esp_timer_get_time() + COVER_BACKOFF_US;
        notify_cover(NULL, false, VDJ_COVER_OFFLINE);
        return;
    }

    (void)esp_http_client_fetch_headers(client);
    int status = esp_http_client_get_status_code(client);

    size_t got = 0;
    if (status == 200) {
        while (got < VDJ_COVER_BYTES) {
            int r = esp_http_client_read(client, (char *)(s_cover_rx + got),
                                         (int)(VDJ_COVER_BYTES - got));
            if (r <= 0) break;
            got += (size_t)r;
        }
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    bool ok = (status == 200 && got == VDJ_COVER_BYTES);
    notify_cover(ok ? s_cover_rx : NULL, ok, ok ? VDJ_COVER_READY : VDJ_COVER_NONE);
    if (ok) {
        ESP_LOGI(TAG, "Color cover updated (%u bytes)", (unsigned)got);
    }
}

static void net_worker_task(void *arg)
{
    (void)arg;
    char script[1024];
    int64_t next_poll_us = 0;

    if (s_want_portal) {
        start_portal_services();
    }

    for (;;) {
        // Handle portal start/stop requests on the worker task
        if (s_want_portal && !s_portal_running) {
            start_portal_services();
        } else if (!s_want_portal && s_portal_running) {
            if (s_portal_saved_ok) {
                vTaskDelay(pdMS_TO_TICKS(600)); // Let HTTP response flush to phone
            }
            stop_portal_services();
            next_poll_us = 0;
        }

        if (s_portal_running) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        vdj_config_t cfg;
        vdj_deck_target_t deck = VDJ_DECK_MASTER;
        if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(50)) == pdTRUE) {
            cfg = s_cfg;
            deck = s_snap.deck_target;
            xSemaphoreGive(s_state_mux);
        } else {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        if (!vdj_config_is_configured(&cfg)) {
            set_status_note(VDJ_LINK_UNCONFIGURED, "Press OK for SoftAP Setup");
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }

        if (!s_sta_got_ip) {
            vTaskDelay(pdMS_TO_TICKS(150));
            continue;
        }

        // Process queued remote /execute commands immediately
        pending_cmd_t pending;
        if (xQueueReceive(s_cmd_queue, &pending, 0) == pdTRUE) {
            char cmd_script[96];
            char cmd_resp[64] = { 0 };
            int status = 0;
            bool ok = false;
            if (vdj_build_execute_script(pending.target, pending.cmd, cmd_script, sizeof(cmd_script)) > 0) {
                ok = vdj_http_post_text(&cfg, "/execute", cmd_script, cmd_resp, sizeof(cmd_resp), &status);
            }
            if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(50)) == pdTRUE) {
                s_snap.cmd_seq++;
                s_snap.last_cmd_ok = ok;
                snprintf(s_snap.last_cmd_note, sizeof(s_snap.last_cmd_note),
                         "%s %s", ok ? "SENT:" : "ERR:", vdj_remote_cmd_label(pending.cmd));
                xSemaphoreGive(s_state_mux);
            }
            next_poll_us = 0; // Refresh track state immediately after command
        }

        int64_t now = esp_timer_get_time();
        if (now < next_poll_us) {
            vTaskDelay(pdMS_TO_TICKS(35));
            continue;
        }
        next_poll_us = now + (int64_t)VDJ_POLL_PERIOD_MS * 1000LL;

        // Refresh Wi-Fi RSSI
        wifi_ap_record_t ap_info = { 0 };
        int8_t rssi = 0;
        if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
            rssi = ap_info.rssi;
        }

        if (vdj_build_query_script(deck, script, sizeof(script)) == 0) continue;

        int http_status = 0;
        bool ok = vdj_http_post_text(&cfg, "/query", script, s_query_resp, sizeof(s_query_resp), &http_status);
        if (ok) {
            vdj_track_state_t parsed;
            if (vdj_parse_query_response(s_query_resp, &parsed)) {
                if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(100)) == pdTRUE) {
                    s_snap.track = parsed;
                    s_snap.wifi_rssi = rssi;
                    s_snap.link_state = VDJ_LINK_LIVE;
                    snprintf(s_snap.status_note, sizeof(s_snap.status_note),
                             "%.36s:%u", cfg.vdj_host, (unsigned)cfg.vdj_port);
                    xSemaphoreGive(s_state_mux);
                }

                // Trigger color cover download ONLY when track or watched deck changes
                if (parsed.track_hash == 0) {
                    if (s_last_cover_hash != 0) {
                        s_last_cover_hash = 0;
                        notify_cover(NULL, false, VDJ_COVER_NONE);
                    }
                } else if (parsed.track_hash != s_last_cover_hash || deck != s_last_cover_deck) {
                    s_last_cover_hash = parsed.track_hash;
                    s_last_cover_deck = deck;
                    if (esp_timer_get_time() >= s_cover_retry_after_us) {
                        fetch_cover_art(&cfg, deck);
                    }
                }
            } else {
                set_status_note(VDJ_LINK_ERROR, "Unexpected VDJ reply");
            }
        } else if (http_status == 401 || http_status == 403) {
            set_status_note(VDJ_LINK_ERROR, "VDJ Bearer auth failed");
            next_poll_us = now + 1500000LL;
        } else {
            char msg[48];
            if (http_status > 0) {
                snprintf(msg, sizeof(msg), "VDJ HTTP %d (%.20s)", http_status, cfg.vdj_host);
            } else {
                snprintf(msg, sizeof(msg), "Wait VDJ %.28s:%u", cfg.vdj_host, (unsigned)cfg.vdj_port);
            }
            set_status_note(VDJ_LINK_VDJ_CONNECTING, msg);
            next_poll_us = now + 1000000LL;
        }
    }
}

esp_err_t vdj_net_start(const vdj_config_t *initial_cfg, bool start_portal_now)
{
    s_state_mux = xSemaphoreCreateMutex();
    s_wifi_ev = xEventGroupCreate();
    s_cmd_queue = xQueueCreate(CMD_QUEUE_DEPTH, sizeof(pending_cmd_t));
    if (!s_state_mux || !s_wifi_ev || !s_cmd_queue) {
        return ESP_ERR_NO_MEM;
    }

    if (initial_cfg) s_cfg = *initial_cfg;
    else vdj_config_set_defaults(&s_cfg);

    memset(&s_snap, 0, sizeof(s_snap));
    s_snap.deck_target = VDJ_DECK_MASTER;
    s_snap.link_state = start_portal_now ? VDJ_LINK_PORTAL_WAIT : VDJ_LINK_WIFI_CONNECTING;
    s_want_portal = start_portal_now;

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;

    s_sta_netif = esp_netif_create_default_wifi_sta();
    s_ap_netif = esp_netif_create_default_wifi_ap();
    if (!s_sta_netif || !s_ap_netif) return ESP_ERR_NO_MEM;

    log_heap_watermark("pre_wifi_init");
    wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&wcfg);
    if (err != ESP_OK) return err;

    err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                              wifi_event_handler, NULL, NULL);
    if (err != ESP_OK) return err;
    err = esp_event_handler_instance_register(IP_EVENT, ESP_EVENT_ANY_ID,
                                              wifi_event_handler, NULL, NULL);
    if (err != ESP_OK) return err;

    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err != ESP_OK) return err;
    err = esp_wifi_set_mode(start_portal_now ? WIFI_MODE_APSTA : WIFI_MODE_STA);
    if (err != ESP_OK) return err;

    if (s_cfg.wifi_ssid[0] != '\0') {
        wifi_config_t sta_cfg = { 0 };
        copy_wifi_cred(sta_cfg.sta.ssid, sizeof(sta_cfg.sta.ssid), s_cfg.wifi_ssid);
        copy_wifi_cred(sta_cfg.sta.password, sizeof(sta_cfg.sta.password), s_cfg.wifi_pass);
        sta_cfg.sta.threshold.authmode = s_cfg.wifi_pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
        esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
    }

    err = esp_wifi_start();
    if (err != ESP_OK) return err;
    log_heap_watermark("post_wifi_start");

    if (xTaskCreate(net_worker_task, "vdj_net", 6144, NULL, 4, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void vdj_net_set_deck_target(vdj_deck_target_t target)
{
    if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(50)) == pdTRUE) {
        s_snap.deck_target = target;
        xSemaphoreGive(s_state_mux);
    }
    s_cover_retry_after_us = 0; // Allow immediate cover check on new deck
}

bool vdj_net_send_command(vdj_deck_target_t target, vdj_remote_cmd_t cmd)
{
    if (!s_cmd_queue) return false;
    pending_cmd_t item = { .target = target, .cmd = cmd };
    return xQueueSend(s_cmd_queue, &item, 0) == pdTRUE;
}

void vdj_net_request_portal(bool enable)
{
    s_want_portal = enable;
}

void vdj_net_get_snapshot(vdj_net_snapshot_t *out_snap, vdj_config_t *out_cfg)
{
    if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(50)) == pdTRUE) {
        if (out_snap) *out_snap = s_snap;
        if (out_cfg) *out_cfg = s_cfg;
        xSemaphoreGive(s_state_mux);
    }
}

void vdj_net_set_cover_callback(vdj_cover_cb_t cb)
{
    s_cover_cb = cb;
}
