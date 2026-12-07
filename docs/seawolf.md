# Sea Wolf: The Next Mission (Coastal Amusements, FreeBSD 6)

Coastal Amusements' periscope ticket game (its "Z4" engine): `seawolf`, a
32-bit **FreeBSD 6** executable (libc.so.6, libm.so.4, libpthread.so.2,
libstdc++.so.5, SDL 1.2, GL), with debug symbols. Run by
`linuxloader_freebsd` (see [temple-run.md](temple-run.md)), not by the
linuxloader. Played through on the desktop with scripted inputs (2026-12-07):
attract, coin, the mission briefing, missions, torpedoes, continue.

## FreeBSD 6 on top of the 9.1 runner (`src/freebsd/`)

- Library names: libc.so.6, libm.so.4, libpthread.so.2 (glibc), libstdc++.so.5
  (the host's .so.6: the game only takes new, delete and the exception
  runtime from it), libSDL.so.11 (sdl12-compat).
- pthread objects are pointers: `pthread_attr_init`, `pthread_mutex_init`,
  `pthread_mutexattr_init`, `pthread_create` and the scheduling attributes
  shimmed (glibc's objects would overrun the game's 4-byte slots).
- `_CurrentRuneLocale` (FreeBSD's ctype table: the inline toupper reads
  `__mapupper` at 0x834), `__stderrp`, `___toupper`, `__inet_ntoa`, `sysctl`
  (zeros).
- `/dev/pci` (it looks for its sound and network cards, and exits without
  the bus): an empty bus.
- `system()`: never run. The game calls `mixer`, and for its USB stick
  updates `mount`, `cp -f -r -v * /` and `reboot`.
- Its crtbegin registers its own `.eh_frame`: the runner does not again.
- Paths: `/usr/seawolf/` is the game's directory, `/usr/shaders/` its
  `shaders/`, `/usr/z4/` its `z4/` (not in the dump), `/rw/` and `/var/`
  (settings, high scores, logs) its `rw/`.
- 60 frames a second at most once the board is open (`FBSD_FPS`, 0 no
  limit): the engine counts its time in frames (uncapped it ran at ~1000
  frames a second and a game lasted a few seconds).
- `FBSD_WINDOWED=1`: a window instead of the 1360x768 full screen it asks for.

## The cio board (`fbsdCio.c`)

Coastal's I/O board on `/dev/cuad0`. The game writes one command at a time
and reads its answer back. It is answered at its bytes:

| Command | Answer |
| --- | --- |
| 0x80 reset | `*` |
| 0x9e revision | 5 bytes |
| 0x81 poll | event (`~` none), switch port (active low) |
| 0x83 optos | 1 byte, active low |
| 0x94 / 0x95 tickets | 0 0 / 0 |
| 0x98 / 0x99 NV write / read | `*` / 4 bytes + `*` (`cio.nv`, 4 bytes per id) |
| 0x9b key | a byte: the key, encrypted with 0x3d |
| 0x9a i | `coastalio_sw2_table[i]`, encrypted with the key |
| others (lamps, LEDs, sign, meters) | `*` |

The copy protection (`coastalio_KeyCheck`, at power-up and when the board
errs): one 0x9b, then twenty 0x9a challenges at random indexes, each
decrypted (`coastalio_decrypt`: eight rounds of a right rotation, XORed with
the key where its bits are set) and compared with the game's own table. The
cipher is a byte permutation, so the board's answers are found by trying all
256 values.

Port bits: 0 coin reset, 1 attendant, 2 menu (switch test, setup), 5 fire
(left), 6 fire (right). Events: 0x35-0x39 the periscope's position (one of
five optos; with the default setting 0x35 is far right), 0x41-0x43 a coin.
Fire also starts a game; on the continue screen left is yes, right is no.

## Controls

| Cabinet | Keyboard | Gamepad |
| --- | --- | --- |
| Periscope (5 positions) | left / right arrows, A / D | left stick or d-pad |
| Fire (left) | Return, Left Ctrl, 1 | A, X, R1, R2 |
| Fire (right) | Right Ctrl, 2 | B, Y, L1, L2 |
| Coin | 5 | Back |
| Menu | F2 | R3 |
| Attendant | F3 | |
| Quit | Esc | |

The periscope picks one of the five torpedo lanes (the lamps 1-5 under the
picture); the view does not turn. Like the cabinet's handle it stays where it
was left: the arrows and the d-pad step one lane a press, the stick pushed
picks the lane of its fifth of the way across (and keeps it once let go).

The game's own key events are its debugging keys (pause, camera, debug
toggles on the function keys). While the board is open they are dropped and
the keys only reach the board, through SDL's key state. Gamepads come
through the SDL2 under sdl12-compat (game controller layout, all OR'ed).

## Running

Desktop: `scripts/linux/runseawolf.sh` (`GAMES_DIR`, `LIBS32` with the host's
`/usr/lib32` first). Batocera: `roms/arcadepc/Seawolf The Next Mission.squashfs`
(built `mksquashfs ... -comp zstd -b 131072 -all-root -e rw cio.nv`). The
generator's kind is `seawolf` (from the rom's name). It runs
`linuxloader_freebsd ./seawolf` from the rom, with sdl12-compat beside the
linuxloader. Writes go to the squashfs's overlay in `/userdata/saves`.

## Known issues

- `currency_wheel.zmd` is missing from the dump (logged, harmless so far).
- No webcam (`/dev/uvc.*`, player photos), no parallel port (`/dev/ppi0`),
  no cabinet link (BSD socket structures not translated).

## Debugging

- `CIO_TRACE=1`: board commands and events. `CIO_EVENTS=seconds:byte,...`
  forces events (`41` a coin, `35`-`39` the periscope). `CIO_PORT=seconds:bits,...`
  holds port switches from then (`20` fire left, `0` release).
- `FBSD_SHOT=<dir>` / `FBSD_SHOT_PERIOD`: frames as PPM. `FBSD_FPS_LOG=1`:
  frame rate.
- The game's own log: `rw/z4<time>.log`.
