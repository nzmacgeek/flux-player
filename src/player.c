/*
 * Music Player (flux-os #447, #564): playlists, seeking, a graphic equalizer and skins. The sound is
 * engine.c's (libaudio decodes, /svc/audio plays: the `audio` grant), the list playlist.c's and the colours
 * skin.c's. It sees the signed-in person's home and drives (the `home` and `volumes` grants) and keeps its
 * settings in /data. Closing the window while music is playing or paused leaves it in the tray.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <flux/fx.h>
#include <flux/object.h>

#include "Tray.fi.h"
#include "Window.fi.h"
#include "about_window.h"
#include "app.h"
#include "engine.h"
#include "filedialog_window.h"
#include "playlist.h"
#include "skin.h"
#include "theme.h"
#include "ui_open.h"
#include "version_flag.h"

#define SETTINGS "/data/settings"
#define LAST     "/data/last.m3u"
#define SKIN     "/data/skin"
#define BANDS    16
#define M3U_MAX  (512u * 1024u)

#define WIDTH          600
#define HEIGHT         560
#define COMPACT_HEIGHT 196

enum {
    ID_PREVIOUS = 1, ID_PLAY, ID_STOP, ID_NEXT, ID_SHUFFLE, ID_REPEAT, ID_EQUALIZER, ID_COMPACT, ID_SKIN,
    ID_LOAD_SKIN, ID_ADD, ID_ADD_FOLDER, ID_REMOVE, ID_UP, ID_DOWN, ID_OPEN_LIST, ID_SAVE_LIST, ID_EQ_ON,
    ID_PRESET, ID_FLAT, ID_STATUS
};

/* Which file dialog is open. */
enum asking { ASK_NOTHING, ASK_FILES, ASK_FOLDER, ASK_OPEN_LIST, ASK_SAVE_LIST, ASK_SKIN };

static struct ui_app app;
static struct ui_view ui;
static struct ui_layout *display_node, *seek_node, *volume_node, *content_node;
static struct ui_widget *play_button, *stop_button, *previous_button, *next_button, *shuffle_button,
    *repeat_button, *skin_button, *remove_button, *up_button, *down_button, *save_button, *eq_button,
    *preset_button, *status_label;

static struct playlist list;
static bool list_changed; /* by the user: only then is it written back */
static size_t selected, top;
static int loaded = -1;   /* the entry the engine holds, -1 for none */
static char status[UI_WIDGET_TEXT_MAX];
static char home[PLAYLIST_PATH_MAX];
static bool have_output;

/* settings */
static unsigned volume = 100;
static bool eq_on, compact, show_eq;
static int8_t eq_gain[EQ_BANDS];
static int eq_preamp, eq_preset_at, eq_column;
static int skin_at; /* 0: the system theme, 1..: built in, then the user's own */

static struct skin skin, own_skin;
static bool have_own_skin;
static struct ui_theme system_theme;

static struct ui_file_dialog_window dialog;
static struct ui_file_result picked;
static enum asking asking = ASK_NOTHING;

static bool hide;
static bool rearrange; /* the window's contents, and maybe its size, are to be made again */
static double drag_to = -1; /* seconds, while the position bar is held */
static uint8_t levels[BANDS], peaks[BANDS];
static unsigned shown_second;
static uint64_t click_at;
static size_t click_row;

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void say(const char *text)
{
    snprintf(status, sizeof(status), "%s", text);
}

static void logged(const char *what, const char *detail)
{
    printf("player: %s %s\n", what, detail); /* the system log */
    fflush(stdout);
}

static const char *file_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

static void duration(double seconds, char *out, size_t cap)
{
    const unsigned s = seconds > 0 ? (unsigned)seconds : 0;
    if (s >= 3600) {
        snprintf(out, cap, "%u:%02u:%02u", s / 3600, s / 60 % 60, s % 60);
    } else {
        snprintf(out, cap, "%u:%02u", s / 60, s % 60);
    }
}

/* ------------------------------------------------------------------ files */

static bool write_file(const char *path, const char *text, size_t n)
{
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        return false;
    }
    while (n > 0) {
        const ssize_t w = write(fd, text, n);
        if (w <= 0) {
            break;
        }
        text += w;
        n -= (size_t)w;
    }
    return close(fd) == 0 && n == 0;
}

/* The whole file, up to cap - 1 bytes, NUL terminated: its length, or -1. */
static long read_file(const char *path, char *out, size_t cap)
{
    const int fd = open(path, O_RDONLY);
    if (fd < 0) {
        return -1;
    }
    size_t n = 0;
    while (n + 1 < cap) {
        const ssize_t r = read(fd, out + n, cap - 1 - n);
        if (r < 0) {
            close(fd);
            return -1;
        }
        if (r == 0) {
            break;
        }
        n += (size_t)r;
    }
    close(fd);
    out[n] = '\0';
    return (long)n;
}

static void find_home(void)
{
    DIR *d = opendir("/home");
    if (d == NULL) {
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] != '.') {
            snprintf(home, sizeof(home), "/home/%s", e->d_name);
            break;
        }
    }
    closedir(d);
}

static int by_name(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/* Every sound file under `folder`, in name order, four folders deep. */
static size_t add_folder(const char *folder, int depth)
{
    DIR *d = opendir(folder);
    if (d == NULL) {
        return 0;
    }
    char **names = NULL;
    size_t n = 0, cap = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && n < PLAYLIST_MAX) {
        if (e->d_name[0] == '.') {
            continue;
        }
        if (n == cap) {
            cap = cap == 0 ? 64 : cap * 2;
            char **grown = realloc(names, cap * sizeof(*names));
            if (grown == NULL) {
                break;
            }
            names = grown;
        }
        names[n] = strdup(e->d_name);
        if (names[n] != NULL) {
            n++;
        }
    }
    closedir(d);
    if (n > 1) {
        qsort(names, n, sizeof(*names), by_name);
    }
    size_t added = 0;
    for (size_t i = 0; i < n; i++) {
        char path[PLAYLIST_PATH_MAX];
        struct stat st;
        if ((size_t)snprintf(path, sizeof(path), "%s/%s", folder, names[i]) < sizeof(path) && stat(path, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                added += depth < 4 ? add_folder(path, depth + 1) : 0;
            } else if (playlist_is_sound(path) && playlist_add(&list, path, NULL, 0)) {
                added++;
            }
        }
        free(names[i]);
    }
    free(names);
    return added;
}

static size_t read_list(const char *path)
{
    char *text = malloc(M3U_MAX);
    if (text == NULL) {
        return 0;
    }
    const long n = read_file(path, text, M3U_MAX);
    size_t added = 0;
    if (n > 0) {
        char folder[PLAYLIST_PATH_MAX];
        snprintf(folder, sizeof(folder), "%s", path);
        char *slash = strrchr(folder, '/');
        if (slash != NULL) {
            *slash = '\0';
        }
        added = playlist_read_m3u(&list, text, (size_t)n, folder);
    }
    free(text);
    return added;
}

