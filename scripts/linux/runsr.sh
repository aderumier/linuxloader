#!/usr/bin/env bash
# Speed Rider M109: run from the dump's bin_linux/ (the cabinet's
# /sr/Game/bin_linux: the game, the era's Ogre 1.4.9, its plugins, Cg and
# OIS) beside data/ and rewrite/. lib/ holds the cabinet's legacy libraries
# (libstdc++.so.5, X11R6 client libraries, libpcsclite); the host's 32-bit
# Mesa gives the GL it renders on. build-linux/igs-sr-libs may hold
# libglut.so.3 (the loader's) for hosts without a 32-bit freeglut; LIBS32
# supplies any further host 32-bit libraries.
set -e
repo_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
game_dir=${GAME_DIR:-${GAMES_DIR:?Set GAME_DIR or GAMES_DIR}/Speed Rider/bin_linux}
game_dir=$(cd -- "$game_dir" && pwd)
cd -- "$game_dir"
# The game runs through the host's 32-bit glibc; GL, X11 and z come from its
# 32-bit (Mesa) libraries, found after the dump's own.
export LD_LIBRARY_PATH=$game_dir:$game_dir/../lib:$repo_dir/build-linux/igs-sr-libs:$repo_dir/libs/linux_x86${LIBS32:+:$LIBS32}
"$repo_dir/build-linux/linuxloader" -L "$repo_dir/build-linux" "$@"
