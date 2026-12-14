// main/vdj_protocol.c — Pure C11 VirtualDJ Network Control protocol & form helpers.
#include "vdj_protocol.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VDJ_FIELD_SEP "|||"
#define VDJ_FIELD_SEP_LEN 3
#define VDJ_EXPECTED_MIN_FIELDS 11
#define VDJ_TOTAL_FIELDS 21

size_t vdj_utf8_copy(char *dst, size_t dst_size, const char *src, size_t src_len)
{
    if (!dst || dst_size == 0) return 0;
    if (!src || src_len == 0) {
        dst[0] = '\0';
        return 0;
    }

    size_t max_bytes = dst_size - 1;
    size_t n = src_len < max_bytes ? src_len : max_bytes;

    // Walk backward if we sliced inside a multi-byte UTF-8 sequence.
    if (n < src_len && n > 0) {
        size_t i = n;
        // Skip continuation bytes (10xxxxxx) at the boundary.
        while (i > 0 && ((unsigned char)src[i] & 0xC0u) == 0x80u) {
            i--;
        }
        if (i > 0) {
            unsigned char lead = (unsigned char)src[i - 1];
            size_t seq_len = 1;
            if ((lead & 0x80u) == 0x00u) seq_len = 1;
            else if ((lead & 0xE0u) == 0xC0u) seq_len = 2;
            else if ((lead & 0xF0u) == 0xE0u) seq_len = 3;
            else if ((lead & 0xF8u) == 0xF0u) seq_len = 4;
            if ((i - 1) + seq_len > n) {
                n = i - 1;
            }
        }
        // Also handle the case where src[n] itself starts a new sequence,
        // while the byte right before n is an incomplete multi-byte leader.
        if (n > 0) {
            size_t back = 0;
            while (back < n && back < 3 &&
                   ((unsigned char)src[n - 1 - back] & 0xC0u) == 0x80u) {
                back++;
            }
            if (back < n) {
                unsigned char lead = (unsigned char)src[n - 1 - back];
                size_t seq_len = 1;
                if ((lead & 0x80u) == 0x00u) seq_len = 1;
                else if ((lead & 0xE0u) == 0xC0u) seq_len = 2;
                else if ((lead & 0xF0u) == 0xE0u) seq_len = 3;
                else if ((lead & 0xF8u) == 0xF0u) seq_len = 4;
                if (back + 1 < seq_len) {
                    n -= (back + 1);
                }
            }
        }
    }

    memcpy(dst, src, n);
    dst[n] = '\0';
    return n;
}

const char *vdj_deck_target_label(vdj_deck_target_t target)
{
    switch (target) {
    case VDJ_DECK_1: return "DECK 1";
    case VDJ_DECK_2: return "DECK 2";
    case VDJ_DECK_MASTER:
    default:
        return "MASTER";
    }
}

const char *vdj_deck_target_query_slug(vdj_deck_target_t target)
{
    switch (target) {
    case VDJ_DECK_1: return "1";
    case VDJ_DECK_2: return "2";
    case VDJ_DECK_MASTER:
    default:
        return "master";
    }
}

const char *vdj_remote_cmd_label(vdj_remote_cmd_t cmd)
{
    switch (cmd) {
    case VDJ_CMD_PLAY_PAUSE:    return "PLAY / PAUSE";
    case VDJ_CMD_LOOP_4:        return "LOOP 4 BEATS";
    case VDJ_CMD_LOOP_TOGGLE:   return "LOOP TOGGLE";
    case VDJ_CMD_BEATJUMP_BACK: return "BEATJUMP -4";
    case VDJ_CMD_BEATJUMP_FWD:  return "BEATJUMP +4";
    case VDJ_CMD_SYNC:          return "SYNC TEMPO";
    case VDJ_CMD_CUE_STOP:      return "CUE STOP";
    default:                    return "UNKNOWN";
    }
}

static const char *deck_prefix(vdj_deck_target_t target)
{
    switch (target) {
    case VDJ_DECK_1: return "deck 1";
    case VDJ_DECK_2: return "deck 2";
    case VDJ_DECK_MASTER:
    default:
        return "deck master";
    }
}