static bool write_list(const struct playlist *p, const char *path)
{
    char folder[PLAYLIST_PATH_MAX];
    snprintf(folder, sizeof(folder), "%s", path);
    char *slash = strrchr(folder, '/');
    if (slash != NULL) {
        *slash = '\0';
    }
    const size_t n = playlist_write_m3u(p, folder, NULL, 0);
    char *text = malloc(n + 1);
    if (text == NULL) {
        return false;
    }
    (void)playlist_write_m3u(p, folder, text, n + 1);
    const bool ok = write_file(path, text, n);
    free(text);
    return ok;
}

/* --------------------------------------------------------------- settings */

static void choose_skin(int at)
{
    const int count = 1 + (int)skin_builtin_count + (have_own_skin ? 1 : 0);
    skin_at = ((at % count) + count) % count;
    unsigned line;
    memset(&skin, 0, sizeof(skin));
    if (skin_at == 0) {
        snprintf(skin.name, sizeof(skin.name), "System");
    } else if (skin_at <= (int)skin_builtin_count) {
        const char *text = skin_builtin[skin_at - 1];
        (void)skin_parse(text, strlen(text), &skin, &line);
    } else {
        skin = own_skin;
    }
}

static void apply_skin(void)
{
    struct ui_theme t = system_theme;
    uint32_t *const roles[] = { &t.background, &t.surface, &t.border, &t.focus, &t.text,
                                &t.secondary,  &t.accent,  &t.disabled, &t.selection };
    for (int i = 0; i <= SKIN_SELECTION; i++) {
        if (skin.set[i]) {
            *roles[i] = skin.colour[i];
        }
    }
    (void)ui_theme_set(&t);
}

static void save_settings(void)
{
    char text[512];
    int n = snprintf(text, sizeof(text), "volume=%u\nshuffle=%d\nrepeat=%d\neq=%d\ncompact=%d\nskin=%d\npreamp=%d\nbands=",
                     volume, list.shuffle ? 1 : 0, (int)list.repeat, eq_on ? 1 : 0, compact ? 1 : 0, skin_at, eq_preamp);
    for (int i = 0; i < EQ_BANDS && n > 0 && (size_t)n < sizeof(text); i++) {
        n += snprintf(text + n, sizeof(text) - (size_t)n, "%d ", eq_gain[i]);
    }
    if (n > 0 && (size_t)n < sizeof(text)) {
        (void)write_file(SETTINGS, text, (size_t)n);
    }
}

static int number_after(const char *text, const char *key, int otherwise)
{
    const char *at = strstr(text, key);
    return at != NULL ? (int)strtol(at + strlen(key), NULL, 10) : otherwise;
}

static void load_settings(void)
{
    char text[512];
    static char skin_text[SKIN_TEXT_MAX];
    const long n = read_file(SKIN, skin_text, sizeof(skin_text));
    unsigned line;
    have_own_skin = n > 0 && skin_parse(skin_text, (size_t)n, &own_skin, &line);
    if (read_file(SETTINGS, text, sizeof(text)) <= 0) {
        choose_skin(0);
        return;
    }
    const int v = number_after(text, "volume=", 100);
    volume = v < 0 ? 0 : v > 100 ? 100 : (unsigned)v;
    list.shuffle = number_after(text, "shuffle=", 0) != 0;
    const int r = number_after(text, "repeat=", 0);
    list.repeat = r == REPEAT_ALL || r == REPEAT_ONE ? (enum repeat)r : REPEAT_OFF;
    eq_on = number_after(text, "eq=", 0) != 0;
    compact = number_after(text, "compact=", 0) != 0;
    eq_preamp = number_after(text, "preamp=", 0);
    const char *at = strstr(text, "bands=");
    if (at != NULL) {
        at += 6;
        for (int i = 0; i < EQ_BANDS; i++) {
            char *end;
            const long g = strtol(at, &end, 10);
            eq_gain[i] = (int8_t)(g < -EQ_MAX_DB ? -EQ_MAX_DB : g > EQ_MAX_DB ? EQ_MAX_DB : g);
            at = end;
        }
    }
    choose_skin(number_after(text, "skin=", 0));
}

static void save_list(void)
{
    if (!list_changed) {
        return;
    }
    /* A file handed over by "Open with" (/open) is not there next time. */
    struct playlist keep = { 0 };
    for (size_t i = 0; i < list.count; i++) {
        if (strncmp(list.item[i].path, "/open/", 6) != 0) {
            (void)playlist_add(&keep, list.item[i].path, list.item[i].title, list.item[i].seconds);
        }
    }
    (void)write_list(&keep, LAST);
    playlist_free(&keep);
}

/* ---------------------------------------------------------------- playing */

static void update(void);

static const char *trouble(enum engine_result r)
{
    switch (r) {
    case ENGINE_NO_OUTPUT: return "This computer has no sound output, so nothing can be played.";
    case ENGINE_BUSY: return "Sound is busy. Close another program that is playing, then press Play.";
    case ENGINE_UNREADABLE: return "That file cannot be opened. It may have been moved: add it again.";
    case ENGINE_UNPLAYABLE: return "That file is not sound this player can play. Try mp3, WAV, FLAC or Ogg.";
    case ENGINE_BROKEN: return "Sound stopped working. Press Play to try again.";
    case ENGINE_OK:
    case ENGINE_FINISHED: break;
    }
    return "";
}

static bool load_current(void)
{
    if (list.count == 0) {
        engine_unload();
        loaded = -1;
        return false;
    }
    struct entry *e = &list.item[list.current];
    const enum engine_result r = engine_load(e->path);
    selected = list.current;
    if (r != ENGINE_OK) {
        loaded = -1;
        say(trouble(r));
        logged("cannot play", file_name(e->path));
        return false;
    }
    loaded = (int)list.current;
    const struct audio_tags *tags = engine_tags();
    if (tags->title[0] != '\0') {
        snprintf(e->title, sizeof(e->title), "%s%s%s", tags->artist, tags->artist[0] != '\0' ? " - " : "", tags->title);
    }
    e->seconds = (unsigned)engine_length();
    say("");
    return true;
}

static void result(enum engine_result r);

static void play(void)
{
    if (list.count == 0) {
        say("Nothing to play yet. Choose Add files or Add folder.");
        return;
    }
    if (loaded != (int)list.current && !load_current()) {
        return;
    }
    const enum engine_result r = engine_play();
    if (r == ENGINE_OK) {
        logged("playing", file_name(list.item[list.current].path));
        say("");
    }
    result(r);
}

