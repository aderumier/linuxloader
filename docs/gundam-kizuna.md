# Gundam: Bonds of the Battlefield (Senjo no Kizuna, Namco ES1) — card play

State: **2026-12-03.** Guest play works (see the Gundam notes in
`namcoEs1Gundam.c`). Card play works on the desktop against CPU pilots, with
the loader's own server:
- card in
- pilot loaded
- shop burst entry room (120 s)
- global match
- MS selection
- 5 vs 5 battle
- results
- second sortie

The pilot's progress is saved after each battle and loads back in the
next session (checked over three sessions). Not yet tested: two
stations matched against each other, and Batocera.

- Code:
  - `namco/namcoEs1Gundam.c`: the game's hooks and the BngRw card reader.
  - `namcoEs1GundamServer.c`: the matching server and the v403 database.
  - `namcoEs1GundamProto.c/.h`: generated message tables.
  - The Namco ES1 network layer: `namcoEs1Net.c` (names, in-process
    HTTPS, TLS streams), `namcoEs1NetServer.c` (ALL.Net, Mucha, the game's
    handler), `namcoEs1Pb.c` (protobuf), `namcoEs1Card.c` (the card's
    identity). Gundam registers its v403 host, `kizuna.loc` and its
    handler (`NamcoEs1NetGame`).
- Protocol: `docs/gundam-proto/*.proto`, rebuilt from the descriptors in
  the station binary by `tools/proto-from-binary.py`. The C tables come
  from `tools/gundam-proto-tables.py`.

## Controls

The game reads the first pad itself, through SDL 3 (`desktopGamepad*`):

| Pad | Cabinet |
|---|---|
| Left stick, right stick | Left lever, right lever |
| L2, R2 | Left pedal, right pedal |
| A, RB | Left lever trigger, right lever trigger |
| X, B | Left lever second and third buttons |
| Y, LB | Right lever second and third buttons |

On Batocera the generator's kind `gundam` maps only the common buttons
(Start = the chat panel's start, which also starts the game in attract;
Select = coin; R3 = test; L3 = service). It maps no gun or mouse, because
those would press the lever buttons. Keyboard (desktop): arrows and WASD
are the levers, 5 is coin, F4 inserts the card.

## The dome picture

On the cabinet the player sits in a spherical dome screen, lit by a
projector. The game draws its 3D in two camera halves (87.5 degrees wide
each) and warps them for the projector through a lookup texture.

The loader draws the 3D itself at each swap
(`panoramaPass`, `namcoEs1Gundam.c`):
- A shader reads the halves straight from the scene texture, at the
  window's own size and aspect.
- The projection is Panini. Vertical lines stay vertical, and shapes are
  kept along the horizon over nearly the dome's whole 175 degrees (about
  170 on a 16:9 screen).
- It shows from 41 degrees above the horizon to 51 below, as the dome
  does, so the HUD at the bottom stays on screen.

The 2D screens (notices, the test menu, boot) are scaled in at 4:3 as
before. With `FULLSCREEN`, the game's window (its own, "xga" 1024x768) is
created at the X screen's size.

| Setting | Effect |
|---|---|
| `GKE_FLAT_D` | Panini distance (default 1; 0 is a plain perspective) |
| `GKE_FLAT_TOP`, `GKE_FLAT_BOTTOM` | Degrees shown above and below the horizon (41, 51) |
| `GKE_FLAT=0` | The older cylinder through the game's lookup, at 1024x768, scaled 4:3 |
| `GKE_DOME=1` | The cabinet's warped picture |
| `GKE_WINDOW=WxH` | The window's size (tests) |

## The card

- The card reader is BngRw. The card is inserted automatically once a play
  is paid for; F4 inserts it by hand. `GKE_CARD=0` disables the automatic
  insert (F4 only).
- `server/gundam_card.ini` holds the card's `ChipId` and `Serial`. The
  access code is the WMMT4 one (`wmmt4AccessCode`). The BAID is a hash of
  the access code.

## ALL.Net

- PowerOn host: `kizuna.loc`. The game then dials:
  - `haikui-matching.kizuna.loc`: TCP 32639, TLS, "pegasus".
  - `damrey-accepter.kizuna.loc`: 32637, the v403 database.
- The game's ALL.Net library deflates with a fixed memory pool sized for
  zlib 1.2.3. The loader clears the z_stream allocators in its
  `deflateInit_`/`inflateInit*` hooks, otherwise the host's zlib fails with
  "Auth Busy".

## The v403 database (HTTPS, protobuf)

