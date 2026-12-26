# Music Player skins

A skin changes the colours of Music Player and the way its level display is drawn. It is a small text file,
with no pictures. Music Player follows the system theme until you choose a skin.

## Using one

- **Skin: ...** cycles through the system theme, the skins that come with the player (Kelpie Night,
  Paperbark, Lagoon) and the last one you loaded.
- **Load skin** opens a skin file from your home folder or a drive. The player keeps a copy, so the file
  can be moved afterwards.

## The format

One `key = value` on each line. Blank lines and lines starting with `#` are ignored. `name` is required;
everything else is optional, and a colour you leave out is the system theme's. A colour is `#rrggbb`.
A file with a line the player does not understand is not loaded, and the player says which line.
At most 4095 bytes.

```ini
# A skin of my own
name = Night shift
display = blocks
background = #101418
text = #d8e0e8
accent = #7ab8ff
```

| Key | What it colours |
|-----|-----------------|
| `name` | what the Skin button shows (up to 31 bytes) |
| `display` | the level display: `bars` (default), `blocks`, `line` or `none` |
| `background` | the window |
| `surface` | buttons, the playlist and the equalizer |
| `border` | outlines |
| `focus` | the focused control and the position marker |
| `text` | words |
| `secondary` | hints and song lengths |
| `accent` | the current song, the filled part of the bars and equalizer handles |
| `disabled` | controls that cannot be used now |
| `selection` | the chosen song or equalizer band |
| `display-background` | the display at the top |
| `display-text` | words on the display |
| `bars` | the level display |
| `bars-peak` | its peaks |

Choose `text`, `background`, `surface` and `selection` so that words stay easy to read: the player does not
adjust them for you.