static void play_entry(size_t at)
{
    if (at >= list.count) {
        return;
    }
    list.current = at;
    loaded = -1;
    play();
}

/* The next or previous track. It plays if the one before was playing. */
static void skip(bool forward, bool ended)
{
    const bool playing = ended || engine_state() == ENGINE_PLAYING;
    /* Back first goes to the start of a track that is under way. */
    if (!forward && engine_position() > 3.0) {
        (void)engine_seek(0);
        return;
    }
    for (size_t tries = 0; tries < list.count; tries++) {
        if (!playlist_step(&list, forward, ended && tries == 0)) {
            if (ended) {
                engine_stop();
                say("The playlist has finished. Press Play to hear the last song again.");
            }
            return;
        }
        if (load_current()) {
            if (playing) {
                play();
            }
            return;
        }
    }
}

static void result(enum engine_result r)
{
    if (r == ENGINE_FINISHED) {
        logged("finished", loaded >= 0 ? file_name(list.item[loaded].path) : "");
        skip(true, true);
    } else if (r != ENGINE_OK) {
        engine_stop();
        say(trouble(r));
        logged("cannot play", loaded >= 0 ? file_name(list.item[loaded].path) : "");
    }
}

static void play_pause(void)
{
    if (engine_state() == ENGINE_PLAYING) {
        engine_pause();
        logged("paused", loaded >= 0 ? file_name(list.item[loaded].path) : "");
    } else {
        play();
    }
}

static void stop(void)
{
    if (engine_state() == ENGINE_PLAYING || engine_state() == ENGINE_PAUSED) {
        engine_stop();
        logged("stopped", loaded >= 0 ? file_name(list.item[loaded].path) : "");
    }
}

static void seek_to(double seconds)
{
    if (loaded >= 0 && engine_length() > 0) {
        result(engine_seek(seconds));
        char at[16];
        duration(seconds < 0 ? 0 : seconds, at, sizeof(at));
        logged("moved to", at);
    }
}

static void set_volume(int percent)
{
    volume = percent < 0 ? 0 : percent > 100 ? 100 : (unsigned)percent;
    engine_set_volume(volume);
}

/* ----------------------------------------------------------- the list */

static void remove_selected(void)
{
    if (selected >= list.count) {
        return;
    }
    if (loaded == (int)selected) {
        engine_unload();
        loaded = -1;
    }
    playlist_remove(&list, selected);
    if (loaded > (int)selected) {
        loaded--;
    }
    if (selected >= list.count && selected > 0) {
        selected--;
    }
    list_changed = true;
}

static void move_selected(int direction)
{
    if (selected >= list.count) {
        return;
    }
    const size_t from = selected;
    selected = playlist_move(&list, from, direction);
    if (selected != from) {
        if (loaded == (int)from) {
            loaded = (int)selected;
        } else if (loaded == (int)selected) {
            loaded = (int)from;
        }
        list_changed = true;
    }
}

/* ------------------------------------------------------------ the dialogs */

static void ask(enum asking what)
{
    if (asking != ASK_NOTHING) {
        return;
    }
    static const struct ui_file_filter sounds[] = { { "Sound files", "audio" }, { "All files", NULL } };
    struct ui_file_request r = what == ASK_FOLDER ? ui_file_request_folder("Add a folder of music")
                               : what == ASK_SAVE_LIST ? ui_file_request_save("Save the playlist", "Playlist.m3u")
                               : ui_file_request_open(what == ASK_FILES ? "Add sound files"
                                                      : what == ASK_SKIN ? "Choose a skin file" : "Open a playlist");
    if (what == ASK_FILES) {
        r.mode = UI_FILE_OPEN_MULTIPLE;
        r.filters = sounds;
        r.nfilters = 2;
        r.accept = "&Add";
    } else if (what == ASK_FOLDER) {
        r.accept = "&Add folder";
    }
    r.start = home[0] != '\0' ? home : NULL;
    if (ui_file_dialog_open(&dialog, &app.window, &app.font, &r) == 0) {
        asking = what;
    } else {
        say("The file window could not be opened.");
    }
}

static void chosen(const char *path)
{
    static char text[SKIN_TEXT_MAX];
    if (asking == ASK_FILES) {
        if (playlist_add(&list, path, NULL, 0)) {
            list_changed = true;
        }
    } else if (asking == ASK_FOLDER) {
        const size_t added = add_folder(path, 1);
        list_changed |= added > 0;
        if (added == 0) {
            say("That folder has no mp3, WAV, FLAC or Ogg files in it.");
        } else {
            snprintf(status, sizeof(status), "Added %zu file%s.", added, added == 1 ? "" : "s");
        }
    } else if (asking == ASK_OPEN_LIST) {
        engine_unload();
        loaded = -1;
        playlist_clear(&list);
        selected = top = 0;
        const size_t added = read_list(path);
        list_changed = true;
        if (added == 0) {
            say("That playlist has no files this player can play.");
        } else {
            snprintf(status, sizeof(status), "Opened %s: %zu file%s.", file_name(path), added, added == 1 ? "" : "s");
        }
    } else if (asking == ASK_SAVE_LIST) {
        if (write_list(&list, path)) {
            snprintf(status, sizeof(status), "Saved the playlist as %s.", file_name(path));
            logged("saved", file_name(path));
        } else {
            say("The playlist was not saved. Choose a folder of your own and try again.");
        }
    } else if (asking == ASK_SKIN) {
        const long n = read_file(path, text, sizeof(text));
        struct skin s;
        unsigned line = 0;
        if (n <= 0 || !skin_parse(text, (size_t)n, &s, &line)) {
            if (line > 0) {
                snprintf(status, sizeof(status), "That is not a skin: line %u is not understood. Nothing changed.", line);
            } else {
                say("That is not a skin: it needs a line saying name = ... Nothing changed.");
            }
            return;
        }
        own_skin = s;
        have_own_skin = true;
        (void)write_file(SKIN, text, (size_t)n);
        choose_skin(1 + (int)skin_builtin_count);
        snprintf(status, sizeof(status), "Using the skin %s.", skin.name);
        logged("skin", skin.name);
        save_settings();
    }
}

static void pump_dialog(void)
{
    int code = 0;
    if (asking == ASK_NOTHING || !ui_file_dialog_pump(&dialog, &code, &picked)) {
        return;
    }
    if (code == 0) {
        for (size_t i = 0; i < picked.count; i++) {
            chosen(picked.path[i]);
        }
        if (asking == ASK_FILES && picked.count > 0) {
            snprintf(status, sizeof(status), "Added %zu file%s.", picked.count, picked.count == 1 ? "" : "s");
        }
        ui_file_result_close(&picked);
    }
    asking = ASK_NOTHING;
    update();
}

/* ---------------------------------------------------------------- drawing */

