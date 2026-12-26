#!/usr/bin/env bash
# Checks that need no flux-os machine. The player is run by the gui-player scenario in flux-os.
set -euo pipefail
cd "$(dirname "$0")"

# App windows take their colours from the system theme (flux-os #239).
if grep -nE 'GFX_RGB|0x[0-9a-fA-F]{6,8}u?\b' src/player.c; then
    echo "FAILED: hard-coded colours in app code (use ui_theme_current() roles)" >&2
    exit 1
fi
# The playlist and skins, on this machine.
mkdir -p out
"${HOSTCC:-cc}" -std=gnu17 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover \
    -o out/player_test tests/player_test.c src/playlist.c src/skin.c
out/player_test
echo "ok"
