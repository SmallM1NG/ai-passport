// main/vdj_ui.h — Black & White Minimalist LVGL 9 UI with Color Album Cover.
#pragma once

#include "vdj_app_state.h"
#include "vdj_config.h"
#include "vdj_net.h"
#include <stdbool.h>
#include <stdint.h>

// Initialize custom CJK font chain and build the initial UI.
// Must be called while holding bsp_lvgl_lock().
void vdj_ui_init(const vdj_app_state_t *initial_state);

// Notify UI of updated navigation state (page, deck, remote cursor, brightness).
// Must be called while holding bsp_lvgl_lock().
void vdj_ui_apply_state(const vdj_app_state_t *state);

// Update the 80x80 RGB565 cover buffer safely (acquires bsp_lvgl_lock internally).
void vdj_ui_update_cover(const uint8_t *rgb565_pixels, bool valid);

// Stop UI timer and tear down screens cleanly.
// Must be called while holding bsp_lvgl_lock().
void vdj_ui_deinit(void);
