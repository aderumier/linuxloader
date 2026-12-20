# Namco N2: Counter Strike NEO (csneo2)

**2026-12-01 update.** The display path (no full loader) reaches the title
screen ("INSERT COINS", local mode) on Mesa and is how Batocera runs the game:
the linuxloader generator's `csneo` kind starts `hlds_amd` directly (see
"Batocera" below). Controls and coins are not mapped yet (no linuxloader input
layer on that path), and display bugs remain. The sections after this one are
the October history.

## The arcade launcher (2026-12-19)

The Open Arcade PC loader's launcher runs it (profile `linuxloader/csneo.yaml`,
its `linuxloader.command`): the dump's `csneo2/lib/ld-linux.so.2` with
`--preload` of the launcher's `linuxloader/libcsneo_display.so` (built by
CMake's `csneo_display` target), `../lib/libSDL-1.2.so.0`, `../shim/libCg*.so`
(relative: ld.so splits the list on spaces too) and the system's GLU and
OpenAL **by path** (`{lib:NAME}`): by name, `hlds_amd`'s RPATH finds
`csneo2/lib`'s stub GLU first, no mipmaps are built and the first map change
dies with `Cache_Alloc: decals/shot_all.tga is size 0`.

- **TCP input.** With `TCP_PORT` the shim connects to the launcher
  (`tcpClient.c`) and ignores the real keyboard and mouse: `TCP_MAP`'s
  `Key_<X keysym>` (`Mouse1..3`, `WheelUp/Down`) become SDL 1.2 key and button
  events through the game's own filter; the mouse's wrapping counter on the
  pedal axes (`accel`/`brake`) and the right stick (`CSNEO_STICK_SPEED`) become
  SDL motion events (menu cursor, mouse look); coin, test, service and card go
  to the emulated I/O board and card reader.
- **Axis C++.** Without `AXISCPP_DEPLOY` the shim writes
  `/tmp/csneo-axis-<uid>/etc/axiscpp.conf` naming `csneo2/lib`'s parser and
  transport.
- **32-bit stat.** `__xstat`/`__fxstat` go through `stat64` with the inode
  folded to 32 bits: a FUSE overlay's (the launcher's fuse-overlayfs) are past
  32 bits, EOVERFLOW ("gfx.wad doesn't have WAD3 id").

## Batocera

- Rom: `namcoes3/Counterstrike Neo.squashfs` (emulator `linuxloader`); the
  name (`counterstrike`/`csneo`) selects the `csneo` kind.
- The generator runs the dump's own `csneo2/lib/ld-linux.so.2` with
  `--preload` (from the image: `csneo2/shim/libcsneo_display.so`, the
  `csneo2/lib/libSDL-1.2.so.0` wrapper, Cg 3.1 `csneo2/shim/libCg.so`/`libCgGL.so`
  (csneo2/lib's are the cabinet's Cg); `/lib32/libGLU.so.1`)
  and `--library-path /lib32:/lib32/pulseaudio:csneo2/lib:csneo2/linux`, from
  `csneo2/linux`, without gamescope (the Wayland build cannot run it): the
  shim opens the game's fixed 1024x768 mode `SDL_FULLSCREEN` (`CSNEO_WINDOWED=1`
  keeps the window, for desktop test runs), and sdl12-compat renders it into an
  FBO it stretches to the desktop-sized window (aspect kept). The engine's
  `gl*` bind to libGL directly, so the shim hands its `glBindFramebuffer(EXT)`,
  `glDrawBuffer` and `glReadBuffer` to sdl12-compat's own (from
  `SDL_GL_GetProcAddress`), which keep framebuffer 0 on that FBO. The window is
  made full screen by the window manager (openbox, labwc); with none (bare
  Xvfb) it stays 1024x768.
  `AXISCPP_DEPLOY=/tmp/csneo-axis` as in `runcsneo.sh`.
