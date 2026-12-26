/* See engine.h. */
#include "engine.h"

#include <audio/control.h>
#include <audio/spectrum.h>
#include <flux/fx.h>
#include <flux/ns.h>
#include <flux/object.h>

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "Mixer.fi.h"

#define CHUNK   1024u  /* frames decoded at a time */
#define HISTORY 65536u /* mono samples kept for the display: more than the mixer and the card can hold */
#define CARD_DELAY_MS 250u /* about what the sound card holds after the mixer */

static struct fx_proxy mixer;
static bool have_mixer;
static int fd = -1;
static struct audio_decoder *decoder;

/*
 * Where the sound goes. The mixer is the one output built in; an output plug-in (flux-os docs/audio.md, "Music
 * Player") is another table like this. Each returns 0 or a negative value.
 */
struct output {
    int (*open)(uint32_t hz, uint32_t channels);
    int (*write)(const int16_t *pcm, size_t frames, size_t *taken);
    uint64_t (*pending)(uint32_t hz); /* frames at `hz` taken and not yet played */
    int (*flush)(void);
    void (*close)(void);
    void (*volume)(unsigned percent);
};
static enum engine_state state = ENGINE_EMPTY;
static uint64_t stream;
static bool stream_open;
static uint32_t stream_hz, stream_channels;
static unsigned volume = 100;

static struct eq eq;
static bool eq_on;
static int8_t eq_gain[EQ_BANDS];
static int eq_preamp;

static uint64_t base, sent; /* frames: where this run started, and how many the mixer has taken */
static int16_t pcm[CHUNK * 2];
static size_t chunk_frames, chunk_done;
static bool at_end;
static int16_t history[HISTORY];

static long fd_read(void *ctx, void *buf, size_t n)
{
    (void)ctx;
    return (long)read(fd, buf, n);
}

static bool fd_seek(void *ctx, uint64_t offset)
{
    (void)ctx;
    return lseek(fd, (off_t)offset, SEEK_SET) == (off_t)offset;
}

bool engine_start(void)
{
    const int conn = ns_open("/svc/audio", AUDIOD_OPEN_RIGHTS(AUDIOD_PLAY_RIGHTS));
    have_mixer = conn >= 0 && fx_proxy_init(&mixer, conn, &Mixer_interface) == 0;
    return have_mixer;
}

static int mixer_open(uint32_t hz, uint32_t channels)
{
    return Mixer_open(&mixer.c, (struct fi_str){ "music", 5 }, hz, channels, &stream);
}

static int mixer_write(const int16_t *samples, size_t frames, size_t *taken)
{
    uint64_t took = 0;
    const struct fi_bytes bytes = { (const uint8_t *)samples, (uint32_t)(frames * stream_channels * 2) };
    const int r = Mixer_write(&mixer.c, stream, bytes, &took);
    *taken = (size_t)took / (2u * stream_channels);
    return r;
}

static uint64_t mixer_left(uint32_t hz)
{
    uint64_t left = 0;
    return Mixer_pending(&mixer.c, stream, &left) == 0 ? left * hz / 48000u : 0; /* `left` is in the card's frames */
}

static int mixer_empty(void)
{
    return Mixer_flush(&mixer.c, stream);
}

static void mixer_end(void)
{
    (void)Mixer_close(&mixer.c, stream);
}

static void mixer_loudness(unsigned percent)
{
    (void)Mixer_set_stream_volume(&mixer.c, stream, percent);
}

static const struct output mixer_output = { mixer_open, mixer_write, mixer_left, mixer_empty, mixer_end,
                                            mixer_loudness };
static const struct output *const out = &mixer_output;

static void close_stream(bool drop)
{
    if (stream_open) {
        if (drop) {
            (void)out->flush();
        }
        out->close();
        stream_open = false;
    }
}

/* Drop what is queued and decode from `frame` on. */
static bool restart_at(uint64_t frame)
{
    if (stream_open && out->flush() != 0) {
        close_stream(false);
    }
    chunk_frames = chunk_done = 0;
    at_end = false;
    sent = 0;
    base = frame;
    eq_reset(&eq);
    memset(history, 0, sizeof(history));
    return audio_seek(decoder, frame) == 0;
}

void engine_unload(void)
{
    close_stream(true);
    audio_close(decoder);
    decoder = NULL;
    if (fd >= 0) {
        close(fd);
        fd = -1;
    }
    state = ENGINE_EMPTY;
    base = sent = 0;
    chunk_frames = chunk_done = 0;
}

enum engine_result engine_load(const char *path)
{
    engine_unload();
    fd = open(path, O_RDONLY);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) != 0) {
        engine_unload();
        return ENGINE_UNREADABLE;
    }
    const struct audio_source source = { NULL, fd_read, fd_seek, (uint64_t)st.st_size };
    const int r = audio_open(&source, &decoder);
    if (r != 0) {
        engine_unload();
        return r == -EIO ? ENGINE_UNREADABLE : ENGINE_UNPLAYABLE;
    }
    const struct audio_info *info = audio_info_of(decoder);
    eq_init(&eq, info->hz, info->channels);
    engine_set_eq(eq_on, eq_gain, eq_preamp);
    at_end = false;
    state = ENGINE_STOPPED;
    return ENGINE_OK;
}

enum engine_state engine_state(void)
{
    return state;
}

const struct audio_info *engine_info(void)
{
    return decoder != NULL ? audio_info_of(decoder) : NULL;
}

const struct audio_tags *engine_tags(void)
{
    return decoder != NULL ? audio_tags_of(decoder) : NULL;
}

/* Frames the mixer holds and has not played, at the file's rate. */
static uint64_t queued(void)
{
    return stream_open ? out->pending(stream_hz) : 0;
}

