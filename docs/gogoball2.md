# Go Go Ball 2 DX (IGS)

Native support targets GoGoBall2-E2000-v1-e63 (`pitch`, 2008), an IGS ball
throwing game: on the cabinet, players throw real balls at the screen and an
infrared frame around it sees where they land. Here a light gun (or the
mouse) stands in for the balls. Checked on the desktop, headless
(2026-12-13): boot sensor check, the whole attract loop, coins, start, the
stage choice, stages played with shots, the result, game end and a
continued game, and the operator menu. Not played by hand yet, not on
Batocera.

## The disk

`e2000_gogoball2_dx.chd` is the whole hard disk, the Gold Captain family's
layout (see gold-captain.md): rofs root on hda2, the game's data as IGS SHFS
(squashfs 2.0) on hda3. `tools/igs-extract.py e2000_gogoball2_dx.chd
"games/Go Go Ball 2 DX" <work>` builds the game directory (the CHD goes
through `chdman extractraw` first).

The kernel runs `/bin/csh` as `/etc/rc.d/rc0.d`. It writes `/mnt/head` (the
1 KiB at hdc2 sector 0x1fb78) and `/mnt/GECA`, which joins the head and
`/etc/rc.d/rc{2,1,6,3,5,4,7}.d` (168 KiB skipped in the first, 17 KiB less
in each one after) into a ramfs as `/GoGoBall2/linux/pitch`: 1936100 bytes,
file CRC32 0xfe8758a6 once `libcasmcard` is linked by name.

**Danger:** the disk's own `linux/pitch` and the root's `/pitch/exec/pitch`
are decoys that write zeroes over every hd*/sd* disk. Never run a `pitch`
other than the rebuilt one.

## Running

`scripts/linux/runggb2.sh` (`GAMES_DIR` or `GAME_DIR`; `LIBS32` for a 32-bit
`libglut.so.3` the desktop lacks). Full screen by default, the 4:3 frame
scaled into the screen; `IGS_WINDOWED=1` keeps an 800x600 window.

| Action | Input |
| --- | --- |
| Throw a ball | left button or Space at the pointer, pad A; evdev: guns 1 and 2 |
| KEY1 (moves in the menus) | right button, z, up/down, pad B |
| KEY2 (chooses) | middle button, x, right |
| Start (and KEY2) | 1, pad Start |
| Coin | 5 |
| Operator menu | F2 |

`[CrossHairs] ENABLE_CROSSHAIRS` draws the loader's gun crosshairs
(`common/gunCrosshair.c`, the Raw Thrills gun games' too) over the picture (`P1.png`/`P2.png` in the game directory, or the configured
pictures, or the drawn ring).

## The board

The cabinet's A27 board (sensors, keys, coins, settings) has no firmware in
the dump: `src/loader/igs/igsGgb.c` answers the game's requests at its
`pcicard` mailbox (`pcicard_vPciCardWrite` 0x0806a8a0, `pcicard_vPciCardRead`
0x0806a960, the payload at 0x08582108). The board does more than I/O:

- type 1 and 3 (command 0x20) are the game's allocators of action-file slots
  (128) and object groups (160). A wrong slot loads every `.rom` in the same
  one, and `c/action.c` asserts on a missing picture;
- type 0x11 is the attract and game flow: the game names the scene or stage
  it starts and asks the board which follows an event;
- 0xd is the per-frame poll: keys (word 11), coins (words 5, 6), the balls
  seen (word 4: a count of (x, y) cells in the data, 79 x 47, half the
  sensors' spacing);
- 0x12 the version (region at +8: 0 TW, the default, ... 4 US; `IGS_GGB_AREA`);
- 3-7 on command 0x30 the stores, kept in `var/ggb-board.bin`; 7/6 the boot
  sensor check's scans (all clear).

A shot is turned into the cell the game sees at that point: its own sums
(0x08065340) worked back with its live calibration (0x08451f60 on).

## Notes

- The game needs working audio: with no device (SDL's `dummy` driver) every
  sound fails to load, and the attract demo then plays a freed one and
  crashes. Headless runs: `SDL_AUDIODRIVER=disk SDL_DISKAUDIOFILE=/dev/null`.
- Its error function writes `rf_data/assert.txt` and exits.
- Debugging: `IGS_TRACE=1`, and `IGS_GGB_SEQ="30:coin,34:key7,40:shot0.5/0.5"`
  replays timed coins, keys and shots.
- Not done: the ball stopper and ball transmission tests, the lights.
