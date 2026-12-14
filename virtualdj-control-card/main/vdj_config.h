// main/vdj_config.h — NVS-backed persistent settings for VirtualDJ Monitor.
#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#define VDJ_WIFI_SSID_MAX   33
#define VDJ_WIFI_PASS_MAX   65
#define VDJ_HOST_MAX        64
#define VDJ_TOKEN_MAX       65

#define VDJ_DEFAULT_PORT        80
#define VDJ_DEFAULT_COVER_PORT  8081
#define VDJ_DEFAULT_BRIGHTNESS  75

typedef struct {
    char wifi_ssid[VDJ_WIFI_SSID_MAX];
    char wifi_pass[VDJ_WIFI_PASS_MAX];
    char vdj_host[VDJ_HOST_MAX];
    uint16_t vdj_port;
    char vdj_token[VDJ_TOKEN_MAX];
    uint16_t cover_port;
    uint8_t brightness;
} vdj_config_t;

void vdj_config_set_defaults(vdj_config_t *cfg);
bool vdj_config_is_configured(const vdj_config_t *cfg);
esp_err_t vdj_config_init_nvs(void);
esp_err_t vdj_config_load(vdj_config_t *cfg);
esp_err_t vdj_config_save(const vdj_config_t *cfg);
esp_err_t vdj_config_save_brightness(uint8_t brightness);