- glibc: the engine's RPATH `lib` (= `csneo2/linux/lib`) is searched before
  any library path, so the libc there is the one used, and the loader must be
  the same version. The host's `/lib32` libs the engine also loads (GLU,
  OpenAL Soft, Mesa) need a libc at least as new as the one they were built
  against, so the dump carries the **newest glibc to date: Arch's generic
  lib32-glibc 2.44** there (libc, libm, libdl, libpthread, librt, libresolv,
  libnsl, libnss_files/dns/compat) with lib32-gcc-libs 16.2 (libgcc_s,
  libstdc++, CXXABI 1.3.17; Arch's, not CachyOS's AVX builds) and its
  `ld-linux.so.2` in `csneo2/lib`. glibc is backward compatible, so it runs
  Batocera v43 (2.40) and v44 (2.43) libs alike. Until 2026-12-05 it held
  v43's 2.40, and v44 failed with `GLIBC_2.43` / `GLIBC_ABI_GNU_TLS` /
  `CXXABI_1.3.15 not found (required by /lib32/libopenal.so.1)`: when a
  future Batocera ships a newer glibc, refresh these libs again. The
  cabinet's 2.3.2 (and its old ld.so) are in `csneo2/lib/oldglibc`. Locally
  the desktop's own `/usr/lib32` works now (plus a 32-bit SDL2/SDL3/OpenAL
  if the desktop lacks them).
- SDL-1.2 wrapper: it once dlopen'ed the real SDL by the desktop's game path,
  so on any other machine `SDL_Init` forwarded to itself until the stack
  overflowed. `gen_sdl_wrapper.sh` now loads `libSDL-1.2.real.so.0` from its
  own directory (dladdr) or by name, refuses itself, and leaves
  `SDL_ADM_GetDevice` to the display shim (a forwarder answered NULL, and
  `Neo_GetVideoMemoryUsage` dereferenced it). Build with
  `bash libs/linux_x86/build_sdl_wrapper.sh <symbols>` (the symbols: `nm -D
  --defined-only` of a previous wrapper) → `libs/csneo32/libSDL-1.2.so.0`.

## The store server (2026-12-02)

Without the shop's servers the game runs in "local mode": the start button
only offers TrialLogin (trial mode, whose map list is the tutorial), nothing
is saved, and a red notice says so. `libs/linux_x86/csneo_server.c`
(compiled into `libcsneo_display.so`) is that server, inside the game
process; the shim's `connect()` sends every connection to `x.x.x.241` (the
cabinet's `localms1`, `owari/net_namco.ini`) to its listeners on 127.0.0.1.

- Member card: real play is a MU card on the reader (`/dev/ttyM1`,
  libMurPort). The shim exports `MUR_Open`/`M_ReadData`/`MUR_Close`: the
  card is touched for 4 s after each coin (F5/F6) or on F4. `CSNEO_CARD` =
  its ID in hex (default `4E454F0000000001`), `off` = no card. idle() →
  `sys_cardCheck` (needs a credit) → `DB::CardCheck` → SOAP
  `executeIDCommand(pcNo, mid)`.
- SOAP (LEDZONE, Axis C++ rpc/encoded, `/lz/services/<Manager>`, port 80 →
  18080): results are strings (`COMPLETE`, `CONFIG_NOT_FOUND`...). Methods
  the stubs read with Call vtable slot 0x68 return a plain string, the others
  a `ResultFor<Method>` struct; every field must be sent (a missing nested
  object makes Axis return NULL for the result). The field lists in
  `csneo_server.c` come from the engine's `Axis_DeSerialize_*`.
  `startGame` must say `global=true` (→ `global.global`) or the game shows
  "LOAD ERROR... not saved"; `registrationRequired=true` until a name is
  saved (REGISTER YOUR NAME screen).
- Player data: `CSNEO_SAVE_DIR` (Batocera:
  `/userdata/saves/<system>/<rom>/players`, default
  `~/.local/share/csneo`): `cards/<card ID>` → sysID,
  `players/<sysID>/{name,plays,values,file-<factorCD>}` (config files are kept
  base64 as sent).