static void text_at(struct gfx_surface *s, const struct gfx_rect *clip, const struct gfx_font *f, int32_t x,
                    int32_t y, int32_t width, const char *text, uint32_t colour, uint32_t flags)
{
    char cut[PLAYLIST_NAME_MAX + 8];
    const size_t n = gfx_text_ellipsise(f, text, strlen(text), width, cut, sizeof(cut));
    gfx_text(s, clip, f, x, y, cut, n, colour, 0, flags);
}

static uint32_t skin_or(enum skin_colour c, uint32_t otherwise)
{
    return skin.set[c] ? skin.colour[c] : otherwise;
}

static void draw_levels(struct gfx_surface *s, const struct gfx_rect *clip, struct gfx_rect r,
                        const struct ui_theme *t)
{
    const uint32_t bar = skin_or(SKIN_BARS_COLOUR, t->accent), peak = skin_or(SKIN_PEAK, t->warning);
    const int32_t w = r.w / BANDS;
    int32_t before = 0;
    for (int i = 0; i < BANDS; i++) {
        const int32_t x = r.x + i * w, h = levels[i] * r.h / 100, p = peaks[i] * r.h / 100;
        if (skin.display == SKIN_BARS) {
            gfx_fill(s, clip, (struct gfx_rect){ x, r.y + r.h - h, w - 2, h }, bar);
            gfx_fill(s, clip, (struct gfx_rect){ x, r.y + r.h - p - 2, w - 2, 2 }, peak);
        } else if (skin.display == SKIN_BLOCKS) {
            for (int32_t y = 4; y <= h; y += 4) {
                gfx_fill(s, clip, (struct gfx_rect){ x, r.y + r.h - y, w - 2, 3 }, y * 4 > r.h * 3 ? peak : bar);
            }
        } else if (skin.display == SKIN_LINE) {
            const int32_t y = r.y + r.h - 1 - h * (r.h - 1) / r.h;
            if (i > 0) {
                gfx_line(s, clip, x - w / 2, before, x + w / 2, y, bar);
                gfx_line(s, clip, x - w / 2, before + 1, x + w / 2, y + 1, bar);
            }
            before = y;
        }
    }
}

static const char *state_words(void)
{
    if (list.count == 0) {
        return "Choose Add files or Add folder, or double-click a sound file in Files.";
    }
    switch (engine_state()) {
    case ENGINE_PLAYING: return "Playing";
    case ENGINE_PAUSED: return "Paused. Press Play to go on.";
    case ENGINE_EMPTY:
    case ENGINE_STOPPED: break;
    }
    return "Stopped. Press Play to start.";
}

static void draw_display(void *context, struct gfx_surface *s, const struct gfx_font *f, const struct ui_theme *t,
                         struct gfx_rect r, struct gfx_rect clip)
{
    (void)context;
    const uint32_t bg = skin_or(SKIN_DISPLAY_BACKGROUND, t->surface), fg = skin_or(SKIN_DISPLAY_TEXT, t->text);
    gfx_fill(s, &clip, r, bg);
    gfx_rect_outline(s, &clip, r, t->border);
    const int32_t line = (int32_t)f->height + 4, x = r.x + 10;
    const bool with_levels = skin.display != SKIN_NONE && r.w > 360;
    const int32_t width = r.w - 20 - (with_levels ? 190 : 0);
    const struct audio_tags *tags = loaded >= 0 ? engine_tags() : NULL;
    const char *title = "Music Player";
    if (list.count > 0) {
        title = tags != NULL && tags->title[0] != '\0' ? tags->title : list.item[list.current].title;
    }
    text_at(s, &clip, f, x, r.y + 8, width, title, fg, GFX_BOLD);
    text_at(s, &clip, f, x, r.y + 8 + line, width,
            tags == NULL ? "" : tags->artist[0] != '\0' ? tags->artist : "Unknown artist", fg, 0);
    if (loaded >= 0) {
        char at[16], length[16], left[16], times[80];
        const double p = drag_to >= 0 ? drag_to : engine_position(), l = engine_length();
        duration(p, at, sizeof(at));
        duration(l, length, sizeof(length));
        duration(l - p, left, sizeof(left));
        if (l > 0) {
            snprintf(times, sizeof(times), "%s of %s, %s left", at, length, left);
        } else {
            snprintf(times, sizeof(times), "%s", at);
        }
        text_at(s, &clip, f, x, r.y + 8 + 2 * line, width, times, fg, 0);
    }
    text_at(s, &clip, f, x, r.y + r.h - line - 2, r.w - 20 - (with_levels && list.count > 0 ? 190 : 0),
            state_words(), fg, 0);
    if (with_levels && list.count > 0) {
        draw_levels(s, &clip, (struct gfx_rect){ r.x + r.w - 186, r.y + 8, 176, r.h - 16 }, t);
    }
}

static void draw_bar(struct gfx_surface *s, const struct gfx_rect *clip, struct gfx_rect r, int32_t part,
                     int32_t of, const struct ui_theme *t, bool usable)
{
    const struct gfx_rect track = { r.x, r.y + r.h / 2 - 3, r.w, 6 };
    gfx_fill(s, clip, track, t->surface);
    gfx_rect_outline(s, clip, track, t->border);
    if (usable && of > 0) {
        const int32_t w = (int32_t)((int64_t)(r.w - 8) * part / of);
        gfx_fill(s, clip, (struct gfx_rect){ r.x, track.y, w + 4, 6 }, t->accent);
        gfx_fill(s, clip, (struct gfx_rect){ r.x + w, r.y + 2, 8, r.h - 4 }, t->focus);
    }
}

static void draw_seek(void *context, struct gfx_surface *s, const struct gfx_font *f, const struct ui_theme *t,
                      struct gfx_rect r, struct gfx_rect clip)
{
    (void)context, (void)f;
    const double l = loaded >= 0 ? engine_length() : 0;
    const double p = drag_to >= 0 ? drag_to : loaded >= 0 ? engine_position() : 0;
    draw_bar(s, &clip, r, (int32_t)(p * 1000), (int32_t)(l * 1000), t, l > 0);
}

static void draw_volume(void *context, struct gfx_surface *s, const struct gfx_font *f, const struct ui_theme *t,
                        struct gfx_rect r, struct gfx_rect clip)
{
    (void)context;
    char words[24];
    snprintf(words, sizeof(words), "Volume %u%%", volume);
    const int32_t label = 100;
    text_at(s, &clip, f, r.x, r.y + (r.h - (int32_t)f->height) / 2, label, words, t->text, 0);
    draw_bar(s, &clip, (struct gfx_rect){ r.x + label, r.y + 4, r.w - label, r.h - 8 }, (int32_t)volume, 100, t, true);
}

