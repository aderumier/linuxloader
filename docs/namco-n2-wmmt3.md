# Namco N2: Wangan Midnight Maximum Tune 3DX+ (and 3)

State on 2026-10-02; car selection rechecked on Mesa 2026-12-15.

## Status

| | Mesa (AMD, desktop) | NVIDIA (Batocera, RTX 2070 SUPER, 590) |
|---|---|---|
| Boot, network check, attract | OK | OK |
| Attract demo and race (track, cars) | OK | OK |
| Car selection: car bodies | OK since 2026-12-15 (was missing: black/transparent) | OK |
| Cards | built-in reader, `cards/` (2026-12-15) | untested |
| Input | keyboard (no config) | keyboard without controller; pads through evdev |
| Picture size | drawn at the window's size (largest 4:3 that fits), 2026-12-15 | untested since (was: 640x480 scaled up) |
| Clock (title screen) | the PC's local time, 2026-12-15 | untested |
| Shifter | sequential (x/c, a pad's L1/R1) or H-pattern (player 2's buttons 1-6), 2026-12-15 | untested |
| Road joint rumble (pad) | hook in, not felt (no pad on the test desktop) | untested |
| Linked play | `LINKED_PLAY`, boots alone through the link check; two cabinets untested | untested |
| Sound | OpenAL Soft (a self-built 32-bit one in `LIBS32`; the system's lacks libsndio) | OK (OpenAL Soft 1.24) |

The export WMMT3 (WM3100) works too (user-tested, 2026-10-02), steering force
feedback included (`namco/namcoFfb.c`). Its dump's `lib/` must hold real
copies of the Boost libraries under their `-1_33_1.so.1.33.1` names: copied
from `libso/`, those are symlinks saved as text files (the target's name),
and the dynamic linker stops on them ("file too short").

## Fixed (uncommitted at the time of writing)

- **Grey, flickering screen (Mesa).** The full-screen effect programs (glow,
  blur, flares, yuv: Cg's vp40) read their texture coordinates as
  `vertex.attrib[8..11]`. NVIDIA aliases generic attributes with the
  conventional ones (2 normal, 3 colour, 8-15 texcoords); Mesa does not, so
  every pixel read texel (0, 0). `aliasAttributes()` in `namcoN2Graphics.c`
  rewrites them to `vertex.texcoord[n]` (etc.) before Mesa sees the program.
- **Unwritten program outputs (Mesa).** `blur.fp` writes only alpha; the
  rewritten NV programs now start their output temporaries at 0, as NVIDIA's
  (`namcoEs1ArbProgram.c`).
- **Crash on Batocera** ("Failed to Map the address", SIGSEGV). The game's
  linked-in NVIDIA nForce OpenAL opens `/dev/dsp` and maps the cabinet's APU
  through it; Batocera has a `/dev/dsp`, the desktop has not. N2 games get
  `/dev/dsp` as absent (`namcoN2RedirectPath`).
- **"Cannot send/receive the ghost data, restart all linked cabinets"**
  (Batocera, 300 s countdown frozen, cannot be skipped). The game hears its own
  multicast announcement (225.0.0.1) on a wired eth0 and links with itself.
  `setsockopt` is interposed: N2 multicast sockets get `IP_MULTICAST_LOOP` 0.
  The interface report also says the link is down for N2 games (the fork's
  `NETWORK_ENABLED 0`; not enough on its own).
- **EmulationStation launch** ("No known game file found"): the launcher's
  game file list now has `main`. The launcher build was also broken by the
  Wheel of Fortune hooks (`rtWofInstall`/`rtWofOverride` now weak).
- **Picture size.** The game draws into a frame (graphics/frameScale, as
  the ES1 portrait games and Raw Thrills ones), scaled to the window at each
  swap. Since 2026-12-15 the frame is the largest 4:3 size that fits the
  window (WIDTH/HEIGHT), not 640x480: `lua_getglobal` answers that size for
  config.lua's `SCREEN_XSIZE`/`SCREEN_YSIZE` (the game then lays out its 2D
  at that size itself), and the race minimap's 88x82 viewport, which stays
  in 640x480 pixels, is scaled during `clMiniMap::draw`. Tested on 3DX+ at
  1440x1080 (menus, cards, race). `NAMCO_N2_CABINET_RESOLUTION=1` keeps the
  cabinet's 640x480.
- **Clock.** The game puts `TZ=UTC` (the cabinet keeps local time as UTC),
  so the title screen showed UTC. For the Wangan titles that `TZ` is
  ignored and `gmtime`/`gmtime_r`/`localtime_r` give the PC's local time,
  `timegm` is `mktime` (libcShared.c, `namcoN2LocalClock()`).
- **Sound.** The game's linked-in nForce OpenAL entry points go to the
  host's OpenAL Soft (`namcoN2Audio.c`, the fork's n2Audio.cpp). Under
  Batocera it needs `XDG_RUNTIME_DIR` (EmulationStation sets it) to reach
  PipeWire.
- **Generator** (rgs repo, deployed): names with "wangan"/"maximum tune" are
  the `driving` kind; with no controller mapped, `INPUT_MODE` 1 (keyboard)
  instead of an empty evdev mode.

- **Controls** (2026-12-15). The cabinet's switches, as Maximum Tune 4's
  (one panel, `namcoEs1Wmmt4Panel`, runs for both): 3 and 4 the shifter
  gate's top and bottom rows, 5 and 6 its left and right columns (gear 1 =
  3+5 ... 6 = 4+6, neutral none; in the test menu the rows move the
  cursor), 9 view change, 10 intrude. The loader's buttons: 3 and 4 shift
  up and down a gear (keyboard x and c), 2 is the view (z), 5 the intrude
  (v). An H-pattern shifter: bind its six gears to `PLAYER_2_BUTTON_1` to
  `PLAYER_2_BUTTON_6` in `[EVDEV]`; a gear is in while its button is held,
  neutral once released, and the sequential buttons go on from there.