static uint64_t heard_frame(void)
{
    const uint64_t q = queued();
    return base + (sent > q ? sent - q : 0);
}

double engine_position(void)
{
    if (decoder == NULL) {
        return 0;
    }
    return (double)(state == ENGINE_PLAYING ? heard_frame() : base) / audio_info_of(decoder)->hz;
}

double engine_length(void)
{
    if (decoder == NULL) {
        return 0;
    }
    const struct audio_info *info = audio_info_of(decoder);
    return (double)info->frames / info->hz;
}

static enum engine_result open_stream(void)
{
    const struct audio_info *info = audio_info_of(decoder);
    if (stream_open && (stream_hz != info->hz || stream_channels != info->channels)) {
        close_stream(false);
    }
    if (stream_open) {
        return ENGINE_OK;
    }
    if (out->open(info->hz, info->channels) != 0) {
        return ENGINE_BUSY;
    }
    stream_open = true;
    stream_hz = info->hz;
    stream_channels = info->channels;
    out->volume(volume);
    return ENGINE_OK;
}

enum engine_result engine_play(void)
{
    if (decoder == NULL) {
        return ENGINE_UNREADABLE;
    }
    if (!have_mixer) {
        return ENGINE_NO_OUTPUT;
    }
    if (state == ENGINE_PLAYING) {
        return ENGINE_OK;
    }
    const enum engine_result r = open_stream();
    if (r != ENGINE_OK) {
        return r;
    }
    if (!restart_at(base)) {
        return ENGINE_UNREADABLE;
    }
    state = ENGINE_PLAYING;
    return engine_feed();
}

void engine_pause(void)
{
    if (state == ENGINE_PLAYING) {
        /* What is still queued is thrown away and decoded again on Play. */
        base = heard_frame();
        sent = 0;
        close_stream(true);
        state = ENGINE_PAUSED;
    }
}

void engine_stop(void)
{
    if (decoder != NULL) {
        close_stream(true);
        (void)restart_at(0);
        state = ENGINE_STOPPED;
    }
}

enum engine_result engine_seek(double seconds)
{
    if (decoder == NULL) {
        return ENGINE_OK;
    }
    const struct audio_info *info = audio_info_of(decoder);
    if (info->frames == 0) {
        return ENGINE_OK;
    }
    uint64_t frame = seconds > 0 ? (uint64_t)(seconds * info->hz) : 0;
    if (frame >= info->frames) {
        frame = info->frames - 1;
    }
    if (!restart_at(frame)) {
        return ENGINE_UNREADABLE;
    }
    if (state == ENGINE_STOPPED && frame > 0) {
        state = ENGINE_PAUSED;
    }
    return state == ENGINE_PLAYING ? engine_feed() : ENGINE_OK;
}

enum engine_result engine_feed(void)
{
    if (state != ENGINE_PLAYING) {
        return ENGINE_OK;
    }
    const enum engine_result r = open_stream();
    if (r != ENGINE_OK) {
        return r;
    }
    const uint32_t ch = stream_channels;
    for (;;) {
        if (chunk_done == chunk_frames) {
            if (at_end) {
                break;
            }
            const long n = audio_read(decoder, pcm, CHUNK);
            if (n < 0) {
                return ENGINE_UNREADABLE;
            }
            if (n == 0) {
                at_end = true;
                break;
            }
            chunk_frames = (size_t)n;
            chunk_done = 0;
            eq_process(&eq, pcm, chunk_frames);
        }
        size_t frames = 0;
        if (out->write(pcm + chunk_done * ch, chunk_frames - chunk_done, &frames) != 0) {
            return ENGINE_BROKEN;
        }
        if (frames == 0) {
            return ENGINE_OK; /* full: next time */
        }
        for (size_t i = 0; i < frames; i++) {
            const int16_t *s = pcm + (chunk_done + i) * ch;
            history[(sent + i) % HISTORY] = ch == 2 ? (int16_t)((s[0] + s[1]) / 2) : s[0];
        }
        chunk_done += frames;
        sent += frames;
    }
    if (queued() > 0) {
        return ENGINE_OK;
    }
    close_stream(false);
    (void)restart_at(0);
    state = ENGINE_STOPPED;
    return ENGINE_FINISHED;
}

void engine_set_volume(unsigned percent)
{
    volume = percent > 100 ? 100 : percent;
    if (stream_open) {
        out->volume(volume);
    }
}

void engine_set_eq(bool on, const int8_t gain[EQ_BANDS], int preamp)
{
    static const int8_t flat[EQ_BANDS];
    eq_on = on;
    memmove(eq_gain, gain, sizeof(eq_gain));
    eq_preamp = preamp;
    if (decoder != NULL) {
        eq_set(&eq, on ? eq_gain : flat, on ? preamp : 0);
    }
}

void engine_levels(uint8_t *level, unsigned bands)
{
    static int16_t window[SPECTRUM_SAMPLES];
    memset(window, 0, sizeof(window));
    uint32_t hz = 44100;
    if (state == ENGINE_PLAYING) {
        hz = stream_hz;
        const uint64_t q = queued() + (uint64_t)hz * CARD_DELAY_MS / 1000u;
        const uint64_t at = sent > q ? sent - q : 0;
        for (size_t i = 0; i < SPECTRUM_SAMPLES; i++) {
            if (at + i >= SPECTRUM_SAMPLES && at + i - SPECTRUM_SAMPLES < sent) {
                window[i] = history[(at + i - SPECTRUM_SAMPLES) % HISTORY];
            }
        }
    }
    spectrum_levels(window, SPECTRUM_SAMPLES, hz, level, bands);
}
