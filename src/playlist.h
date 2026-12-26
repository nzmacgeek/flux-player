/* The playlist: an ordered list of files, the order they play in, and M3U files. No system calls. */
#ifndef PLAYER_PLAYLIST_H
#define PLAYER_PLAYLIST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PLAYLIST_MAX      2000
#define PLAYLIST_PATH_MAX 1024
#define PLAYLIST_NAME_MAX 160

enum repeat { REPEAT_OFF, REPEAT_ALL, REPEAT_ONE };

struct entry {
    char *path;
    char title[PLAYLIST_NAME_MAX]; /* "Artist - Title" once known, else the file's name */
    unsigned seconds;              /* 0: not known yet */
};

struct playlist {
    struct entry *item;
    size_t count, cap;
    size_t current; /* the one playing or to be played; meaningless when count is 0 */
    bool shuffle;
    enum repeat repeat;
    unsigned *order; /* the shuffled order: a permutation of 0..count-1 */
    size_t order_cap;
    uint32_t seed;
};

/* True for the file names this player takes (.mp3 .wav .flac .ogg), whatever the case. */
bool playlist_is_sound(const char *name);
/* True for .m3u and .m3u8. */
bool playlist_is_list(const char *name);

/* Add at the end: false when the list is full or there is no memory. */
bool playlist_add(struct playlist *p, const char *path, const char *title, unsigned seconds);
void playlist_remove(struct playlist *p, size_t at);
/* Move an entry one up (-1) or down (+1): where it is now. */
size_t playlist_move(struct playlist *p, size_t at, int direction);
void playlist_clear(struct playlist *p);
/* Clear it and give back its memory. */
void playlist_free(struct playlist *p);
void playlist_set_shuffle(struct playlist *p, bool on);

/* Make `current` the track after (forward) or before it. `ended` is true when the one playing ran out, which
 * "repeat one" plays again; the Next button does not. False when there is nothing to go to. */
bool playlist_step(struct playlist *p, bool forward, bool ended);

/* Add the entries of an M3U file's text; relative paths are taken from `folder`. Returns how many were added. */
size_t playlist_read_m3u(struct playlist *p, const char *text, size_t n, const char *folder);
/* The list as M3U: paths inside `folder` are written relative to it. Returns the length needed (not counting
 * the NUL), writing at most cap bytes. */
size_t playlist_write_m3u(const struct playlist *p, const char *folder, char *out, size_t cap);

#endif
