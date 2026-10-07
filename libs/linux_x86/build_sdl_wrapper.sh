#!/bin/bash
# Build the CSNeo libSDL-1.2.so.0 wrapper (forwarders + SDL_GL_SetAttribute
# override). The real SDL stays as libSDL-1.2.real.so.0; the wrapper loads it
# from its own directory, or by name on the library path (gen_sdl_wrapper.sh).
#
# Usage: build_sdl_wrapper.sh <symsfile> [<out .so>]
#   symsfile: the SDL_ symbols the engine, its mods and the cabinet SDL libs
#             need (nm -D --defined-only of an existing wrapper lists them).
#   out:      default libs/csneo32/libSDL-1.2.so.0; install it into the dump's
#             csneo2/lib, or LD_PRELOAD it (Batocera).
set -e
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
SYMS="${1:?symbols file}"
WRAPPER="${2:-$repo/libs/csneo32/libSDL-1.2.so.0}"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

bash "$repo/libs/linux_x86/gen_sdl_wrapper.sh" "$SYMS" "$tmp/fwd.c"

# The forwarders first: the override uses their _sdl_real_sym.
cat "$tmp/fwd.c" - > "$tmp/combined.c" <<'C'
int SDL_GL_SetAttribute(int attr, int value)
{
    static int (*real)(int, int) = 0;
    if (!real) real = (int (*)(int, int))_sdl_real_sym("SDL_GL_SetAttribute");
    if (!real) return -1;
    // The cabinet asks 5-bit RGB (its 15-bit panel): no Mesa/NVIDIA visual.
    if (attr >= 0 && attr <= 3 && value > 0 && value < 8) value = 8;
    if (attr == 12) return 0; // SDL_GL_STEREO
    return real(attr, value);
}
C
gcc -m32 -shared -fPIC -O1 -Wl,-soname,libSDL-1.2.so.0 -o "$WRAPPER" "$tmp/combined.c" -ldl
echo "built wrapper: $WRAPPER"
readelf -d "$WRAPPER" | grep -E "NEEDED|SONAME"
