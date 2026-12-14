// main/vdj_app_state.c — Pure C11 navigation & 3-button state machine for VDJ Monitor.
#include "vdj_app_state.h"

static const uint8_t k_brightness_steps[4] = { 25, 50, 75, 100 };

static uint8_t nearest_brightness_idx(uint8_t pct)
{
    if (pct <= 37) return 0;
    if (pct <= 62) return 1;
    if (pct <= 87) return 2;
    return 3;
}

void vdj_app_state_init(vdj_app_state_t *st, uint8_t initial_brightness, bool start_in_setup)
{
    if (!st) return;
    st->page = start_in_setup ? VDJ_PAGE_SETUP : VDJ_PAGE_NOW_PLAYING;
    st->deck_target = VDJ_DECK_MASTER;
    st->remote_selected = 0;
    st->brightness_idx = nearest_brightness_idx(initial_brightness);
    st->portal_active = start_in_setup;
}

uint8_t vdj_app_brightness_percent(const vdj_app_state_t *st)
{
    if (!st) return 85;
    uint8_t idx = st->brightness_idx < 4 ? st->brightness_idx : 3;
    return k_brightness_steps[idx];
}

static vdj_app_effect_t step_brightness(vdj_app_state_t *st)
{
    st->brightness_idx = (uint8_t)((st->brightness_idx + 1u) % 4u);
    vdj_app_effect_t eff = {
        .kind = VDJ_EFFECT_BRIGHTNESS_CHANGED,
        .cmd = VDJ_CMD_PLAY_PAUSE,
        .brightness = k_brightness_steps[st->brightness_idx],
    };
    return eff;
}

vdj_app_effect_t vdj_app_state_handle_input(vdj_app_state_t *st, vdj_input_t input)
{
    vdj_app_effect_t eff = { .kind = VDJ_EFFECT_NONE, .cmd = VDJ_CMD_PLAY_PAUSE, .brightness = 0 };
    if (!st) return eff;

    // Global UP long-press adjusts screen brightness safely on any screen
    if (input == VDJ_INPUT_UP_LONG) {
        return step_brightness(st);
    }

    switch (st->page) {
    case VDJ_PAGE_NOW_PLAYING:
    case VDJ_PAGE_DETAILS:
        if (input == VDJ_INPUT_UP_CLICK) {
            st->page = (st->page == VDJ_PAGE_NOW_PLAYING) ? VDJ_PAGE_SETUP : VDJ_PAGE_NOW_PLAYING;
            eff.kind = VDJ_EFFECT_REDRAW;
        } else if (input == VDJ_INPUT_DOWN_CLICK) {
            st->page = (vdj_page_t)((st->page + 1) % VDJ_PAGE_COUNT);
            eff.kind = VDJ_EFFECT_REDRAW;
        } else if (input == VDJ_INPUT_OK_CLICK) {
            st->deck_target = (vdj_deck_target_t)((st->deck_target + 1) % VDJ_DECK_TARGET_COUNT);
            eff.kind = VDJ_EFFECT_DECK_CHANGED;
        } else if (input == VDJ_INPUT_OK_LONG) {
            st->page = VDJ_PAGE_SETUP;
            eff.kind = VDJ_EFFECT_REDRAW;
        }
        break;

    case VDJ_PAGE_REMOTE:
        if (input == VDJ_INPUT_UP_CLICK) {
            st->remote_selected = (st->remote_selected == 0)
                                ? (uint8_t)(VDJ_CMD_COUNT - 1)
                                : (uint8_t)(st->remote_selected - 1);
            eff.kind = VDJ_EFFECT_REDRAW;
        } else if (input == VDJ_INPUT_DOWN_CLICK) {
            st->remote_selected = (uint8_t)((st->remote_selected + 1u) % VDJ_CMD_COUNT);
            eff.kind = VDJ_EFFECT_REDRAW;
        } else if (input == VDJ_INPUT_OK_CLICK) {
            eff.kind = VDJ_EFFECT_EXEC_CMD;
            eff.cmd = (vdj_remote_cmd_t)st->remote_selected;
        } else if (input == VDJ_INPUT_OK_LONG) {
            st->page = VDJ_PAGE_NOW_PLAYING;
            eff.kind = VDJ_EFFECT_REDRAW;
        } else if (input == VDJ_INPUT_DOWN_LONG) {
            st->page = VDJ_PAGE_SETUP;
            eff.kind = VDJ_EFFECT_REDRAW;
        }
        break;

    case VDJ_PAGE_SETUP:
        if (input == VDJ_INPUT_UP_CLICK) {
            return step_brightness(st);
        } else if (input == VDJ_INPUT_DOWN_CLICK) {
            if (!st->portal_active) {
                st->page = VDJ_PAGE_NOW_PLAYING;
                eff.kind = VDJ_EFFECT_REDRAW;
            }
        } else if (input == VDJ_INPUT_OK_CLICK) {
            eff.kind = VDJ_EFFECT_TOGGLE_PORTAL;
        } else if (input == VDJ_INPUT_OK_LONG) {
            st->page = VDJ_PAGE_NOW_PLAYING;
            eff.kind = st->portal_active ? VDJ_EFFECT_STOP_PORTAL : VDJ_EFFECT_REDRAW;
        }
        break;

    default:
        st->page = VDJ_PAGE_NOW_PLAYING;
        eff.kind = VDJ_EFFECT_REDRAW;
        break;
    }

    return eff;
}
