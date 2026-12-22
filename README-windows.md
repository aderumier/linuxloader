# Linux Loader for Windows: Raw Thrills games

This fork (branch `rawthrills-windows`) runs the PC-based Raw Thrills arcade
games on Windows. `linuxloader.exe` loads the game's Linux executable into its
own process, so no Linux, Wine or virtual machine is needed.

Tested on Windows: Cruis'n Blast (v1.25), Jurassic Park, The Walking Dead,
Big Buck HD Wild (v08.29 and v08.40) and Big Buck Safari, and the 64-bit
Centipede Chaos, Halo: Fireteam Raven and Minecraft Dungeons Arcade, run by
`linuxloader64.exe`. The
Gaelco games (Tokyo Cop, Ring Riders, Gaelco Championship Tuning Race) run
too; Ring Riders' and Tuning Race's dumps are the cabinet's whole disk, the
game in `home\joc2001\<game>\salidas`.

## Install

Unzip the release anywhere, keep `ll-deps` next to `linuxloader.exe` (and
`ll-deps64` next to `linuxloader64.exe`), and put each game in a `games`
folder next to it, under the name its `.bat` uses:

```
linuxloader\
  linuxloader.exe
  ll-deps\
  linuxloader64.exe
  ll-deps64\
  run-centipede.bat games\Centipede Chaos\
  run-halo.bat      games\Halo Fireteam Raven\
  run-minecraft.bat games\Minecraft Dungeons Arcade\
  run-mcoc.bat      games\Marvel Contest of Champions\
  setup-wheel.bat
  run-cb.bat        games\Cruis'n Blast\
  run-jp.bat        games\Jurassic Park\
  run-twd.bat       games\The Walking Dead\
  run-bbhd.bat      games\Big Buck HD Wild\
  run-bbhd840.bat   games\Big Buck HD Wild 8.40\
  run-bbhr.bat      games\Big Buck Hunter Reloaded\
  run-bbs.bat       games\Big Buck Safari\
  run-mono.bat      games\Monopoly Arcade\
  run-tc.bat        games\Tokyo Cop\
  run-rr.bat        games\Ring Riders\ (the whole disk)
  run-gctr.bat      games\Gaelco Championship Tuning Race\ (the whole disk)
  run-ttg.bat       games\Target - Terror Gold\
  run-wof.bat       games\Wheel of Fortune\
  run-dond.bat      games\Deal or No Deal\
  run-donddlx.bat   games\Deal or No Deal Deluxe\
  run-dondlxuk.bat  games\Deal or No Deal Deluxe UK\
  run-galaga.bat    games\Galaga Assault\
  run-pmcm.bat      games\Pac-Man Chomp Mania\
  run-wlpm.bat      games\World's Largest Pac-Man\
  run-sif.bat       games\Space Invaders Frenzy\
  run-sd3.bat       games\Speed Driver 3\ (game\ and data\)
  run-*.bat         the other IGS games: see IGS games
  run-army.bat, run-bowl.bat, run-occ.bat, run-ggs.bat, run-sky.bat,
  run-act.bat, run-puckoff.bat
                    more arcade PC games: see Other arcade PC games
  run-pinkpanther.bat games\Pink Panther Jewel Heist\
  run-tippin.bat    games\Tippin Bloks\
  run-bbhpro.bat    games\Big Buck Hunter Pro\
  run-aa.bat        games\Aliens Armageddon\
  run-dj.bat        games\Doodle Jump\
  run-gb.bat        games\Ghostbusters Arcade\
  run-sbb.bat       games\SpongeBob SquarePants Bikini Bottom Bowling\
  run-t4.bat        games\Terminator Salvation\
  run-nerf.bat      games\Nerf Arcade\ (with nerf\Nerf.exe, nerfwin.dll)
  run-mgp.bat       games\MotoGP\
  run-ab.bat        games\Angry Birds Arcade\
  run-sb3.bat       games\Super Bikes 3\ (with sb3\fnfmega.exe, sb3win.dll)
  examples\linuxloader.ini
```

