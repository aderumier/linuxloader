# Speed Rider (IGS)

Native support targets Speed Rider (`SR`, IGS 2009, M-109CNC / S-100CNC),
a motorbike racing game by IGS: one seat, a leaning bike with throttle and
brake levers, an IGS036 protection board behind a PLX9030, and an STM32
cabinet controller. Played on the desktop (2026-11-12, user: working 100%):
warning, attract, coins, start, mode / course / bike select, Story races.
Not played on Batocera yet.

## The dump

`games/Speed Rider/` is built from the cabinet's disk,
`e2000_speedrider_m109cnc.chd` (MAME CHD), by `tools/igs-extract.py`, then
completed by hand, in the cabinet's layout:

| Path | Content |
| --- | --- |
| `bin_linux/` | the data partition's (hda3, the cabinet's `/sr/Game/bin_linux`): `SR` (file CRC 0x2770c27e, loader ID 0xdc9fbc3b), the era's Ogre 1.4.9, its plugins, Cg, OIS, the card reader's `libcasmcard.so` |
| `data/` | hda3's `data/`: models, sounds, `zip/*.zipsep` (Ogre's `zipsep` archives), `Ogre.cfg`; `script` and `ui` are its links to `script_hascard/` and `ui_chinese/` |
| `rewrite/` | hda4, the cabinet's `/rewrite`: rankings, ghosts, challenge tables, logs |
| `lib/` | from the disk's root: `libstdc++.so.5`, the X11R6 client libraries (Xaw, Xmu, Xpm, Xt, SM, ICE), GLU, freetype, bz2, the card reader's `libpcsclite.so.0` |
| `firmware/erom.bin` | the board's external ROM, decrypted (not on the disk) |
| `firmware/nvram_sr1.bin` | the board's NVRAM (0x1d00 bytes, settings and calibration; not on the disk) |