size_t vdj_build_query_script(vdj_deck_target_t target, char *out, size_t out_size)
{
    if (!out || out_size == 0) return 0;
    const char *d = deck_prefix(target);
    int n = snprintf(
        out, out_size,
        "%s loaded ? %s get_text '%%title|||%%artist|||%%album|||"
        "`%s get_key`|||`%s get_bpm`|||`%s get_bpm absolute`|||`%s get_pitch`|||"
        "`%s play`|||`%s is_audible`|||`%s get_time elapsed`|||`%s get_time remain`|||"
        "`%s song_pos`|||`%s get_beat_num`|||`%s loop`|||`%s get_vu_meter`|||"
        "`deck 1 is_audible`|||`deck 2 is_audible`|||`get_activedeck`|||0|||"
        "%%genre|||`%s get_filepath`' : "
        "get_text '||||||||||||||||||||||||||||||||||||||||||||||||||||||||||||'",
        d, d, d, d, d, d, d, d, d, d, d, d, d, d, d);
    if (n < 0 || (size_t)n >= out_size) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)n;
}

size_t vdj_build_execute_script(vdj_deck_target_t target, vdj_remote_cmd_t cmd,
                                char *out, size_t out_size)
{
    if (!out || out_size == 0) return 0;
    const char *verb = NULL;
    switch (cmd) {
    case VDJ_CMD_PLAY_PAUSE:    verb = "play_pause"; break;
    case VDJ_CMD_LOOP_4:        verb = "loop 4"; break;
    case VDJ_CMD_LOOP_TOGGLE:   verb = "loop"; break;
    case VDJ_CMD_BEATJUMP_BACK: verb = "beatjump -4"; break;
    case VDJ_CMD_BEATJUMP_FWD:  verb = "beatjump +4"; break;
    case VDJ_CMD_SYNC:          verb = "sync"; break;
    case VDJ_CMD_CUE_STOP:      verb = "cue_stop"; break;
    default:
        out[0] = '\0';
        return 0;
    }
    int n = snprintf(out, out_size, "%s %s", deck_prefix(target), verb);
    if (n < 0 || (size_t)n >= out_size) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)n;
}

static void trim_span(const char **p, size_t *len)
{
    const char *s = *p;
    size_t n = *len;
    while (n > 0 && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')) {
        s++;
        n--;
    }
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) {
        n--;
    }
    *p = s;
    *len = n;
}

static bool parse_bool_field(const char *s, size_t len)
{
    trim_span(&s, &len);
    if (len == 0) return false;
    if (len == 1) return s[0] == '1';
    if (len == 2 && (s[0] == 'o' || s[0] == 'O') && (s[1] == 'n' || s[1] == 'N')) return true;
    if (len == 4 &&
        (s[0] == 't' || s[0] == 'T') &&
        (s[1] == 'r' || s[1] == 'R') &&
        (s[2] == 'u' || s[2] == 'U') &&
        (s[3] == 'e' || s[3] == 'E')) {
        return true;
    }
    if (len == 3 &&
        (s[0] == 'y' || s[0] == 'Y') &&
        (s[1] == 'e' || s[1] == 'E') &&
        (s[2] == 's' || s[2] == 'S')) {
        return true;
    }
    // Non-zero numeric value (e.g., loop length "4" or "1.0")
    char tmp[24];
    size_t c = len < sizeof(tmp) - 1 ? len : sizeof(tmp) - 1;
    memcpy(tmp, s, c);
    tmp[c] = '\0';
    char *end = NULL;
    double v = strtod(tmp, &end);
    if (end != tmp && v > 0.0) return true;
    return false;
}

static bool parse_double_field(const char *s, size_t len, double *out_val)
{
    trim_span(&s, &len);
    if (len == 0) return false;
    char tmp[32];
    size_t c = len < sizeof(tmp) - 1 ? len : sizeof(tmp) - 1;
    memcpy(tmp, s, c);
    tmp[c] = '\0';
    // Strip trailing '%' if present
    while (c > 0 && (tmp[c - 1] == '%' || tmp[c - 1] == ' ')) {
        tmp[--c] = '\0';
    }
    if (c == 0) return false;
    char *end = NULL;
    double v = strtod(tmp, &end);
    if (end == tmp) return false;
    *out_val = v;
    return true;
}