static int32_t row_height(void)
{
    return (int32_t)app.font.height + 6;
}

static size_t rows_shown(struct gfx_rect r)
{
    const int32_t n = (r.h - 4) / row_height();
    return n > 0 ? (size_t)n : 1;
}

/* Keep the selected entry in sight. */
static void follow_selection(void)
{
    if (content_node == NULL) {
        return;
    }
    const size_t n = rows_shown(content_node->bounds);
    if (selected < top) {
        top = selected;
    } else if (selected >= top + n) {
        top = selected - n + 1;
    }
}

static void draw_list(struct gfx_surface *s, const struct gfx_font *f, const struct ui_theme *t, struct gfx_rect r,
                      struct gfx_rect clip)
{
    if (list.count == 0) {
        text_at(s, &clip, f, r.x + 12, r.y + 12, r.w - 24, "The playlist is empty.", t->text, GFX_BOLD);
        text_at(s, &clip, f, r.x + 12, r.y + 12 + row_height(), r.w - 24,
                "Choose Add files or Add folder below, or Open list to load a saved one.", t->secondary, 0);
        return;
    }
    const size_t n = rows_shown(r);
    if (top + n > list.count) {
        top = list.count > n ? list.count - n : 0;
    }
    for (size_t i = top; i < list.count && i < top + n; i++) {
        const struct entry *e = &list.item[i];
        const int32_t y = r.y + 2 + (int32_t)(i - top) * row_height();
        if (i == selected) {
            gfx_fill(s, &clip, (struct gfx_rect){ r.x + 1, y, r.w - 2, row_height() }, t->selection);
        }
        const uint32_t colour = i == list.current ? t->accent : t->text;
        const uint32_t flags = i == list.current ? GFX_BOLD : 0;
        char name[PLAYLIST_NAME_MAX + 8], length[16] = "";
        snprintf(name, sizeof(name), "%zu. %s", i + 1, e->title);
        if (e->seconds > 0) {
            duration(e->seconds, length, sizeof(length));
        }
        text_at(s, &clip, f, r.x + 8, y + 3, r.w - 90, name, colour, flags);
        const int32_t w = (int32_t)gfx_text_width(f, length, strlen(length));
        text_at(s, &clip, f, r.x + r.w - 10 - w, y + 3, w + 2, length, t->secondary, 0);
    }
}

static const char *const BAND_NAMES[EQ_BANDS + 1] = { "Level", "31", "62", "125", "250", "500",
                                                      "1k",    "2k", "4k", "8k",  "16k" };

static int column_value(int column)
{
    return column == 0 ? eq_preamp : eq_gain[column - 1];
}

static struct gfx_rect column_track(struct gfx_rect r, int column)
{
    const int32_t w = r.w / (EQ_BANDS + 1), line = (int32_t)app.font.height + 6;
    return (struct gfx_rect){ r.x + column * w, r.y + line, w, r.h - 2 * line };
}

static void draw_equalizer(struct gfx_surface *s, const struct gfx_font *f, const struct ui_theme *t,
                           struct gfx_rect r, struct gfx_rect clip)
{
    for (int c = 0; c <= EQ_BANDS; c++) {
        const struct gfx_rect track = column_track(r, c);
        const int32_t mid = track.x + track.w / 2;
        const int32_t y = track.y + (EQ_MAX_DB - column_value(c)) * (track.h - 8) / (2 * EQ_MAX_DB);
        if (c == eq_column) {
            gfx_fill(s, &clip, (struct gfx_rect){ track.x + 2, r.y + 2, track.w - 4, r.h - 4 }, t->selection);
        }
        gfx_fill(s, &clip, (struct gfx_rect){ mid - 2, track.y, 4, track.h }, t->border);
        gfx_fill(s, &clip, (struct gfx_rect){ mid - 10, track.y + track.h / 2, 20, 1 }, t->secondary);
        gfx_fill(s, &clip, (struct gfx_rect){ mid - 12, y, 24, 8 }, eq_on ? t->accent : t->disabled);
        char value[8];
        snprintf(value, sizeof(value), "%+d", column_value(c));
        const int32_t vw = (int32_t)gfx_text_width(f, value, strlen(value));
        const int32_t nw = (int32_t)gfx_text_width(f, BAND_NAMES[c], strlen(BAND_NAMES[c]));
        text_at(s, &clip, f, mid - vw / 2, r.y + 4, vw + 2, value, t->text, 0);
        text_at(s, &clip, f, mid - nw / 2, r.y + r.h - (int32_t)f->height - 2, nw + 2, BAND_NAMES[c], t->text, 0);
    }
}

static void draw_content(void *context, struct gfx_surface *s, const struct gfx_font *f, const struct ui_theme *t,
                         struct gfx_rect r, struct gfx_rect clip)
{
    (void)context;
    gfx_fill(s, &clip, r, t->surface);
    gfx_rect_outline(s, &clip, r, t->border);
    if (show_eq) {
        draw_equalizer(s, f, t, r, clip);
    } else {
        draw_list(s, f, t, r, clip);
    }
}

/* ------------------------------------------------------------- the window */

static void enable(struct ui_widget *w, bool on)
{
    if (w != NULL) {
        ui_widget_set_enabled(&ui.widgets, w, on);
    }
}

static void label(struct ui_widget *w, const char *text)
{
    if (w != NULL) {
        ui_widget_set_text(w, text);
    }
}

static void update(void)
{
    const enum engine_state st = engine_state();
    char text[UI_WIDGET_TEXT_MAX];
    if (st != ENGINE_PLAYING) {
        memset(levels, 0, sizeof(levels));
        memset(peaks, 0, sizeof(peaks));
    }
    label(play_button, st == ENGINE_PLAYING ? "Pause" : "Play");
    enable(play_button, list.count > 0 && have_output);
    enable(stop_button, st == ENGINE_PLAYING || st == ENGINE_PAUSED);
    enable(previous_button, list.count > 0);
    enable(next_button, list.count > 0);
    label(shuffle_button, list.shuffle ? "Shuffle: on" : "Shuffle: off");
    label(repeat_button, list.repeat == REPEAT_ALL ? "Repeat: all"
                         : list.repeat == REPEAT_ONE ? "Repeat: one" : "Repeat: off");
    snprintf(text, sizeof(text), "Skin: %s", skin.name);
    label(skin_button, text);
    enable(remove_button, list.count > 0);
    enable(up_button, selected > 0 && selected < list.count);
    enable(down_button, selected + 1 < list.count);
    enable(save_button, list.count > 0);
    label(eq_button, eq_on ? "Turn equalizer off" : "Turn equalizer on");
    snprintf(text, sizeof(text), "Preset: %s", eq_preset_at < 0 ? "your own" : eq_presets[eq_preset_at].name);
    label(preset_button, text);
    if (status_label != NULL) {
        const char *hint = show_eq ? (eq_on ? "Drag a slider, or use the arrow keys."
                                            : "The equalizer is off. Turn it on to hear your settings.")
                           : list.count > 0 ? "Enter plays the chosen song. Closing the window keeps music playing."
                                            : "";
        label(status_label, status[0] != '\0' ? status : hint);
    }
    /* woken twice a second even when still, to take a file opened meanwhile */
    app.tick_ms = asking != ASK_NOTHING || st == ENGINE_PLAYING ? 25 : 500;
    ui_view_redraw(&ui);
}

