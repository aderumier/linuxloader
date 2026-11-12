#ifndef FBSD_WIN_H
#define FBSD_WIN_H

#include <stdint.h>

// FreeBSD games on Windows (Temple Run, FreeBSD 9.1; Sea Wolf: The Next
// Mission, FreeBSD 6): what linuxloader_freebsd does on Linux
// (src/freebsd/), done by the loader's ELF loader. The game's libraries are
// the Windows ones (SDL 1.2, OpenAL, zlib) or Linux ones the loader loads
// (libstdc++, libpng); its libc is the loader's Linux one, through the
// shims of fbsdWinLibc.c where FreeBSD's ABI differs, bound on the game's
// own imports only (the Linux libraries keep the Linux functions).

#ifdef __cplusplus
extern "C" {
#endif

// The executable is a FreeBSD one (its ELF's OS ABI): the loader runs it
// as such from then on (isFreebsdGame()).
int fbsdWinIsFreebsdElf(const char *path);
int isFreebsdGame(void);

// Before the ELF is loaded: FreeBSD's library names, the loader's.
void fbsdWinRegisterLibraries(void);

// After it is loaded: the game's imports that FreeBSD's ABI makes
// different, bound to the shims (fbsdWinLibc.c).
void fbsdWinBind(const char *elfPath);

// The names the loader shows.
const char *fbsdWinGameName(void);

#ifdef __cplusplus
}
#endif

#endif // FBSD_WIN_H
