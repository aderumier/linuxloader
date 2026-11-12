# Speed Driver 2 (IGS, 2007)

Native Linux support targets the supplied M207CNC executable and decrypted
S207CNC external firmware. The original executable and ROM remain unchanged.
The loader runs the firmware, including its game flow and car physics, using
its ARMv5TE interpreter and a compatibility implementation of the missing
internal-ROM services. No Kitsune or TeknoRaven process is needed at runtime.

## Running

Build with `cmake -S . -B build-linux` and
`cmake --build build-linux --parallel 4`, then:

```sh
GAMES_DIR="$PWD/games" \
LIBS32=/usr/lib32:/home/aderumier/code/jp-native/lib32 \
  scripts/linux/runsd2.sh
```

`GAME_DIR` overrides the complete game directory. It should contain `sd2`,
`data/`, `lib_extra/`, and `roms/sd2_eprom.bin` (512 KiB). The launcher
recognises the original executable (file CRC `8f4020d5`, code ID `2602638a`).
It stages a temporary copy with `/lib/libcasmcard.so` resolved by SONAME,
executes it through the host's 32-bit linker, and removes it on normal exit.
The script also stages a GLU symlink that an archive flattened. Cabinet
`/data` and `//data` paths resolve inside the game directory; bookkeeping
and operator settings use the game's own files there.

### The dump

`games/Speed Driver 2` is built from the cabinet's disk,
`e2000_speeddriver2.chd` (MAME CHD), by `tools/igs-extract.py`, then
completed by hand:

- `sd2`, `io.inf`, `data/`: the data partition (hda3, the cabinet's
  `/race/linux`). The disk's `sd2` is a link into a ramfs (`/race/exec`); the
  tool rebuilds the ELF from the root's `/lib/libc1.so`..`libc9.so` as
  `/etc/rc.d/rc4.d` does, with the 1 KiB head from hda1 sector `0x1be9`.
  The `/lib/libcasmcard.so` path is restored in the dump's copy (the tool
  writes the soname), so `sd2` is the original file, byte for byte.
- `data/*.bin`, `data/*.rpd`: hda4 (the cabinet's `/data`: settings,
  bookkeeping, ranking, 27 replays), merged into `data/` (no name clashes).
- `lib_extra/`: from the disk's root: `libcasmcard.so` and
  `libpcsclite.so.0` (card reader), `libGLU.so.1`, `libstdc++.so.5` and
  `libncurses.so.5`.
- `roms/sd2_eprom.bin`: the board's external ROM, decrypted (not on
  the disk).

The earlier TeknoRaven-sourced dump (file CRC `2593d7f6`) differed from the
original `sd2` only by 23 bytes at `0x080bd7a6`: the previous menu entry's
pointer (`table + index * 0x2c0`, index -1 before the first choice) made NULL
for a negative index. The original only reads that stray entry's `+0x44`
word, before the table; it plays through selection and races unchanged
(two credits, two races, headless, 2026-12-13).

Dependencies include 32-bit SDL 1.2 / sdl12-compat and OpenGL; the legacy
C++ and curses libraries come from the dump's `lib_extra/`. Set `LIBS32` to
additional library directories. `build-linux/igs-sd2-libs/`, which the
script also searches, holds local copies from earlier dumps. Do not add an
old runtime's entire libc directory to the library path.

## Controls

| Keyboard | Cabinet input |
| --- | --- |
| 5 / U | Coin |
| 1 / I | Start / confirm |
| Left / Right | Steering / menu selection |
| Up / Down | Accelerator / brake |
| Space | Turbo |
| Z | View |
| C / V | Gear up / down |
| F1 / P | Service coin |
| F2 | Operator test menu |