static void set_equalizer(void)
{
    engine_set_eq(eq_on, eq_gain, eq_preamp);
}

static void set_column(int column, int value)
{
    value = value > EQ_MAX_DB ? EQ_MAX_DB : value < -EQ_MAX_DB ? -EQ_MAX_DB : value;
    if (column == 0) {
        eq_preamp = value;
    } else {
        eq_gain[column - 1] = (int8_t)value;
    }
    eq_preset_at = -1;
    set_equalizer();
}

/* The view is made again once the event that asked has been dealt with (idle). */
static void show_equalizer(bool on)
{
    show_eq = on;
    compact = false;
    rearrange = true;
    logged("showing", on ? "the equalizer" : "the playlist");
}

static void show_compact(bool on)
{
    compact = on;
    rearrange = true;
    logged("showing", on ? "the compact view" : "the full view");
}

static void pressed(void *arg, const struct ui_notice *notice)
{
    (void)arg;
    say("");
    switch (notice->widget->id) {
    case ID_PREVIOUS: skip(false, false); break;
    case ID_PLAY: play_pause(); break;
    case ID_STOP: stop(); break;
    case ID_NEXT: skip(true, false); break;
    case ID_SHUFFLE: playlist_set_shuffle(&list, !list.shuffle); break;
    case ID_REPEAT: list.repeat = (enum repeat)((list.repeat + 1) % 3); break;
    case ID_EQUALIZER: show_equalizer(!show_eq); break;
    case ID_COMPACT: show_compact(!compact); break;
    case ID_SKIN:
        choose_skin(skin_at + 1);
        logged("skin", skin.name);
        break;
    case ID_LOAD_SKIN: ask(ASK_SKIN); break;
    case ID_ADD: ask(ASK_FILES); break;
    case ID_ADD_FOLDER: ask(ASK_FOLDER); break;
    case ID_REMOVE: remove_selected(); break;
    case ID_UP: move_selected(-1); break;
    case ID_DOWN: move_selected(1); break;
    case ID_OPEN_LIST: ask(ASK_OPEN_LIST); break;
    case ID_SAVE_LIST: ask(ASK_SAVE_LIST); break;
    case ID_EQ_ON:
        eq_on = !eq_on;
        set_equalizer();
        logged("equalizer", eq_on ? "on" : "off");
        break;
    case ID_PRESET: {
        eq_preset_at = (eq_preset_at + 1) % (int)eq_preset_count;
        const struct eq_preset *p = &eq_presets[eq_preset_at];
        memcpy(eq_gain, p->gain, sizeof(eq_gain));
        eq_preamp = p->preamp;
        eq_on = true;
        set_equalizer();
        logged("preset", p->name);
        break;
    }
    case ID_FLAT:
        memset(eq_gain, 0, sizeof(eq_gain));
        eq_preamp = 0;
        eq_preset_at = 0;
        set_equalizer();
        break;
    }
    save_settings();
    follow_selection();
    update();
}

static bool seek_input(void *arg, const struct ui_pointer *p)
{
    (void)arg;
    const double l = loaded >= 0 ? engine_length() : 0;
    if (l <= 0) {
        return false;
    }
    if (p->kind == UI_POINTER_WHEEL) {
        seek_to(engine_position() + (p->wheel > 0 ? 5 : -5));
    } else {
        double part = p->bounds.w > 8 ? (double)(p->x - p->bounds.x - 4) / (p->bounds.w - 8) : 0;
        part = part < 0 ? 0 : part > 1 ? 1 : part;
        drag_to = part * l;
        if (p->kind == UI_POINTER_UP) { /* the sound moves when the bar is let go */
            seek_to(drag_to);
            drag_to = -1;
            update();
        }
    }
    return true;
}

static bool volume_input(void *arg, const struct ui_pointer *p)
{
    (void)arg;
    if (p->kind == UI_POINTER_WHEEL) {
        set_volume((int)volume + (p->wheel > 0 ? 5 : -5));
    } else {
        const int32_t w = p->bounds.w - 100 - 8;
        set_volume(w > 0 ? (p->x - p->bounds.x - 100 - 4) * 100 / w : 0);
    }
    if (p->kind != UI_POINTER_MOVE) {
        save_settings();
    }
    return true;
}

static bool content_input(void *arg, const struct ui_pointer *p)
{
    (void)arg;
    const struct gfx_rect r = p->bounds;
    if (show_eq) {
        int column = (p->x - r.x) / (r.w / (EQ_BANDS + 1));
        column = column < 0 ? 0 : column > EQ_BANDS ? EQ_BANDS : column;
        if (p->kind == UI_POINTER_WHEEL) {
            eq_column = column;
            set_column(column, column_value(column) + (p->wheel > 0 ? 1 : -1));
        } else {
            if (p->kind == UI_POINTER_DOWN) {
                eq_column = column;
            }
            const struct gfx_rect track = column_track(r, eq_column);
            const int32_t span = track.h - 8;
            if (span > 0) {
                set_column(eq_column, EQ_MAX_DB - ((p->y - track.y - 4) * 2 * EQ_MAX_DB + span / 2) / span);
            }
        }
        if (p->kind == UI_POINTER_UP) {
            save_settings();
        }
        update();
        return true;
    }
    if (p->kind == UI_POINTER_WHEEL) {
        const size_t n = rows_shown(r);
        if (p->wheel > 0) {
            top = top > 3 ? top - 3 : 0;
        } else if (top + n < list.count) {
            top += 3;
        }
        return true;
    }
    if (p->kind != UI_POINTER_DOWN) {
        return false;
    }
    const size_t row = top + (size_t)((p->y - r.y - 2) / row_height());
    if (row >= list.count) {
        return false;
    }
    selected = row;
    const uint64_t now = now_ms();
    if (row == click_row && now - click_at < 500) {
        play_entry(row);
    }
    click_row = row;
    click_at = now;
    update();
    return true;
}