- APDU (TCP 21584/21585, one-way; replies are new connections to the
  cabinet's 18253, matched by the sequence byte [0x17]; [2] is the result):
  LOGINPC → reply + F2 sub 2 (logged into the center); LOGIN → [2]=0x10 (0 =
  silently stuck on the login screen); "start now" = GET_SERVER2 (0x52) then
  GET_SERVER (0x50) polled every second ([2]=0 waits). The server answers
  RUN_SERVER (0xA0, mode [0x32]) so this cabinet hosts, then GET_SERVER
  [2]=0x10 with the cabinet's address ([0x20..0x23], port [0x24..0x25]).
- Hosting: the engine joins with `connect <ip>` (`Taka_JoinGame`, port 18259
  by default); to its own address that only drops the menu map. The shim's
  `Taka_JoinGame` hosts instead through the engine's own "MP" path,
  `serverRunCheck(mode, players, map)` (map loaded locally, rules and COM
  bots): `CSNEO_HOST_MODE` (default 20 = mercenary, `setNEO2Rule(4)`,
  `bot_quota 9`), `CSNEO_HOST_MAP` (map index, 0 = neo_01collision).
- `owari/net_namco.ini` gets `[DEBUG] ALLNETAUTH=OK` (the cabinet's own
  switch: online without ALL.Net authentication; else `IsLocalMode()`).
- 3DNow!: the AMD build's `ApplyVectorMatrix`/`NormalizeVector` (particles)
  are 3DNow! code, SIGILL on today's CPUs; the shim replaces them.

State on 2026-10-06. The game boots to the PrepareMenu/attract state under the
full loader, and the display path gets **past** video init (the GLX visual
error is fixed) but is **blocked** by the Neo renderer's NVIDIA-only ADM
backend, so a visible window is not reachable on a non-NVIDIA host.

## Playable fixes (2026-12-02)

All in `libs/linux_x86/csneo_display.c` unless noted; user-confirmed
("everything is ok now") on the desktop.

- **`czero/delta.lst` (dump data).** The dump's copy was 0 bytes and shadows
  the fallback: no clientdata/usercmd delta, so the camera sat at the world
  origin ("spawned out of the map") and the server read garbage commands.
  It must be **`cstrike/delta.lst`** (czero's `fallback_dir`), not valve's:
  the CS client gates its local weapon prediction on clientdata `iuser3`
  (the "can shoot" flag), which only the CS file sends. On a listen server
  the host's own shot sound/tracers/impacts come only from that prediction
  (the server sends them `FEV_NOTHOST`).
- **`czero/events/*.sc` (dump data).** Missing; created as one-line files for
  the 31 names `cs_amd.so` precaches (GoldSrc only needs the name).
- **Studio models (weapon, players).** `czero/cgfx/*.vp|*.fp` are cgc 1.5
  vp40/fp40 objects (`OPTION NV_vertex_program3`), refused by Mesa: only the
  shadows drew. `cgCreateProgramFromFile` reads `# source file:` and
  `#program` from the object header and compiles that `.cg` (beside it) for
  arbvp1/arbfp1 instead. Covers all 28 objects (one entry per variant, no
  `-D`).
- **3DNow!** `ApplyVectorMatrix`/`NormalizeVector` replaced in C (SIGILL).
- **Mouse.** The engine's Linux `GetMousePos` writes nothing (DirectInput
  only): the shim returns centre + accumulated SDL motion (x
  `CSNEO_MOUSE_SCALE`, default 3). The cursor is hidden and the input
  grabbed (`SDL_WM_GrabInput`) after `SDL_SetVideoMode`, so turning is not
  stopped by the screen edge (`CSNEO_SHOW_CURSOR`, `CSNEO_NO_GRAB`: scripted
  absolute clicks need the latter).
- **Operator data dir.** The engine's `../../../freespace` (the cabinet's
  writable partition beside the game; 10 string constants in
  `engine_amd.so`) is rewritten in memory by a `dlopen` hook to
  `../.././/freespace`: the dump's own `freespace/` (Batocera's squashfs
  overlay is writable). The engine also joins those strings onto its
  writable game dir `freespace/contents2/czero`, one level deeper (the
  cabinet's `../../../` was right from both), so `freespace/freespace` is a
  symlink to `.` (in the dump; the shim creates it when missing). Logs, `setting.ini`, `CloseTime.ini`, `usercfg.ini`
  land there.
- **Free play** by default: `FREEPLAY=1` written into
  `freespace/contents2/setting.ini` when the game opens it, the key added
  or the file created on first boot (`CSNEO_FREEPLAY=0` keeps coins).
- **Member card** auto-touched while the scene (`cNowScene`) is
  `START_LOGIN` (`CSNEO_CARD_AUTO=0`: only F4, or 4 s after a coin).
- **Esc** quits (`quit`, `_exit` after 3 s; `CSNEO_NO_ESC_QUIT`). fps capped
  at `CSNEO_FPS_MAX` (100).
- Debug: `CSNEO_TRACE_EVENTS` (event precache/playback, `PostRunCmd`
  runfuncs), `CSNEO_TRACE_SOAP`, `CSNEO_TRACE_MOUSE`, `CSNEO_PLAYCMD`.

## What the game is

CSNeo is, unlike the Wangan N2 titles, **not** a Namco clSystemN2 app. The
cabinet runs Valve's GoldSrc HLDS: `hlds_amd` (a stripped launcher, the one
the cabinet runs) dlopen's `engine_amd.so` (the client + dedicated-server
engine, the czero mod) from `csneo2/linux`, and the two talk over loopback.
Windows setups run `hlds_amd` from `Contents2\csneo2\linux` with a 32-bit
`hlds_amd` DLL wrapper; on Linux we run the cabinet's own 32-bit
`hlds_amd`/`engine_amd.so` under the loader.

