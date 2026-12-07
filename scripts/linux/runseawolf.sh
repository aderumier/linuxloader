#!/usr/bin/env bash
# Sea Wolf: The Next Mission (Coastal Amusements, FreeBSD 6): seawolf runs
# from the game's directory through linuxloader_freebsd (no loader
# preloaded). LIBS32 for the host's 32-bit libraries (sdl12-compat's SDL
# 1.2...), its /usr/lib32 first for ALSA's plugins.
set -e
repo_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
game_dir=${GAME_DIR:-${GAMES_DIR:?Set GAME_DIR or GAMES_DIR}/Seawolf The Next Mission}
cd -- "$game_dir"
export LD_LIBRARY_PATH=$game_dir/lib${LIBS32:+:$LIBS32}
# Pads through evdev: SDL's HIDAPI drivers can block in libusb when a
# device comes or goes.
export SDL_JOYSTICK_HIDAPI=${SDL_JOYSTICK_HIDAPI-0}
exec "$repo_dir/build-linux/linuxloader_freebsd" ./seawolf "$@"