static void format_time_display(char *dst, size_t dst_size, int32_t secs, bool is_remain,
                                const char *raw, size_t raw_len)
{
    if (secs >= 0) {
        int32_t m = secs / 60;
        int32_t s = secs % 60;
        snprintf(dst, dst_size, "%s%02ld:%02ld", is_remain ? "-" : "", (long)m, (long)s);
        return;
    }
    if (raw_len == 0) {
        dst[0] = '\0';
        return;
    }
    if (is_remain && raw[0] != '-') {
        char tmp[VDJ_TIME_MAX];
        int w = snprintf(tmp, sizeof(tmp), "-%.*s", (int)(raw_len < 14 ? raw_len : 14), raw);
        if (w > 0) vdj_utf8_copy(dst, dst_size, tmp, (size_t)w);
    } else {
        vdj_utf8_copy(dst, dst_size, raw, raw_len);
    }
}

static int32_t parse_time_seconds(const char *s, size_t len)
{
    trim_span(&s, &len);
    if (len == 0) return -1;
    if (*s == '-' || *s == '+') {
        s++;
        len--;
    }
    if (len == 0) return -1;

    int parts[3] = { 0, 0, 0 };
    int count = 0;
    size_t i = 0;
    bool has_colon = false;
    while (i < len && count < 3) {
        if (!isdigit((unsigned char)s[i])) return -1;
        int val = 0;
        while (i < len && isdigit((unsigned char)s[i])) {
            val = val * 10 + (s[i] - '0');
            if (val > 99999999) return -1;
            i++;
        }
        parts[count++] = val;
        if (i < len && s[i] == ':') {
            has_colon = true;
            i++;
        } else if (i < len && s[i] == '.') {
            break; // Ignore fractional seconds
        } else {
            break;
        }
    }
    if (count == 1 && !has_colon) {
        // Standalone VDJ get_time returns milliseconds (e.g. 132500 -> 132s)
        return (int32_t)(parts[0] / 1000);
    }
    if (count == 2) {
        return (int32_t)parts[0] * 60 + parts[1];
    }
    if (count == 3) {
        return (int32_t)parts[0] * 3600 + (int32_t)parts[1] * 60 + parts[2];
    }
    return -1;
}

static uint32_t fnv1a_update(uint32_t h, const char *s)
{
    while (s && *s) {
        h ^= (unsigned char)(*s++);
        h *= 16777619u;
    }
    return h;
}