static enum ui_handled key(void *arg, const struct ui_key_press *k)
{
    (void)arg;
    const bool button = ui_widgets_focused(&ui.widgets) != NULL;
    const bool ctrl = (k->mods & UI_KEYMOD_CTRL) != 0;
    say("");
    if (show_eq && !compact && (k->usage == 0x50 || k->usage == 0x4f)) { /* Left, Right */
        eq_column += k->usage == 0x4f ? 1 : -1;
        eq_column = eq_column < 0 ? 0 : eq_column > EQ_BANDS ? EQ_BANDS : eq_column;
    } else if (show_eq && !compact && (k->usage == 0x52 || k->usage == 0x51)) { /* Up, Down */
        set_column(eq_column, column_value(eq_column) + (k->usage == 0x52 ? 1 : -1));
        save_settings();
    } else if (k->usage == 0x50 || k->usage == 0x4f) {
        seek_to(engine_position() + (k->usage == 0x4f ? 5 : -5));
    } else if (k->usage == 0x52 && ctrl) {
        move_selected(-1);
    } else if (k->usage == 0x51 && ctrl) {
        move_selected(1);
    } else if (k->usage == 0x52) {
        selected -= selected > 0 ? 1 : 0;
    } else if (k->usage == 0x51) {
        selected += selected + 1 < list.count ? 1 : 0;
    } else if (k->usage == 0x4c) { /* Delete */
        remove_selected();
    } else if (k->usage == 0x28 && !button) {
        play_entry(selected);
    } else if (k->ch == ' ' && !button) {
        play_pause();
    } else if (k->ch == 'n') {
        skip(true, false);
    } else if (k->ch == 'p') {
        skip(false, false);
    } else if (k->ch == 'v') {
        stop();
    } else if (k->ch == '+' || k->ch == '=') {
        set_volume((int)volume + 5);
        save_settings();
    } else if (k->ch == '-') {
        set_volume((int)volume - 5);
        save_settings();
    } else if (k->ch == 's') {
        playlist_set_shuffle(&list, !list.shuffle);
        save_settings();
    } else if (k->ch == 'r') {
        list.repeat = (enum repeat)((list.repeat + 1) % 3);
        save_settings();
    } else if (k->ch == 'e') {
        show_equalizer(compact || !show_eq);
    } else if (k->ch == 'c') {
        show_compact(!compact);
        save_settings();
    } else if (k->ch == 'o') {
        eq_on = !eq_on;
        set_equalizer();
        logged("equalizer", eq_on ? "on" : "off");
        save_settings();
    } else if (k->ch == 'k') {
        choose_skin(skin_at + 1);
        logged("skin", skin.name);
        save_settings();
    } else if (k->ch == 'a' || (ctrl && k->usage == 0x12)) { /* a, Ctrl+O */
        ask(ASK_FILES);
    } else if (ctrl && k->usage == 0x16 && list.count > 0) { /* Ctrl+S */
        ask(ASK_SAVE_LIST);
    } else {
        return UI_PASS;
    }
    follow_selection();
    update();
    return UI_REDRAW;
}

static void tick(void *arg)
{
    (void)arg;
    const enum engine_state before = engine_state();
    const int was = loaded;
    if (before == ENGINE_PLAYING) {
        result(engine_feed());
    }
    engine_levels(levels, BANDS);
    for (int i = 0; i < BANDS; i++) {
        peaks[i] = levels[i] >= peaks[i] ? levels[i] : (uint8_t)(peaks[i] > 2 ? peaks[i] - 2 : 0);
    }
    const unsigned second = (unsigned)engine_position();
    if (engine_state() != before || loaded != was || second != shown_second) {
        shown_second = second;
        update();
    } else if (engine_state() == ENGINE_PLAYING) {
        ui_view_redraw(&ui);
    }
}

static bool build(void *arg, struct ui_app *a);

/* Ask for the size the view needs, and build it. */
static void make_again(void)
{
    const uint32_t height = compact ? COMPACT_HEIGHT : HEIGHT;
    rearrange = false;
    if (app.window.surf.h != height || app.window.surf.w != WIDTH) {
        static struct fi_client c;
        static uint8_t memory[1024];
        fi_client_init(&c, app.window.conn, memory, sizeof(memory));
        fi_client_begin(&c);
        if (Window_resize(&c, WIDTH, height) != 0 || ui_window_buffer(&app.window, WIDTH, height) != 0) {
            say("The window could not change size.");
        }
    }
    ui_view_init(&ui, &app.font);
    (void)build(NULL, &app);
    ui_app_redraw(&app);
}

/* A sound file or playlist opened while the player runs is added to the list and played (#577). */
static void take_opened(void)
{
    static uint64_t next;
    if (now_ms() < next) {
        return;
    }
    next = now_ms() + 250;
    char path[PLAYLIST_PATH_MAX];
    while (ui_open_receive(path, sizeof(path)) == 1) {
        const size_t before = list.count;
        if (playlist_is_list(path)) {
            (void)read_list(path);
        } else {
            (void)playlist_add(&list, path, NULL, 0);
        }
        if (list.count > before) {
            selected = before;
            play_entry(before);
            follow_selection();
        } else {
            say("Nothing was added: the file has no songs, or the playlist is full.");
        }
        logged("took", file_name(path));
        update();
        ui_app_redraw(&app);
    }
}

static void idle(void *arg)
{
    (void)arg;
    pump_dialog();
    take_opened();
    apply_skin(); /* a dialog's window brings the system theme with it */
    if (rearrange) {
        make_again();
    }
}

static void event(void *arg, const struct WindowEventKind *e)
{
    (void)arg;
    if (e->tag == WindowEventKind_theme) {
        system_theme = *ui_theme_current();
        apply_skin();
    }
}

static struct ui_widget *button(struct ui_layout *row, int32_t width, uint32_t id, const char *text)
{
    return ui_view_button(&ui, row, width > 0 ? UI_FIXED(width) : UI_FILL, id, text, pressed, NULL);
}