The disk's `SR` is a link into a ramfs (`/sr/exec`); the tool rebuilds the
ELF from the root's pieces, as the cabinet's start-up does. It is the file
the earlier TeknoRaven package had, byte for byte, as are all its `data/`
files and libraries but its `libcasmcard.so` (a 22 KB stub in place of the
disk's 102 KB library). That package also added decrypted `zip/*.zip`
copies, a `data/sr1_render/` of GLSL programs listed in its `Resource.cfg`,
a windowed `Ogre.cfg`, and materialised the two links.

Run from `bin_linux/`: `scripts/linux/runsr.sh` (`GAMES_DIR` or `GAME_DIR`;
`LIBS32` for further 32-bit libraries). `build-linux/igs-sr-libs/` may hold
`libglut.so.3` (the loader's) for hosts without a 32-bit freeglut. The game
writes its saves to `/rewrite`, the loader's `../rewrite`; it reads
`Ogre.cfg` (the cabinet's `Full Screen=Yes`) through a copy with full
screen as the loader's configuration has it; Ogre's plugin list
(`PluginFolder=.`) finds the plugins in `bin_linux/` as on the cabinet.

The loader writes the NVRAM back (atomically, every two seconds when it
changed, and at exit). Without a valid NVRAM the game stops on "values not
set: VR calibration, link setting"; the file (from the TeknoRaven package)
has both set.

## Controls

| Keyboard | Cabinet input |
| --- | --- |
| 5 / U | Coin (2 coins a credit, 1 credit a game by default) |
| 1 / I / Space | Start / turbo |
| Left / Right | Lean, and the menus' left/right |
| Up / Down | Throttle / brake (and their switches) |
| F1 / P | Service (a service credit) |
| F2 | Operator test menu |

The desktop gamepad uses its left stick to lean and its triggers for
throttle (RT) and brake (LT). Evdev uses analogue channels 1/2/3 for lean,
throttle and brake. The cabinet has no force feedback: its operator menu
tests inputs and lamps only, and the board's outputs during a race are
lamp bits.

## The board (`src/loader/igs/igsSr1.c`)

The board is Speed Driver 2's (`igsSd2.c`): the firmware runs in the
loader's ARMv5TE interpreter (`igsArm7.c`), mapped at `0x10000000` (also
`0x30000000`), internal SRAM at `0x02000000`, external SRAM at
`0x20000000`, the PC's shared RAM (PLX BAR2) at `0x40000000`. The PLX
library calls and the game's doorbell/command-latch functions are
detoured, and the board runs synchronously at the PLX boundary. The
missing internal ROM is represented by its services (veneers at
`0x10008168..0x1000823c`, 27 services). Unknown services stop the CPU. The
reset state (CPSR `0x53`, banked stacks `0x2001f600..0x2001fe00`) follows
the IGS036 internal ROM, as in [Speed Driver 2](speed-driver-2.md).

### Internal-ROM services

Rebuilt on 2026-12-11 from the EROM's own calls, the game, and IGS's PM2008
internal ROM (which has the three interrupt-controller functions at the same
addresses; its other functions are elsewhere). Addresses are the EROM's call
sites unless marked.

| Service | Meaning | Evidence |
| --- | --- | --- |
| `0x3c` | enable source `r0` | PM2008 IROM `0x3c` (AIC enable) |
| `0xbc` | end of interrupt `r0` | PM2008 IROM `0xbc` (AIC clear + EOI); each handler's last call |
| `0xd4` | source `r0`: mode `r1`, handler `r2` | PM2008 IROM `0xd4` (AIC SMR/SVR); `0x10003986..0x10003a54`: timers 6-8, USART0 4, 0, PC doorbell 3 |
| `0x1628` | timer `r0`: count `r1` of clock `r2` (MCK/2, /8, /32, /128, /1024) | `0x1000397c..0x100039b0`; MCK 65 MHz (`0x3dfd240` at `0x10005ca4`): 3 ms, 15 ms, 258 ms; timer 1 is the main loop's tick (`0x10003bba` sets `0x20000120`) |
| `0x9a4` | no request from the PC yet | main loop `0x10003faa`: idles on the tick until 0 |
| `0x9b0` | the PC's command byte into buffer `r0` | `0x10001bc4`; the game writes the byte (sequence `0x81, 0x83, ...`) to every latch slot before ringing |
| `0x9e8`, `0x9cc` | doorbell interrupt taken | the doorbell handler, `0x10000128` |
| `0xa24` | output latch `r0` (0-7) = `r1` | `0x10001b44..0x10001bec` |
| `0xa08` | ring the PC | `0x10001bf0`, after latch 0; the PC polls |
| `0xd94`, `0xe54` | `r0 / r1`, `r0 % r1` | `0x10005b74`; `0x10005368` (periodic work fires on 0) |
| `0xff4` | random number | `0x1000185c..0x100018d4`: the link's nonce in shared RAM, also taken modulo 100 |
| `0x12a0`, `0x12a8`, `0x12b0`, `0x12b8` | internal-ROM identification: 100, 0, 1, `0x30001` | the firmware's report (`0x10002154`, with its own 109, 0, 1, `0x30001`); the game's check `0x0832c6c1` ("36 Version" must be 100.0.1, else "Version Error!") |
| `0xc9c` | assertion: condition `r0`, file `r1`, line `r2` | `0x10005708` ("UART.C") |
| `0x998`, `0x550`, `0x67c`, `0x154c`, `0xfc8`, `0x1068`, `0x15c0`, `0x15ac`, `0x15f4` | link set-up, GPIO outputs, fatal-error display, start-up, timer housekeeping: no effect needed | call sites in `igsSr1.c`; results unused |

The first version (2026-11-12) took the services' meanings from the user's
Kitsune IGS core 0.1.10. It was rebuilt as above without it; the game's
version check gives the same identification values.

The STM32 is on USART0 (IRQ 4; `igsStm32.c`, shared with
[Speed Rider 2](speed-rider-2.md)). The firmware's handler reads CSR without
IMR, so the transmitter and receiver enables are modelled: TXRDY/TXEMPTY
only while the transmitter is enabled, the reply only once the receiver is
(otherwise the firmware re-sends bytes and loses the reply's first one).
After a two-packet handshake (`55 aa 11` / `aa 55 22`, `66 99 aa` /
`99 66 bb`), each ten-byte command (`0x18`, lamps, byte sum) gets an
eleven-byte reply (`0x44`, decoded at `0x10004782`):

| Bytes | Field |
| --- | --- |
| 1-5 | four 10-bit pots: VR1 lean, VR2 throttle, VR3 brake, VR4 unused |
| 6-7 | coins since the last reply: coin 1 (5 bits), coin 2 (6), coin 3 (2) |
| 8-9 | the 10-bit switch word, active high |
| 10 | byte sum |

The switch word's bits, as the firmware's input printout names them
(`0x10002f14`): 0 start/turbo, 1 left, 2 right, 3 test, 4 service,
5 sensor, 6 down, 7 up. The firmware turns them into key events and
XOR-keyed state words in shared RAM for the PC; it owns credits and the
pots' calibration.

## Graphics

Ogre 1.4.9's GL render system on the host's Mesa. The bike and rider materials (`moto.material`,
`damnit_shader.program`) are Cg programs for vp40/fp40 only: without
NVIDIA's program extensions they drew untextured. As for Speed Driver 3,
`igsNvProgram.c` advertises the extensions to Mesa and rewrites Cg's
NV-option ARB assembly into plain ARB programs; Speed Rider's fragment
programs needed its `SHORT OUTPUT` declarations handled. OIS's joystick
scan is skipped (its evdev structures predate modern kernels; input comes
through the board).

## Debugging

`IGS_TRACE=1` logs switch changes, `=2` adds periodic board status and
the STM32 lamp commands, `=3` service calls and MMIO.
`IGS_SR1_BREAK=address[,...]` prints the registers at up to eight ARM
addresses. `IGS_SHOT=<dir>` / `IGS_SHOT_PERIOD` capture frames,
`IGS_NV_DUMP=<dir>` the compiled programs and their rewrites.

Earlier attempts crashed once in a session (an Ogre `Cannot create GL
vertex buffer` exception, then a segfault at shutdown), before Start
worked; it has not recurred.
