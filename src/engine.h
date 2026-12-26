/* The sound: one file decoded, equalized and written to the mixer, with pause and seek. */
#ifndef PLAYER_ENGINE_H
#define PLAYER_ENGINE_H

#include <audio/decoder.h>
#include <audio/eq.h>

#include <stdbool.h>
#include <stdint.h>

enum engine_state { ENGINE_EMPTY, ENGINE_STOPPED, ENGINE_PLAYING, ENGINE_PAUSED };

enum engine_result {
    ENGINE_OK,
    ENGINE_FINISHED,   /* the file has played to its end */
    ENGINE_NO_OUTPUT,  /* there is no sound output */
    ENGINE_BUSY,       /* other programs hold every stream */
    ENGINE_UNREADABLE, /* the file cannot be opened or read */
    ENGINE_UNPLAYABLE, /* it is not sound this can play */
    ENGINE_BROKEN      /* the sound service stopped answering */
};

/* Connect to the mixer: false where there is no sound output. */
bool engine_start(void);
/* Open a file (stopped, at its start). The one before is closed. */
enum engine_result engine_load(const char *path);
void engine_unload(void);
enum engine_state engine_state(void);
const struct audio_info *engine_info(void); /* NULL when nothing is loaded */
const struct audio_tags *engine_tags(void);

enum engine_result engine_play(void);
void engine_pause(void);
void engine_stop(void); /* back to the start */
/* Go to a time in seconds (held to the length). */
enum engine_result engine_seek(double seconds);
double engine_position(void); /* seconds */
double engine_length(void);   /* seconds; 0 if the file does not say */
/* Call often while playing: gives the mixer what it has room for. */
enum engine_result engine_feed(void);

void engine_set_volume(unsigned percent); /* this player's sound only */
void engine_set_eq(bool on, const int8_t gain[EQ_BANDS], int preamp);
/* Levels (0 to 100) of the sound being heard now; all 0 when not playing. */
void engine_levels(uint8_t *level, unsigned bands);

#endif