The desktop gamepad uses its left stick, trigger pedals and the shared
button mappings. Evdev uses analogue channels 1/2/3 for steering,
accelerator and brake, with the shared start/service/test/button mappings.
Physical gamepads and wheels remain untested. Digital controls enter the
firmware through the PC switch words (the cabinet's `io.inf` indices);
analogue controls enter its serial receive buffer, with the original packet
checksum, decoding, debounce and calibration retained. Keyboard Left/Right
also feed the firmware's digital wheel inputs (io.inf indices 58/22), which
the selection menus require. Physical cards and LAN are not implemented.

Force feedback uses the firmware's outgoing I/O-board motor packets and
the shared evdev backend: constant force on a wheel, or rumble on a pad.
The motor byte contains enable/direction flags and a bit-reversed six-bit
magnitude; the firmware supplies the mixed steering and road effects.
Packets are checked for length and checksum, and normal shutdown stops
the motor. With evdev input, FFB follows the device assigned to steering;
otherwise it uses the first FFB-capable device. Set `IGS_FFB_TRACE=1` to
log changes in the motor output.

Menus use the accelerator (Up) to confirm team, car, transmission and
mode/course choices. Start confirms the card prompt; choose the no-card
option to play without a card reader. A coin during the initial warning or
logo may be ignored; insert after the title screen appears.

## Implementation

`src/loader/igs/igsSd2.c` implements SD2's PLX9030 boundary and board. The
PC's mapped BAR2 is 128 KiB shared RAM; BAR3 contains its command writes.
The board's command output is a separate latch: PC writes must not change
the last reply. Each exchange has two sequence increments, with bit 7 set;
publication updates both the output latch and shared offset `0x3000`.

The firmware is mapped at `0x10000000` (also `0x30000000`), internal SRAM
at `0x02000000`, external SRAM at `0x20000000`, and shared RAM at
`0x40000000`. The bootstrap starts at `0x10000000` with CPSR `0x53` and
the banked stacks the IGS036 internal ROM sets up (Percussion Master 2008's
dump, `0x280c..0x2848`): IRQ `0x2001fa00`, FIQ `0x2001f800`, abort
`0x2001fc00`, undefined `0x2001fe00`, SVC `0x2001f600`. The internal ROM
itself is not run.

### Internal-ROM services

The EROM's veneers at `0x1003050c..0x100305fc` (`ldr pc, [pc, #-4]`, then
the service's address: readable in a hex dump) name 31 services of the
missing internal ROM. Each was worked out from its call sites in the EROM,
the game's checks and runs of the loader; unknown services stop the CPU.

| Service | Meaning | Evidence |
| --- | --- | --- |
| `0x144` | end of interrupt `r0` | last call of every handler, with its source, before `subs pc, lr, #4` (`0x10000058`...) |
| `0x15c`, `0xc4` | register handler `r2` (priority `r1`) for source `r0`; enable it | `0x1000ea5a..0x1000eb4a`: IRQ 6, 7 (timers), 4, 5 (USARTs), 3 (doorbell) |
| `0x134c` | timer `r0`: period `r1` of clock `r2` | `0x1000ea50`; clocks MCK/2, /8, /32, /128, /1024 (Atmel timer), MCK 65 MHz from the EROM's baud computation (`0x3dfd240`, `0x1000e7fc`) |
| `0x12e4`, `0x12d0`, `0x1318` | timer housekeeping | timer handlers, results unused |
| `0x244`, `0x228` | doorbell housekeeping | doorbell handler, results unused |
| `0x200` | no PC request yet | the EROM blinks GPIO bit 0 until it is 0, then enters its main loop (`0x1000e126`) |
| `0x1410`, `0x142c`, `0x1448` | link reset | on entering the main loop (`0x10003024`), results unused |
| `0x20c` | the PC's command latch into `r0`'s buffer | `0x10003704`: `buffer[0] & 0xff` |
| `0x280`, `0x264` | command latch `r0` = `r1`; notify the PC | start-up writes ports 0-7; `0x10003714` publishes port 0, then notifies |
| `0x4b0`, `0x500` | read / write output port `r0` | read-modify-write of bit 13 (`0x1000323c`, `0x10003288`) and bits 3-6 (`0x1000029c`). Not the EROM's own GPIO shadow at `0x0200002c` (its byte latch at `0x50000000`, `0x1000e130`) |
| `0xb10`, `0xbd0` | `r0 / r1`, `r0 % r1` | baud divisor (`0x1000e7fe`); periodic counters compared with 0 (`0x10013f00`) |
| `0xd70` | a random number | taken modulo 26, 14... (`0x100179c0`, `0x1001cc62`) |
| `0x14e0` | `assert(r0)`, `r1` the file, `r2` the line | `"UART.C"`, `0x1000e3ae` |
| `0x1514`, `0x151c`, `0x1524` | 1, 1, 200 | the EROM stops otherwise (`0x1000ec34`); the game checks them too (`0x080adf92`) |
| `0x150c` | 207 | the game requires it in the hundreds of its own version and the EROM's, 207 (`0x080adf92`) |
| `0x152c`, `0x1f4`, `0xd44`, `0xde4`, `0x13ec` | (0) | results unused or not checked |

The EROM writes the PC's reply sequence to shared RAM `0x3000` itself
(`0x100098bc`); the game waits for it there and on latch port 0
(`0x08110352`). IRQ 3 handles the PC doorbell; IRQs 6 and 7 run the
firmware's timers. CPU execution is synchronous at the PLX boundary,
avoiding concurrent PC/ARM writes to the shared window.

`IGS_TRACE=1` logs switch changes, `=2` adds periodic board/sequence status,
and `=3` includes service calls and MMIO. `IGS_SHOT=<directory>` saves
frames using the shared IGS capture path. `IGS_SHOT_PERIOD` controls the
capture interval in seconds.

## Validation

Verified on the desktop host through headless Gamescope/Mesa: warning,
logos, animated title, coins/start, no-card play, team/car/transmission and
story selection, then a rendered race. Accelerator reached 113 km/h and
turbo reached 184 km/h. The run completed more than three minutes without
an ARM halt or game crash. A follow-up run verified keyboard Right changes
Future Driver to Sirius and Left changes it back. A virtual evdev FFB wheel
received changing positive/negative constant forces during a race, plus
zero-force commands. Physical wheel feel remains untested.
Race steering was confirmed by the user; braking, the operator menu, audio,
physical controllers and Batocera still need playtesting. Test runs use
`/tmp/linuxloader-sd2-test`, leaving the supplied dump unchanged. Logs and
captures are in `/tmp/linuxloader-sd2-race.log` and
`/tmp/linuxloader-sd2-race-shots/`.

The standalone regression check uses the supplied firmware without
redistributing it:

```sh
cc -O2 -ffunction-sections -fdata-sections \
  -Isrc/SDL3 -Isrc/minhook/include \
  tools/tests/igs-sd2.c src/loader/igs/igsArm7.c \
  -Wl,--gc-sections -o /tmp/igs-sd2-check
/tmp/igs-sd2-check 'games/Speed Driver 2/roms/sd2_eprom.bin'
```

It checks boot, mask-ROM service ABI/interworking, directional latches,
timer interrupts, all 256 motor-byte values, packet checksum rejection,
motor shutdown, 140 real firmware exchanges including sequence wrap, and
rejection of unknown internal-ROM services. The final rejection deliberately
prints an error before reporting success.

The first version of the service layer (2026-11-12) took the services'
meanings from the user's Kitsune IGS core 0.1.10 (`Sd2EromBoard`,
`0x387ab0`) and TeknoRaven's `core.igs.win-x86-0.9.879.zip` (TeknoRaven.dll
SHA-256 `3f6fab804a708766f658338396af589e70d99dfec6fb5c69f2edc099af0e3478`)
as references. On 2026-12-11 it was rebuilt from the EROM, the game and
IGS's PM2008 internal ROM alone (the table above); neither is used now.
The supplied SD2 shim's named input handlers also establish the PC switch
indices. REA/Hopper inspection of the original executable identifies the
PLX initialisation at `0x0810fe68`; ordinary disassembly and measured game
runs establish the remaining implementation details.