Copy `examples\linuxloader.ini` (full screen at the screen's resolution, every
other setting listed, commented out, with its default; see Settings) next to
`linuxloader.exe` once: it is kept out of the way so that unzipping a new
release does not overwrite your settings. Every `.bat` file uses
`linuxloader.ini`. Without it, a game starts with a `linuxloader.ini` in its
own folder if there is one, else with the defaults (a window, at the game's own
size).

The `.bat` files take their paths from their own folder (`%~dp0`), so the
folder can be moved:

```bat
@echo off
cd /d "%~dp0games\Jurassic Park"
"%~dp0linuxloader.exe" -c "%~dp0linuxloader.ini" -g "%~dp0games\Jurassic Park" > "%~dp0jp-run.log" 2>&1
```

`-c` is the settings file, `-g` the game's folder, and the output goes to
`jp-run.log`. The loader's log is off by default; when something does not work,
turn it on in the settings file and look there first:

```
[System]
DEBUG_MSGS=1
```

Esc or Alt+F4 quits. In the `.ini` files, a comment (`;` or `#`) must be on a
line of its own.

## Settings

`examples\linuxloader.ini` lists them all; a line starting with `;` is off
(remove the `;` to use it), and the value shown there is the default.

### Display

```ini
[Display]
; 0: a window
FULLSCREEN = 1
; the game's resolution
;WIDTH = 1920
;HEIGHT = 1080
; 0: stretched to the window or screen; 1: the game's shape, with black bars
;KEEP_ASPECT_RATIO = 1
```

Without `WIDTH` and `HEIGHT`, full screen draws the games at the screen's
resolution (its display mode, whatever Windows' scaling), and a window at the
game's own size (640x480 for most, 1920x1080 for Cruis'n Blast). Set them to
draw at another size, for example a lower one on a slow graphics card. The
light gun border's settings are under Light guns.

### Sound

```ini
[Sound]
; the 64-bit games' master level in percent (empty: the game's own; 40 for
; Minecraft, which is mixed loud)
;VOLUME =
; 1: a game's surround sound as is (Nitro Trucks' 5.1), for surround
; speakers; 0: mixed down to stereo
;SURROUND = 0
```

### Others

```ini
[Network]
; Nitro Trucks: the cabinet's number in a linked game, 1 to 8
;CABINET_NUMBER =

[System]
; 1: the loader's log, in the -run.log file the .bat writes
;DEBUG_MSGS = 0
```

`[Input]` (two light guns) is under Light guns, the wheel's own settings
under Wheel.

## Light guns

A mouse over the game's window is player 1's gun (left button the trigger,
right button the second button). **Two guns** are read each on its own
through Windows Raw Input, by default:

```ini
[Input]
; default 1; 0: the Windows cursor only, player 1's gun
ENABLE_RAW_GUNS = 1
; optional: which gun is which player, see below
;PLAYER_1_GUN = VID_16C0&PID_0F01
;PLAYER_2_GUN = VID_16C0&PID_0F39

[Display]
; the white border Sinden guns track: AUTO (the default, also when the line
; is missing) draws it in the light gun games only, when a Sinden gun is
; plugged in at game start; 1 always, 0 never
BORDER_ENABLED = AUTO
; its thickness, in % of the screen (default 2)
WHITE_BORDER_PERCENTAGE = 2
; a black edge around it (default 0)
BLACK_BORDER_PERCENTAGE = 0

[CrossHairs]
; 1: a crosshair at each gun's aim, in Big Buck HD Wild v08.40 and Big Buck
; Hunter Reloaded (default 0): the game folder's P1.png and P2.png if there
; are, else a ring and a cross (player 1 blue, player 2 red)
ENABLE_CROSSHAIRS = 0
; optional: other pictures, from the game folder when relative
;P1_CROSSHAIR_PATH =
;P2_CROSSHAIR_PATH =
; their size, in pixels of a 1280x960 screen (default 64)
;CUSTOM_CROSSHAIRS_WIDTH = 64
;CUSTOM_CROSSHAIRS_HEIGHT = 64
```

