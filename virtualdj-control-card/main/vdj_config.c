// main/vdj_config.c — NVS-backed persistent settings for VirtualDJ Monitor.
#include "vdj_config.h"

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include <string.h>

static const char *TAG = "vdj_cfg";
static const char *NVS_NS = "vdj_cfg";

void vdj_config_set_defaults(vdj_config_t *cfg)
{
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->vdj_port = VDJ_DEFAULT_PORT;
    cfg->cover_port = VDJ_DEFAULT_COVER_PORT;
    cfg->brightness = VDJ_DEFAULT_BRIGHTNESS;
}

bool vdj_config_is_configured(const vdj_config_t *cfg)
{
    return cfg && cfg->wifi_ssid[0] != '\0' && cfg->vdj_host[0] != '\0' && cfg->vdj_port > 0;
}

esp_err_t vdj_config_init_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS partition reset required (%s)", esp_err_to_name(err));
        err = nvs_flash_erase();
        if (err == ESP_OK) {
            err = nvs_flash_init();
        }
    }
    return err;
}

static void read_str_opt(nvs_handle_t h, const char *key, char *dst, size_t dst_size)
{
    size_t len = dst_size;
    esp_err_t err = nvs_get_str(h, key, dst, &len);
    if (err != ESP_OK) {
        dst[0] = '\0';
    }
}

esp_err_t vdj_config_load(vdj_config_t *cfg)
{
    if (!cfg) return ESP_ERR_INVALID_ARG;
    vdj_config_set_defaults(cfg);

    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(NVS_NS, NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open read failed: %s", esp_err_to_name(err));
        return err;
    }

    read_str_opt(h, "wifi_ssid", cfg->wifi_ssid, sizeof(cfg->wifi_ssid));
    read_str_opt(h, "wifi_pass", cfg->wifi_pass, sizeof(cfg->wifi_pass));
    read_str_opt(h, "vdj_host", cfg->vdj_host, sizeof(cfg->vdj_host));
    read_str_opt(h, "vdj_token", cfg->vdj_token, sizeof(cfg->vdj_token));

    uint16_t port = 0;
    if (nvs_get_u16(h, "vdj_port", &port) == ESP_OK && port > 0) {
        cfg->vdj_port = port;
    }
    uint16_t cover_port = 0;
    if (nvs_get_u16(h, "cover_port", &cover_port) == ESP_OK) {
        cfg->cover_port = cover_port;
    }
    uint8_t br = 0;
    if (nvs_get_u8(h, "brightness", &br) == ESP_OK && br >= 10 && br <= 100) {
        cfg->brightness = br;
    }

    nvs_close(h);
    ESP_LOGI(TAG, "Loaded config: ssid='%s' vdj=%s:%u cover_port=%u token=%s",
             cfg->wifi_ssid, cfg->vdj_host, (unsigned)cfg->vdj_port,
             (unsigned)cfg->cover_port, cfg->vdj_token[0] ? "set" : "none");
    return ESP_OK;
}

esp_err_t vdj_config_save(const vdj_config_t *cfg)
{
    if (!cfg) return ESP_ERR_INVALID_ARG;
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;

    err = nvs_set_str(h, "wifi_ssid", cfg->wifi_ssid);
    if (err == ESP_OK) err = nvs_set_str(h, "wifi_pass", cfg->wifi_pass);
    if (err == ESP_OK) err = nvs_set_str(h, "vdj_host", cfg->vdj_host);
    if (err == ESP_OK) err = nvs_set_str(h, "vdj_token", cfg->vdj_token);
    if (err == ESP_OK) err = nvs_set_u16(h, "vdj_port", cfg->vdj_port);
    if (err == ESP_OK) err = nvs_set_u16(h, "cover_port", cfg->cover_port);
    if (err == ESP_OK) err = nvs_set_u8(h, "brightness", cfg->brightness);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);

    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Saved config: ssid='%s' vdj=%s:%u cover_port=%u",
                 cfg->wifi_ssid, cfg->vdj_host, (unsigned)cfg->vdj_port,
                 (unsigned)cfg->cover_port);
    }
    return err;
}

esp_err_t vdj_config_save_brightness(uint8_t brightness)
{
    if (brightness < 10) brightness = 10;
    if (brightness > 100) brightness = 100;
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_u8(h, "brightness", brightness);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}
