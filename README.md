# flux-player

![Music Player with the song's title, artist and times, a level display, a position bar, and the playlist](docs/screenshot.png)

Music Player for flux-os. Double-click a sound file in Files and it starts playing, or open it from the
start menu and add your own. Opening another while it is running adds it to the list and plays it, in the same
window. Packaged as `player`.

- **Formats:** mp3, WAV, FLAC and Ogg Vorbis, with the title and artist from the file.
- **Playlists:** add files or a whole folder from your home folder or a CD or USB drive, remove and reorder,
  save and open M3U lists, shuffle, repeat all or one. The list you built is there next time.
- **Position:** drag the bar to move through a song; the display shows the time played, the length and
  what is left.
- **Equalizer:** ten bands and a level, with presets and on/off. It changes only the player's sound.
- **Skins:** the system theme, three of its own, or yours ([docs/skins.md](docs/skins.md)).
- **Volume** for the player only (the speaker on the taskbar is the computer's).
- **Compact view**, and it keeps playing when the window is closed: click its note by the clock to bring it
  back. Press **Stop** before closing to quit.

It cannot change the computer's volume or record, and sees only your home folder and your drives.

| Key | Does |
|-----|------|
| Space / Enter | play or pause / play the chosen song |
| Left, Right | back or forward 5 seconds (in the equalizer: choose a band) |
| Up, Down | choose a song (in the equalizer: raise or lower the band) |
| Ctrl+Up, Ctrl+Down, Delete | move or remove the chosen song |
| `n`, `p`, `v` | next, previous, stop |
| `+`, `-` | volume |
| `s`, `r`, `c` | shuffle, repeat, compact view |
| `e`, `o` | show the equalizer, turn it on or off |
| `k` | next skin |
| `a` or Ctrl+O, Ctrl+S | add files, save the playlist |

Keys work while the player's window is in front.

The decoding, the equalizer and the level display's sums are `libaudio`, in flux-os's SDK. How package
repositories work: `docs/design/package-repos.md`.

F1 opens help; About Music Player has the version and build to quote in a problem report.

## Build

Needs clang, lld, make, python3, git, and git credentials that can read `nzmacgeek/flux-os`.

```sh
./build.sh        # fetches the pinned SDK, builds out/player-<version>-<release>.fpk (development key)
./test.sh         # host tests of the playlist and skins
```

To work against a local flux-os tree: `FLUX_OS=~/flux-os ./build.sh`.

## Release into the image

flux-os builds this package from source at the commit pinned in its `packages/external.lock`.
After merging here, run the `gui-player` scenario in flux-os, update `docs/screenshot.png` if the window
looks different, and update that line.
