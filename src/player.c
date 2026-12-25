/*
 * Music Player (flux-os #447): plays one mp3 file. Started by "Open with" it gets the file at /open/<name>.
 * The decoding is libaudio's and the sound goes to the mixer (/svc/audio, the `audio` grant), which it can
 * play through but not turn up or down.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <audio/control.h>
#include <audio/mp3.h>
#include <flux/fx.h>
#include <flux/ns.h>
#include <flux/object.h>

#include "Mixer.fi.h"
#include "about_window.h"
#include "app.h"
#include "version_flag.h"

#define WINDOW 16384u /* the decoder wants a few frames ahead to be sure of a frame boundary */

enum { ID_PLAY = 1, ID_STOP, ID_NAME, ID_STATUS };
enum state { EMPTY, STOPPED, PLAYING, PAUSED, FAILED };

static struct ui_app app;
static struct ui_view ui;
static struct ui_widget *play_button, *stop_button, *name_label, *status_label;

static struct fx_proxy mixer;
static bool have_mixer, test;
static int file = -1;
static char name[96];
static enum state state = EMPTY;
static const char *problem = "";

static struct mp3 decoder;
static uint8_t window[WINDOW];
static size_t have;
static bool at_end, stream_open;
static uint64_t stream, sent; /* frames given to the mixer */
static uint32_t hz, channels;
static uint8_t chunk[MP3_MAX_SAMPLES * 2]; /* one decoded frame the mixer has not yet taken all of */
static size_t chunk_len, chunk_off;
static unsigned shown_seconds;

static unsigned seconds_played(void)
{
    uint64_t left = 0;
    if (!stream_open || hz == 0 || Mixer_pending(&mixer.c, stream, &left) != 0) {
        return shown_seconds;
    }
    /* `left` is in the card's frames (48 kHz). */
    const uint64_t queued = left * hz / 48000u;
    return (unsigned)((sent > queued ? sent - queued : 0) / hz);
}

static void update(void)
{
    char text[UI_WIDGET_TEXT_MAX];
    const unsigned s = shown_seconds;
    switch (state) {
    case EMPTY: snprintf(text, sizeof(text), "Double-click an mp3 file in Files to hear it here."); break;
    case STOPPED: snprintf(text, sizeof(text), "Stopped. Press Play to hear it from the start."); break;
    case PLAYING: snprintf(text, sizeof(text), "Playing - %u:%02u", s / 60, s % 60); break;
    case PAUSED: snprintf(text, sizeof(text), "Paused at %u:%02u. Press Play to go on.", s / 60, s % 60); break;
    case FAILED: snprintf(text, sizeof(text), "%s", problem); break;
    }
    ui_widget_set_text(name_label, name[0] != '\0' ? name : "No file is open.");
    ui_widget_set_text(status_label, text);
    ui_widget_set_text(play_button, state == PLAYING ? "Pause" : "Play");
    ui_widget_set_enabled(&ui.widgets, play_button, state != EMPTY && file >= 0 && have_mixer);
    ui_widget_set_enabled(&ui.widgets, stop_button, state == PLAYING || state == PAUSED);
    app.tick_ms = state == PLAYING ? 20 : 0;
    ui_view_redraw(&ui);
}

static void said(const char *what)
{
    if (test) {
        printf("player: %s %s\n", what, name);
        fflush(stdout);
    }
}

static void close_stream(void)
{
    if (stream_open) {
        (void)Mixer_close(&mixer.c, stream);
        stream_open = false;
    }
}

/* Back to the start of the file, with nothing queued that was not already on its way. */
static void rewind_file(void)
{
    close_stream();
    (void)lseek(file, 0, SEEK_SET);
    mp3_init(&decoder);
    have = 0;
    at_end = false;
    sent = 0;
    chunk_len = chunk_off = 0;
    shown_seconds = 0;
}

static void fail(const char *why)
{
    close_stream();
    state = FAILED;
    problem = why;
    said("cannot play");
}

/* The next frame into `chunk`: 1, or 0 at the end of the file, or -1 with the state FAILED. */
static int next_frame(void)
{
    static int16_t pcm[MP3_MAX_SAMPLES];
    for (;;) {
        while (have < WINDOW && !at_end) {
            const ssize_t n = read(file, window + have, WINDOW - have);
            if (n < 0) {
                fail("The file could not be read. Open it again from Files.");
                return -1;
            }
            at_end = n == 0;
            have += (size_t)n;
        }
        if (have == 0) {
            return 0;
        }
        struct mp3_info info;
        size_t used = 0;
        const uint32_t frames = mp3_decode(&decoder, window, have, pcm, &used, &info);
        if (used == 0 && frames == 0) {
            if (at_end) {
                return 0; /* what is left is not a whole frame */
            }
            if (have == WINDOW) {
                fail("This file is not mp3 sound, so it cannot be played.");
                return -1;
            }
            continue;
        }
        memmove(window, window + used, have - used);
        have -= used;
        if (frames == 0) {
            continue;
        }
        if (!stream_open) {
            hz = info.hz;
            channels = info.channels;
            if (Mixer_open(&mixer.c, (struct fi_str){ "music", 5 }, hz, channels, &stream) != 0) {
                fail("Sound is busy. Close another program that is playing, then press Play.");
                return -1;
            }
            stream_open = true;
        } else if (info.hz != hz || info.channels != channels) {
            return 0;
        }
        const size_t samples = (size_t)frames * channels;
        for (size_t i = 0; i < samples; i++) {
            chunk[i * 2] = (uint8_t)((uint16_t)pcm[i] & 0xff);
            chunk[i * 2 + 1] = (uint8_t)((uint16_t)pcm[i] >> 8);
        }
        chunk_len = samples * 2;
        chunk_off = 0;
        return 1;
    }
}