`engine_amd.so` is the **rendering** build: a full "Neo" OpenGL engine
(`Neo_RenderAll`, `CNeoOpenGLMaterialImpl`, the `NEO_CGFX_*` Cg shader path)
on SDL 1.2 + GL 1.x. There is also `hlds_i486`/`engine_i486.so`, a
**non-rendering** build (no OpenGL; the display is an external NVIDIA
"Alchemy" SystemModule). We drive `hlds_amd` because it has its own GL window.

Background: `docs/namcon2info.html` (saved N2 page), `docs/namco-n2-wmmt3.md`.

## Status

| | full loader (`MODE=full`) | display path (`MODE=display`) |
|---|---|---|
| Boot to PrepareMenu/attract | **OK** (headless) | OK |
| Video init (SDL `InitDraw`) | fails ("x11 not available") | **OK** (window/GLX context created) |
| Enters menu | OK | OK |
| Render loop / visible frame | — (no display) | **crash** (SIGSEGV, NVIDIA ADM) |

`MODE` is a knob in `scripts/linux/runcsneo.sh`:
- `full` (default): `LD_PRELOAD` the whole `linuxloader.so`. The loader's
  X11 interposers break the engine's dlopen'd X11/GLX stack
  ("x11 not available"), so it runs headless attract.
- `display`: **no** full loader — only the small display shim
  (`libs/csneo32/libcsneo_display.so`) + the SDL-1.2 wrapper already installed
  in `csneo2/lib`. Gets past video init but dies in the render loop.

## The display stack (32-bit)

`engine_amd.so → libSDL-1.2.so.0 (=sdl12-compat) → dlopen libSDL2-2.0.so.0
(=sdl2-compat) → dlopen libSDL3.so.0 (=real SDL3, does the X11/GLX work)`.
SDL3 dlopens `libGL.so.1`/`libX11.so.6`/`libEGL.so.1` at runtime (libGLVND),
so **LD_PRELOAD interposers of GLX/X11 are invisible** to it — it resolves
those via its dlopen handle, not the global scope. The 32-bit libs come from
`/home/aderumier/code/jp-native/lib32/`; the 32-bit interpreter is
`/usr/lib32/ld-linux.so.2` (`/lib/ld-linux.so.2` is broken on this host).

## Fixed this session

### 1. The "Couldn't find matching GLX visual" error (SDL wrapper)

The engine's `sdl_main` (0x65ec04) and `CMtSDL::InitDraw` (0x4467b4) set
`SDL_GL_SetAttribute(RED/GREEN/BLUE_SIZE, 5)` — the 15-bit Alchemy panel.
No Mesa GLX visual has 5-bit RGB, so `SDL_SetVideoMode` failed with
"Couldn't find matching GLX visual".

