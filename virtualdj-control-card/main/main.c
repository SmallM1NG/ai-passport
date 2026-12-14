// main/main.c — VirtualDJ Network Master Monitor & Mini Remote for FoloToy AI Passport.
#include "bsp_battery.h"
#include "bsp_button.h"
#include "bsp_display.h"
#include "bsp_i2c.h"
#include "bsp_pins.h"
#include "key_guard.h"
#include "vdj_app_state.h"
#include "vdj_config.h"
#include "vdj_net.h"
#include "vdj_ui.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "vdj_main";

#define INPUT_QUEUE_DEPTH 8
#define KEY_GUARD_MAX_US  (10LL * 1000 * 1000)

typedef struct {
    bsp_btn_t btn;
    bsp_btn_ev_t ev;
} input_event_t;

static QueueHandle_t s_input_queue;
static volatile bool s_input_ready;
static key_guard_t s_key_guard;
static vdj_app_state_t s_app_state;
static uint32_t s_seen_setup_done_seq;

static bool map_input(bsp_btn_t btn, bsp_btn_ev_t ev, vdj_input_t *out)
{
    if (ev == BSP_BTN_CLICK) {
        if (btn == BSP_BTN_UP)   { *out = VDJ_INPUT_UP_CLICK; return true; }
        if (btn == BSP_BTN_DOWN) { *out = VDJ_INPUT_DOWN_CLICK; return true; }
        if (btn == BSP_BTN_OK)   { *out = VDJ_INPUT_OK_CLICK; return true; }
    } else if (ev == BSP_BTN_LONG) {
        if (btn == BSP_BTN_UP)   { *out = VDJ_INPUT_UP_LONG; return true; }
        if (btn == BSP_BTN_DOWN) { *out = VDJ_INPUT_DOWN_LONG; return true; }
        if (btn == BSP_BTN_OK)   { *out = VDJ_INPUT_OK_LONG; return true; }
    }
    return false;
}

static void handle_input_event(const input_event_t *ie)
{
    vdj_input_t mapped;
    if (!map_input(ie->btn, ie->ev, &mapped)) return;

    // Sync latest portal state before running state transition
    vdj_net_snapshot_t snap;
    vdj_net_get_snapshot(&snap, NULL);
    s_app_state.portal_active = snap.portal_running;
    if (snap.setup_done_seq != s_seen_setup_done_seq && !snap.portal_running) {
        s_seen_setup_done_seq = snap.setup_done_seq;
        if (s_app_state.page == VDJ_PAGE_SETUP) {
            s_app_state.page = VDJ_PAGE_NOW_PLAYING;
        }
    }

    vdj_app_effect_t eff = vdj_app_state_handle_input(&s_app_state, mapped);

    switch (eff.kind) {
    case VDJ_EFFECT_DECK_CHANGED:
        vdj_net_set_deck_target(s_app_state.deck_target);
        break;
    case VDJ_EFFECT_EXEC_CMD:
        (void)vdj_net_send_command(s_app_state.deck_target, eff.cmd);
        break;
    case VDJ_EFFECT_TOGGLE_PORTAL:
        s_app_state.portal_active = !s_app_state.portal_active;
        vdj_net_request_portal(s_app_state.portal_active);
        break;
    case VDJ_EFFECT_STOP_PORTAL:
        s_app_state.portal_active = false;
        vdj_net_request_portal(false);
        break;
    case VDJ_EFFECT_BRIGHTNESS_CHANGED:
        bsp_display_backlight(eff.brightness);
        (void)vdj_config_save_brightness(eff.brightness);
        break;
    case VDJ_EFFECT_REDRAW:
    case VDJ_EFFECT_NONE:
    default:
        break;
    }

    if (eff.kind != VDJ_EFFECT_NONE && bsp_lvgl_lock(300)) {
        vdj_ui_apply_state(&s_app_state);
        bsp_lvgl_unlock();
    }
}

static void input_task(void *arg)
{
    (void)arg;
    input_event_t ie;
    for (;;) {
        if (xQueueReceive(s_input_queue, &ie, portMAX_DELAY) == pdTRUE) {
            handle_input_event(&ie);
        }
    }
}

// Button callback runs in shared esp_timer task: never block or touch LVGL.
static void on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user)
{
    (void)user;
    if (key_guard_consume(&s_key_guard, ev == BSP_BTN_RELEASE, esp_timer_get_time())) {
        return;
    }
    if (!s_input_ready || !s_input_queue) return;
    const input_event_t ie = { .btn = btn, .ev = ev };
    (void)xQueueSend(s_input_queue, &ie, 0);
}

void app_main(void)
{
    ESP_LOGI(TAG, "Passport VirtualDJ Monitor starting (heap=%lu, largest=%lu)",
             (unsigned long)esp_get_free_heap_size(),
             (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));

    const uint32_t wake_causes = esp_sleep_get_wakeup_causes();
    if (wake_causes & (1u << ESP_SLEEP_WAKEUP_GPIO)) {
        key_guard_arm(&s_key_guard, esp_timer_get_time(), KEY_GUARD_MAX_US);
    }

    if (vdj_config_init_nvs() != ESP_OK) {
        ESP_LOGE(TAG, "NVS initialization failed");
    }

    vdj_config_t cfg;
    (void)vdj_config_load(&cfg);
    bool start_in_setup = !vdj_config_is_configured(&cfg);

    // Initialize shared I2C + battery only (skip ES8311 audio to preserve RAM for Wi-Fi + cover).
    bsp_i2c_init();
    (void)bsp_battery_init();

    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init()) {
        ESP_LOGE(TAG, "Display/LVGL init failed (MOSI=%d SCLK=%d CS=%d DC=%d BL=%d)",
                 BSP_LCD_MOSI, BSP_LCD_SCLK, BSP_LCD_CS, BSP_LCD_DC, BSP_LCD_BL);
        return;
    }

    vdj_app_state_init(&s_app_state, cfg.brightness, start_in_setup);
    bsp_display_backlight(vdj_app_brightness_percent(&s_app_state));

    s_input_queue = xQueueCreate(INPUT_QUEUE_DEPTH, sizeof(input_event_t));
    if (s_input_queue && xTaskCreate(input_task, "vdj_input", 4096, NULL, 5, NULL) == pdPASS) {
        if (bsp_button_init(on_key, NULL) == ESP_OK && s_key_guard.armed) {
            key_guard_sync_released(&s_key_guard,
                                    bsp_button_read_mv() >= BSP_BTN_MV_RELEASED_MIN);
        }
    } else {
        ESP_LOGE(TAG, "Input dispatch init failed");
    }

    vdj_net_set_cover_callback(vdj_ui_update_cover);
    esp_err_t net_err = vdj_net_start(&cfg, start_in_setup);
    if (net_err != ESP_OK) {
        ESP_LOGE(TAG, "vdj_net_start failed: %s", esp_err_to_name(net_err));
    }

    if (bsp_lvgl_lock(1000)) {
        vdj_ui_init(&s_app_state);
        bsp_lvgl_unlock();
        s_input_ready = true;
    }

    ESP_LOGI(TAG, "Ready (free_heap=%lu, largest_block=%lu)",
             (unsigned long)esp_get_free_heap_size(),
             (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
}