- Each `/v403/<path>` request gets `V403RES_<name>`:
  - header: `{success 1, errcode 0}`, with the request's protocol version
    echoed;
  - every required field filled from the tables, because the game's
    protobuf 2 rejects a message with a required field missing.
- Pilots are stored in `server/gundam_<baid>.pilots`: length-prefixed
  `PilotInfo` records.
  - `pilot/info` creates two pilots (EFSF and Zeon, level 1) for a new
    card.
  - `pilot/create`, `pilot/migration`, `pilot/update` and `battle/update`
    store the game's `PilotInfo`, merged by id. `battle/update` carries the
    whole pilot after a sortie.
- After a sortie the game sends its pilot with the battle still pending:
  the `*_unadd` counters (basic info fields 16, 18-21) and `sequence_flag`
  bit 0x10000. The server commits them, as the real one does. It adds the
  counters to the totals (17, 22, 23), clears them, and clears the bit.
  Left pending, the game refuses the card at its next entry (caution
  screen, back to attract with the credits unspent, `pilot/unlock`, again
  and again). Clearing only one of the two is not enough. Pilots stored
  pending are committed at `pilot/info` too.
- `ms_info.data` must hold one `MSData` per MS id, with `ms_level` ≥ 1.
  The weapon lists come from that level (`0x80f6a90(msid, level, out)`).
  With level 0 the lists are empty, and the MS selection crashes when its
  time runs out. New pilots get 240 entries at level 1. The game writes
  back its own 95 after a battle.

## The matching server ("pegasus")

The protocol is CRLF text lines over TLS, and the server speaks first.
Replies have the form `<COMMAND> OK <name> <data…>`. The client checks
that `<name>` echoes its request. The `pegasus::*Responder` classes split
each reply into a fixed number of tokens; the last token takes the rest of
the line.

| Request | Reply |
|---|---|
| `HELLO v7 {...}` | `HELLO OK {"time":..,"majorVer":1,"minorVer":0,"localVer":0,"sessionId":N}` |
| `SUBSCRIBE <ch> <n>` / `UNSUBSCRIBE <ch>` | `SUBSCRIBE OK <ch>` / `UNSUBSCRIBE OK <ch>` |
| `PUBLISH <ch> <b64>` | `PUBLISH OK <ch>`, plus `MSG_NOTIFY <ch> <b64>` to every subscriber |
| `GROUP_CREATE <name> <team> <mode> {"max","attr",..}` | `GROUP_CREATE OK <name> <id> {"id","owner","max","attr","member":[[sessions],[..]]}` |
| `GROUP_SEARCH <name> <n> <filter>` | `GROUP_SEARCH OK <name> []` |
| `GROUP_CLOSE <name> <id>` | `GROUP_CLOSE OK <name> <id>`, plus `GROUP_CLOSE_NOTIFY <name> <id> <group>` to its members |
| `STS_OPEN` / `STS_CLOSE <name> ..` | `STS_OPEN OK <name> {}` / `STS_CLOSE OK <name> {}` |
| `KEY_MATCH_ENTRY <key> <a> <b> {"max","group"}` | `KEY_MATCH_ENTRY OK <key> <wait>`, then `KEY_MATCH_RESULT <key> <battle id> <relay host> <relay port> {"grouporder":[1],"groups":{"1":<group>}}` |

- Group rules:
  - `owner` is the creating session. The owner sends `GROUP_CLOSE` when
    the entry countdown ends.
  - The group's `attr.time` is base64 binary: a Unix time and 4 more
    bytes.
- The match result holds only the entering group. The game fills the
  remaining seats with CPU pilots.
- The relay is the shop's local `n_gun_relay_server` (UDP), run by the main
  terminal POD at `192.168.92.11:32641`. `GKE_RELAY_HOST` and
  `GKE_RELAY_PORT` override it.
- Not implemented (accepted with `OK {}`): the `KVS_*`, `SYNC`, `LV_MATCH`
  replies beyond the key-match format, and `GROUP_JOIN`/`LEAVE`/`UPDATE`
  between stations.

## Debugging

- `WMMT4_SERVER_TRACE=1`: the server's requests and replies.
- `GKE_NETLOG=1`: the game's own NET log (a detour of `0x83565fc`).
- `GKE_ASSERT_TRACE=1`: the game's frame chain when one of its (jsoncpp)
  assertions fails. This is how the JSON keys were found.
- `GKE_PEGASUS="CMD=template;..."`: overrides a pegasus reply (`$C`
  command, `$N` name, `$J` request data).
- `GKE_PRESS`, `GKE_SHOT`, `GKE_FPS`: scripted inputs, screenshots, frame
  rate.
