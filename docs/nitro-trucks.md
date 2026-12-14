# Nitro Trucks (Play Mechanix / Raw Thrills g7)

Nitro Trucks v02.02 (Game Rev 67231, Library Rev 1506), a 64-bit g7 game.
It runs on linuxloader64 like Halo, Centipede and Minecraft.

## Game folder

```
Nitro Trucks/
  g7/atv/game2     the runnable ELF (a clean dump: it has its own relocations)
  g7/atv/game      the envelope original (encrypted, not used)
  g7/atv/data      the game's data
  g7/atv/pmuser    operator settings, audits and the game log
  g7/atv/lib/      libfmod.so.10, libfmodstudio.so.10, libiw.so.30,
                   liblapack.so.3, libblas.so.3, libgfortran.so.5,
                   libquadmath.so.0 (the same set as Minecraft)
```

Start `linuxloader64` from the game folder. It finds `g7/atv/game2`.
The environment prefix is `ATV`.

## What the loader does

All the code is in `src/loader/rawthrills/g7/g7NitroTrucks.c`. The descriptor is in
`g7Games.c`.

- **Imports.** `game2` is a clean ELF, so it has no import table.
  `g7_rt.c` (`wrapOwnImports`) points the game's own GLOB_DAT and
  JUMP_SLOT relocations at the loader's wrappers.
- **Dongle.**
  - The HASP API is detoured.
  - Factory setup is done, the cabinet is type 1, and the region is
    48, the cabinet's own "Country Code" (it shows as "WORLD WIDE").
  - With region 0 the game takes its `chinese/` assets.
  - The game asks for two decrypts, 128 and 64 bytes long. They have no
    answer, and the game plays without them.
- **Code hash.**
  - The game hashes its own code (0x784630, range 0x414890..0x11b3639,
    hashed by 0xb158a0).
  - That hash is the key it decrypts its scene data with.
  - The loader's hooks are inside that range. With them in the hash, the
    scene animations never run:
    - the attract's `transition` scene never raises
      `TRANSITION_OUT_DONE`;
    - AtProc then waits forever, so START never leads to a game.
  - Fix: the hash is computed over a copy of the code read from `game2`, as
    for Minecraft.
  - `game2` has no NOP-patched branches. Its only NOP runs are padding after
    `ret`.
- **Setup wizard.**
  - The wizard is armed at every start (0x5e4480).
  - Its check 0x5e4630 is made to return 0.
  - `ATV_SETUP_WIZARD=1` keeps the wizard.
- **Wheel calibration.**
  - Calibration is the adjustment `WheelCalibration` (floats). Fields:
    steering left, right and middle; throttle least and most; brake least
    and most; and a "still to do" flag at +0x1c.
  - It is filled in for the loader's 0..255 axes when the game flow starts
    (0x4179f0).
  - With that, the calibration screen ("Press TEST to quit") does not come up.
  - The game then applies it (0x416240) straight to the board table's axis
    records (0x18a8dc0 + board * 0x2200 + input * 0x50 + 0xaea8), not through
    the raw-axis lookup 0x630690. So the loader's axes are those records:
    with records of its own, the steering reached the game as an uncalibrated
    0..255 instead of -1..1 (+1 left), and the gas as 0..255 instead of 0..1.
- **Race picture size.**
  - The video mode is [Display] WIDTH x HEIGHT (the command-line parser's
    settings at 0x17e6780, see g7_rt.c), and the HUD and most render
    targets follow it.
  - The race's 3D scene goes into "MainRT" (0x1786940), whose size is data
    in the binary: 1280x720 (+0x24/+0x26, shorts). At any other mode the
    scene sat at 1280x720 in the bottom left corner. The loader gives it
    the mode's size before the game sets it up.
- **Webcam.**
  - The game takes the player's photo (high scores, player tag) with V4L2
    webcams, up to four (`ls -1 /dev/video*`, then YUYV 640x480). The
    test menu has webcam calibration and tests.
  - The descriptor's `.webcam = 1` lets it see the host's `/dev/video*`
    (the other g7 games see none). Without a webcam it starts 0 devices
    and plays as before.
  - `hardware/webcamFlip` (on unless set) draws the picture upside down,
    for the cabinet's camera. The loader answers 0 (0x54ed90 hook), so a
    desktop webcam is upright; `ATV_WEBCAM_FLIP=1` turns it back on.
- **Network.**
  - The game reads eth0's address, mask, MAC and ethtool link.
  - Without eth0 it shows "Networking Error: No IP Address detected".
  - `g7_rt.c` answers those ioctls for every g7 game from the host's own
    network: the interface of the default route (wired or Wifi, whatever
    its name), else the first IPv4 interface that is up and running, else
    192.168.1.2/24. A real eth0 answers itself only when it carries that
    route. A Wifi adapter gets a 1 Gb/s ethtool link.
  - The game never changes the host's network. Its connection manager
    (online play, card reader, Wifi and cell modem) would take interfaces
    down and up, give them static addresses (192.168.128.1NN,
    169.254.0.1), run dhclient/pppd/route and set a deny-all firewall
    (`utils/pm_iptables.sh`), all as root on Batocera. `g7_rt.c` skips those
    commands (`system`, `popen`, `execlp`, `posix_spawn`) and the interface
    and route set ioctls, and logs `g7: network change not run`.
