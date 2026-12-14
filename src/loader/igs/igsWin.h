// The IGS system on Windows (linuxloader.exe): the POSIX calls its files
// make of the host, as the ELF loader has them. The game's symbols (its
// executable's, its libraries') are the loader's native ones, else its
// bridges' (dlsym); the rest are the C runtime's.

#ifndef IGS_WIN_H
#define IGS_WIN_H

#ifdef _WIN32

#include <windows.h>
#include <direct.h>
#include <io.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 260
#endif

#define MAP_FAILED ((void *)-1)

#define RTLD_LAZY 1
#define RTLD_NOW 2
#define RTLD_NOLOAD 4
#define RTLD_DEFAULT ((void *)0)
#define RTLD_NEXT ((void *)-1)

// A symbol of the game's (its executable, its libraries), else the loader's
// bridge for it (igs.c).
void *igsWinSymbol(const char *name);

static inline void *igsWinDlsym(void *handle, const char *name)
{
    (void)handle;
    return igsWinSymbol(name);
}
#define dlsym igsWinDlsym

static inline void *igsWinDlopen(const char *name, int flags)
{
    (void)name;
    (void)flags;
    return NULL;
}
#define dlopen igsWinDlopen

static inline int igsWinMkdir(const char *path, int mode)
{
    (void)mode;
    return _mkdir(path);
}
#define mkdir igsWinMkdir

static inline int igsWinSetenv(const char *name, const char *value, int overwrite)
{
    if (!overwrite && getenv(name))
        return 0;
    return _putenv_s(name, value);
}
#define setenv igsWinSetenv

// The debugging traces' call stacks: the addresses only.
static inline int igsWinBacktrace(void **frames, int size)
{
    return CaptureStackBackTrace(1, (DWORD)size, frames, NULL);
}
#define backtrace igsWinBacktrace

static inline void igsWinBacktraceSymbolsFd(void *const *frames, int size, int fd)
{
    (void)fd;
    for (int i = 0; i < size; i++)
        printf("  %p\n", frames[i]);
}
#define backtrace_symbols_fd igsWinBacktraceSymbolsFd

#endif

#endif
