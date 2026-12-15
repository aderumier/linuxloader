// The Namco ES1 online layer and its games (WMMT4, WMMT5DX+, Gundam) on
// Windows (linuxloader.exe): the POSIX calls their files make of the host,
// as the ELF loader has them. The game's sockets are Winsock's (the network
// bridge hands them out), so the loader's servers use Winsock too; the
// game's symbols are the ELF loader's (its executable's, its libraries'),
// else its bridges'.

#ifndef NAMCO_WIN_H
#define NAMCO_WIN_H

#ifdef _WIN32

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <direct.h>
#include <io.h>
#include <errno.h>
#include <pthread.h>
#include <time.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 260
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

// The Linux getaddrinfo flags the (Linux-built) game passes.
#define NAMCO_AI_NUMERICHOST 0x0004
#define NAMCO_AI_ADDRCONFIG 0x0020

// glibc's struct ifaddrs and interface flags, which the games' getifaddrs
// answers are made of (Winsock's IFF_ values differ).
struct ifaddrs
{
    struct ifaddrs *ifa_next;
    char *ifa_name;
    unsigned int ifa_flags;
    struct sockaddr *ifa_addr;
    struct sockaddr *ifa_netmask;
    struct sockaddr *ifa_broadaddr;
    void *ifa_data;
};
#undef IFF_UP
#undef IFF_BROADCAST
#undef IFF_LOOPBACK
#undef IFF_RUNNING
#undef IFF_MULTICAST
#define IFF_UP 0x1
#define IFF_BROADCAST 0x2
#define IFF_LOOPBACK 0x8
#define IFF_RUNNING 0x40
#define IFF_MULTICAST 0x1000

typedef uint32_t in_addr_t;

// The host's own addresses (Gundam's check of what comes from this
// machine): the loopback's only, which it checks by itself.
static inline int getifaddrs(struct ifaddrs **list)
{
    *list = NULL;
    return -1;
}
static inline void freeifaddrs(struct ifaddrs *list)
{
    (void)list;
}

// glibc's reentrant time conversions (the C runtime's are the _s ones).
#include <time.h>
static inline struct tm *namcoWinLocaltimeR(const time_t *t, struct tm *result)
{
    return localtime_s(result, t) == 0 ? result : NULL;
}
static inline struct tm *namcoWinGmtimeR(const time_t *t, struct tm *result)
{
    return gmtime_s(result, t) == 0 ? result : NULL;
}
#define localtime_r namcoWinLocaltimeR
#define gmtime_r namcoWinGmtimeR

// clock_nanosleep to an absolute time (WMMT4's 60 Hz frame clock, its
// terminal's beat, Gundam's): winpthreads' refuses TIMER_ABSTIME on the
// monotonic clock (an error at once, a loop waiting on it spun for good).
// What is left is slept on a high-resolution timer, the last bit yielded.
static inline int namcoWinClockNanosleep(clockid_t clock, int flags, const struct timespec *request,
                                         struct timespec *remain)
{
    static __thread HANDLE timer;
    struct timespec now;
    double until;

    (void)remain;
    if (!request)
        return EINVAL;
    clock_gettime(clock, &now);
    until = request->tv_sec + request->tv_nsec / 1e9;
    if (!(flags & TIMER_ABSTIME))
        until += now.tv_sec + now.tv_nsec / 1e9;
    if (!timer)
        timer = CreateWaitableTimerExW(NULL, NULL, 0x2 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */,
                                       TIMER_ALL_ACCESS);
    for (;;)
    {
        double left;
        clock_gettime(clock, &now);
        left = until - (now.tv_sec + now.tv_nsec / 1e9);
        if (left <= 0)
            return 0;
        if (left > 0.0015 && timer)
        {
            LARGE_INTEGER due;
            due.QuadPart = -(LONGLONG)((left - 0.001) * 1e7); // 100 ns units, relative
            if (SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE))
            {
                WaitForSingleObject(timer, INFINITE);
                continue;
            }
        }
        if (left > 0.002)
            Sleep(1);
        else
            SwitchToThread();
    }
}
#define clock_nanosleep namcoWinClockNanosleep

// glibc's i386 struct msghdr and struct iovec: what the game passes to
// recvmsg (the bridge's, elfLoader/networkBridge.cpp, takes them so).
struct iovec
{
    void *iov_base;
    size_t iov_len;
};

struct msghdr
{
    void *msg_name;
    socklen_t msg_namelen;
    struct iovec *msg_iov;
    size_t msg_iovlen;
    void *msg_control;
    size_t msg_controllen;
    int msg_flags;
};

#define RTLD_LAZY 1
#define RTLD_NOW 2
#define RTLD_NOLOAD 4
#define RTLD_DEFAULT ((void *)0)
#define RTLD_NEXT ((void *)-1)

void *bridgeFindNativeSymbol(const char *symbolName);
void *loaderBridgedSymbol(const char *name);
void *bridgeDlopenHandle(const char *filename);
void *bridgeDlsymHandle(void *handle, const char *symbol);

void *GLHooks_RealGlProc(const char *name);
void *glImportFront(const char *name);

// RTLD_DEFAULT: the game's symbol, else the loader's bridge of that name,
// else for a GL entry point the host's behind a cdecl front (opengl32's are
// stdcall; Gundam's dome pass found no glBlitFramebuffer, no shader calls,
// and its picture stayed unscaled in the window's corner);
// RTLD_NEXT (what the loader's own interposer would reach): the bridge; a
// library's handle: its symbol.
static inline void *namcoWinDlsym(void *handle, const char *name)
{
    void *symbol;
    if (handle == RTLD_NEXT)
        return loaderBridgedSymbol(name);
    if (handle == RTLD_DEFAULT)
    {
        if ((symbol = bridgeFindNativeSymbol(name)) || (symbol = loaderBridgedSymbol(name)))
            return symbol;
        if (name && name[0] == 'g' && name[1] == 'l' && !(symbol = GLHooks_RealGlProc(name)))
            symbol = glImportFront(name);
        return symbol;
    }
    return bridgeDlsymHandle(handle, name);
}
#define dlsym namcoWinDlsym

static inline void *namcoWinDlopen(const char *name, int flags)
{
    (void)flags;
    return name ? bridgeDlopenHandle(name) : RTLD_DEFAULT;
}
#define dlopen namcoWinDlopen

static inline int namcoWinMkdir(const char *path, int mode)
{
    (void)mode;
    return _mkdir(path);
}
#define mkdir namcoWinMkdir

// The saves are written to a temporary file renamed over the old one: the
// C runtime's rename refuses an existing target.
static inline int namcoWinRename(const char *from, const char *to)
{
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED) ? 0 : -1;
}
#define rename namcoWinRename

#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4

static inline int namcoWinMprotect(void *address, size_t length, int protection)
{
    DWORD old;
    (void)protection; // only ever made writable and executable here
    return VirtualProtect(address, length, PAGE_EXECUTE_READWRITE, &old) ? 0 : -1;
}
#define mprotect namcoWinMprotect

// A socket of the loader's own (the Namco ES1 server's: handed to the game's
// OpenSSL, it is marked as one of the game's while open, networkBridge.cpp).
void bridgeSocketAdopt(int fd, int on);

static inline int namcoWinCloseSocket(int fd)
{
    bridgeSocketAdopt(fd, 0);
    return closesocket((SOCKET)(unsigned)fd);
}
#define closeSocket namcoWinCloseSocket

#else

#define closeSocket close

#endif

#endif