- **Linked cabinets (LAN).**
  - Each cabinet broadcasts on UDP 28001 ([::], `online/gameLanPort`) and
    then talks to the others at their own addresses. Any LAN where
    broadcasts pass works, Wifi included.
  - Each linked cabinet needs its own number (`online/LANCabNumber`,
    default 1). With the same number they never link: the network state
    (0x1cb5da0) stays 3 and the attract raises `NETWORKING_ERROR` every
    frame. The test menu sets it, or `[Network] CABINET_NUMBER = 1..8` in
    linuxloader.ini (`ATV_CABINET_NUMBER`) sets it over the saved value.
  - Tested with two copies in separate network namespaces over a veth
    pair (10.77.0.1 / 10.77.0.2): numbers 1 and 2 link
    (`NETWORKING_CONNECT` only).

## Cabinet inputs

The RIO records are kept as raw ids 0x239..0x298 and the cabinet aliases them:

| raw | logical | use |
|-----|---------|-----|
| 0x239 | 0x256, 0x2a1 (and 0x287, aliased by the loader) | TEST (diag) |
| 0x23a | 0x288, 0x2a2 | SERVICE |
| 0x23b / 0x23c | 0x254 / 0x255 | volume up / down |
| 0x23d / 0x23e / 0x23f | 0x257 / 0x258 / 0x25a | coins |
| 0x240 | 0x24e, 0x2a1 | START |
| 0x24a (axis) | 0x2d7 | steering |
| 0x24b (axis) | 0x2d8 | gas pedal |
| 0x24c | 0x2da | brake (held: full brake) |

Axis readings go in through the game's own axis input, 0x62e5e0. That
function keeps the raw value at +0xc. It also stores the calibrated value at
+4, the field the RAM check reads.

**RAM.** In a race START is the RAM button: the `RAM READY!` banner's hand
points at it, and a press turns it into `RAM_PRESSED`. The loader's RAM keys
press START too.

A double tap of the gas pedal also rams: the states at 0x44aaeb are let go,
floored, let go, floored, the pedal crossing its half each time.

**Force feedback.** The wheel's motor is set by 0x4b1e40(motor, force), with
force from -1 to 1. The game turns it into a direction and a 0..255 strength
for the I/O board's motor output (0x6443b0). The loader replaces that
function: the force goes to the steering device's force feedback, or else to
the first device with force feedback. Positive pulls to the left, the same
convention as `evdevFfbConstant`: with the wheel turned left (+1) the game
asks for -1. Only a wheel (FF_CONSTANT) gets it as a constant force.

A pad rumbles instead with the force's fast changes. Most of the force is
the centering against the steering (about 0.2 straight, 1 at full lock), so
as a rumble level, as the Windows loader plays Dirty Drivin', it would buzz
at every turn. Once a frame, the force's distance from its own average
(about 150 ms) times 2.5 is the strong motor's level, falling back over
about 100 ms: walls, landings, rams and rough ground.

**Test menu.** It scrolls with the volume buttons (- / +). While `DiagProc`
runs, the up/down arrows, W/S and the pad's d-pad scroll too.

### Keys and pads

| input | keyboard | pad |
|-------|----------|-----|
| steer | ← → / A D | left stick / wheel (ABS_X) |
| gas | ↑ / W | R2 (ABS_GAS, else ABS_RZ), or Y |
| brake | ↓ / S / Space | L2 (ABS_BRAKE, else ABS_Z), or B |
| RAM (= START) | R, 1 / Enter | X, R1, A, START |
| START | 1 / Enter | A, START |
| coin | 5 | SELECT |
| TEST | F2 | R3 |
| SERVICE | 9 | L3 |
| volume | - / + | |

## Test switches

- `ATV_PRESS="<in>@<s>[:<held>],..."`: scripted inputs for headless runs.
  - 0..6 are TEST, SERVICE, vol+, vol-, coin, START and brake.
  - 7 is gas, 8/9 are full lock left/right, 10 is RAM.
  - Example of a full race:
    `4@26,4@27,5@36:0.5,5@44,5@50,5@56,5@62,7@66:25,10@80:0.3`.
- `ATV_TRACE_INPUTS=1` logs:
  - the aliases;
  - the running procs and every proc launched;
  - every event raised (0x4ad330);
  - the steering and throttle records.
- `ATV_REGION`, `ATV_CABINET_TYPE`, `ATV_FACTORY_SETUP` and `ATV_SERIAL_NO`
  override the dongle identity.

## Notes

- The game runs `utils/cm6206_reset_dac.sh` through `system()`. The path,
  mapped into the game folder, breaks on the space in "Nitro Trucks", so the
  script does not run. It only resets the cabinet's USB sound card.
- Every run logs `c er from d! Stored c (0) does not match data c (...)`.
  The game plays with it.