Fix: a wrapper `libSDL-1.2.so.0` (installed into `csneo2/lib/`) that
overrides `SDL_GL_SetAttribute` to **clamp sub-8-bit colour sizes (attrs
0-3) up to 8** and **drop STEREO** (attr 12), then forwards every needed SDL
symbol to the **real** SDL.

The real SDL is kept as `csneo2/lib/libSDL-1.2.real.so.0`. **Key gotcha:** its
SONAME inside the ELF is still `libSDL-1.2.so.0`, so linking it as a NEEDED
of the wrapper emitted a *self-referencing* `NEEDED` and `RTLD_NEXT` resolved
to nothing (`SDL_GetVideoInfo` → null → "Video query failed"). The fix is to
resolve the real SDL **by absolute path via `dlopen`** (in each forwarder),
which sidesteps the SONAME collision and the load-order race entirely.

Sources (32-bit, built with `gcc -m32`):
- `libs/linux_x86/sdl12_wrapper.c` — hand-written `SDL_GL_SetAttribute`
  override + a few explicit forwarders.
- `libs/linux_x86/gen_sdl_wrapper.sh` — generates `sdl12_wrapper_fwd.c`, a
  generic 6-arg i386-cdecl trampoline `long NAME(long×6)` →
  `dlsym(dlopen(real), name)` for each symbol in the list. The 6-arg shape is
  safe: i386 cdecl passes all args on the stack as 4-byte slots, so any real
  signature forwards correctly; the `long` return covers int/pointer/Uint32.
- `libs/linux_x86/build_sdl_wrapper.sh` — combines override + forwarders and
  builds/installs the wrapper. Re-run it if the symbol list grows.

The forwarded-symbol list is the union of SDL_ imports over
`engine_amd.so cs_amd.so client_amd.so filesystem_stdio_amd.so` + all
`csneo2/lib/*.so*` (59 symbols). If a new "undefined symbol: SDL_..." appears,
add it to that union and rebuild.

### 2. The cabinet `libGLU.so.1` breaking GLX (dump-local, not in repo)

The engine NEEDs `libGLU.so.1` (RPATH `../lib` = `csneo2/lib/`). The cabinet's
real GLU references GL entry points as undefined symbols; loading it grabs an
early/broken GL context and breaks SDL3's later GLX visual lookup. **Dump
local fix:** replaced `csneo2/lib/libGLU.so.1` with a stub
(`libs/linux_x86/glu_stub.c`) providing only the 5 symbols the engine imports
(`gluErrorString, gluBuild2DMipmaps, gluLookAt, gluOrtho2D, gluPerspective`)
+ no-ops, no GL deps. Original backed up as `libGLU.so.1.cabinet.bak`.

### 3. Ancient host glibc + old zlib (dump-local, not in repo)

- `csneo2/lib/` shipped a **glibc 2.3.2** (`libc/libm/libdl/libpthread`) from
  the ~2007 cabinet. The engine only needs up to `GLIBC_2.3.2` and the system
  glibc (2.44) exports all of it, so the old glibc was unnecessary and was
  breaking SDL3's GLX/EGL backend. **Dump local fix:** moved to
  `csneo2/lib/oldglibc/`.
- Cabinet `libz.so.1` lacked `ZLIB_1.2.3.4` (needed by system `libpng16`)
  → "symbol lookup error: inflateReset2". **Dump local fix:** moved to
  `csneo2/lib/libz.so.1.cabinet.bak`; system zlib-ng is used.

These three dump-local changes live **outside the repo** (in the game dir) and
cannot be committed; they are documented here so a fresh dump can be set up.
The display-path launch (no full loader) is `MODE=display bash
scripts/linux/runcsneo.sh`.

## The remaining blocker: the Neo renderer's NVIDIA ADM pixel buffer

With video init fixed, the engine enters the menu and then crashes in the
render loop with `SIGSEGV (si_addr=NULL)`. Root cause:

The Neo renderer's pixel buffer is **`CNeoPixelBufferADMImpl`** (NVIDIA's
"Alchemy Display Manager"). `Neo_CreatePixelBuffer` (0x3b3788) **always**
constructs `CNeoPixelBufferADMImpl` — there is no SDL/GLX/non-ADM fallback.
Its `init` (0x3b3000) calls `admChooseFBConfigi` / `admCreatePbufferi` /
`admCreateGraphicsContext`.