- The guns must be in **mouse mode with absolute positioning** (GUN4IR, Sinden).
  For Sinden, `Lightgun.exe` must be running.
- Set each gun's Start button to keyboard `1` (P1) or `2` (P2). With raw
  guns enabled, short Start taps are retained until the next input poll.
- Without `PLAYER_n_GUN`, the guns are the first two mice that report absolute
  positions, sorted by device name, so each gun keeps its player from one start
  to the next. A desktop mouse or touchpad is ignored. A gun counts once it has
  pointed at the screen; until both have, the Windows cursor is player 1's gun.
- To choose which gun is which player, look for the mice listed at startup in
  the log (`DEBUG_MSGS=1`):

  ```
  Desktop input: mouse 1: \\?\HID#VID_16C0&PID_0F01&MI_02&Col02#...
  Desktop input: mouse 2: \\?\HID#VID_16C0&PID_0F39&MI_02&Col02#...
  ```

  and give each player a part of its gun's name: `VID_xxxx&PID_yyyy` when the
  two guns have different ids, the whole name for two identical guns (it holds
  the USB port).

  ```ini
  PLAYER_1_GUN = VID_16C0&PID_0F01
  PLAYER_2_GUN = VID_16C0&PID_0F39
  ```

Two guns are tested with Jurassic Park (two Sindens). Big Buck HD Wild reads
its guns the same way and should work too, untested.

## Wheel

Cruis'n Blast reads a wheel and its pedals with force feedback, and without a
wheel the first gamepad (left stick steers, right trigger gas, left trigger
brake). A wheel with a Logitech PRO Racing Wheel's axes works without setup.

For any other wheel, or to use its buttons, close the game and run
`setup-wheel.bat` once. It asks you to move each control, finds the force's
direction, then asks for each button of a standard pad (Enter skips one). The
result is used by all the games, in `%LOCALAPPDATA%\linuxloader\wheel.ini`:

```ini
[Driving]
Steer = JOY0_AXIS_0
Gas = JOY0_AXIS_3
; _INVERTED reverses an axis
Brake = JOY0_AXIS_4_INVERTED

[Config]
Wheel_Setup = 1
; 1 if the force pulls the wrong way
Wheel_FFB_Inverted = 0
Wheel_SDL_Mapping = <written by setup-wheel.bat>

; A B X Y Start Select L1 R1 L2 R2 L3 R3 Up Down Left Right:
; JOY0_BUTTON_<n>, JOY0_HAT<n>_<UP|DOWN|LEFT|RIGHT> or NONE
[Buttons]
A = JOY0_BUTTON_0
Start = JOY0_BUTTON_9
Up = JOY0_HAT0_UP
L2 = NONE
```

Each game gives the buttons the meaning it gives a gamepad's. Without
`wheel.ini`, the axes come from `controls.ini` in the game's folder.
`Wheel_SDL_Mapping` makes the wheel a gamepad for the Lindbergh games: run
`setup-wheel.bat` again rather than editing only `[Buttons]`.

## Centipede Chaos

`linuxloader64.exe` runs the 64-bit g7 games; Centipede Chaos (v01.11) is the
one done so far. Its folder is the cabinet's `pm` folder: `g7\centipede\game2`
(the dump of `game`) and the dongle's recorded answers in `g7\dump`.
`run-centipede.bat` uses `linuxloader.ini`: with `FULLSCREEN = 1` the game
renders at `WIDTH` x `HEIGHT` (at most the screen's, the screen's by default),
scaled to the screen; with `FULLSCREEN = 0` it is a 1280x720 window.

Keys: 5, 6, 7 coins, 1, 2, 3 start; player 1 the arrows and Space (or left
Ctrl), player 2 D, G, R, F and A, player 3 J, L, I, K and right Ctrl; F2 held a
second opens the test menu, F1 is service, Page Up/Down the volume. XInput
pads are players 1 to 3: the left stick or the D-pad, A/B/X/Y the button,
Start, Back a coin, the right stick's click the test button, the left's
service. Esc or Alt+F4 quits.

