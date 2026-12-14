// main/vdj_protocol.h — Pure C11 VirtualDJ Network Control protocol & form helpers.
// Independent of ESP-IDF and LVGL so it is directly unit-tested on the host.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VDJ_TITLE_MAX     96
#define VDJ_ARTIST_MAX    80
#define VDJ_ALBUM_MAX     80
#define VDJ_GENRE_MAX     40
#define VDJ_KEY_MAX       16
#define VDJ_TIME_MAX      16
#define VDJ_FILEPATH_MAX  192

typedef enum {
    VDJ_DECK_MASTER = 0,
    VDJ_DECK_1,
    VDJ_DECK_2,
    VDJ_DECK_TARGET_COUNT,
} vdj_deck_target_t;

typedef enum {
    VDJ_CMD_PLAY_PAUSE = 0,
    VDJ_CMD_LOOP_4,
    VDJ_CMD_LOOP_TOGGLE,
    VDJ_CMD_BEATJUMP_BACK,
    VDJ_CMD_BEATJUMP_FWD,
    VDJ_CMD_SYNC,
    VDJ_CMD_CUE_STOP,
    VDJ_CMD_COUNT,
} vdj_remote_cmd_t;

typedef struct {
    char title[VDJ_TITLE_MAX];
    char artist[VDJ_ARTIST_MAX];
    char album[VDJ_ALBUM_MAX];
    char genre[VDJ_GENRE_MAX];
    char key[VDJ_KEY_MAX];
    char elapsed[VDJ_TIME_MAX];
    char remain[VDJ_TIME_MAX];
    char filepath[VDJ_FILEPATH_MAX];

    uint16_t bpm_x10;          // Live BPM * 10 (e.g. 1280 => 128.0)
    uint16_t abs_bpm_x10;      // Original BPM * 10
    int16_t  pitch_x10;        // Pitch % * 10 (e.g. +24 => +2.4%)
    int32_t  elapsed_sec;      // -1 if unavailable
    int32_t  remain_sec;       // -1 if unavailable
    uint16_t song_pos_permille;// 0..1000
    uint8_t  beat_bar_idx;     // 0..3
    uint8_t  vu_percent;       // 0..100
    uint8_t  master_deck_num;  // 0 = unknown, 1..4 = detected audible deck

    bool has_track;
    bool playing;
    bool audible;
    bool loop_active;
    bool remain_warning;       // true when playing and 0 <= remain_sec <= 30

    uint32_t track_hash;       // FNV-1a hash of filepath (or title|artist|album); 0 if empty
} vdj_track_state_t;

// UTF-8 safe bounded copy: never splits a multibyte sequence; always NUL-terminates.
size_t vdj_utf8_copy(char *dst, size_t dst_size, const char *src, size_t src_len);

// Deck target human-readable label and VDJScript prefix.
const char *vdj_deck_target_label(vdj_deck_target_t target);
const char *vdj_deck_target_query_slug(vdj_deck_target_t target);

// Remote command labels and VDJScript builder.
const char *vdj_remote_cmd_label(vdj_remote_cmd_t cmd);
size_t vdj_build_query_script(vdj_deck_target_t target, char *out, size_t out_size);
size_t vdj_build_execute_script(vdj_deck_target_t target, vdj_remote_cmd_t cmd,
                                char *out, size_t out_size);

// Parse the composite '|||'-delimited VirtualDJ /query response into *out.
// Returns true if the response had the expected structure (>= 11 fields).
bool vdj_parse_query_response(const char *resp, vdj_track_state_t *out);

// Safe application/x-www-form-urlencoded decoding and extraction.
size_t vdj_url_decode(const char *src, size_t src_len, char *dst, size_t dst_size);
bool vdj_parse_form_field(const char *body, const char *key, char *out, size_t out_size);

// Validate host (IPv4 or hostname without whitespace/control/path chars) and port.
bool vdj_validate_host(const char *host);
bool vdj_parse_u16_port(const char *text, uint16_t *out_port, bool allow_zero);