The ADM layer (in `engine_amd.so`'s `_nv000633adm` at 0x6f4f20, and in
`engine_amd.so`'s NEEDED `libambizdev-nsl.so` at 0x1b61df) sets up a
segment-relative data area by:
```
mmap(block) ; modify_ldt(LDT entry -> block) ; mov (addr<<3)|7, %gs ; use %gs:off
```
i.e. it treats a linear mmap address as a **segment selector** and builds a
GDT/LDT entry for it. That only works on the NVIDIA cabinet's kernel, which
populates the segment base accordingly. On a Mesa/X11/GLX host the segment
base is invalid, so the first `%gs:offset` dereference faults at **NULL**.
This is a hardware-backend mismatch, not a tunable:
- The engine's own `mprotect(RWX)` byte-patching does not work here (32-bit
  address-space exhaustion → ENOMEM), so we can't patch `CNeoPixelBufferADMImpl`
  or the ADM code in place.
- The faulting code lives in the stripped `engine_amd.so` + the cabinet
  `libambizdev-nsl.so`, not in the loader's interposable surface, so the
  loader cannot redirect it to the SDL/GLX window that `InitDraw` already
  created.

## Where a real fix would have to live

Interpose the **ADM layer** itself: provide a replacement
`libambizdev-nsl.so` (and match the engine's inlined `_nv000633adm` behaviour)
whose `admChooseFBConfigi` / `admCreatePbufferi` / `admCreateGraphicsContext`
map onto the SDL/GLX window that `CMtSDL::InitDraw` already created, so
`CNeoPixelBufferADMImpl` gets a real GL context instead of the cabinet ADM's.
That is a substantial new shim (the ADM API surface is large — see the
`adm*` symbols in `engine_amd.so`), and is the next thing to attempt if a
visible window on non-NVIDIA hardware is the goal.

## Launch (display path)

```
MODE=display LIBS32=<copy of the box's /lib32> bash scripts/linux/runcsneo.sh
```
The game dir defaults to `games/Counterstrike Neo`, the loader to its
`csneo2/lib/ld-linux.so.2`. Notes:
- `XAUTHORITY` changes each XWayland session: `ls /run/user/1000/.mutter-Xwaylandauth.*`.
- The game dir path has a **space** — quote it.
- Do **not** use `timeout` (the 64-bit binary breaks the 32-bit LD_PRELOAD);
  the script caps runtime with a background process + `kill`.

## Diagnostics

- `strace -f` (64-bit strace works on 32-bit children): shows the last syscalls
  before the crash — the tell-tale is `modify_ldt(...)` right before
  `SIGSEGV si_code=SI_KERNEL si_addr=NULL`.
- `libs/linux_x86/segv_dump.c` → `libs/csneo32/libsegv_dump.so`: a 32-bit
  SIGSEGV register dumper (interposes `sigaction`/`signal` to chain before the
  engine's own handler). `LD_PRELOAD="...libcsneo_display.so ...libsegv_dump.so"`,
  crash writes `/tmp/csneo_segv.txt` (+ `_bt.txt`). Useful for confirming the
  ADM/`%gs` fault.
- The engine installs its own SIGSEGV handler (the `modify_ldt` safe-stack
  seen in strace is its crash-reporting setup), so a plain constructor-installed
  handler is overridden — hence the `sigaction` interposition in segv_dump.c.

## References

- `src/loader/namco/namcoN2Csneo.c` — the loader hooks (shim preloading, hasp
  login, card reader, cabinet-management channel).
- `src/loader/graphics/x11Bridge.c` — `isNamcoN2Game()` XOpenDisplay passthrough.
- `src/loader/redirections/filesystemShared.c` — X11-socket/Xauthority early-returns.
- `scripts/linux/runcsneo.sh` — `MODE=full` / `MODE=display` launch.
- `csneo.net/download/` — Windows setups run `hlds_amd` from
  `Contents2\csneo2\linux`.
- Maps: `czero/maps/` (`neo_00collision`, `neo_01..12collision`). Console
  (ALT+F7): `login 12`, `map neo_06collision`, `bot_add`.
