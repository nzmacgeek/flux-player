/* Host tests of the playlist and skins (no flux-os needed): run by test.sh. */
#include "../src/playlist.h"
#include "../src/skin.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(x)                                                  \
    do {                                                          \
        if (!(x)) {                                               \
            printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); \
            failures++;                                           \
        }                                                         \
    } while (0)

static void test_playlist(void)
{
    struct playlist p = { 0 };
    CHECK(playlist_is_sound("a.MP3") && playlist_is_sound("b.flac") && playlist_is_sound("c.Ogg"));
    CHECK(!playlist_is_sound(".mp3") && !playlist_is_sound("a.txt") && playlist_is_list("x.M3U8"));
    CHECK(!playlist_step(&p, true, false));
    for (int i = 0; i < 10; i++) {
        char path[32];
        snprintf(path, sizeof(path), "/home/ada/Music/%d.mp3", i);
        CHECK(playlist_add(&p, path, NULL, 0));
    }
    CHECK(strcmp(p.item[3].title, "3.mp3") == 0);
    CHECK(!playlist_step(&p, false, false) && p.current == 0);
    CHECK(playlist_step(&p, true, true) && p.current == 1);
    p.repeat = REPEAT_ONE;
    CHECK(playlist_step(&p, true, true) && p.current == 1);
    CHECK(playlist_step(&p, true, false) && p.current == 2);
    p.repeat = REPEAT_ALL;
    CHECK(playlist_step(&p, false, false) && playlist_step(&p, false, false) && playlist_step(&p, false, false));
    CHECK(p.current == 9);
    p.repeat = REPEAT_OFF;
    CHECK(!playlist_step(&p, true, true) && p.current == 9);

    /* Shuffle plays every track once, from the current one; backwards retraces it. */
    p.current = 4;
    playlist_set_shuffle(&p, true);
    bool seen[10] = { false };
    size_t went[10];
    seen[4] = true;
    went[0] = 4;
    for (int i = 1; i < 10; i++) {
        CHECK(playlist_step(&p, true, true));
        CHECK(!seen[p.current]);
        seen[p.current] = true;
        went[i] = p.current;
    }
    CHECK(!playlist_step(&p, true, true));
    CHECK(playlist_step(&p, false, false) && p.current == went[8]);
    p.repeat = REPEAT_ALL;
    CHECK(playlist_step(&p, true, true));
    const size_t last = p.current;
    CHECK(playlist_step(&p, true, true) && p.current != last);
    playlist_set_shuffle(&p, false);

    p.current = 2;
    CHECK(playlist_move(&p, 2, -1) == 1 && p.current == 1 && strcmp(p.item[1].title, "2.mp3") == 0);
    CHECK(playlist_move(&p, 0, -1) == 0 && playlist_move(&p, 9, 1) == 9);
    playlist_remove(&p, 0);
    CHECK(p.count == 9 && p.current == 0);
    p.current = 8;
    playlist_remove(&p, 8);
    CHECK(p.current == 7);
    playlist_clear(&p);
    CHECK(p.count == 0);

    static const char m3u[] = "\xef\xbb\xbf#EXTM3U\r\n#EXTINF:83,Flux - Tone\r\nsub/a.mp3\r\n\n"
                              "# a comment\n/volumes/cd/b.ogg\nnotes.txt\n#EXTINF:-1,No length\nc.wav";
    CHECK(playlist_read_m3u(&p, m3u, sizeof(m3u) - 1, "/home/ada") == 3);
    CHECK(strcmp(p.item[0].path, "/home/ada/sub/a.mp3") == 0 && p.item[0].seconds == 83);
    CHECK(strcmp(p.item[0].title, "Flux - Tone") == 0);
    CHECK(strcmp(p.item[1].path, "/volumes/cd/b.ogg") == 0 && strcmp(p.item[1].title, "b.ogg") == 0);
    CHECK(p.item[2].seconds == 0 && strcmp(p.item[2].title, "No length") == 0);
    char out[512];
    const size_t n = playlist_write_m3u(&p, "/home/ada", out, sizeof(out));
    CHECK(n == strlen(out) && strstr(out, "#EXTINF:83,Flux - Tone\nsub/a.mp3\n") != NULL);
    CHECK(strstr(out, "\n/volumes/cd/b.ogg\n") != NULL);
    char small[20];
    CHECK(playlist_write_m3u(&p, "/home/ada", small, sizeof(small)) == n && strlen(small) < sizeof(small));
    struct playlist again = { 0 };
    CHECK(playlist_read_m3u(&again, out, n, "/home/ada") == 3);
    CHECK(strcmp(again.item[0].path, p.item[0].path) == 0);
    playlist_clear(&again);
    playlist_clear(&p);

    for (int i = 0; i < PLAYLIST_MAX; i++) {
        CHECK(playlist_add(&p, "/a.mp3", NULL, 0));
    }
    CHECK(!playlist_add(&p, "/a.mp3", NULL, 0));
    playlist_clear(&p);
}

static void test_skin(void)
{
    struct skin s;
    unsigned line = 9;
    for (size_t i = 0; i < skin_builtin_count; i++) {
        CHECK(skin_parse(skin_builtin[i], strlen(skin_builtin[i]), &s, &line));
        for (int c = 0; c < SKIN_COLOURS; c++) {
            CHECK(s.set[c]);
        }
    }
    static const char partial[] = "# mine\r\n name = Mine \r\n text = #A0b1C2\r\n display=none\r\n";
    CHECK(skin_parse(partial, sizeof(partial) - 1, &s, &line));
    CHECK(strcmp(s.name, "Mine") == 0 && s.display == SKIN_NONE && s.set[SKIN_TEXT] && !s.set[SKIN_SURFACE]);
    CHECK((s.colour[SKIN_TEXT] & 0xffffffu) == 11579842u && s.colour[SKIN_TEXT] >> 24 == 255u);
    CHECK(!skin_parse("name = x\ntext = red\n", 20, &s, &line) && line == 2);
    CHECK(!skin_parse("name = x\nshape = round\n", 23, &s, &line) && line == 2);
    CHECK(!skin_parse("display = bars\n", 15, &s, &line) && line == 0);
    CHECK(!skin_parse("nonsense\n", 9, &s, &line) && line == 1);
    CHECK(!skin_parse("", 0, &s, &line));
}

int main(void)
{
    test_playlist();
    test_skin();
    if (failures != 0) {
        printf("player_test: %d check(s) failed\n", failures);
        return 1;
    }
    printf("player_test: all checks passed\n");
    return 0;
}
