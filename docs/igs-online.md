# IGS online games: the servers in the loader

We Dancing Online 2 and Percussion Master 3 were online games: members,
saved progress, rankings, events and versus play went through IGS's
servers, long gone. The loader answers them itself, in its own process,
on 127.0.0.1 (`src/loader/igs/igsOnline*.c`):

| Game | Server | Port | Code |
| --- | --- | --- | --- |
| We Dancing Online 2 | KoNet (AES, zlib, HMAC-MD5 login) | 10000 | `igsOnlineWedo.c` |
| Percussion Master 3 | its NetManager's (CRC-16 frames) | 19999, patches 9998 (`rewrite/netGame.cfg`, `netPatch.cfg`) | `igsOnlinePm3.c` |

The game's connections out of the machine go to the loader's server at
the same port (`igs.c`'s `connect`), its server names resolve to
127.0.0.1 (`gethostbyname`, `getaddrinfo`). Nothing to set up: the game
registers its cabinet, logs in and plays online.

The protocols were written from the games' code and after
[igs-online](https://github.com/Puyodead1/igs-online)'s notes and Python
servers, used as a protocol reference (it has no licence: nothing of it is
copied). What it invents (which events run, missions, rewards) is the
loader's own here (below).

## Settings

| Variable | |
| --- | --- |
| `IGS_ONLINE=0` | no server: the game's connections are refused (it plays offline) |
| `IGS_ONLINE_LOG=1` | every message in and out, in the loader's log |

## Several cabinets

The servers listen on 127.0.0.1 only. A second loader on the same machine
finds the ports taken and its game uses the first one's server: two We
Dancing cabinets see each other in the versus lists (fight and co-op), the
same members and rankings. Percussion Master 3's versus is local (two
players on one cabinet).

## The files

In the game's directory (Batocera: the image's save overlay), `online/`:

| Path | |
| --- | --- |
| `online/wedo/registration` | the cabinet's network registration (We Dancing's IGS036 board, request 0x12: store id, keys) |
| `online/wedo/stores/<id>`, `players/<uid>`, `groups/<id>` | stores, members (key=value text), dancer groups |
| `online/wedo/scores`, `plays`, `coop` | results, for the rankings |
| `online/wedo/book`, `results` | what the cabinet reports (bookkeeping, play logs), kept as sent |
| `online/pm3/stores/<id>`, `members/<mid>` | stores, members (the 2748-byte profile in hex) |
| `online/pm3/ranks`, `dragons`, `marks`, `baselines`, `played` | rankings, dragons, event counters, plays |
| `online/pm3/logs`, `book` | play logs and bookkeeping, as sent |

Deleting `online/` starts over: a new server, the cabinet registers again
(We Dancing's registration is kept there for that reason).

## We Dancing Online 2

Registration (0x21..0x24) and login (0x11..0x14), the static AES-256 key
then the cabinet's keycpu; guests, member accounts (keypad numbers, 6..11
digits), account creation and info, passwords, the account transfer
(0x21c); the profile (0x212: every field the game sends kept); results
(counters, wardrobe, worn clothes, pets, fight and co-op scores, combos,
play logs); the market (0x271: trades checked against the game's own
`script/market.db3`, read with its SQLite) and lucky bags (0x273: drawn
with the game's own tables, `script/luckybag.lua.out`, run with its Lua);
missions; rankings (fight and co-op all time and this month, suite score
and combo, songs, co-op pairs, stores this week, song popularity); the
store's coin settings, text and bookkeeping; the ticker, notice and
conditions; "no update" for the mini update; versus (fighter lists,
challenges, the song choice and the in-song stream relayed between the
two cabinets).

The loader's own choices: g_wFeature 0 (every online feature on), the
world tour's map a new seed each week on its normal table, the EXP rate
200 % on weekend evenings (20:00-23:00) else 100 %, six missions on the
lucky bags' limited songs (three plays and a growing best combo each; the
song unlocked, then the list starts over), a group level of 1 + credits /
20. Dancer groups are made by hand: a file `online/wedo/groups/<id>` with
`name=<GBK name in hex>`, `leader=<uid>`, `members=<uid,uid,...>`
(optional `song=`, `max=`).

## Percussion Master 3

Registration (0x111..0x114) and login (0x121..0x124), the time, the hot
songs (the most played of 30 days, else the game's new songs), the notice;
members (two players per cabinet: ID check, sign-up, login, the profile
both ways, difficulty and last song); play logs; rankings (normal and
nonstop per difficulty, the three contests per period; pages, the tower's
names, the place before and after a result); event boards and tickers
(the game's own sample texts, `BoardInfo::SetFakeData`); dragons (board 14:
three per difficulty, shared by every cabinet) and the world dragon (board
22); the store info and bookkeeping; the patch server's "nothing newer".

The loader's own events: two boards a month, a pair from a rotation
through the game's boards (Knights' contest and dragons, score contest and
world dragon, combo contest and the classical festival, sign-up bonus and
level rewards, pop festival and new songs, original and song festivals),
a holiday's board on its days (New Year, Labour Day, Dragon Boat,
Valentine's, Mid-Autumn, National Day, Singles' Day, Christmas, Children's
and Women's Days). The Knights' contest song: the game's new songs in turn,
a month each. Rewards: a holiday title at 30 and 200 of its cursors hit,
contest titles by place, the Knight cursor for the Knights' contest, the
chick cursors for a sign-up while board 18 runs, the dragon title at 7 and
10 caught in a difficulty and the dragon songs (150..158) for full
difficulties.
