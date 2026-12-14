// tests/test_vdj_protocol.c — Host tests for VirtualDJ Network protocol & form helpers.
#include "vdj_protocol.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_utf8_copy(void)
{
    // "中" = E4 B8 AD (3 bytes), "文" = E6 96 87 (3 bytes)
    const char *zh = "\xE4\xB8\xAD\xE6\x96\x87";
    char dst[6]; // max 5 bytes + NUL -> must keep only first 3-byte char, never split
    size_t n = vdj_utf8_copy(dst, sizeof(dst), zh, strlen(zh));
    assert(n == 3);
    assert(strcmp(dst, "\xE4\xB8\xAD") == 0);

    char dst_full[7];
    n = vdj_utf8_copy(dst_full, sizeof(dst_full), zh, strlen(zh));
    assert(n == 6);
    assert(strcmp(dst_full, zh) == 0);
}

static void test_query_builder_and_parser(void)
{
    char script[1024];
    size_t len = vdj_build_query_script(VDJ_DECK_MASTER, script, sizeof(script));
    assert(len > 100);
    assert(strstr(script, "deck master loaded ? deck master get_text") != NULL);
    assert(strstr(script, "%title|||%artist|||%album") != NULL);
    assert(strstr(script, "deck master get_filepath") != NULL);

    len = vdj_build_query_script(VDJ_DECK_2, script, sizeof(script));
    assert(len > 100);
    assert(strstr(script, "deck 2 get_bpm") != NULL);

    // Full 21-field response with CJK title/artist/album, <30s remain warning, Deck 2 audible
    const char *resp =
        "\xE5\xA4\x9C\xE6\x9B\xB2|||"
        "\xE5\x91\xA8\xE6\x9D\xB0\xE4\xBC\xA6|||"
        "\xE5\x8D\x81\xE4\xB8\x80\xE6\x9C\x88\xE7\x9A\x84\xE8\x90\xA7\xE9\x82\xA6|||"
        "8A|||128.4|||125.0|||+2.7%|||on|||true|||03:15|||-00:25|||0.885|||0.62|||on|||0.74|||"
        "false|||true|||false|||false|||Mandopop|||D:\\Music\\Nocturne.flac";

    vdj_track_state_t st;
    assert(vdj_parse_query_response(resp, &st));
    assert(st.has_track);
    assert(strcmp(st.title, "\xE5\xA4\x9C\xE6\x9B\xB2") == 0);
    assert(strcmp(st.artist, "\xE5\x91\xA8\xE6\x9D\xB0\xE4\xBC\xA6") == 0);
    assert(strcmp(st.key, "8A") == 0);
    assert(st.bpm_x10 == 1284);
    assert(st.abs_bpm_x10 == 1250);
    assert(st.pitch_x10 == 27);
    assert(st.playing);
    assert(st.audible);
    assert(strcmp(st.elapsed, "03:15") == 0);
    assert(strcmp(st.remain, "-00:25") == 0);
    assert(st.elapsed_sec == 195);
    assert(st.remain_sec == 25);
    assert(st.remain_warning);
    assert(st.song_pos_permille == 885);
    assert(st.beat_bar_idx == 2); // 0.62 * 4 = 2.48 -> idx 2 (3rd beat)
    assert(st.loop_active);
    assert(st.vu_percent == 74);
    assert(st.master_deck_num == 2);
    assert(strcmp(st.genre, "Mandopop") == 0);
    assert(strcmp(st.filepath, "D:\\Music\\Nocturne.flac") == 0);
    assert(st.track_hash != 0);

    // Real VirtualDJ response format: fractional seconds "2:46.3", "1:43.6", beat_num "2"
    const char *resp_real =
        "Mi Amor (Original Mix)|||7 SKIES, Sadie Rose Van, ARTBAT||||||07B|||126|||126|||0|||"
        "on|||on|||2:46.3|||1:43.6|||0.62|||2|||off|||0.11|||on|||off|||1|||0||||||"
        "F:\\Music\\Mi Amor.mp3";
    vdj_track_state_t st_real;
    assert(vdj_parse_query_response(resp_real, &st_real));
    assert(st_real.has_track);
    assert(strcmp(st_real.elapsed, "02:46") == 0);
    assert(strcmp(st_real.remain, "-01:43") == 0);
    assert(st_real.beat_bar_idx == 1); // 1-based beat_num 2 -> 0-based index 1
    assert(st_real.master_deck_num == 1);
    assert(st_real.vu_percent == 11);

    // Fallback progress calculation from elapsed/remain when songpos is blank
    const char *resp_fallback =
        "Track A|||Artist B|||Album C|||5A|||120.0|||120.0||||||1|||1|||01:00|||03:00||||||0.0|||0|||50|||0|||0|||0|||0|||House|||";
    vdj_track_state_t st2;
    assert(vdj_parse_query_response(resp_fallback, &st2));
    assert(st2.song_pos_permille == 250);
    assert(strcmp(st2.remain, "-03:00") == 0);
    assert(!st2.remain_warning);
    assert(st2.vu_percent == 50);
    assert(st2.track_hash != 0);
    assert(st2.track_hash != st.track_hash);

    // Empty / unloaded deck
    const char *resp_empty = "||||||||||||||||||||||||||||||||||||||||||||||||||||||||||||";
    vdj_track_state_t st3;
    assert(vdj_parse_query_response(resp_empty, &st3));
    assert(!st3.has_track);
    assert(st3.track_hash == 0);

    // Malformed reply rejected
    assert(!vdj_parse_query_response("not a vdj response", &st3));
}

