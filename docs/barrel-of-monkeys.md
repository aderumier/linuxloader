# Barrel of Monkeys (Raw Thrills / PlayMechanix g6, v3.80, Oct 6 2014)

Run with `scripts/linux/runbom.sh` (the game folder is
`$GAMES_DIR/Barrel of Monkeys (game)`).

## Game folder

The dump is the cabinet's restore disc (Porteus), its partitions DFSee images
(`boot/rawsrc/part*.imz`): part0 the system, part1 `/pm`, the game.

1. `tools/dfsee-imz.c` unpacks an image (`gcc -O2 -o dfsee-imz
   tools/dfsee-imz.c -lz; dfsee-imz part1.imz part1.img`), checking each
   block's CRC. The game folder is the content of part1.
2. `g6/bom/data/prod` (564 files) is dongle-encrypted, with no dongle
   recording. `tools/rt-bom-data.py <game folder> <HD Wild's folder>` rebuilds
   it as plain files:
   - 278 files have a plain copy on the same disk, in `data/`.
   - 281 shader files and the two `core_*` struct headers come from Big Buck
     HD Wild v08.29 (same engine, dongle answers in its `hasp/`). 260 of the
     shader files have the same encrypted size in both games; the other 21
     are Wild's revision.
   - `game_rtdt`, `game_statemachine` and `rdm_rtdt_datatypes.h` are written
     from the game's code. Layouts matter: the game allocates what a header
     declares and uses its own offsets, a struct too short is a heap overflow.
     Field names are the data files' where those have them, guesses elsewhere.
     `GameHighScores` is left undeclared (the game has no high scores).
   It also creates `g6/bom/pmuser`'s save folders, which the game does not.
3. `lib/`: libcsv.so, libesd.so.0, libglut.so.3, PhysX 2.8.1 (Monopoly's).

## Loader

- Monopoly's engine, four months older: a patched copy (absolute library
  paths), `rtGames.c` (`bom*`), `rtBom.c`.
- TracerGuard answers 1 (it forks and watches the game otherwise).
- File crypto: FileKeyInit, CheckFileIntegrity and DiagCheckAllFiles answer
  0; the three openers' file type masks are cleared, every file is plain.
- RIO board: connected, no transport; its 12 V fault (0x8167a65) answers 0,
  or attract mode shows "problem detected with 12v fuse".

Keys: 5 / pad Back coin (2 for a game), 1 / pad Start or A the game's button (both
on the number pad too),
F2 test and select, F1 service and back, up/down volume and menu.

`[Emulation] FREEPLAY` (1 on, 0 off) answers the game's own free play
adjustment (playerCost/freeplay, read at 0x81373a0); not set, the operator
menu's setting applies.

There is no ticket dispenser: the tickets won stay "owed" in the audits.
