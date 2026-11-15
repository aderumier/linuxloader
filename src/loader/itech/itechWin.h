// The IT system on Windows (linuxloader.exe): the POSIX calls its files make
// of the host, as the ELF loader has them. dlsym finds the game's own
// symbols (it exports them all), else the loader's bridges; the game's
// descriptors are the loader's, so its reads, writes and ioctls on them go
// through the bridges (Linux's numbers and flags), not the C runtime.

#ifndef ITECH_WIN_H
#define ITECH_WIN_H

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#include <cpuid.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <x86intrin.h>
#include "../common/winClock.h"

#ifndef PATH_MAX
#define PATH_MAX 260
#endif

#define RTLD_DEFAULT ((void *)0)

void *bridgeFindNativeSymbol(const char *symbolName);
void *loaderBridgedSymbol(const char *name);
void *loaderLibrarySymbol(const char *name);

static inline void *itechWinSymbol(const char *name)
{
    void *symbol = bridgeFindNativeSymbol(name);
    if (!symbol)
        symbol = loaderBridgedSymbol(name);
    return symbol ? symbol : loaderLibrarySymbol(name);
}

static inline void *itechWinDlsym(void *handle, const char *name)
{
    (void)handle;
    return itechWinSymbol(name);
}
#define dlsym itechWinDlsym

static inline int itechWinMkdir(const char *path, int mode)
{
    (void)mode;
    return _mkdir(path);
}
#define mkdir itechWinMkdir

// The game's descriptors, through the loader's bridges. A negative one (a
// device that did not open: the game asks it anyway) fails as glibc's
// EBADF: the bridges' device hooks not opened are -1 too, and would take it.
#define ITECH_LINUX_O_RDWR 2

static inline int itechGameOpen(const char *path, int flags)
{
    static int (*f)(const char *, int, ...);
    if (!f)
        *(void **)&f = itechWinSymbol("open64");
    return f(path, flags);
}

static inline int itechGameIoctl(int fd, unsigned long request, void *arg)
{
    static int (*f)(int, unsigned long, ...);
    if (!f)
        *(void **)&f = itechWinSymbol("ioctl");
    if (fd < 0)
        return -1;
    return f(fd, request, arg);
}

static inline ssize_t itechGameRead(int fd, void *buffer, size_t n)
{
    static ssize_t (*f)(int, void *, size_t);
    if (!f)
        *(void **)&f = itechWinSymbol("read");
    if (fd < 0)
        return -1;
    return f(fd, buffer, n);
}

static inline ssize_t itechGameWrite(int fd, const void *buffer, size_t n)
{
    static ssize_t (*f)(int, const void *, size_t);
    if (!f)
        *(void **)&f = itechWinSymbol("write");
    if (fd < 0)
        return -1;
    return f(fd, buffer, n);
}

static inline int itechGameClose(int fd)
{
    static int (*f)(int);
    if (!f)
        *(void **)&f = itechWinSymbol("close");
    if (fd < 0)
        return -1;
    return f(fd);
}

// A read stream of text (Windows has no fmemopen): a temporary file, removed
// once closed.
static inline FILE *itechTextStream(const char *text)
{
    char dir[MAX_PATH], path[MAX_PATH];
    FILE *f;

    if (!GetTempPathA(sizeof(dir), dir) || !GetTempFileNameA(dir, "itg", 0, path) || !(f = fopen(path, "w+bD")))
        return NULL;
    fputs(text, f);
    rewind(f);
    return f;
}

// The TSC's rate in MHz, measured over 100 ms (the game times itself with
// it, as /proc/cpuinfo's "cpu MHz" gives it).
static inline double itechTscMhz(void)
{
    static double mhz;
    if (!mhz)
    {
        LARGE_INTEGER freq, start, end;
        unsigned long long ticks;

        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&start);
        ticks = __rdtsc();
        Sleep(100);
        QueryPerformanceCounter(&end);
        ticks = __rdtsc() - ticks;
        mhz = ticks / ((double)(end.QuadPart - start.QuadPart) / freq.QuadPart) / 1e6;
    }
    return mhz;
}

// The CPU's brand string (CPUID 0x80000002-4).
static inline const char *itechCpuName(void)
{
    static char name[49];
    if (!name[0])
    {
        unsigned int r[12];
        for (unsigned int i = 0; i < 3; i++)
            __cpuid(0x80000002 + i, r[i * 4], r[i * 4 + 1], r[i * 4 + 2], r[i * 4 + 3]);
        memcpy(name, r, 48);
        const char *p = name;
        while (*p == ' ')
            p++;
        memmove(name, p, strlen(p) + 1);
    }
    return name;
}

#endif

#endif