- **Road joint rumble** (2026-12-15). On the expressway's joints the
  cabinet's wheel kicks. A pad (not a wheel, which gets the game's own
  force) gets an 80 ms knock each time `yt::SAreaData::CheckGap()` turns
  true while the game has the steering motor powered (a race, not the
  attract demo). `NAMCO_N2_RUMBLE` (0-100, 100; 0 off) and
  `NAMCO_N2_RUMBLE_MS`; `NAMCO_KB_TRACE=1` logs each knock.
- **Linked play** (2026-12-15). `[Network] LINKED_PLAY = 1` (or
  `NAMCO_N2_LINK=1`), every PC in the same /24 with UDP and TCP port 50765
  open, a distinct PCB ID per cabinet in the test menu. The interface is
  `[Network] NIC_NAME` (else the first with an IPv4 address): the game is
  given its address with the link up (`ifconfig.pl`), its own
  `ifconfig eth0` is not applied (the others reach it at its real address),
  and its multicast (225.0.0.1) is sent and joined on that interface,
  without loopback. The boot keeps the game's link check (300 s counted
  down on the start-up screen) instead of the 1 s of a single cabinet.
  Tested alone on the desktop: the link check runs and counts down; two
  PCs not tried.

## Open

### Cards

The card reader on /dev/ttyM2 is the loader's (`namcoN2Card.c`, the Sanwa
CR-S31 protocol): read, write,
eject, dispenser, and the printer's commands, acknowledged but not drawn.
Cards are `cards/*.bin` in the game folder (3 tracks of 69 bytes).
- "Do you have a card?" YES: `cards/card.bin` goes in by itself; without one,
  the question times out as on a cabinet with no card inserted.
- "Buy a card?" YES: the dispenser makes `cards/card.bin` (or a dated name
  beside an existing one), which the game then writes.
- `NAMCO_CARD_TRACE=1` logs the reader's commands.
- Still to do: the printed face (text on the card) as an image.

### Car bodies in car selection (Mesa): fixed

Black or transparent bodies on Mesa, painted on NVIDIA. Rechecked on
2026-12-15 (desktop, Mesa): the bodies are painted in both the maker and the
model lists. Most likely fixed by the paint readback handling
(`glGetCompressedTexImage` size into `igImage::allocateImageMemory`). A queue
for texture calls made off the render thread was tried and removed: no such
call happens up to car selection.

## How the tests were run

- Desktop: `scripts/linux/runwmmt3.sh` (`T=<seconds>`, `GAME=3` for the
  export WMMT3), log in `/tmp/wmmt3.log`. `LIBS32` must hold a 32-bit glut
  (`build-linux/ll32lib`) and a 32-bit OpenAL Soft that loads. Without the
  OpenAL Soft, the game's own nForce OpenAL runs and crashes ("Failed to Map
  the address"). Keys: ↑ gas (also starts a free play game), ←/→ steer. `NAMCO_N2_TRACE=1` logs each
  program's first line and Mesa's errors.
- Batocera, by hand from ssh (EmulationStation does not pass the trace
  variables): in the game folder, `DISPLAY=:0.0`, `LD_LIBRARY_PATH` as the
  generator sets it plus the game's `lib/`, then
  `script -qfc "LD_PRELOAD=<loader>/linuxloader.so /lib/ld-linux.so.2 ./main" /tmp/wmmt3.log`.
- The game folder needs `lib/` with the Boost and Cg libraries of its own
  `libso/` (26 files) and `main` executable.
- The snapshot, call census, program dump and experiments (red outputs, opaque
  bodies, fixed-function switches) were debug code and are removed; they lived
  in `namcoN2Graphics.c` (wrappers on `glDrawArrays`/`glDrawElements`,
  `glProgramLocalParameter4*`, `glCompressedTexImage2D*`, a counting stub per
  GL entry point). Note: the N2 code maps `/tmp/...` into the game folder's
  `tmp/`, so debug output must go elsewhere (e.g. `~/.cache`).
