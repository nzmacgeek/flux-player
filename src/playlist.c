/* See playlist.h. */
#include "playlist.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool ends(const char *name, const char *ending)
{
    const size_t n = strlen(name), m = strlen(ending);
    if (n <= m) {
        return false;
    }
    for (size_t i = 0; i < m; i++) {
        const char c = name[n - m + i];
        if ((c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c) != ending[i]) {
            return false;
        }
    }
    return true;
}

bool playlist_is_sound(const char *name)
{
    return ends(name, ".mp3") || ends(name, ".wav") || ends(name, ".flac") || ends(name, ".ogg");
}

bool playlist_is_list(const char *name)
{
    return ends(name, ".m3u") || ends(name, ".m3u8");
}

static uint32_t next_random(struct playlist *p)
{
    p->seed = p->seed * 1103515245u + 12345u;
    return p->seed >> 16;
}

/* A new shuffled order that starts with the current track. */
static void shuffle_order(struct playlist *p)
{
    for (size_t i = 0; i < p->count; i++) {
        p->order[i] = (unsigned)i;
    }
    if (p->count < 2) {
        return;
    }
    const size_t first = p->current < p->count ? p->current : 0;
    p->order[first] = 0;
    p->order[0] = (unsigned)first;
    for (size_t i = p->count - 1; i > 1; i--) {
        const size_t j = 1 + next_random(p) % i;
        const unsigned t = p->order[i];
        p->order[i] = p->order[j];
        p->order[j] = t;
    }
}

bool playlist_add(struct playlist *p, const char *path, const char *title, unsigned seconds)
{
    if (p->count >= PLAYLIST_MAX || strlen(path) >= PLAYLIST_PATH_MAX) {
        return false;
    }
    if (p->count == p->cap) {
        const size_t cap = p->cap == 0 ? 32 : p->cap * 2;
        struct entry *item = realloc(p->item, cap * sizeof(*item));
        if (item == NULL) {
            return false;
        }
        p->item = item;
        unsigned *order = realloc(p->order, cap * sizeof(*order));
        if (order == NULL) {
            return false;
        }
        p->order = order;
        p->cap = cap;
    }
    struct entry *e = &p->item[p->count];
    e->path = strdup(path);
    if (e->path == NULL) {
        return false;
    }
    if (title == NULL || title[0] == '\0') {
        const char *slash = strrchr(path, '/');
        title = slash != NULL ? slash + 1 : path;
    }
    snprintf(e->title, sizeof(e->title), "%s", title);
    e->seconds = seconds;
    p->count++;
    if (p->shuffle) {
        shuffle_order(p);
    }
    return true;
}

void playlist_remove(struct playlist *p, size_t at)
{
    if (at >= p->count) {
        return;
    }
    free(p->item[at].path);
    memmove(&p->item[at], &p->item[at + 1], (p->count - at - 1) * sizeof(p->item[0]));
    p->count--;
    if (p->current > at || (p->current == at && p->current == p->count && at > 0)) {
        p->current--;
    }
    if (p->shuffle) {
        shuffle_order(p);
    }
}

size_t playlist_move(struct playlist *p, size_t at, int direction)
{
    if (at >= p->count || (direction < 0 ? at == 0 : at + 1 >= p->count)) {
        return at;
    }
    const size_t to = direction < 0 ? at - 1 : at + 1;
    const struct entry t = p->item[at];
    p->item[at] = p->item[to];
    p->item[to] = t;
    if (p->current == at) {
        p->current = to;
    } else if (p->current == to) {
        p->current = at;
    }
    if (p->shuffle) {
        shuffle_order(p);
    }
    return to;
}

void playlist_clear(struct playlist *p)
{
    for (size_t i = 0; i < p->count; i++) {
        free(p->item[i].path);
    }
    p->count = 0;
    p->current = 0;
}

void playlist_free(struct playlist *p)
{
    playlist_clear(p);
    free(p->item);
    free(p->order);
    p->item = NULL;
    p->order = NULL;
    p->cap = 0;
}

