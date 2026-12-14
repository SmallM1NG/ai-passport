// main/vdj_net.h — Wi-Fi STA, SoftAP captive portal, VirtualDJ HTTP client & cover fetcher.
#pragma once

#include "vdj_config.h"
#include "vdj_protocol.h"
#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#define VDJ_COVER_W      80
#define VDJ_COVER_H      80
#define VDJ_COVER_BYTES  (VDJ_COVER_W * VDJ_COVER_H * 2)

#define VDJ_SOFTAP_SSID  "Passport-VDJ"
#define VDJ_SOFTAP_IP    "192.168.4.1"

typedef enum {
    VDJ_LINK_UNCONFIGURED = 0,
    VDJ_LINK_PORTAL_WAIT,
    VDJ_LINK_PORTAL_CLIENT,
    VDJ_LINK_PORTAL_DHCP,
    VDJ_LINK_PORTAL_TESTING,
    VDJ_LINK_WIFI_CONNECTING,
    VDJ_LINK_VDJ_CONNECTING,
    VDJ_LINK_LIVE,
    VDJ_LINK_ERROR,
} vdj_link_state_t;

typedef enum {
    VDJ_COVER_NONE = 0,
    VDJ_COVER_READY,
    VDJ_COVER_OFFLINE,
} vdj_cover_state_t;

typedef struct {
    vdj_link_state_t link_state;
    vdj_cover_state_t cover_state;
    vdj_track_state_t track;
    vdj_deck_target_t deck_target;

    char device_ip[20];
    char status_note[48];
    char last_cmd_note[32];
    int8_t wifi_rssi;
    bool portal_running;
    uint32_t cover_gen;      // Increments whenever cover image data or validity changes
    uint32_t cmd_seq;        // Increments when a remote command completes
    uint32_t setup_done_seq; // Increments when SoftAP setup saves and closes
    bool last_cmd_ok;
} vdj_net_snapshot_t;

// Start Wi-Fi stack and background worker task.
esp_err_t vdj_net_start(const vdj_config_t *initial_cfg, bool start_portal_now);

// Request deck switch for subsequent VirtualDJ polls.
void vdj_net_set_deck_target(vdj_deck_target_t target);

// Enqueue a remote /execute command (non-blocking).
bool vdj_net_send_command(vdj_deck_target_t target, vdj_remote_cmd_t cmd);

// Start or stop the SoftAP setup portal (non-blocking request to worker).
void vdj_net_request_portal(bool enable);

// Thread-safe snapshot for the LVGL UI.
void vdj_net_get_snapshot(vdj_net_snapshot_t *out_snap, vdj_config_t *out_cfg);

// Register callback invoked by net worker when an 80x80 RGB565 cover arrives or clears.
typedef void (*vdj_cover_cb_t)(const uint8_t *rgb565_pixels, bool valid);
void vdj_net_set_cover_callback(vdj_cover_cb_t cb);
