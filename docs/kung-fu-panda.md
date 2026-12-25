# Kung Fu Panda: Dojo Mojo (PlayMechanix / Raw Thrills, 2017)

`game` v02.08, Nov 9 2017, md5 b1cd775a87654e98cb23b95becaeb6e5, g6 engine
(Barrel of Monkeys'). Run: `scripts/linux/runkfp.sh` (GAMES_DIR or GAME_DIR);
`scripts/windows/run-kfp.bat` on Windows (the same folder, nothing else needed).

## Game folder

The dump's `g6/kungfu/data/prod` (642 files) is dongle-encrypted; everything
else on the disk is plain. The game's own dongle answers are not known: the
folder is rebuilt as plain files, nothing is decrypted from this game.

    tools/rt-kfp-data.py <encrypted data/prod> <game dir> <sister game dir>...

- Same path and size in a sister game (with its answers in its `hasp/`): that
  game's file. Used: Pink Panther, Angry Birds, Ghostbusters, MotoGP,
  The Walking Dead, Big Buck Reloaded, Big Buck HD Wild. 524 files.
- Written in the tool from the game's code, its scenes and programs, 72 files:
  struct headers, adjustments, attract pages, layouts, texts (English in all
  six languages).
- The nearest sister file, 46 files (operator menu, other languages).

**Not the original's**: texts, their fonts and places, and the goals. The
display over the game copies the attract mode's recordings, as do 25 targets in
round 2 and 34 and 37 dumplings; the other goals (20 targets in round 1, 25, 28
and 31 dumplings) are guesses. All are in the tool's ADJ table; the
operator menu shows only Difficulty and the jackpot size.

`game_ad` and `rt_logo` are left out of the attract mode: they wait for movies
that are not on the disk.

`lib/`: libcsv.so, libesd.so.0, libglut.so.3 (Barrel of Monkeys').

## Loader

`rtGames.c` (`kfp*`), `rtKfp.c`; the stubs and the file openers' masks are
Barrel of Monkeys', at this build's addresses. `io_get_input_digital` is
0x816c184; 0x816c638, which looks like it, is the analog getter.

`fntgang50`'s glyph table is off by one letter and `fntazuki50` draws Y as Z:
the texts use `azuki75`, scaled.

## Keys

| Pad | Keyboard | Gamepad |
|---|---|---|
| Left, top | W | d-pad up, L1 |
| Left, bottom | A | d-pad left |
| Bottom, left | S | d-pad down |
| Bottom, right | Down | A |
| Right, bottom | Right | B |
| Right, top | Up | Y, R1 |

5 coin (4 for a game), 1 start, F2 test and select, F1 service and back, Page
Up/Down (right stick) volume and menu. `[Emulation] FREEPLAY` as Barrel of
Monkeys.