void playlist_set_shuffle(struct playlist *p, bool on)
{
    p->shuffle = on;
    if (on) {
        shuffle_order(p);
    }
}

bool playlist_step(struct playlist *p, bool forward, bool ended)
{
    if (p->count == 0) {
        return false;
    }
    if (ended && p->repeat == REPEAT_ONE) {
        return true;
    }
    size_t at = p->current;
    if (p->shuffle) {
        for (size_t i = 0; i < p->count; i++) {
            if (p->order[i] == p->current) {
                at = i;
                break;
            }
        }
    }
    const bool wrap = forward ? at + 1 >= p->count : at == 0;
    if (wrap && p->repeat == REPEAT_OFF) {
        return false;
    }
    if (wrap && forward && p->shuffle && p->count > 1) {
        /* A new round, in a new order that does not begin with what just played. */
        const size_t just = p->current;
        p->current = (just + 1 + next_random(p) % (p->count - 1)) % p->count;
        shuffle_order(p);
        return true;
    }
    at = forward ? (wrap ? 0 : at + 1) : (wrap ? p->count - 1 : at - 1);
    p->current = p->shuffle ? p->order[at] : at;
    return true;
}

size_t playlist_read_m3u(struct playlist *p, const char *text, size_t n, const char *folder)
{
    size_t added = 0, at = 0;
    char title[PLAYLIST_NAME_MAX] = "";
    unsigned seconds = 0;
    if (n >= 3 && memcmp(text, "\xef\xbb\xbf", 3) == 0) {
        at = 3;
    }
    while (at < n) {
        size_t end = at;
        while (end < n && text[end] != '\n') {
            end++;
        }
        size_t len = end - at;
        while (len > 0 && (text[at + len - 1] == '\r' || text[at + len - 1] == ' ')) {
            len--;
        }
        const char *line = text + at;
        at = end + 1;
        if (len > 8 && memcmp(line, "#EXTINF:", 8) == 0) {
            size_t i = 8;
            long secs = 0;
            const bool negative = line[i] == '-';
            i += negative ? 1 : 0;
            while (i < len && line[i] >= '0' && line[i] <= '9' && secs < 1000000) {
                secs = secs * 10 + (line[i++] - '0');
            }
            while (i < len && line[i] != ',') {
                i++;
            }
            seconds = negative ? 0 : (unsigned)secs;
            snprintf(title, sizeof(title), "%.*s", i < len ? (int)(len - i - 1) : 0, line + i + (i < len ? 1 : 0));
            continue;
        }
        if (len == 0 || line[0] == '#' || len >= PLAYLIST_PATH_MAX || memchr(line, '\0', len) != NULL) {
            continue;
        }
        char path[PLAYLIST_PATH_MAX];
        const int w = line[0] == '/' ? snprintf(path, sizeof(path), "%.*s", (int)len, line)
                                     : snprintf(path, sizeof(path), "%s/%.*s", folder, (int)len, line);
        if (w > 0 && (size_t)w < sizeof(path) && playlist_is_sound(path) && playlist_add(p, path, title, seconds)) {
            added++;
        }
        title[0] = '\0';
        seconds = 0;
    }
    return added;
}

size_t playlist_write_m3u(const struct playlist *p, const char *folder, char *out, size_t cap)
{
    size_t at = 0;
    const size_t skip = strlen(folder);
    if (cap > 0) {
        out[0] = '\0';
    }
    int w = snprintf(out, cap, "#EXTM3U\n");
    at += w > 0 ? (size_t)w : 0;
    for (size_t i = 0; i < p->count; i++) {
        const struct entry *e = &p->item[i];
        const char *path = e->path;
        if (skip > 0 && strncmp(path, folder, skip) == 0 && path[skip] == '/' && path[skip + 1] != '#') {
            path += skip + 1;
        }
        w = snprintf(at < cap ? out + at : NULL, at < cap ? cap - at : 0, "#EXTINF:%d,%s\n%s\n",
                     e->seconds > 0 ? (int)e->seconds : -1, e->title, path);
        at += w > 0 ? (size_t)w : 0;
    }
    return at;
}