bool vdj_parse_query_response(const char *resp, vdj_track_state_t *out)
{
    if (!resp || !out) return false;
    memset(out, 0, sizeof(*out));
    out->elapsed_sec = -1;
    out->remain_sec = -1;

    const char *fields[VDJ_TOTAL_FIELDS] = { 0 };
    size_t flens[VDJ_TOTAL_FIELDS] = { 0 };
    size_t field_count = 0;

    const char *cur = resp;
    while (field_count < VDJ_TOTAL_FIELDS) {
        const char *sep = strstr(cur, VDJ_FIELD_SEP);
        if (!sep) {
            fields[field_count] = cur;
            flens[field_count] = strlen(cur);
            field_count++;
            break;
        }
        fields[field_count] = cur;
        flens[field_count] = (size_t)(sep - cur);
        field_count++;
        cur = sep + VDJ_FIELD_SEP_LEN;
    }

    if (field_count < VDJ_EXPECTED_MIN_FIELDS) {
        return false;
    }

    const char *s;
    size_t n;

    // 0: title
    s = fields[0]; n = flens[0]; trim_span(&s, &n);
    vdj_utf8_copy(out->title, sizeof(out->title), s, n);

    // 1: artist
    s = fields[1]; n = flens[1]; trim_span(&s, &n);
    vdj_utf8_copy(out->artist, sizeof(out->artist), s, n);

    // 2: album
    s = fields[2]; n = flens[2]; trim_span(&s, &n);
    vdj_utf8_copy(out->album, sizeof(out->album), s, n);

    // 3: key
    s = fields[3]; n = flens[3]; trim_span(&s, &n);
    vdj_utf8_copy(out->key, sizeof(out->key), s, n);

    // 4: bpm, 5: abs_bpm
    double val = 0.0;
    if (parse_double_field(fields[4], flens[4], &val) && val > 0.0) {
        long scaled = (long)(val * 10.0 + 0.5);
        if (scaled < 0) scaled = 0;
        if (scaled > 9999) scaled = 9999;
        out->bpm_x10 = (uint16_t)scaled;
    }
    if (parse_double_field(fields[5], flens[5], &val) && val > 0.0) {
        long scaled = (long)(val * 10.0 + 0.5);
        if (scaled < 0) scaled = 0;
        if (scaled > 9999) scaled = 9999;
        out->abs_bpm_x10 = (uint16_t)scaled;
    }

    // 6: pitch (percent); fallback to (bpm - abs_bpm) / abs_bpm * 100
    bool has_pitch = false;
    s = fields[6]; n = flens[6]; trim_span(&s, &n);
    if (n > 0 && strchr(s, '%') != NULL && parse_double_field(s, n, &val)) {
        long scaled = (long)(val >= 0.0 ? (val * 10.0 + 0.5) : (val * 10.0 - 0.5));
        if (scaled < -999) scaled = -999;
        if (scaled > 999) scaled = 999;
        out->pitch_x10 = (int16_t)scaled;
        has_pitch = true;
    } else if (out->bpm_x10 > 0 && out->abs_bpm_x10 > 0) {
        double pct = ((double)out->bpm_x10 - (double)out->abs_bpm_x10) * 100.0 /
                     (double)out->abs_bpm_x10;
        long scaled = (long)(pct >= 0.0 ? (pct * 10.0 + 0.5) : (pct * 10.0 - 0.5));
        if (scaled < -999) scaled = -999;
        if (scaled > 999) scaled = 999;
        out->pitch_x10 = (int16_t)scaled;
        has_pitch = true;
    } else if (parse_double_field(s, n, &val)) {
        // VDJ get_pitch may return 0..1 slider value where 0.5 = 0% or direct percent
        if (val >= -100.0 && val <= 100.0) {
            long scaled = (long)(val >= 0.0 ? (val * 10.0 + 0.5) : (val * 10.0 - 0.5));
            out->pitch_x10 = (int16_t)scaled;
            has_pitch = true;
        }
    }
    (void)has_pitch;

    // 7: play, 8: is_audible
    out->playing = parse_bool_field(fields[7], flens[7]);
    out->audible = parse_bool_field(fields[8], flens[8]);

    // 9: elapsed, 10: remain
    s = fields[9]; n = flens[9]; trim_span(&s, &n);
    out->elapsed_sec = parse_time_seconds(s, n);
    format_time_display(out->elapsed, sizeof(out->elapsed), out->elapsed_sec, false, s, n);

    s = fields[10]; n = flens[10]; trim_span(&s, &n);
    out->remain_sec = parse_time_seconds(s, n);
    format_time_display(out->remain, sizeof(out->remain), out->remain_sec, true, s, n);

    // 11: song_pos (0.0..1.0 or 0..100%)
    bool pos_set = false;
    if (field_count > 11 && parse_double_field(fields[11], flens[11], &val)) {
        if (val >= 0.0 && val <= 1.0) {
            out->song_pos_permille = (uint16_t)(val * 1000.0 + 0.5);
            pos_set = true;
        } else if (val > 1.0 && val <= 100.0) {
            out->song_pos_permille = (uint16_t)(val * 10.0 + 0.5);
            pos_set = true;
        }
    }
    if (!pos_set && out->elapsed_sec >= 0 && out->remain_sec >= 0) {
        int32_t total = out->elapsed_sec + out->remain_sec;
        if (total > 0) {
            int32_t pm = (out->elapsed_sec * 1000) / total;
            if (pm < 0) pm = 0;
            if (pm > 1000) pm = 1000;
            out->song_pos_permille = (uint16_t)pm;
        }
    }

    // 12: beat_bar 4 (0.0..1.0 -> 0..3)
    if (field_count > 12 && parse_double_field(fields[12], flens[12], &val)) {
        int idx = 0;
        if (val >= 0.0 && val < 1.0) {
            idx = (int)(val * 4.0);
        } else if (val >= 1.0 && val <= 4.0) {
            idx = (int)val - 1;
        }
        if (idx < 0) idx = 0;
        if (idx > 3) idx = 3;
        out->beat_bar_idx = (uint8_t)idx;
    }

    // 13: loop
    if (field_count > 13) {
        out->loop_active = parse_bool_field(fields[13], flens[13]);
    }

    // 14: vu_meter (0.0..1.0 or 0..100)
    if (field_count > 14 && parse_double_field(fields[14], flens[14], &val)) {
        long pct = (val <= 1.0 && val >= 0.0) ? (long)(val * 100.0 + 0.5) : (long)(val + 0.5);
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        out->vu_percent = (uint8_t)pct;
    }

    // 15..16: deck 1..2 is_audible, 17: get_activedeck (1..4) or deck 3 is_audible
    if (field_count > 15 && parse_bool_field(fields[15], flens[15])) {
        out->master_deck_num = 1;
    } else if (field_count > 16 && parse_bool_field(fields[16], flens[16])) {
        out->master_deck_num = 2;
    } else if (field_count > 17 && parse_double_field(fields[17], flens[17], &val) &&
               val >= 1.0 && val <= 4.0) {
        out->master_deck_num = (uint8_t)val;
    } else if (field_count > 18 && parse_bool_field(fields[18], flens[18])) {
        out->master_deck_num = 4;
    }

    // 19: genre
    if (field_count > 19) {
        s = fields[19]; n = flens[19]; trim_span(&s, &n);
        vdj_utf8_copy(out->genre, sizeof(out->genre), s, n);
    }

    // 20: filepath
    if (field_count > 20) {
        s = fields[20]; n = flens[20]; trim_span(&s, &n);
        vdj_utf8_copy(out->filepath, sizeof(out->filepath), s, n);
    }

    out->has_track = (out->title[0] != '\0' || out->artist[0] != '\0' || out->filepath[0] != '\0');
    out->remain_warning = (out->playing && out->remain_sec >= 0 && out->remain_sec <= 30);

    if (out->has_track) {
        uint32_t h = 2166136261u;
        if (out->filepath[0] != '\0') {
            h = fnv1a_update(h, out->filepath);
        } else {
            h = fnv1a_update(h, out->title);
            h = fnv1a_update(h, "|");
            h = fnv1a_update(h, out->artist);
            h = fnv1a_update(h, "|");
            h = fnv1a_update(h, out->album);
        }
        out->track_hash = (h == 0) ? 1u : h;
    } else {
        out->track_hash = 0;
    }

    return true;
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

size_t vdj_url_decode(const char *src, size_t src_len, char *dst, size_t dst_size)
{
    if (!dst || dst_size == 0) return 0;
    if (!src) {
        dst[0] = '\0';
        return 0;
    }
    size_t out = 0;
    size_t max_out = dst_size - 1;
    for (size_t i = 0; i < src_len && out < max_out; i++) {
        if (src[i] == '+') {
            dst[out++] = ' ';
        } else if (src[i] == '%' && i + 2 < src_len) {
            int hi = hex_nibble(src[i + 1]);
            int lo = hex_nibble(src[i + 2]);
            if (hi >= 0 && lo >= 0) {
                char decoded = (char)((hi << 4) | lo);
                if (decoded != '\0') {
                    dst[out++] = decoded;
                }
                i += 2;
            } else {
                dst[out++] = src[i];
            }
        } else {
            dst[out++] = src[i];
        }
    }
    dst[out] = '\0';
    // Ensure UTF-8 safety if truncated at dst_size boundary
    if (out == max_out) {
        char tmp[256];
        size_t safe_cap = dst_size < sizeof(tmp) ? dst_size : sizeof(tmp);
        memcpy(tmp, dst, out);
        return vdj_utf8_copy(dst, safe_cap, tmp, out);
    }
    return out;
}

bool vdj_parse_form_field(const char *body, const char *key, char *out, size_t out_size)
{
    if (!body || !key || !out || out_size == 0) return false;
    size_t klen = strlen(key);
    const char *p = body;
    while (*p) {
        const char *amp = strchr(p, '&');
        size_t pair_len = amp ? (size_t)(amp - p) : strlen(p);
        const char *eq = memchr(p, '=', pair_len);
        if (eq && (size_t)(eq - p) == klen && memcmp(p, key, klen) == 0) {
            const char *val = eq + 1;
            size_t vlen = pair_len - klen - 1;
            vdj_url_decode(val, vlen, out, out_size);
            return true;
        }
        if (!amp) break;
        p = amp + 1;
    }
    return false;
}

bool vdj_validate_host(const char *host)
{
    if (!host || host[0] == '\0') return false;
    size_t len = strlen(host);
    if (len > 63) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)host[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '.' || c == '-';
        if (!ok) return false;
    }
    if (host[0] == '-' || host[len - 1] == '-' || host[0] == '.') return false;
    return true;
}

bool vdj_parse_u16_port(const char *text, uint16_t *out_port, bool allow_zero)
{
    if (!text || !out_port || text[0] == '\0') return false;
    unsigned long val = 0;
    for (const char *p = text; *p; p++) {
        if (!isdigit((unsigned char)*p)) return false;
        val = val * 10u + (unsigned long)(*p - '0');
        if (val > 65535u) return false;
    }
    if (val == 0 && !allow_zero) return false;
    *out_port = (uint16_t)val;
    return true;
}
