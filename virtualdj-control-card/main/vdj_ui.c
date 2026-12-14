// main/vdj_ui.c — Black & White Minimalist LVGL 9 UI with 80x80 Color Album Art.
#include "vdj_ui.h"

#include "bsp_battery.h"
#include "bsp_display.h"
#include "bsp_pins.h"
#include "esp_log.h"
#include "lvgl.h"
#include <stdio.h>
#include <string.h>

static const char *TAG = "vdj_ui";

LV_FONT_DECLARE(vdj_font_cjk_16);
static lv_font_t s_meta_font;

// Monochrome Swiss palette (pure color is reserved exclusively for the 80x80 album cover)
#define COL_BG         0x000000
#define COL_SURFACE    0x121212
#define COL_RULE       0x2C2C2C
#define COL_BORDER     0x505050
#define COL_MUTED      0x767676
#define COL_SECONDARY  0xBDBDBD
#define COL_WHITE      0xFFFFFF

static lv_obj_t *s_scr;
static lv_timer_t *s_timer;

// Shared top bar (inset from 30px rounded screen corners)
static lv_obj_t *s_deck_pill;
static lv_obj_t *s_deck_lbl;
static lv_obj_t *s_link_lbl;
static lv_obj_t *s_batt_lbl;

// Four page containers (shown/hidden without tearing down LVGL objects)
static lv_obj_t *s_page_now;
static lv_obj_t *s_page_details;
static lv_obj_t *s_page_remote;
static lv_obj_t *s_page_setup;

// Page 1: NOW PLAYING widgets
static lv_obj_t *s_cover_img;
static lv_obj_t *s_cover_vinyl;
static lv_obj_t *s_bpm_lbl;
static lv_obj_t *s_pitch_lbl;
static lv_obj_t *s_key_pill;
static lv_obj_t *s_key_lbl;
static lv_obj_t *s_loop_pill;
static lv_obj_t *s_loop_lbl;
static lv_obj_t *s_beat_cells[4];
static lv_obj_t *s_vu_bar;
static lv_obj_t *s_title_lbl;
static lv_obj_t *s_artist_lbl;
static lv_obj_t *s_album_lbl;
static lv_obj_t *s_prog_bar;
static lv_obj_t *s_elapsed_lbl;
static lv_obj_t *s_remain_pill;
static lv_obj_t *s_remain_lbl;

// Page 2: DETAILS widgets
static lv_obj_t *s_det_title;
static lv_obj_t *s_det_artist;
static lv_obj_t *s_det_album;
static lv_obj_t *s_det_meta_row;
static lv_obj_t *s_det_tempo_row;
static lv_obj_t *s_det_net_row;

// Page 3: REMOTE widgets
static lv_obj_t *s_rem_rows[VDJ_CMD_COUNT];
static lv_obj_t *s_rem_lbls[VDJ_CMD_COUNT];
static lv_obj_t *s_rem_feedback;

// Page 4: SETUP widgets
static lv_obj_t *s_set_wifi_lbl;
static lv_obj_t *s_set_vdj_lbl;
static lv_obj_t *s_set_cover_lbl;
static lv_obj_t *s_set_bright_lbl;
static lv_obj_t *s_set_portal_box;
static lv_obj_t *s_set_portal_lbl;
static lv_obj_t *s_set_status_lbl;

static lv_obj_t *s_footer_lbl;

// Cover display buffer owned strictly under bsp_lvgl_lock()
static uint8_t s_cover_disp[VDJ_COVER_BYTES];
static lv_image_dsc_t s_cover_dsc = {
    .header = {
        .magic = LV_IMAGE_HEADER_MAGIC,
        .cf = LV_COLOR_FORMAT_RGB565,
        .flags = 0,
        .w = VDJ_COVER_W,
        .h = VDJ_COVER_H,
        .stride = VDJ_COVER_W * 2,
        .reserved_2 = 0,
    },
    .data_size = VDJ_COVER_BYTES,
    .data = s_cover_disp,
    .reserved = NULL,
};
static bool s_cover_valid;

static vdj_app_state_t s_app_state;
static uint32_t s_tick_counter;
static uint32_t s_seen_setup_done_seq;
static int s_cached_soc = -1;

static lv_obj_t *make_clean_box(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *make_rule(lv_obj_t *parent, int32_t x, int32_t y, int32_t w)
{
    lv_obj_t *r = make_clean_box(parent, x, y, w, 1);
    lv_obj_set_style_bg_color(r, lv_color_hex(COL_RULE), 0);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
    return r;
}

static lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, uint32_t hex_col)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(hex_col), 0);
    return l;
}