## Halo: Fireteam Raven

Run by `linuxloader64.exe` too (v03.11). Its folder holds
`game` (the dump), `game.orig` (the original, which the file check hashes),
`lib`, `data`, `eFileMaps` and the dongle's recorded answers in `dump`.
`run-halo.bat` uses `linuxloader.ini`: `FULLSCREEN = 1` is full screen at
`WIDTH` x `HEIGHT` (the screen's by default), `FULLSCREEN = 0` a window.
The cabinet is the 4 player one; the environment variable
`HALO_CABINET_TYPE=4` (or 8) makes it a 2 player one.

The mouse is player 1's gun: left button the trigger, right reload, middle
the action button. Keys: 5, 6, 7, 8 coins, 1 to 4 start (also I and O for
players 1 and 2); F2 test, F1 service, Up/Down the volume. XInput pads are
players 1 to 4, each aiming its gun with the sticks (or the D-pad): right
trigger or A fires, left trigger, X or LB reload, B, Y or RB the action,
Start, Back a coin, the right stick's click test, the left's service. Player
1's pad takes the gun when its stick moves, the mouse when it moves.

## Minecraft Dungeons Arcade

Run by `linuxloader64.exe` (v05.00, the dump `gamedump.exec`). Its
folder is the game's one with `lib`, `data`, `pmuser` and `dump`: the dongle's
recorded answers, `dongle_memory.bin` (the cards it may dispense) and the card
art in `dump\binder_art`. The folder must be writable (the game keeps its log
and settings in `pmuser`). `run-minecraft.bat` uses `linuxloader.ini`:
`FULLSCREEN = 1` renders at `WIDTH` x `HEIGHT` (the screen's by default),
`[Sound] VOLUME` the level in percent (40 by default: the game is mixed loud).

Four players, MAME's keys: player 1 the arrows and left Ctrl, left Alt, Space,
player 2 R, F, D, G and A, S, Q, player 3 I, K, J, L and right Ctrl, right
Shift, Enter, player 4 the keypad's 8, 2, 4, 6 and 0, `.`, `+`; 1 to 4 start,
5 or 6 coins for players 1 and 2, 7 or 8 for 3 and 4; F2 test, F1 or 9
service. XInput pads are players 1 to 4: the left stick or the D-pad, A, B
and X (or Y) the three buttons, Start.

The cabinet scans paper cards with webcams; here F3 to F6 (or Select+Start on
a pad) open a card binder for player 1 to 4: arrows pick, Space takes a card
into the hand, Q/E change the kind, Enter scans the hand, Backspace closes (on
a pad: A, LB/RB, Start, B). Esc or Alt+F4 quits the game.

## Marvel Contest of Champions

A Unity game: its Linux dump runs on Unity's own Windows player of the same
version (2021.3.23f1), from the same folder, which still runs on Linux. The
folder needs, beside the Linux files:

- `mcoc2.exe` and `mcocwin.dll`, from this release's `mcoc` folder;
- `UnityPlayer.dll` and `MonoBleedingEdge\`, Unity's Windows player, and
  `mcoc2_Data\Managed_win32\`, the Windows builds of Mono's libraries the game
  ships. They are Unity's, not in this release: `tools/mcoc-add-windows.sh`
  (on Linux) downloads them from Unity and adds them, with the two files
  above, to a game folder.

`run-mcoc.bat` uses `linuxloader.ini` (`[Display]` `WIDTH`, `HEIGHT`,
`FULLSCREEN`); the log is `mcocwin.log` in the game's folder, Unity's in
`rt_data\unity.log`. The game draws with OpenGL.

Keys, MAME's: player 1 the arrows and left Ctrl, left Alt, Space, left Shift
(light, medium, heavy, special attack), player 2 R, F, D, G and A, S, Q, W;
1 and 2 start, 5 and 6 coins, F2 test, 9 service, Page Up/Down the volume.
XInput pads 1 and 2: the left stick or the D-pad, X light, Y medium, B heavy,
A special, Start, Back a coin; pad 1's shoulders the volume. No webcam yet:
on the scan screen, the stick left/right picks a champion and down opens the
card binder. Esc or Alt+F4 quits.

## Superbikes 3

Its dump has Unity's 32-bit Windows player (2018.4.3f1) with a JConfig/BepInEx
setup; the loader runs it with its own launcher and the cabinet's plugins
instead. Copy this release's `sb3\fnfmega.exe` and `sb3\sb3win.dll` into the
game's folder, over its `fnfmega.exe` (keep a copy if you want JConfig back);
`winhttp.dll` (BepInEx) can stay, it is turned off.

`run-sb3.bat` uses `linuxloader.ini` (`[Display]` `WIDTH`, `HEIGHT`,
`FULLSCREEN`); the log is `sb3win.log` in the game's folder, Unity's in
`%USERPROFILE%\AppData\LocalLow\Unknown Vendor\Unknown Unity Application`.
The game draws with OpenGL.

Keys: 5 coin, Enter or S start, the arrows ride (left/right lean, up the
throttle, down the brake), V view, T music, F2 test, F1 service, Page Up/Down
the volume. A wheel set up with `setup-wheel.bat` steers, throttles and brakes,
with force feedback; else gamepad 1: the left stick or D-pad leans, RT
throttles, LT brakes, Start or A starts, Back a coin, B view, Y music, the
shoulders the volume. Esc or Alt+F4 quits.

Wheel of Fortune: the gamepad's left stick spins the wheel (further means
faster), D-pad left/right moves through menus, A or Start presses the cabinet's
push button, and Back adds a coin. D-pad up/down controls volume.

Deal or No Deal (all three versions): Back adds a coin, Start starts, the
left stick moves the case-selection crosshair, A picks a case, X is Deal,
B is No Deal, and Y is Double Deal. D-pad up/down controls volume.

## Nerf Arcade

Copy this release's `nerf\Nerf.exe` and `nerf\nerfwin.dll` into the game
folder, replacing its launcher. Keep the dump's Unity 2018.2.21f1 Windows
`UnityPlayer.dll`, `MonoBleedingEdge\`, and `Nerf_Data\`. Start with
`run-nerf.bat`: `linuxloader.exe` sees the launcher in the game folder and
starts it with the same settings file (Marvel's `mcoc2.exe` and Super Bikes
3's `fnfmega.exe` start the same way). Its log is `nerfwin.log` in the game
folder.

The mouse aims player 1; left fires and right presses the shoulder button.
Two light guns (`[Input] ENABLE_RAW_GUNS`, on by default) aim and fire for
players 1 and 2, chosen as for the other games (`PLAYER_1_GUN`, `PLAYER_2_GUN`), and
the white border the Sinden guns track is drawn when one is plugged in
(`[Display] BORDER_ENABLED`, AUTO by default).
Each player's fire also starts or joins them. 5/6 add coins, 1/2 start, F2
opens test, F1 is service, and Page Up/Down controls volume. The first two
gamepads move their aim with the left stick, A or RT fires, B presses the
shoulder button, Start starts, and Back adds a coin. Esc or Alt+F4 exits.
Nerf uses a 1920x1080 canvas for its aim and shots.

## MotoGP

`run-mgp.bat` starts MotoGP. Keep the whole dump, including its `lib\` and
`hasp\` folders. The first gamepad's left stick leans the bike, the right
trigger is the throttle and the left trigger the brake; a wheel set up with
`setup-wheel.bat` steers and brakes the same way. On the keyboard, Left/Right
lean, Up accelerates and Down brakes (held keys override the pad). 1 or
Start starts and enters the menus' choices, 5/6 add coins, F2 opens test, F1
is service, and Page Up/Down are the volume buttons, which also move through
the test menu. The numeric keypad is the cabinet's keypad.

## Angry Birds Arcade

`run-ab.bat` starts Angry Birds Arcade. Keep the whole dump, including its
`lib\` and `hasp\` folders. The cabinet's slingshot fires balls at a touch
frame; here the mouse (or a light gun, see Light guns) aims and its left button
or Space shoots where it points. 5/6 add coins, 1 starts (as the ball taken
from the tray does: pressing it again during a game reports a missed ball),
F2 opens test, F1 is service, and Up/Down are the volume buttons, which also
move through the test menu.

## Big Buck Hunter Reloaded

`run-bbhr.bat` starts Big Buck Hunter Reloaded. Its folder is the cabinet's
`/pm` tree (`game`, `g6\bbh2019`...) with the `lib\` and `hasp\` folders of
the dump, writable: the game keeps its settings in `g6\bbh2019\pmuser`. The
mouse (or a light gun, see Light guns) aims and shoots; keys as Big Buck HD
Wild: 5/6 add coins, 1/2 start, F2 opens test, F1 is service.

## Space Invaders Frenzy

`run-sif.bat` starts Space Invaders Frenzy v1.79. Its folder holds the
decrypted `game_dump.exec` next to the original `game` and the game's data
(`images\`, `shaders\`, `sounds\`...), writable: the game keeps its
settings and audits there. The mouse (or a light gun, see Light guns) aims
and its left button fires; 5/6 add coins, 1/2 start, F2 opens test.

## IGS games

Each `.bat` file runs one game from its folder in `games\`, the game's
image unpacked as it is (the folder must be writable: the games keep their
settings, records and bookkeeping there). The boards (IGS036, A27, A36,
the I/O and card boards) are the loader's.

```
  run-demon.bat     games\Demon Hunter\
  run-ezt.bat       games\EZ Touch (Shou Zhi Zhi)\
  run-fh2.bat       games\Fish Hunter SKL 2\
  run-ggb2.bat      games\Go Go Ball 2 DX\
  run-gc.bat        games\Gold Captain\
  run-hor.bat       games\Hero of Robots\
  run-iqnet.bat     games\IQnet\
  run-iq2008.bat    games\IQ Paradise 2008\
  run-iq4.bat       games\IQ Paradise Part 4\
  run-mb.bat        games\MuziBox\
  run-op.bat        games\Ocean Party\
  run-pf.bat        games\Panda Family\
  run-pm1.bat       games\Percussion Master\
  run-pm2.bat       games\Percussion Master 2\
  run-pm3.bat       games\Percussion Master 3\
  run-pm2008.bat    games\Percussion Master 2008\
  run-pmkids.bat    games\Percussion Master Kids\
  run-pmplus.bat    games\Percussion Master Plus\
  run-pr.bat        games\Pirate Revenge\
  run-pt.bat        games\Power Truck\
  run-pts.bat       games\Power Truck S\
  run-rf5.bat       games\Rock Fever 5\
  run-scratch.bat   games\Scratch\
  run-sd.bat        games\Speed Driver\
  run-sd2.bat       games\Speed Driver 2\
  run-sd3.bat       games\Speed Driver 3\
  run-sd4.bat       games\Speed Driver 4\
  run-sr.bat        games\Speed Rider\
  run-sr2.bat       games\Speed Rider 2\
  run-vib.bat       games\Vibraphone\
  run-wedo.bat      games\We Dancing Online 2\
```

Keys, for most of them: 5 adds a coin, 1 starts and confirms, F2 opens the
test menu, F1 is service. The racing games (Speed Driver, Speed Rider,
Power Truck): the arrows steer (or lean), accelerate and brake, Space
boosts. Gold Captain and Pirate Revenge: the arrows turn the helm, Space or
the left mouse button fires, Z or the right one starts. The touch screen
games (EZ Touch, the IQ games, Panda Family, Vibraphone, Go Go Ball): the
mouse. Each game's own keys are in its page in the project's `docs/`
folder (for example `docs/speed-rider.md`), not in this zip.

The cabinet's network is simulated: a game never changes a Windows network
adapter. `[Network] NIC_NAME` names the adapter (as Windows shows it) whose
address the games see as their cabinet's.

### Speed Driver 3

`run-sd3.bat` starts IGS's Speed Driver 3. Its folder is the TeknoRaven
package (`game\`, `data\`), writable: the game runs from `game\` and keeps
its settings and records there. The board (its firmware in `game\roms`) is
the loader's. Keys: 5 adds coins, 1 starts and confirms, the arrows steer,
accelerate, brake and move through the menus, Space boosts, Z changes the
view, C/V shift up/down, F2 opens test, F1 is service. The card reader is
there with no card in it: on the card screen choose the right option (no
card) and press 1.

## Other arcade PC games

Each `.bat` file runs one game from its folder in `games\`, the game's
image unpacked as it is, writable:

```
  run-army.bat      games\America's Army\ (starts in System\)
  run-bowl.bat      games\Rockin Bowl-O-Rama\
  run-occ.bat       games\Orange County Choppers Pinball\
  run-ggs.bat       games\Go Go Strike\
  run-sky.bat       games\Skycurser\
  run-act.bat       games\The Act\ (starts in decaf\bin\)
  run-puckoff.bat   games\Puck Off\
```

Keys: 5 adds a coin, 1 starts, F2 opens the test menu. America's Army:
the mouse aims player 1's gun, the left button fires. Rockin' Bowl-O-Rama
and Go Go Strike: the mouse is the trackball (captured by the window).
OCC Pinball: the Left and Right arrows are the flippers (hold one and
release it to launch the ball), Space selects, Z/X nudge; its picture is
upright in a portrait window. Skycurser: the arrows move, Left Ctrl fires,
Left Alt is the katana, Space switches weapons. Puck Off: the mouse (captured
by the window) or the arrows are the trackball, the left button selects,
the right one is the menu; its remote-player lobby has no server to reach. Each game's page in the
project's `docs/` folder has the rest.

## Nitro Trucks

Run by `linuxloader64.exe`. Its folder, `games\Nitro Trucks`, is the game's
`g7\atv` tree (`game2`, `lib`, `data`, `pmuser`...), writable: the game keeps
its settings in `pmuser`. `run-nitrotrucks.bat` uses `linuxloader.ini`:

- `[Display] FULLSCREEN`, `WIDTH`, `HEIGHT`: the race is drawn at that size;
  without them, at the screen's in full screen.
- `[Sound] SURROUND = 1`: the game's 5.1 sound as such, for surround
  speakers. By default it is mixed down to stereo.
- `[Network] CABINET_NUMBER = 1..8`: the cabinet's number in a linked game
  (linked play itself is not done on Windows).

Keys: the arrows or W A S D steer, accelerate and brake (Space too), R rams,
1 or Enter starts, 5 adds a coin, F2 test (- and + scroll its menu), 9
service. A gamepad: left stick steers, right trigger gas, left trigger or B
brake, X or R1 rams, A or Start starts, Back adds a coin, R3 test, L3
service. It rumbles with the hits and bumps. A wheel (see Wheel) gets the
game's force feedback, and its buttons as a gamepad's.

A webcam takes the players' photos (player tag, high scores), if Windows has
one.



Aliens Armageddon, Ghostbusters Arcade, and Terminator Salvation use
`run-aa.bat`, `run-gb.bat`, and `run-t4.bat`. Keep the complete dump, including
its `hasp\` answers and game data. Mouse aims P1, left fires, right reloads
or pumps, 5/6 add coins, and 1/2 start. In Aliens Armageddon and Terminator
Salvation each gun's trigger also starts or joins its player. F1 is service
and F2 opens test.

`run-dj.bat` starts Doodle Jump: the left/right arrows, mouse X, or gamepad
left stick move the bar. 5 or Back adds a coin; 1, Space, A, or Start starts.
Keep both executables if supplied: the loader selects the supported `game`.

`run-sbb.bat` starts SpongeBob Bowling: move the mouse or gamepad left stick
to roll the trackball, 5 or Back adds a coin, and 1 or Start starts.

## More

See [docs/guide-windows.md](docs/guide-windows.md) for the other options and
the Lindbergh games.
