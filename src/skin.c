/* See skin.h. */
#include "skin.h"

#include <stdio.h>
#include <string.h>

static const char *const KEYS[SKIN_COLOURS] = {
    "background", "surface", "border", "focus", "text", "secondary", "accent", "disabled", "selection",
    "display-background", "display-text", "bars", "bars-peak",
};

const char *const skin_builtin[] = {
    "name = Kelpie Night\n"
    "display = blocks\n"
    "background = #17120f\nsurface = #2a211b\nborder = #4a3a2e\nfocus = #e58a3c\ntext = #f3e6d8\n"
    "secondary = #b59d86\naccent = #f0a152\ndisabled = #6d5c4e\nselection = #5a3a22\n"
    "display-background = #0d0907\ndisplay-text = #ffb866\nbars = #e58a3c\nbars-peak = #ffe0a8\n",
    "name = Paperbark\n"
    "display = bars\n"
    "background = #efe8da\nsurface = #fbf7ee\nborder = #c4b59b\nfocus = #7a5b2e\ntext = #2c261c\n"
    "secondary = #6e634f\naccent = #8c5a1f\ndisabled = #a99c85\nselection = #e3d3ac\n"
    "display-background = #dfd4bd\ndisplay-text = #2c261c\nbars = #6b7f3a\nbars-peak = #8c3b1f\n",
    "name = Lagoon\n"
    "display = line\n"
    "background = #06222b\nsurface = #0c333f\nborder = #1f5563\nfocus = #46d6c4\ntext = #dcf5f2\n"
    "secondary = #8fc2c0\naccent = #5ee2cf\ndisabled = #4d7279\nselection = #135061\n"
    "display-background = #03151b\ndisplay-text = #7ff2e0\nbars = #46d6c4\nbars-peak = #f2f7a1\n",
};
const size_t skin_builtin_count = sizeof(skin_builtin) / sizeof(skin_builtin[0]);

static int hex(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                                                                                        : -1;
}

/* "#rrggbb" */
static bool colour(const char *v, size_t n, uint32_t *out)
{
    if (n != 7 || v[0] != '#') {
        return false;
    }
    uint32_t c = 0;
    for (int i = 1; i < 7; i++) {
        const int d = hex(v[i]);
        if (d < 0) {
            return false;
        }
        c = c << 4 | (uint32_t)d;
    }
    *out = 0xffu << 24 | c;
    return true;
}

static void trim(const char **s, size_t *n)
{
    while (*n > 0 && (**s == ' ' || **s == '\t')) {
        (*s)++;
        (*n)--;
    }
    while (*n > 0 && ((*s)[*n - 1] == ' ' || (*s)[*n - 1] == '\t' || (*s)[*n - 1] == '\r')) {
        (*n)--;
    }
}

static bool is(const char *s, size_t n, const char *word)
{
    return strlen(word) == n && memcmp(s, word, n) == 0;
}

bool skin_parse(const char *text, size_t n, struct skin *out, unsigned *line)
{
    memset(out, 0, sizeof(*out));
    unsigned number = 0;
    for (size_t at = 0; at < n;) {
        size_t end = at;
        while (end < n && text[end] != '\n') {
            end++;
        }
        const char *s = text + at;
        size_t len = end - at;
        at = end + 1;
        number++;
        *line = number;
        trim(&s, &len);
        if (len == 0 || s[0] == '#') {
            continue;
        }
        const char *equals = memchr(s, '=', len);
        if (equals == NULL) {
            return false;
        }
        const char *key = s, *value = equals + 1;
        size_t nk = (size_t)(equals - s), nv = len - nk - 1;
        trim(&key, &nk);
        trim(&value, &nv);
        if (is(key, nk, "name")) {
            if (nv == 0 || nv >= SKIN_NAME_MAX) {
                return false;
            }
            for (size_t i = 0; i < nv; i++) {
                if ((unsigned char)value[i] < 0x20) {
                    return false;
                }
            }
            memcpy(out->name, value, nv);
            out->name[nv] = '\0';
        } else if (is(key, nk, "display")) {
            static const char *const ways[] = { "bars", "blocks", "line", "none" };
            int way = 0;
            while (way < 4 && !is(value, nv, ways[way])) {
                way++;
            }
            if (way == 4) {
                return false;
            }
            out->display = (enum skin_display)way;
        } else {
            int k = 0;
            while (k < SKIN_COLOURS && !is(key, nk, KEYS[k])) {
                k++;
            }
            if (k == SKIN_COLOURS || !colour(value, nv, &out->colour[k])) {
                return false;
            }
            out->set[k] = true;
        }
    }
    *line = 0;
    return out->name[0] != '\0';
}