static void style_pill(lv_obj_t *pill, lv_obj_t *lbl, bool inverted, bool dim)
{
    if (inverted) {
        lv_obj_set_style_bg_color(pill, lv_color_hex(COL_WHITE), 0);
        lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(pill, 0, 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(COL_BG), 0);
    } else {
        lv_obj_set_style_bg_color(pill, lv_color_hex(COL_BG), 0);
        lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(pill, lv_color_hex(dim ? COL_RULE : COL_BORDER), 0);
        lv_obj_set_style_border_width(pill, 1, 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(dim ? COL_MUTED : COL_WHITE), 0);
    }
}

static void build_vinyl_placeholder(lv_obj_t *frame)
{
    s_cover_vinyl = make_clean_box(frame, 0, 0, VDJ_COVER_W, VDJ_COVER_H);
    lv_obj_set_style_bg_color(s_cover_vinyl, lv_color_hex(0x0A0A0A), 0);
    lv_obj_set_style_bg_opa(s_cover_vinyl, LV_OPA_COVER, 0);

    // Concentric monochrome vinyl grooves
    lv_obj_t *outer = make_clean_box(s_cover_vinyl, 10, 10, 60, 60);
    lv_obj_set_style_radius(outer, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_color(outer, lv_color_hex(0x6E6E6E), 0);
    lv_obj_set_style_border_width(outer, 1, 0);

    lv_obj_t *mid = make_clean_box(s_cover_vinyl, 20, 20, 40, 40);
    lv_obj_set_style_radius(mid, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_color(mid, lv_color_hex(0x363636), 0);
    lv_obj_set_style_border_width(mid, 1, 0);

    lv_obj_t *core = make_clean_box(s_cover_vinyl, 31, 31, 18, 18);
    lv_obj_set_style_radius(core, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(core, lv_color_hex(COL_WHITE), 0);
    lv_obj_set_style_bg_opa(core, LV_OPA_COVER, 0);

    lv_obj_t *spindle = make_clean_box(s_cover_vinyl, 38, 38, 4, 4);
    lv_obj_set_style_radius(spindle, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(spindle, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(spindle, LV_OPA_COVER, 0);
}

static void build_page_now(void)
{
    s_page_now = make_clean_box(s_scr, 0, 34, 240, 258);

    // Left 80x80 Cover frame (1px hairline border)
    lv_obj_t *frame = make_clean_box(s_page_now, 12, 8, VDJ_COVER_W + 2, VDJ_COVER_H + 2);
    lv_obj_set_style_border_color(frame, lv_color_hex(COL_BORDER), 0);
    lv_obj_set_style_border_width(frame, 1, 0);
    lv_obj_set_style_pad_all(frame, 1, 0);

    build_vinyl_placeholder(frame);

    s_cover_img = lv_image_create(frame);
    lv_obj_set_pos(s_cover_img, 0, 0);
    lv_obj_set_size(s_cover_img, VDJ_COVER_W, VDJ_COVER_H);
    lv_image_set_src(s_cover_img, &s_cover_dsc);
    lv_obj_add_flag(s_cover_img, LV_OBJ_FLAG_HIDDEN);

    // Right Hero Metrics: Giant BPM + Pitch + KEY + LOOP
    s_bpm_lbl = make_label(s_page_now, &lv_font_montserrat_28, COL_WHITE);
    lv_obj_set_pos(s_bpm_lbl, 104, 6);
    lv_obj_set_width(s_bpm_lbl, 124);
    lv_label_set_text(s_bpm_lbl, "---.-");

    s_pitch_lbl = make_label(s_page_now, &lv_font_montserrat_12, COL_SECONDARY);
    lv_obj_set_pos(s_pitch_lbl, 105, 38);
    lv_obj_set_width(s_pitch_lbl, 124);
    lv_label_set_text(s_pitch_lbl, "BPM   +0.0%");

    // KEY badge
    s_key_pill = make_clean_box(s_page_now, 104, 60, 56, 26);
    lv_obj_set_style_radius(s_key_pill, 2, 0);
    s_key_lbl = make_label(s_key_pill, &lv_font_montserrat_14, COL_WHITE);
    lv_obj_center(s_key_lbl);
    lv_label_set_text(s_key_lbl, "--");
    style_pill(s_key_pill, s_key_lbl, false, true);

    // LOOP badge
    s_loop_pill = make_clean_box(s_page_now, 166, 60, 62, 26);
    lv_obj_set_style_radius(s_loop_pill, 2, 0);
    s_loop_lbl = make_label(s_loop_pill, &lv_font_montserrat_12, COL_MUTED);
    lv_obj_center(s_loop_lbl);
    lv_label_set_text(s_loop_lbl, "LOOP");
    style_pill(s_loop_pill, s_loop_lbl, false, true);

    // 4-Beat Bar + VU Micro-Meter
    for (int i = 0; i < 4; i++) {
        s_beat_cells[i] = make_clean_box(s_page_now, 12 + i * 32, 98, 26, 8);
        lv_obj_set_style_bg_color(s_beat_cells[i], lv_color_hex(COL_SURFACE), 0);
        lv_obj_set_style_bg_opa(s_beat_cells[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(s_beat_cells[i], lv_color_hex(COL_RULE), 0);
        lv_obj_set_style_border_width(s_beat_cells[i], 1, 0);
    }

    s_vu_bar = lv_bar_create(s_page_now);
    lv_obj_remove_style_all(s_vu_bar);
    lv_obj_set_pos(s_vu_bar, 148, 98);
    lv_obj_set_size(s_vu_bar, 80, 8);
    lv_bar_set_range(s_vu_bar, 0, 100);
    lv_obj_set_style_bg_color(s_vu_bar, lv_color_hex(COL_SURFACE), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_vu_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_vu_bar, lv_color_hex(COL_RULE), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_vu_bar, 1, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_vu_bar, lv_color_hex(COL_WHITE), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_vu_bar, LV_OPA_COVER, LV_PART_INDICATOR);

    make_rule(s_page_now, 12, 114, 216);

    // Metadata block (explicitly bound to s_meta_font for CJK + Latin coverage)
    s_title_lbl = make_label(s_page_now, &s_meta_font, COL_WHITE);
    lv_obj_set_pos(s_title_lbl, 12, 121);
    lv_obj_set_size(s_title_lbl, 216, 42);
    lv_label_set_long_mode(s_title_lbl, LV_LABEL_LONG_DOT);
    lv_label_set_text(s_title_lbl, "Waiting for VirtualDJ...");

    s_artist_lbl = make_label(s_page_now, &s_meta_font, COL_SECONDARY);
    lv_obj_set_pos(s_artist_lbl, 12, 167);
    lv_obj_set_size(s_artist_lbl, 216, 22);
    lv_label_set_long_mode(s_artist_lbl, LV_LABEL_LONG_DOT);
    lv_label_set_text(s_artist_lbl, "--");

    s_album_lbl = make_label(s_page_now, &s_meta_font, COL_MUTED);
    lv_obj_set_pos(s_album_lbl, 12, 191);
    lv_obj_set_size(s_album_lbl, 216, 22);
    lv_label_set_long_mode(s_album_lbl, LV_LABEL_LONG_DOT);
    lv_label_set_text(s_album_lbl, "--");

    // Progress bar + Elapsed / Remaining time
    s_prog_bar = lv_bar_create(s_page_now);
    lv_obj_remove_style_all(s_prog_bar);
    lv_obj_set_pos(s_prog_bar, 12, 220);
    lv_obj_set_size(s_prog_bar, 216, 4);
    lv_bar_set_range(s_prog_bar, 0, 1000);
    lv_obj_set_style_bg_color(s_prog_bar, lv_color_hex(COL_RULE), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_prog_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_prog_bar, lv_color_hex(COL_WHITE), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_prog_bar, LV_OPA_COVER, LV_PART_INDICATOR);

    s_elapsed_lbl = make_label(s_page_now, &lv_font_montserrat_14, COL_SECONDARY);
    lv_obj_set_pos(s_elapsed_lbl, 12, 231);
    lv_label_set_text(s_elapsed_lbl, "00:00");

    s_remain_pill = make_clean_box(s_page_now, 152, 229, 76, 20);
    lv_obj_set_style_radius(s_remain_pill, 2, 0);
    s_remain_lbl = make_label(s_remain_pill, &lv_font_montserrat_14, COL_WHITE);
    lv_obj_align(s_remain_lbl, LV_ALIGN_RIGHT_MID, -4, 0);
    lv_label_set_text(s_remain_lbl, "-00:00");
}

static void build_page_details(void)
{
    s_page_details = make_clean_box(s_scr, 0, 34, 240, 258);
    lv_obj_add_flag(s_page_details, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *hdr = make_label(s_page_details, &lv_font_montserrat_12, COL_MUTED);
    lv_obj_set_pos(hdr, 12, 6);
    lv_label_set_text(hdr, "TRACK SPECIFICATION");

    lv_obj_t *t_k = make_label(s_page_details, &lv_font_montserrat_12, COL_MUTED);
    lv_obj_set_pos(t_k, 12, 24);
    lv_label_set_text(t_k, "TITLE");
    s_det_title = make_label(s_page_details, &s_meta_font, COL_WHITE);
    lv_obj_set_pos(s_det_title, 12, 38);
    lv_obj_set_size(s_det_title, 216, 42);
    lv_label_set_long_mode(s_det_title, LV_LABEL_LONG_DOT);

    lv_obj_t *a_k = make_label(s_page_details, &lv_font_montserrat_12, COL_MUTED);
    lv_obj_set_pos(a_k, 12, 82);
    lv_label_set_text(a_k, "ARTIST");
    s_det_artist = make_label(s_page_details, &s_meta_font, COL_SECONDARY);
    lv_obj_set_pos(s_det_artist, 12, 96);
    lv_obj_set_size(s_det_artist, 216, 22);
    lv_label_set_long_mode(s_det_artist, LV_LABEL_LONG_DOT);

    lv_obj_t *al_k = make_label(s_page_details, &lv_font_montserrat_12, COL_MUTED);
    lv_obj_set_pos(al_k, 12, 122);
    lv_label_set_text(al_k, "ALBUM");
    s_det_album = make_label(s_page_details, &s_meta_font, COL_SECONDARY);
    lv_obj_set_pos(s_det_album, 12, 136);
    lv_obj_set_size(s_det_album, 216, 22);
    lv_label_set_long_mode(s_det_album, LV_LABEL_LONG_DOT);

    make_rule(s_page_details, 12, 164, 216);

    s_det_meta_row = make_label(s_page_details, &s_meta_font, COL_WHITE);
    lv_obj_set_pos(s_det_meta_row, 12, 170);
    lv_obj_set_size(s_det_meta_row, 216, 22);
    lv_label_set_long_mode(s_det_meta_row, LV_LABEL_LONG_DOT);

    s_det_tempo_row = make_label(s_page_details, &lv_font_montserrat_12, COL_SECONDARY);
    lv_obj_set_pos(s_det_tempo_row, 12, 196);
    lv_obj_set_width(s_det_tempo_row, 216);

    s_det_net_row = make_label(s_page_details, &lv_font_montserrat_12, COL_MUTED);
    lv_obj_set_pos(s_det_net_row, 12, 216);
    lv_obj_set_width(s_det_net_row, 216);
}

static void build_page_remote(void)
{
    s_page_remote = make_clean_box(s_scr, 0, 34, 240, 258);
    lv_obj_add_flag(s_page_remote, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *hdr = make_label(s_page_remote, &lv_font_montserrat_12, COL_MUTED);
    lv_obj_set_pos(hdr, 12, 6);
    lv_label_set_text(hdr, "REMOTE COMMANDS");

    for (int i = 0; i < VDJ_CMD_COUNT; i++) {
        s_rem_rows[i] = make_clean_box(s_page_remote, 12, 24 + i * 29, 216, 25);
        lv_obj_set_style_radius(s_rem_rows[i], 2, 0);
        s_rem_lbls[i] = make_label(s_rem_rows[i], &lv_font_montserrat_14, COL_WHITE);
        lv_obj_align(s_rem_lbls[i], LV_ALIGN_LEFT_MID, 10, 0);
        lv_label_set_text(s_rem_lbls[i], vdj_remote_cmd_label((vdj_remote_cmd_t)i));
    }

    s_rem_feedback = make_label(s_page_remote, &lv_font_montserrat_12, COL_SECONDARY);
    lv_obj_set_pos(s_rem_feedback, 12, 232);
    lv_obj_set_width(s_rem_feedback, 216);
    lv_label_set_text(s_rem_feedback, "READY · SELECT & PRESS OK");
}

static void build_page_setup(void)
{
    s_page_setup = make_clean_box(s_scr, 0, 34, 240, 258);
    lv_obj_add_flag(s_page_setup, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *hdr = make_label(s_page_setup, &lv_font_montserrat_12, COL_MUTED);
    lv_obj_set_pos(hdr, 12, 6);
    lv_label_set_text(hdr, "NETWORK & SYSTEM");

    s_set_wifi_lbl = make_label(s_page_setup, &lv_font_montserrat_12, COL_WHITE);
    lv_obj_set_pos(s_set_wifi_lbl, 12, 26);
    lv_obj_set_width(s_set_wifi_lbl, 216);

    s_set_vdj_lbl = make_label(s_page_setup, &lv_font_montserrat_12, COL_SECONDARY);
    lv_obj_set_pos(s_set_vdj_lbl, 12, 46);
    lv_obj_set_width(s_set_vdj_lbl, 216);

    s_set_cover_lbl = make_label(s_page_setup, &lv_font_montserrat_12, COL_SECONDARY);
    lv_obj_set_pos(s_set_cover_lbl, 12, 66);
    lv_obj_set_width(s_set_cover_lbl, 216);

    s_set_bright_lbl = make_label(s_page_setup, &lv_font_montserrat_12, COL_WHITE);
    lv_obj_set_pos(s_set_bright_lbl, 12, 86);
    lv_obj_set_width(s_set_bright_lbl, 216);

    make_rule(s_page_setup, 12, 108, 216);

    s_set_portal_box = make_clean_box(s_page_setup, 12, 118, 216, 92);
    lv_obj_set_style_radius(s_set_portal_box, 3, 0);
    lv_obj_set_style_border_width(s_set_portal_box, 1, 0);
    lv_obj_set_style_border_color(s_set_portal_box, lv_color_hex(COL_BORDER), 0);

    s_set_portal_lbl = make_label(s_set_portal_box, &lv_font_montserrat_14, COL_WHITE);
    lv_obj_set_width(s_set_portal_lbl, 196);
    lv_obj_align(s_set_portal_lbl, LV_ALIGN_TOP_LEFT, 10, 10);

    s_set_status_lbl = make_label(s_page_setup, &lv_font_montserrat_12, COL_SECONDARY);
    lv_obj_set_pos(s_set_status_lbl, 12, 222);
    lv_obj_set_width(s_set_status_lbl, 216);
}

static void refresh_page_visibility(void)
{
    lv_obj_t *pages[VDJ_PAGE_COUNT] = {
        s_page_now, s_page_details, s_page_remote, s_page_setup
    };
    for (int i = 0; i < VDJ_PAGE_COUNT; i++) {
        if ((vdj_page_t)i == s_app_state.page) {
            lv_obj_clear_flag(pages[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(pages[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    switch (s_app_state.page) {
    case VDJ_PAGE_NOW_PLAYING:
        lv_label_set_text(s_footer_lbl, "UP/DN PAGE · OK DECK");
        break;
    case VDJ_PAGE_DETAILS:
        lv_label_set_text(s_footer_lbl, "UP/DN PAGE · OK DECK");
        break;
    case VDJ_PAGE_REMOTE:
        lv_label_set_text(s_footer_lbl, "OK SEND · HOLD BACK");
        break;
    case VDJ_PAGE_SETUP:
        lv_label_set_text(s_footer_lbl, "UP BRIGHT · OK PORTAL");
        break;
    default:
        break;
    }
}

static void refresh_remote_selection(void)
{
    for (int i = 0; i < VDJ_CMD_COUNT; i++) {
        bool sel = (i == (int)s_app_state.remote_selected);
        style_pill(s_rem_rows[i], s_rem_lbls[i], sel, !sel);
    }
}

static void ui_refresh_tick(lv_timer_t *t)
{
    (void)t;
    s_tick_counter++;

    // Sample battery every ~3 seconds
    if ((s_tick_counter % 30u) == 1u) {
        s_cached_soc = bsp_battery_soc();
    }

    vdj_net_snapshot_t snap;
    vdj_config_t cfg;
    vdj_net_get_snapshot(&snap, &cfg);

    // Sync portal flag into local display state; auto-enter NOW PLAYING once setup saves
    s_app_state.portal_active = snap.portal_running;
    if (snap.setup_done_seq != s_seen_setup_done_seq && !snap.portal_running) {
        s_seen_setup_done_seq = snap.setup_done_seq;
        if (s_app_state.page == VDJ_PAGE_SETUP) {
            s_app_state.page = VDJ_PAGE_NOW_PLAYING;
            refresh_page_visibility();
        }
    }

    // 1. Top bar: Deck badge
    char deck_buf[16];
    if (snap.deck_target == VDJ_DECK_MASTER && snap.track.master_deck_num > 0) {
        snprintf(deck_buf, sizeof(deck_buf), "M·D%u", (unsigned)snap.track.master_deck_num);
    } else {
        snprintf(deck_buf, sizeof(deck_buf), "%s", vdj_deck_target_label(snap.deck_target));
    }
    lv_label_set_text(s_deck_lbl, deck_buf);
    style_pill(s_deck_pill, s_deck_lbl,
               snap.link_state == VDJ_LINK_LIVE && snap.track.audible, false);

    // Link / Playback status label
    const char *st_text = "OFF";
    if (snap.portal_running) st_text = "PORTAL";
    else if (snap.link_state == VDJ_LINK_LIVE) {
        if (snap.track.playing && snap.track.audible) st_text = "ON-AIR";
        else if (snap.track.playing) st_text = "PLAY";
        else if (snap.track.has_track) st_text = "PAUSE";
        else st_text = "IDLE";
    } else if (snap.link_state == VDJ_LINK_WIFI_CONNECTING) st_text = "WIFI..";
    else if (snap.link_state == VDJ_LINK_VDJ_CONNECTING) st_text = "WAIT..";
    else if (snap.link_state == VDJ_LINK_ERROR) st_text = "ERR";
    else st_text = "SETUP";
    lv_label_set_text(s_link_lbl, st_text);

    // Battery readout (gracefully blank when unavailable)
    if (s_cached_soc >= 0 && s_cached_soc <= 100) {
        lv_label_set_text_fmt(s_batt_lbl, "%d%%", s_cached_soc);
    } else {
        lv_label_set_text(s_batt_lbl, "");
    }

    // 2. Page-specific updates
    if (s_app_state.page == VDJ_PAGE_NOW_PLAYING) {
        // Cover visibility
        if (s_cover_valid && snap.track.has_track) {
            lv_obj_clear_flag(s_cover_img, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_cover_vinyl, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_cover_img, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_cover_vinyl, LV_OBJ_FLAG_HIDDEN);
        }

        // BPM & Pitch
        if (snap.link_state == VDJ_LINK_LIVE && snap.track.bpm_x10 > 0) {
            lv_label_set_text_fmt(s_bpm_lbl, "%u.%u",
                                  (unsigned)(snap.track.bpm_x10 / 10u),
                                  (unsigned)(snap.track.bpm_x10 % 10u));
            int p = snap.track.pitch_x10;
            char sign = p >= 0 ? '+' : '-';
            int ap = p >= 0 ? p : -p;
            lv_label_set_text_fmt(s_pitch_lbl, "BPM   %c%d.%d%%", sign, ap / 10, ap % 10);
        } else {
            lv_label_set_text(s_bpm_lbl, "---.-");
            lv_label_set_text(s_pitch_lbl, "BPM   --.-%");
        }

        // KEY & LOOP pills
        if (snap.link_state == VDJ_LINK_LIVE && snap.track.key[0] != '\0') {
            lv_label_set_text(s_key_lbl, snap.track.key);
            style_pill(s_key_pill, s_key_lbl, true, false);
        } else {
            lv_label_set_text(s_key_lbl, "--");
            style_pill(s_key_pill, s_key_lbl, false, true);
        }
        style_pill(s_loop_pill, s_loop_lbl,
                   snap.link_state == VDJ_LINK_LIVE && snap.track.loop_active,
                   !(snap.link_state == VDJ_LINK_LIVE && snap.track.loop_active));

        // 4-Beat Bar
        for (int i = 0; i < 4; i++) {
            bool active = (snap.link_state == VDJ_LINK_LIVE &&
                           snap.track.playing &&
                           i == (int)snap.track.beat_bar_idx);
            lv_obj_set_style_bg_color(s_beat_cells[i],
                                      lv_color_hex(active ? COL_WHITE : COL_SURFACE), 0);
            lv_obj_set_style_border_color(s_beat_cells[i],
                                          lv_color_hex(active ? COL_WHITE : COL_RULE), 0);
        }

        // VU bar
        lv_bar_set_value(s_vu_bar,
                         snap.link_state == VDJ_LINK_LIVE ? snap.track.vu_percent : 0,
                         LV_ANIM_OFF);

        // Title / Artist / Album
        if (snap.link_state != VDJ_LINK_LIVE) {
            lv_label_set_text(s_title_lbl,
                              snap.status_note[0] ? snap.status_note : "Connecting...");
            lv_label_set_text(s_artist_lbl,
                              cfg.vdj_host[0] ? cfg.vdj_host : "Hold OK for Setup");
            lv_label_set_text(s_album_lbl, "");
        } else if (!snap.track.has_track) {
            lv_label_set_text(s_title_lbl, "No Track Loaded");
            lv_label_set_text(s_artist_lbl, vdj_deck_target_label(snap.deck_target));
            lv_label_set_text(s_album_lbl, "");
        } else {
            lv_label_set_text(s_title_lbl,
                              snap.track.title[0] ? snap.track.title : "Untitled Track");
            lv_label_set_text(s_artist_lbl,
                              snap.track.artist[0] ? snap.track.artist : "Unknown Artist");
            lv_label_set_text(s_album_lbl,
                              snap.track.album[0] ? snap.track.album : "");
        }

        // Progress & Elapsed/Remain
        lv_bar_set_value(s_prog_bar,
                         snap.link_state == VDJ_LINK_LIVE ? snap.track.song_pos_permille : 0,
                         LV_ANIM_OFF);
        lv_label_set_text(s_elapsed_lbl,
                          (snap.link_state == VDJ_LINK_LIVE && snap.track.elapsed[0])
                              ? snap.track.elapsed : "00:00");
        lv_label_set_text(s_remain_lbl,
                          (snap.link_state == VDJ_LINK_LIVE && snap.track.remain[0])
                              ? snap.track.remain : "-00:00");
        // Monochrome end-of-track alert (<30s remaining): inverted solid white pill!
        bool warn = (snap.link_state == VDJ_LINK_LIVE && snap.track.remain_warning);
        if (warn) {
            lv_obj_set_style_bg_color(s_remain_pill, lv_color_hex(COL_WHITE), 0);
            lv_obj_set_style_bg_opa(s_remain_pill, LV_OPA_COVER, 0);
            lv_obj_set_style_text_color(s_remain_lbl, lv_color_hex(COL_BG), 0);
        } else {
            lv_obj_set_style_bg_opa(s_remain_pill, LV_OPA_TRANSP, 0);
            lv_obj_set_style_text_color(s_remain_lbl, lv_color_hex(COL_WHITE), 0);
        }
    } else if (s_app_state.page == VDJ_PAGE_DETAILS) {
        lv_label_set_text(s_det_title, snap.track.title[0] ? snap.track.title : "--");
        lv_label_set_text(s_det_artist, snap.track.artist[0] ? snap.track.artist : "--");
        lv_label_set_text(s_det_album, snap.track.album[0] ? snap.track.album : "--");
        lv_label_set_text_fmt(s_det_meta_row, "KEY %s  ·  %s",
                              snap.track.key[0] ? snap.track.key : "--",
                              snap.track.genre[0] ? snap.track.genre : "GENRE --");
        int p = snap.track.pitch_x10;
        lv_label_set_text_fmt(s_det_tempo_row, "LIVE %u.%u  ORIG %u.%u  %c%d.%d%%",
                              (unsigned)(snap.track.bpm_x10 / 10u),
                              (unsigned)(snap.track.bpm_x10 % 10u),
                              (unsigned)(snap.track.abs_bpm_x10 / 10u),
                              (unsigned)(snap.track.abs_bpm_x10 % 10u),
                              p >= 0 ? '+' : '-', (p >= 0 ? p : -p) / 10, (p >= 0 ? p : -p) % 10);
        const char *cov = (snap.cover_state == VDJ_COVER_READY) ? "OK"
                        : (snap.cover_state == VDJ_COVER_OFFLINE) ? "OFF" : "--";
        lv_label_set_text_fmt(s_det_net_row, "VDJ %s:%u\nCOVER %s  ·  RSSI %d dBm",
                              cfg.vdj_host[0] ? cfg.vdj_host : "--",
                              (unsigned)cfg.vdj_port, cov, (int)snap.wifi_rssi);
    } else if (s_app_state.page == VDJ_PAGE_REMOTE) {
        refresh_remote_selection();
        if (snap.cmd_seq > 0 && snap.last_cmd_note[0]) {
            lv_label_set_text(s_rem_feedback, snap.last_cmd_note);
        } else {
            lv_label_set_text_fmt(s_rem_feedback, "TARGET: %s",
                                  vdj_deck_target_label(snap.deck_target));
        }
    } else if (s_app_state.page == VDJ_PAGE_SETUP) {
        lv_label_set_text_fmt(s_set_wifi_lbl, "WIFI: %s  (%s)",
                              cfg.wifi_ssid[0] ? cfg.wifi_ssid : "--",
                              snap.device_ip[0] ? snap.device_ip : "NO IP");
        lv_label_set_text_fmt(s_set_vdj_lbl, "VDJ:  %s:%u",
                              cfg.vdj_host[0] ? cfg.vdj_host : "--",
                              (unsigned)cfg.vdj_port);
        if (cfg.cover_port > 0) {
            lv_label_set_text_fmt(s_set_cover_lbl, "ART:  PORT %u (%s)",
                                  (unsigned)cfg.cover_port,
                                  snap.cover_state == VDJ_COVER_READY ? "LIVE" : "STANDBY");
        } else {
            lv_label_set_text(s_set_cover_lbl, "ART:  DISABLED");
        }
        lv_label_set_text_fmt(s_set_bright_lbl, "BRIGHTNESS: %u%%",
                              (unsigned)vdj_app_brightness_percent(&s_app_state));

        if (snap.portal_running) {
            lv_obj_set_style_bg_color(s_set_portal_box, lv_color_hex(COL_WHITE), 0);
            lv_obj_set_style_bg_opa(s_set_portal_box, LV_OPA_COVER, 0);
            lv_obj_set_style_text_color(s_set_portal_lbl, lv_color_hex(COL_BG), 0);
            lv_label_set_text(s_set_portal_lbl,
                              "SOFTAP ACTIVE\n"
                              "SSID: " VDJ_SOFTAP_SSID "\n"
                              "URL:  http://" VDJ_SOFTAP_IP);
        } else {
            lv_obj_set_style_bg_color(s_set_portal_box, lv_color_hex(COL_SURFACE), 0);
            lv_obj_set_style_bg_opa(s_set_portal_box, LV_OPA_COVER, 0);
            lv_obj_set_style_text_color(s_set_portal_lbl, lv_color_hex(COL_WHITE), 0);
            lv_label_set_text(s_set_portal_lbl,
                              "WEB SETUP PORTAL\n"
                              "Press OK to start hotspot\n"
                              "and edit Wi-Fi / VDJ IP.");
        }
        lv_label_set_text(s_set_status_lbl,
                          snap.status_note[0] ? snap.status_note : "READY");
    }
}

static void log_cjk_font_probe(void)
{
    static const uint32_t probe_cps[] = { 'A', 0x4E2D, 0x6587, 0x6B4C, 0x97F3, 0x3000, 0x9F98 };
    int ok_cnt = 0;
    for (size_t i = 0; i < sizeof(probe_cps) / sizeof(probe_cps[0]); i++) {
        lv_font_glyph_dsc_t g = { 0 };
        bool has = lv_font_get_glyph_dsc(&s_meta_font, &g, probe_cps[i], 0) && !g.is_placeholder;
        if (probe_cps[i] != 0x9F98 && has) ok_cnt++;
    }
    ESP_LOGI(TAG, "CJK metadata font probe: %d/6 expected glyphs resolved (lh=%d)",
             ok_cnt, (int)s_meta_font.line_height);
}

void vdj_ui_init(const vdj_app_state_t *initial_state)
{
    if (initial_state) s_app_state = *initial_state;

    // Bind generated Noto Sans SC 16px CJK font with Montserrat 14 fallback
    s_meta_font = vdj_font_cjk_16;
    s_meta_font.fallback = &lv_font_montserrat_14;
    log_cjk_font_probe();

    s_scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(s_scr);
    lv_obj_set_size(s_scr, BSP_LCD_W, BSP_LCD_H);
    lv_obj_set_style_bg_color(s_scr, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(s_scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_scr, LV_OBJ_FLAG_SCROLLABLE);

    // Top bar inset safely inside 30px rounded display corners (x=22..218)
    s_deck_pill = make_clean_box(s_scr, 22, 9, 64, 18);
    lv_obj_set_style_radius(s_deck_pill, 2, 0);
    s_deck_lbl = make_label(s_deck_pill, &lv_font_montserrat_12, COL_WHITE);
    lv_obj_center(s_deck_lbl);
    lv_label_set_text(s_deck_lbl, "MASTER");

    s_link_lbl = make_label(s_scr, &lv_font_montserrat_12, COL_SECONDARY);
    lv_obj_set_pos(s_link_lbl, 94, 11);
    lv_obj_set_width(s_link_lbl, 76);
    lv_obj_set_style_text_align(s_link_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(s_link_lbl, "INIT");

    s_batt_lbl = make_label(s_scr, &lv_font_montserrat_12, COL_SECONDARY);
    lv_obj_set_pos(s_batt_lbl, 174, 11);
    lv_obj_set_width(s_batt_lbl, 44);
    lv_obj_set_style_text_align(s_batt_lbl, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_text(s_batt_lbl, "");

    make_rule(s_scr, 12, 32, 216);

    build_page_now();
    build_page_details();
    build_page_remote();
    build_page_setup();

    // Footer hint inset safely inside bottom 30px corners
    s_footer_lbl = make_label(s_scr, &lv_font_montserrat_12, COL_MUTED);
    lv_obj_set_pos(s_footer_lbl, 30, 296);
    lv_obj_set_width(s_footer_lbl, 180);
    lv_obj_set_style_text_align(s_footer_lbl, LV_TEXT_ALIGN_CENTER, 0);

    refresh_page_visibility();
    refresh_remote_selection();
    lv_screen_load(s_scr);

    s_timer = lv_timer_create(ui_refresh_tick, 100, NULL);
    ui_refresh_tick(s_timer);
}

void vdj_ui_apply_state(const vdj_app_state_t *state)
{
    if (!state || !s_scr) return;
    s_app_state = *state;
    refresh_page_visibility();
    refresh_remote_selection();
    ui_refresh_tick(s_timer);
}

void vdj_ui_update_cover(const uint8_t *rgb565_pixels, bool valid)
{
    if (!bsp_lvgl_lock(200)) return;
    if (valid && rgb565_pixels) {
        memcpy(s_cover_disp, rgb565_pixels, VDJ_COVER_BYTES);
        s_cover_valid = true;
        if (s_cover_img) {
            lv_image_set_src(s_cover_img, &s_cover_dsc);
            lv_obj_invalidate(s_cover_img);
        }
    } else {
        s_cover_valid = false;
    }
    bsp_lvgl_unlock();
}

void vdj_ui_deinit(void)
{
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    if (s_scr) {
        lv_obj_delete(s_scr);
        s_scr = NULL;
    }
}
