# Ice Age: Icebreaker (ICE / PlayMechanix, 2013)

`game` v01.90.00, Mar 28 2013, md5 c21052e2784de62b2a4594cb9b8c6653: the g3
engine, two years before Wheel of Fortune's. Run: `scripts/linux/runice.sh`
(GAMES_DIR or GAME_DIR); `scripts/windows/run-ice.bat` on Windows.

## Game folder

The dump as it is: `game`, `version.txt`, `data/`. Nothing in it is encrypted;
the game only looks for its dongle. The loader makes `iceageuser/` (settings,
audits, log). 32-bit libraries needed: libglut.so.3, libGLU.so.1,
libSDL-1.2.so.0, libbz2.so.1, libasound.so.2.

## Loader (`rtIce.c`, `ice*` in `rtGames.c`)

- Dongle: the HASP answers and the blank 0x24-byte record of Wheel of Fortune.
- RIO board: its connection (0x82feabe) and output queue stubbed; switches
  through the game's callback (0x8083274). Tickets: outputs 0x21 and 0x22, what
  is left reported to 0x808338b, one ticket each 150 ms.
- Hit pads: two USB boards (0c70:0781). `hitpad_get(player, &position, &force)`
  (0x83210fc) is answered; position 0..0x200, brought to one of five columns.
- `RevenueShareProc` (0x80f106b), an online query, does not run: it reads its
  argument after the process scheduler wrote over it. With no server to answer
  at once, the game froze some seconds after its start ("LOCKUP: -11999").
- Picture: one 1664x768 frame for two monitors, the table (1024x768, on its
  side) and the marquee (640x480). Drawn at twice that, shown with the table
  upright for player 1 and the marquee beside it, or above it in a portrait
  window (`frameScaleSetLayout`).

## Keys

| | Player 1 (bottom) | Player 2 (top) |
|---|---|---|
| Hit a column, from the player's left | D F G H J | X C V B N |
| Mouse | click on the bottom half | click on the top half |
| Gamepad | L1, X, A, B, R1 | the second gamepad's |
| Coin (2 for a game) | 5, Back | 6, Back |

F2 test and select, F1 service, Up/Down volume and menu. From evdev, a player's
BUTTON_1 to BUTTON_5 are the columns. `[Emulation] FREEPLAY`: 1 on, 0 off; not
set, the operator menu's setting.
