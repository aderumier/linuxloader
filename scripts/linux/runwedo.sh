#!/usr/bin/env bash
# We Dancing Online 2 (IGS, IGS036 board): wedo runs from the game's
# directory, its old libraries (libstdc++.so.5, SDL_mixer 1.2, ncurses 5) in
# lib/. LIBS32 for the host's 32-bit libraries (SDL 1.2: sdl12-compat).
set -e
repo_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
game_dir=${GAME_DIR:-${GAMES_DIR:?Set GAME_DIR or GAMES_DIR}/We Dancing Online 2}
game_dir=$(cd -- "$game_dir" && pwd)
cd -- "$game_dir"
export LD_LIBRARY_PATH=$game_dir/lib:$repo_dir/libs/linux_x86${LIBS32:+:$LIBS32}
exec "$repo_dir/build-linux/linuxloader" -L "$repo_dir/build-linux" "$@"