/* Give the mixer as much as it has room for. */
static void feed(void)
{
    for (;;) {
        if (chunk_off == chunk_len) {
            const int r = next_frame();
            if (r < 0) {
                return;
            }
            if (r == 0) {
                break;
            }
        }
        uint64_t took = 0;
        if (Mixer_write(&mixer.c, stream, (struct fi_bytes){ chunk + chunk_off, (uint32_t)(chunk_len - chunk_off) },
                        &took) != 0) {
            fail("Sound stopped working. Press Play to try again.");
            return;
        }
        if (took == 0) {
            return; /* full: the next tick */
        }
        chunk_off += (size_t)took;
        sent += took / (2u * channels);
    }
    uint64_t left = 0;
    if (!stream_open) {
        fail("This file has no sound in it that can be played.");
    } else if (Mixer_pending(&mixer.c, stream, &left) != 0 || left == 0) {
        rewind_file();
        state = STOPPED;
        said("finished");
    }
}

static void play_pause(void)
{
    if (file < 0 || !have_mixer) {
        return;
    }
    if (state == PLAYING) {
        state = PAUSED;
        said("paused");
    } else {
        if (state == FAILED) {
            rewind_file();
        }
        state = PLAYING;
        said("playing");
        feed();
    }
    update();
}

static void stop(void)
{
    if (state == PLAYING || state == PAUSED) {
        rewind_file();
        state = STOPPED;
        said("stopped");
        update();
    }
}

static void pressed(void *arg, const struct ui_notice *notice)
{
    (void)arg;
    if (notice->widget->id == ID_PLAY) {
        play_pause();
    } else if (notice->widget->id == ID_STOP) {
        stop();
    }
}

static void tick(void *arg)
{
    (void)arg;
    if (state != PLAYING) {
        return;
    }
    const enum state before = state;
    feed();
    const unsigned s = seconds_played();
    if (state != before || s != shown_seconds) {
        shown_seconds = s;
        update();
    }
}

static bool build(void *arg, struct ui_app *a)
{
    (void)arg, (void)a;
    ui.padding = 12;
    struct ui_layout *root = ui_view_column(&ui, NULL, UI_FILL, 8);
    name_label = ui_view_label(&ui, root, UI_FIXED(20), ID_NAME, "");
    status_label = ui_view_label(&ui, root, UI_FIXED(20), ID_STATUS, "");
    struct ui_layout *row = ui_view_row(&ui, root, UI_FIXED(30), 8);
    play_button = ui_view_button(&ui, row, UI_FIXED(90), ID_PLAY, "Play", pressed, NULL);
    stop_button = ui_view_button(&ui, row, UI_FIXED(90), ID_STOP, "Stop", pressed, NULL);
    if (!ui_view_ok(&ui)) {
        return false;
    }
    if (file >= 0 && !have_mixer) {
        state = FAILED;
        problem = "This computer has no sound output, so nothing can be played.";
    }
    update();
    if (state == STOPPED) {
        play_pause(); /* it was opened to be heard */
    }
    return true;
}

int main(int argc, char **argv)
{
    if (util_version(argc, argv, "player")) {
        return 0;
    }
    test = argc > 1 && strcmp(argv[argc - 1], "test") == 0;
    if (argc > 1 && argv[1][0] == '/') {
        const char *slash = strrchr(argv[1], '/');
        snprintf(name, sizeof(name), "%s", slash + 1);
        file = open(argv[1], O_RDONLY);
        if (file >= 0) {
            state = STOPPED;
        } else {
            state = FAILED;
            problem = "The file could not be opened. Open it again from Files.";
        }
        mp3_init(&decoder);
    }
    const int conn = ns_open("/svc/audio", AUDIOD_OPEN_RIGHTS(AUDIOD_PLAY_RIGHTS));
    have_mixer = conn >= 0 && fx_proxy_init(&mixer, conn, &Mixer_interface) == 0;
    app = (struct ui_app){ .title = "Music Player", .width = 420, .height = 130, .view = &ui, .build = build,
                           .tick = tick, .tick_ms = 0, .about = ui_about_for("player") };
    const int r = ui_app_run(&app);
    close_stream();
    if (r != 0) {
        fprintf(stderr, "player: the window could not be opened (%s). Open an mp3 file from Files.\n", strerror(-r));
        return 1;
    }
    return 0;
}
