// main/vdj_app_state.h — Pure C11 navigation & 3-button state machine for VDJ Monitor.
#pragma once

#include "vdj_protocol.h"
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    VDJ_PAGE_NOW_PLAYING = 0,
    VDJ_PAGE_DETAILS,
    VDJ_PAGE_REMOTE,
    VDJ_PAGE_SETUP,
    VDJ_PAGE_COUNT,
} vdj_page_t;

typedef enum {
    VDJ_INPUT_UP_CLICK = 0,
    VDJ_INPUT_DOWN_CLICK,
    VDJ_INPUT_OK_CLICK,
    VDJ_INPUT_UP_LONG,
    VDJ_INPUT_DOWN_LONG,
    VDJ_INPUT_OK_LONG,
} vdj_input_t;

typedef enum {
    VDJ_EFFECT_NONE = 0,
    VDJ_EFFECT_REDRAW,
    VDJ_EFFECT_DECK_CHANGED,
    VDJ_EFFECT_EXEC_CMD,
    VDJ_EFFECT_TOGGLE_PORTAL,
    VDJ_EFFECT_STOP_PORTAL,
    VDJ_EFFECT_BRIGHTNESS_CHANGED,
} vdj_effect_kind_t;

typedef struct {
    vdj_effect_kind_t kind;
    vdj_remote_cmd_t cmd;
    uint8_t brightness;
} vdj_app_effect_t;

typedef struct {
    vdj_page_t page;
    vdj_deck_target_t deck_target;
    uint8_t remote_selected;
    uint8_t brightness_idx;   // 0..3 -> 25, 50, 75, 100
    bool portal_active;
} vdj_app_state_t;

void vdj_app_state_init(vdj_app_state_t *st, uint8_t initial_brightness, bool start_in_setup);
uint8_t vdj_app_brightness_percent(const vdj_app_state_t *st);
vdj_app_effect_t vdj_app_state_handle_input(vdj_app_state_t *st, vdj_input_t input);
