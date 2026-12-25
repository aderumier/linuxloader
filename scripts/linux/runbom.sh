#!/usr/bin/env bash
# Barrel of Monkeys (g6): runs a patched copy (libcsv and libozcollide paths), its
# data/prod folder rebuilt by tools/rt-bom-data.py (docs/barrel-of-monkeys.md).
set -e
repo_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
# ("Barrel of Monkeys" alone is the name of the cabinet's restore disc.)
game_dir=${GAME_DIR:-${GAMES_DIR:?Set GAME_DIR or GAMES_DIR}/Barrel of Monkeys (game)}
cd -- "$game_dir"
export LD_LIBRARY_PATH=$repo_dir/libs/linux_x86${LIBS32:+:$LIBS32}${TP_LIBS:+:$TP_LIBS}
exec "$repo_dir/build-linux/linuxloader" -L "$repo_dir/build-linux" "$@"