static bool build(void *arg, struct ui_app *a)
{
    (void)arg, (void)a;
    ui.padding = 10;
    struct ui_layout *root = ui_view_column(&ui, NULL, UI_FILL, 8);
    display_node = ui_view_custom(&ui, root, UI_FIXED(104), draw_display, NULL);
    seek_node = ui_view_custom(&ui, root, UI_FIXED(20), draw_seek, NULL);
    ui_view_set_input(&ui, seek_node, seek_input, NULL);
    ui_view_follow(&ui, seek_node);
    struct ui_layout *row = ui_view_row(&ui, root, UI_FIXED(30), 6);
    previous_button = button(row, 84, ID_PREVIOUS, "Previous");
    play_button = button(row, 70, ID_PLAY, "Play");
    stop_button = button(row, 56, ID_STOP, "Stop");
    next_button = button(row, 56, ID_NEXT, "Next");
    volume_node = ui_view_custom(&ui, row, UI_FILL, draw_volume, NULL);
    ui_view_set_input(&ui, volume_node, volume_input, NULL);
    ui_view_follow(&ui, volume_node);
    shuffle_button = repeat_button = skin_button = remove_button = up_button = down_button = save_button =
        eq_button = preset_button = status_label = NULL;
    content_node = NULL;
    if (compact) {
        (void)button(row, 84, ID_COMPACT, "Full view");
    } else {
        row = ui_view_row(&ui, root, UI_FIXED(30), 6);
        shuffle_button = button(row, 94, ID_SHUFFLE, "Shuffle");
        repeat_button = button(row, 92, ID_REPEAT, "Repeat");
        (void)button(row, 80, ID_EQUALIZER, show_eq ? "Playlist" : "Equalizer");
        (void)button(row, 68, ID_COMPACT, "Compact");
        skin_button = button(row, 0, ID_SKIN, "Skin");
        (void)button(row, 78, ID_LOAD_SKIN, "Load skin");
        content_node = ui_view_custom(&ui, root, UI_FILL, draw_content, NULL);
        ui_view_set_input(&ui, content_node, content_input, NULL);
        ui_view_follow(&ui, content_node);
        row = ui_view_row(&ui, root, UI_FIXED(30), 6);
        if (show_eq) {
            eq_button = button(row, 160, ID_EQ_ON, "Turn equalizer on");
            preset_button = button(row, 190, ID_PRESET, "Preset");
            (void)button(row, 130, ID_FLAT, "Reset to flat");
        } else {
            (void)button(row, 84, ID_ADD, "Add files");
            (void)button(row, 94, ID_ADD_FOLDER, "Add folder");
            remove_button = button(row, 72, ID_REMOVE, "Remove");
            up_button = button(row, 46, ID_UP, "Up");
            down_button = button(row, 56, ID_DOWN, "Down");
            (void)button(row, 84, ID_OPEN_LIST, "Open list");
            save_button = button(row, 84, ID_SAVE_LIST, "Save list");
        }
        status_label = ui_view_label(&ui, root, UI_FIXED(18), ID_STATUS, "");
    }
    ui_view_set_keys(&ui, key, NULL);
    if (!ui_view_ok(&ui)) {
        return false;
    }
    update();
    return true;
}

/* One window, until it is closed. */
static int show_window(void)
{
    memset(&app, 0, sizeof(app));
    memset(&ui, 0, sizeof(ui));
    app = (struct ui_app){ .title = "Music Player", .width = WIDTH, .height = compact ? COMPACT_HEIGHT : HEIGHT,
                           .view = &ui, .build = build, .tick = tick, .idle = idle, .event = event,
                           .about = ui_about_for("player") };
    hide = rearrange = false;
    drag_to = -1;
    const int r = ui_app_run(&app);
    /* However the window went (its close box, Ctrl+Alt+W), music that is under way carries on in the tray. */
    hide = engine_state() == ENGINE_PLAYING || engine_state() == ENGINE_PAUSED;
    if (asking != ASK_NOTHING) {
        ui_file_dialog_close(&dialog);
        asking = ASK_NOTHING;
    }
    return r;
}

/* --------------------------------------------------------------- the tray */

static struct fi_str str(const char *s)
{
    return (struct fi_str){ s, (uint32_t)strlen(s) };
}

static void tray_words(char out[64])
{
    const char *title = loaded >= 0 ? list.item[loaded].title : "Music Player";
    size_t n = 0;
    snprintf(out, 64, "%s", engine_state() == ENGINE_PLAYING ? "Playing: " : "Not playing: ");
    n = strlen(out);
    for (size_t i = 0; title[i] != '\0'; i++) {
        if (n >= 63) {
            while (n > 0 && ((unsigned char)title[i] & 0xc0) == 0x80) {
                n--;
                i--;
            }
            break;
        }
        out[n++] = (unsigned char)title[i] < 0x20 ? ' ' : title[i];
    }
    out[n] = '\0';
}

/* Keep playing with no window until the tray item is chosen: false to quit instead. */
static bool wait_in_tray(void)
{
    static struct fx_proxy tray;
    if (fx_open("/ui/tray", RIGHT_READ | RIGHT_WRITE, &Tray_interface, &tray) != 0) {
        return false;
    }
    char words[64], shown[64];
    tray_words(words);
    uint64_t id = 0;
    bool back = false;
    if (Tray_register(&tray.c, str("player"), str("music"), str(words), str("active"), &id) == 0) {
        snprintf(shown, sizeof(shown), "%s", words);
        logged("hidden", "in the tray");
        for (unsigned turn = 0; !back; turn++) {
            const bool playing = engine_state() == ENGINE_PLAYING;
            if (playing) {
                result(engine_feed());
            }
            const struct timespec nap = { 0, playing ? 25000000 : 150000000 };
            (void)nanosleep(&nap, NULL);
            if (!playing || turn % 8 == 0) {
                struct Tray_t2 events;
                if (Tray_poll(&tray.c, &events) != 0) {
                    break; /* the desktop has gone */
                }
                back = events.n > 0;
                tray_words(words);
                if (strcmp(words, shown) != 0 &&
                    Tray_update(&tray.c, id, str("music"), str(words), str("active")) == 0) {
                    snprintf(shown, sizeof(shown), "%s", words);
                }
            }
        }
        (void)Tray_remove(&tray.c, id);
        if (back) {
            logged("shown", "again");
        }
    }
    fx_proxy_close(&tray);
    return back;
}

int main(int argc, char **argv)
{
    if (util_version(argc, argv, "player")) {
        return 0;
    }
    system_theme = *ui_theme_current();
    find_home();
    load_settings();
    have_output = engine_start();
    engine_set_volume(volume);
    set_equalizer();
    list.seed = (uint32_t)now_ms();
    eq_preset_at = eq_preamp == 0 && memcmp(eq_gain, eq_presets[0].gain, sizeof(eq_gain)) == 0 ? 0 : -1;
    bool start = false;
    if (argc > 1 && argv[1][0] == '/') {
        if (playlist_is_list(argv[1])) {
            (void)read_list(argv[1]);
        } else {
            (void)playlist_add(&list, argv[1], NULL, 0);
        }
        start = list.count > 0; /* it was opened to be heard */
    } else {
        (void)read_list(LAST);
    }
    if (list.shuffle) {
        playlist_set_shuffle(&list, true);
    }
    if (!have_output) {
        say("This computer has no sound output, so nothing can be played.");
    }
    if (start) {
        play();
    }
    int r;
    for (;;) {
        r = show_window();
        if (r == 0 && hide && wait_in_tray()) {
            continue;
        }
        break;
    }
    save_list();
    save_settings();
    engine_unload();
    if (r != 0) {
        fprintf(stderr, "player: the window could not be opened (%s). Start Music Player again from the menu.\n",
                strerror(-r));
        return 1;
    }
    return 0;
}
