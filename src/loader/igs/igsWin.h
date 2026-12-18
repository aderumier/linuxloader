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
#include "../common/winClock.h"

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


// Memory: anonymous mappings (the boards' registers and frame buffers) and
// protection changes (code patches).
#ifndef PROT_READ
#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4
#define MAP_PRIVATE 2
#define MAP_ANONYMOUS 0x20
#endif

static inline void *igsWinMmap(void *address, size_t size, int prot, int flags, int fd, long offset)
{
    (void)address;
    (void)prot;
    (void)flags;
    (void)fd;
    (void)offset;
    void *p = VirtualAlloc(NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    return p ? p : MAP_FAILED;
}
#define mmap igsWinMmap

static inline int igsWinMprotect(void *address, size_t size, int prot)
{
    DWORD old;
    DWORD mode = prot & PROT_EXEC ? (prot & PROT_WRITE ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ)
                                  : (prot & PROT_WRITE ? PAGE_READWRITE : PAGE_READONLY);
    return VirtualProtect(address, size, mode, &old) ? 0 : -1;
}
#define mprotect igsWinMprotect

// The game's descriptors (sockets, devices) are the loader's: its bridges
// (Linux's numbers, structures and flags) work on them, the C runtime's
// calls do not.
#define IGS_LINUX_F_GETFL 3
#define IGS_LINUX_F_SETFL 4
#define IGS_LINUX_O_NONBLOCK 04000
#define IGS_LINUX_POLLIN 1

struct igsLinuxPollFd
{
    int fd;
    short events, revents;
};

static inline int igsWinGameRead(int fd, void *buffer, size_t n)
{
    static int (*f)(int, void *, size_t);
    if (!f)
        *(void **)&f = igsWinSymbol("read");
    return f(fd, buffer, n);
}

static inline int igsWinGameWrite(int fd, const void *buffer, size_t n)
{
    static int (*f)(int, const void *, size_t);
    if (!f)
        *(void **)&f = igsWinSymbol("write");
    return f(fd, buffer, n);
}

static inline int igsWinGameClose(int fd)
{
    static int (*f)(int);
    if (!f)
        *(void **)&f = igsWinSymbol("close");
    return f(fd);
}

// The descriptor readable within ms milliseconds.
static inline int igsWinGameReadable(int fd, int ms)
{
    static int (*f)(struct igsLinuxPollFd *, unsigned long, int);
    if (!f)
        *(void **)&f = igsWinSymbol("poll");
    struct igsLinuxPollFd p = {fd, IGS_LINUX_POLLIN, 0};
    return f(&p, 1, ms) > 0 && (p.revents & IGS_LINUX_POLLIN);
}

static inline void igsWinGameNonBlocking(int fd)
{
    static int (*f)(int, int, ...);
    if (!f)
        *(void **)&f = igsWinSymbol("fcntl");
    f(fd, IGS_LINUX_F_SETFL, f(fd, IGS_LINUX_F_GETFL) | IGS_LINUX_O_NONBLOCK);
}

// glibc's memmem.
static inline void *igsWinMemmem(const void *haystack, size_t length, const void *needle, size_t size)
{
    const char *h = haystack;
    if (!size)
        return (void *)h;
    for (size_t i = 0; i + size <= length; i++)
        if (h[i] == *(const char *)needle && !memcmp(h + i, needle, size))
            return (void *)(h + i);
    return NULL;
}
#define memmem igsWinMemmem

// A connected pair of the game's stream sockets (Linux's socketpair): two
// loopback TCP ends, through the loader's bridges.
int igsWinGameSocketPair(int pair[2]);

#endif

#endif
