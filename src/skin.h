/* Skins: colours and the way the level display is drawn, from a small text file (docs/skins.md). No system
 * calls. */
#ifndef PLAYER_SKIN_H
#define PLAYER_SKIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SKIN_NAME_MAX 32
#define SKIN_TEXT_MAX 4096 /* the largest skin file */

enum skin_display { SKIN_BARS, SKIN_BLOCKS, SKIN_LINE, SKIN_NONE };

/* The colour keys, in the order of skin.colour[]. */
enum skin_colour {
    SKIN_BACKGROUND, SKIN_SURFACE, SKIN_BORDER, SKIN_FOCUS, SKIN_TEXT, SKIN_SECONDARY, SKIN_ACCENT, SKIN_DISABLED,
    SKIN_SELECTION, SKIN_DISPLAY_BACKGROUND, SKIN_DISPLAY_TEXT, SKIN_BARS_COLOUR, SKIN_PEAK, SKIN_COLOURS
};

struct skin {
    char name[SKIN_NAME_MAX];
    enum skin_display display;
    uint32_t colour[SKIN_COLOURS]; /* opaque 0xAARRGGBB */
    bool set[SKIN_COLOURS];        /* false: the system theme's colour is used */
};

/* The skins that come with the player. */
extern const char *const skin_builtin[];
extern const size_t skin_builtin_count;

/* False when the text is not a skin; *line is then the first line that is wrong (0: it has no name). */
bool skin_parse(const char *text, size_t n, struct skin *out, unsigned *line);

#endif
