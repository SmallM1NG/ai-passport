// tests/test_vdj_app_state.c — Host tests for 3-button navigation & anti-mispress state machine.
#include "vdj_app_state.h"

#include <assert.h>
#include <stdio.h>

int main(void)
{
    vdj_app_state_t st;

    // 1. Unconfigured device boots straight into Setup with SoftAP portal active
    vdj_app_state_init(&st, 75, true);
    assert(st.page == VDJ_PAGE_SETUP);
    assert(st.portal_active);
    assert(vdj_app_brightness_percent(&st) == 75);

    // OK long-press exits Setup and requests stopping portal
    vdj_app_effect_t eff = vdj_app_state_handle_input(&st, VDJ_INPUT_OK_LONG);
    assert(eff.kind == VDJ_EFFECT_STOP_PORTAL);
    assert(st.page == VDJ_PAGE_NOW_PLAYING);

    // 2. Configured device boots into NOW PLAYING (anti-mispress: OK cycles deck, never executes)
    vdj_app_state_init(&st, 75, false);
    assert(st.page == VDJ_PAGE_NOW_PLAYING);
    assert(st.deck_target == VDJ_DECK_MASTER);

    eff = vdj_app_state_handle_input(&st, VDJ_INPUT_OK_CLICK);
    assert(eff.kind == VDJ_EFFECT_DECK_CHANGED);
    assert(st.deck_target == VDJ_DECK_1);

    eff = vdj_app_state_handle_input(&st, VDJ_INPUT_OK_CLICK);
    assert(eff.kind == VDJ_EFFECT_DECK_CHANGED);
    assert(st.deck_target == VDJ_DECK_2);

    eff = vdj_app_state_handle_input(&st, VDJ_INPUT_OK_CLICK);
    assert(eff.kind == VDJ_EFFECT_DECK_CHANGED);
    assert(st.deck_target == VDJ_DECK_MASTER);

    // 3. Navigate DOWN -> DETAILS -> REMOTE
    eff = vdj_app_state_handle_input(&st, VDJ_INPUT_DOWN_CLICK);
    assert(eff.kind == VDJ_EFFECT_REDRAW);
    assert(st.page == VDJ_PAGE_DETAILS);

    eff = vdj_app_state_handle_input(&st, VDJ_INPUT_DOWN_CLICK);
    assert(eff.kind == VDJ_EFFECT_REDRAW);
    assert(st.page == VDJ_PAGE_REMOTE);
    assert(st.remote_selected == 0);

    // Move remote cursor down & wrap up
    eff = vdj_app_state_handle_input(&st, VDJ_INPUT_DOWN_CLICK);
    assert(eff.kind == VDJ_EFFECT_REDRAW);
    assert(st.remote_selected == VDJ_CMD_LOOP_4);

    eff = vdj_app_state_handle_input(&st, VDJ_INPUT_OK_CLICK);
    assert(eff.kind == VDJ_EFFECT_EXEC_CMD);
    assert(eff.cmd == VDJ_CMD_LOOP_4);

    // OK long-press exits REMOTE back to NOW PLAYING
    eff = vdj_app_state_handle_input(&st, VDJ_INPUT_OK_LONG);
    assert(eff.kind == VDJ_EFFECT_REDRAW);
    assert(st.page == VDJ_PAGE_NOW_PLAYING);

    // 4. Global UP long-press steps brightness 75 -> 100 -> 25
    eff = vdj_app_state_handle_input(&st, VDJ_INPUT_UP_LONG);
    assert(eff.kind == VDJ_EFFECT_BRIGHTNESS_CHANGED);
    assert(eff.brightness == 100);

    eff = vdj_app_state_handle_input(&st, VDJ_INPUT_UP_LONG);
    assert(eff.kind == VDJ_EFFECT_BRIGHTNESS_CHANGED);
    assert(eff.brightness == 25);

    printf("vdj_app_state tests: PASS\n");
    return 0;
}
