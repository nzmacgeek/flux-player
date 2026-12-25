# flux-player

![Music Player playing an mp3 file, with the file name, the time played, and Pause and Stop buttons](docs/screenshot.png)

Music Player for flux-os: hear an mp3 file. Double-click one in Files and it starts playing. Packaged as `player`.

- **Pause** and **Play** (or Space) stop and go on; **Stop** goes back to the start.
- It plays one file at a time, mp3 only. It cannot change the computer's volume (use the speaker on the taskbar)
  and it cannot record: its `audio` permission is for playing.

The decoding (`libaudio`) is flux-os's, in its SDK. How package repositories work:
`docs/design/package-repos.md`.

F1 opens About Music Player, with the version and build to quote in a problem report.

## Build

Needs clang, lld, make, python3, git, and git credentials that can read `nzmacgeek/flux-os`.

```sh
./build.sh        # fetches the pinned SDK, builds out/player-<version>-<release>.fpk (development key)
./test.sh         # checks
```

To work against a local flux-os tree: `FLUX_OS=~/flux-os ./build.sh`.

## Release into the image

flux-os builds this package from source at the commit pinned in its `packages/external.lock`.
After merging here, run the `gui-player` scenario in flux-os, update `docs/screenshot.png` if the window
looks different, and update that line.
