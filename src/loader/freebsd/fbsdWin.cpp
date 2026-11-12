// FreeBSD games on Windows: the executable's kind, its libraries' names
// (see fbsdWin.h).

#include <stdio.h>
#include <string.h>

#include "fbsdWin.h"
#include "../elfLoader/symbolResolver.hpp"
#include "../log/log.h"

static int freebsdGame;

int fbsdWinIsFreebsdElf(const char *path)
{
    unsigned char ident[16] = {0};
    FILE *f = fopen(path, "rb");

    if (!f)
        return 0;
    size_t got = fread(ident, 1, sizeof(ident), f);
    fclose(f);
    // EI_OSABI: ELFOSABI_FREEBSD
    freebsdGame = got == sizeof(ident) && !memcmp(ident, "\x7f" "ELF", 4) && ident[7] == 9;
    return freebsdGame;
}

int isFreebsdGame(void)
{
    return freebsdGame;
}

void fbsdWinRegisterLibraries(void)
{
    static const struct
    {
        const char *freebsd, *loader;
    } names[] = {
        // (Not here, the Linux libraries the loader loads by their own
        // names: libstdc++.so.5 and .6 (ll-deps), libpng15.so.15 (a Linux
        // libpng 1.6 under that name in the game's lib/: the same API for
        // what the game uses, see fbsdWinLibc.c's png_create_read_struct).
        // A name mapped is tried as a DLL first, which Windows refuses
        // with a "bad image" box.)
        // its libc and libm (9.1's, 6's), libpthread: the loader's Linux ones
        {"libc.so.7", "INTERNAL"},
        {"libm.so.5", "INTERNAL"},
        {"libc.so.6", "INTERNAL"},
        {"libm.so.4", "INTERNAL"},
        {"libpthread.so.2", "INTERNAL"},
        {"libgcc_s.so.1", "libgcc_s_dw2-1.dll"},
        {"libSDL.so.11", "SDL.dll"},
        {"libSDL-1.2.so.11", "SDL.dll"},
        {"libz.so.6", "zlib1.dll"},
        {"libGL.so.1", "INTERNAL"},
        {"libGLU.so.1", "INTERNAL"},
        {"libopenal.so.1", "openal32.dll"},
    };
    for (const auto &n : names)
        SymbolResolver::GetInstance().RegisterLibrary(n.freebsd, n.loader);
    log_info("FreeBSD: the game's libraries, the loader's");
}
