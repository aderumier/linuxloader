#ifndef FBSD_WIN_COMPAT_H
#define FBSD_WIN_COMPAT_H

// The board files (fbsdCoastal.c, fbsdCio.c) in linuxloader.exe (see
// src/loader/freebsd/fbsdWin.h): dlsym's global lookups are the loader's
// (its libc, SDL.dll), SDL2 the DLL under SDL.dll's sdl12-compat, the null
// device Windows' own.

#ifdef _WIN32

#include <fcntl.h>
#include <io.h>
#include <string.h>
#include <sys/types.h>
#include <windows.h>

void *bridgeResolveSymbol(const char *symbolName);

#define RTLD_DEFAULT ((void *)0)
#define RTLD_NOW 0
#define RTLD_NOLOAD 0

static inline void *fbsdWinDlopen(const char *name, int flags)
{
    (void)flags;
    return !strcmp(name, "libSDL2-2.0.so.0") ? (void *)LoadLibraryA("SDL2.dll") : NULL;
}

static inline void *fbsdWinDlsym(void *handle, const char *name)
{
    return handle ? (void *)GetProcAddress((HMODULE)handle, name) : bridgeResolveSymbol(name);
}

static inline int fbsdWinOpen(const char *path, int flags)
{
    return _open(!strcmp(path, "/dev/null") ? "NUL" : path, flags | _O_BINARY);
}

#define dlopen fbsdWinDlopen
#define dlsym fbsdWinDlsym
// (object-like: the files' own .open members are renamed alike)
#define open fbsdWinOpen

#endif

#endif // FBSD_WIN_COMPAT_H
