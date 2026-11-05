# Minecraft Dungeons Arcade (g7) — port / dongle-recording findings

Status as of 2026-11-05: **resolved**, the game runs on the native loader (see
the result at the end). Written so another agent can pick
it up. Companion: [dongle-recording.md](dongle-recording.md), [hasp-bypass.md](hasp-bypass.md).

## The goal

Record the HASP dongle encrypt/decrypt answers so the game runs under our native
`linuxloader64`. Under the native loader the game already runs to the dongle calls
but two decrypts return "no answer":

```
decrypt len 128  sha256 454ce150c44400c6814ee0acc3412054b0dd95a5e3bfbbed61aca345d55e50de -> no answer
decrypt len 64   sha256 1d57e7b041bc3c5fee583915833137a058b09f346ba20127a0d174ce20f1500f -> no answer
```

The plan was to launch an instrumented dump through a Windows ELF loader
that emulates the dongle and log the answers
via a code cave. See [dongle-recording.md](dongle-recording.md) and
`tools/dongle-recording/mcd-cave.S`.

## Files

Game dir: `wineprefix/drive_c/game/Minecraft Dungeons Arcade/pm/g7/minecraft/`

| file            | size      | crc32      | what it is |
|-----------------|-----------|------------|------------|
| `gamedump.exec` | 35651584  | 0x46229ce6 | memory dump, clean (section-less) |
| `gamedump.exec2`| 35651584  | 0x454e6ad3 | clean + dongle cave (`mcd-cave.S`) |

## Game-side analysis of the two decrypts (2026-11-05)

Captured the exact ciphertext inputs by instrumenting the native loader
(`g7_rt.c` `haspCrypt`, new env `G7_DONGLE_DUMPDIR` dumps the full input on a
miss). Run:
`G7_DONGLE_DUMPDIR=<dir> ./linuxloader64 -g '<minecraft dir>' -c mcd.ini`
→ files `decrypt_<sha256>_len{128,64}.in` (also in session scratchpad
`dongle_in/`). Both are high-entropy and 16-byte-aligned. This is consistent
with block-cipher ciphertext, but entropy and alignment alone do not identify
AES, its mode, or its key size.

Where they live and how they're used (all in the dump):
- The two blocks are embedded, contiguous, in `.data`: 64-byte at `0x16dedc0`,
  128-byte at `0x16dee00`. They are part of a **5-blob set** (`0x16dedc0`,
  `0x16dee00`, `0x16dee80`, `0x16df260`, `0x16df2a0`) passed by the DRM init at
  `0x430880` to the license routine **`0x4a7850`**.
- `0x4a7850` calls the HASP decrypt wrapper (`0x6532a0`) **in place**: first the
  128-byte blob (`len 0x80`) at `0x16dee00`, then the 64-byte blob (`len 0x40`) at
  `0x16dedc0`. The decrypted pointers are stored in globals `0x1ec6088` (128) and
  `0x1ec6090` (64), then consumed by the license logic (`0x4a6f20` and the global
  license state `0x17c69c0/0x17c69c4/0x1c78d98/0x1c78d9c`), which also does further
  dongle reads and a retry loop.

**Feasibility verdict:** the decrypted plaintext is **used as structured license
data**, not compared to a single constant, so it cannot be faked with a stand-in.
The correct plaintext requires the dongle's AES key, which is not in the dump and
is not recoverable by analysis (AES). So the real answers must come from a real
HASP dongle or a dongle emulation — none was available here when this was
written (no dongle, and the cave approach could not be recorded). AES key
recovery from known input alone is infeasible.

Captured inputs (hex, for whoever gets a key/dongle to compute the answers):
- 128B @0x16dee00 starts `7937348b a3964ea3 de7938eb 9359935f …`
- 64B  @0x16dedc0 starts `73b25110 043c7fbf eec67ed2 83e1c2ab …`
Full bytes in the `.in` files. Answer files go in the game's `dump/` dir named by
the input's sha256 (what `g7_rt.c` looks up), each exactly 128/64 bytes.

## RESOLVED 2026-11-05 — answers extracted via process memory on real Windows

The game runs on native `linuxloader` now. What worked, end to end:
1. The **original** `gamedump.exec` (unmodified) runs on a **bare-metal
   Windows** box under a Windows ELF loader that emulates the dongle. Modified
   dumps (exec2) are rejected with a "crc error" (game
   filesystem-integrity check), so the cave approach was a dead end there.
2. With the real dongle emulation running, the two license blobs are **decrypted
   in place** at their `.data` addresses. As an admin SSH session, read them out
   of the running loader process with `ReadProcessMemory` (the ELF is
   mapped at its vaddr `0x400000`, non-PIE):
   - `0x16dee00`, 128 bytes  -> plaintext answer for input sha256 `454ce150…`
   - `0x16dedc0`,  64 bytes  -> plaintext answer for input sha256 `1d57e7b0…`
   Enable SeDebugPrivilege, verify the
   ELF magic at 0x400000, dump the two blobs). No dump patching, no cave.
3. Install each plaintext as an answer file named by the **input** ciphertext's
   sha256, in the game's **`pm/g7/dump/`** folder (sibling of `minecraft`, NOT
   `minecraft/dump`), exactly 128/64 bytes. `g7_rt.c` looks them up there.
4. Native run: both decrypts log `-> answered` and the game boots (no more SIGFPE).

Answer plaintext (hex), for the record / redeploy:
- 128B: `fc0d02b72c248b5ceb59faa3c251c8b531db8d59973c077aafce8b266254ecdd13bd1c225a3e8b1dab9dcb5ffb3d86ac0c218489749bdbf84b0faee9c92453c0066d6e3e3bee3f7e1aecc6f0d955ac716535821240f5e9b4d018547f0d3954572a0de367216a5310b36f1b8fbb4d12f81f83b6e000a9ab6b504098dfaefad5d7`
- 64B:  `379c9d4db746a7c2d6561bd5be9fd525a101a294021497a235a094678b3b80aa7a78323ba83571c605cf1ff694e1ab6592c78263622e63e7f3c9e1a189ad532d`

Note: more per-file decrypts may appear during gameplay/level loads; capture any
new `-> no answer` the same way (read the in-place result from the Windows run)
and drop them in `pm/g7/dump/`.