static void test_execute_builder(void)
{
    char cmd[64];
    assert(vdj_build_execute_script(VDJ_DECK_MASTER, VDJ_CMD_PLAY_PAUSE, cmd, sizeof(cmd)) > 0);
    assert(strcmp(cmd, "deck master play_pause") == 0);

    assert(vdj_build_execute_script(VDJ_DECK_1, VDJ_CMD_LOOP_4, cmd, sizeof(cmd)) > 0);
    assert(strcmp(cmd, "deck 1 loop 4") == 0);

    assert(vdj_build_execute_script(VDJ_DECK_2, VDJ_CMD_BEATJUMP_BACK, cmd, sizeof(cmd)) > 0);
    assert(strcmp(cmd, "deck 2 beatjump -4") == 0);
}

static void test_form_and_validation(void)
{
    const char *body = "ssid=DJ+Booth%202.4G&pass=sec%26ret%3D1&host=192.168.1.42&port=8080&cport=8081&token=abc%20123";
    char val[64];
    assert(vdj_parse_form_field(body, "ssid", val, sizeof(val)));
    assert(strcmp(val, "DJ Booth 2.4G") == 0);
    assert(vdj_parse_form_field(body, "pass", val, sizeof(val)));
    assert(strcmp(val, "sec&ret=1") == 0);
    assert(vdj_parse_form_field(body, "host", val, sizeof(val)));
    assert(vdj_validate_host(val));
    assert(!vdj_parse_form_field(body, "missing", val, sizeof(val)));

    assert(vdj_validate_host("dj-pc.local"));
    assert(!vdj_validate_host("192.168.1.1/evil"));
    assert(!vdj_validate_host("192.168.1.1\r\nX-Inject: 1"));
    assert(!vdj_validate_host(""));

    uint16_t p = 0;
    assert(vdj_parse_u16_port("80", &p, false) && p == 80);
    assert(!vdj_parse_u16_port("0", &p, false));
    assert(vdj_parse_u16_port("0", &p, true) && p == 0);
    assert(!vdj_parse_u16_port("65536", &p, true));
    assert(!vdj_parse_u16_port("80a", &p, true));
}

int main(void)
{
    test_utf8_copy();
    test_query_builder_and_parser();
    test_execute_builder();
    test_form_and_validation();
    printf("vdj_protocol tests: PASS\n");
    return 0;
}
