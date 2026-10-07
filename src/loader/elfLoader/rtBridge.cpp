#include <set>
#include <mutex>
// Symbols the Raw Thrills games import that the other bridges do not cover:
// the glibc internals and FORTIFY wrappers their 2015 build was made with,
// the udev/ogg/theora libraries the cabinet ran (stubs, ogg/theora's
// only when the game has no copy of its own), and the CRT and
// win32 functions a 32-bit game looks up by its Linux names.

#include <string.h>
#if defined(_WIN32) || defined(__MINGW32__)

#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
#include <unwind.h>
#include <wchar.h>
#include <winsock2.h> // (before windows.h)
#include <windows.h>
#include <ws2tcpip.h>
#include <cerrno>

// <sys/mman.h>'s protections (the game's glibc values), the toolchain has no
// mman header on Windows.
#ifndef PROT_NONE
#define PROT_NONE 0
#define PROT_READ 0x1
#define PROT_WRITE 0x2
#define PROT_EXEC 0x4
#endif

#include "libcBridge.hpp"
#include "symbolResolver.hpp"
#include "rtBridge.hpp"
#include "memoryManager.hpp"
#include "wide32.hpp"

#include "../log/log.h"
#include "../rawthrills/rawthrills.h"
#include "../redirections/libcShared.h"
#include "../redirections/filesystemShared.h"
#include "../common/gamePath.h"

#define MAP(name, func) SymbolResolver::GetInstance().RegisterVTable(name, reinterpret_cast<void *>(func))
#define MAP_FALLBACK(name, func) SymbolResolver::GetInstance().RegisterFallback(name, reinterpret_cast<void *>(func))

// The loader's emulated semaphore (pthreadSemaphore.cpp), as the game's sem_t.
extern "C" int emuSemTrywait(void *sem);
extern "C" int isTeamplayGame(void);
extern "C" int isNamcoEs1Game(void);
extern "C" int namcoEs1DropCommand(const char *command);
extern "C" const char *namcoEs1CommandOutput(const char *command);

extern "C" int sharedOpen(const char *pathname, int flags, ...);

namespace RtBridge
{
    int bridgeVasprintf(char **ptr, const char *fmt, va_list args);

    // ------------------------------------------------------------------
    // C++ exception support: the personality of the Itanium ABI, from the
    // exe's statically linked libgcc (unwind-dw2). Referencing it pulls the
    // object into the exe; the _Unwind_* entry points come from the
    // libgcc_s_dw2-1.dll the resolver loads (see symbolResolver.cpp).

    // ------------------------------------------------------------------
    // The games' popen and system: the cabinet's paths in their commands,
    // as for the game's own file calls (see rawthrills.c). The others'
    // (the Roxor games') keep the libc bridge's.

    // sha1sum "file" (The Walking Dead's boot file test), which Windows
    // lacks: its output, "<40 hex digits>  file", from CryptoAPI's SHA-1 in
    // a temporary file read as the pipe. NULL if the file cannot be hashed.
    static FILE *sha1sumOutput(const char *cmd)
    {
        typedef BOOL(WINAPI * AcquireFn)(HCRYPTPROV *, LPCSTR, LPCSTR, DWORD, DWORD);
        typedef BOOL(WINAPI * CreateFn)(HCRYPTPROV, ALG_ID, HCRYPTKEY, DWORD, HCRYPTHASH *);
        typedef BOOL(WINAPI * DataFn)(HCRYPTHASH, const BYTE *, DWORD, DWORD);
        typedef BOOL(WINAPI * ParamFn)(HCRYPTHASH, DWORD, BYTE *, DWORD *, DWORD);
        typedef BOOL(WINAPI * DestroyFn)(HCRYPTHASH);
        typedef BOOL(WINAPI * ReleaseFn)(HCRYPTPROV, DWORD);
        HMODULE advapi = LoadLibraryA("advapi32.dll");
        AcquireFn acquire = (AcquireFn)(void (*)(void))GetProcAddress(advapi, "CryptAcquireContextA");
        CreateFn create = (CreateFn)(void (*)(void))GetProcAddress(advapi, "CryptCreateHash");
        DataFn data = (DataFn)(void (*)(void))GetProcAddress(advapi, "CryptHashData");
        ParamFn param = (ParamFn)(void (*)(void))GetProcAddress(advapi, "CryptGetHashParam");
        DestroyFn destroy = (DestroyFn)(void (*)(void))GetProcAddress(advapi, "CryptDestroyHash");
        ReleaseFn release = (ReleaseFn)(void (*)(void))GetProcAddress(advapi, "CryptReleaseContext");
        char path[MAX_PATH];
        const char *p = cmd + 8;
        size_t n = 0;

        while (*p == ' ')
            p++;
        char end = *p == '"' ? *p++ : ' ';
        while (*p && *p != end && n + 1 < sizeof(path))
            path[n++] = *p++;
        path[n] = 0;
        if (!acquire || !create || !data || !param || !destroy || !release)
            return NULL;

        FILE *in = fopen(path, "rb");
        if (!in)
            return NULL;
        HCRYPTPROV prov = 0;
        HCRYPTHASH hash = 0;
        BYTE digest[20];
        DWORD len = sizeof(digest);
        int ok = acquire(&prov, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT) &&
                 create(prov, CALG_SHA1, 0, 0, &hash);
        static BYTE chunk[1 << 16];
        size_t got;
        while (ok && (got = fread(chunk, 1, sizeof(chunk), in)) > 0)
            ok = data(hash, chunk, (DWORD)got, 0);
        ok = ok && param(hash, HP_HASHVAL, digest, &len, 0);
        fclose(in);
        if (hash)
            destroy(hash);
        if (prov)
            release(prov, 0);
        FILE *out = ok ? tmpfile() : NULL;
        if (!out)
            return NULL;
        for (DWORD i = 0; i < len; i++)
            fprintf(out, "%02x", digest[i]);
        fprintf(out, "  %s\n", path);
        rewind(out);
        return out;
    }

    // The popen answers made here (not pipes): pclose closes them.
    static std::set<FILE *> answered;
    static std::mutex answeredLock;

    int bridgeRtPclose(FILE *stream)
    {
        {
            std::lock_guard<std::mutex> guard(answeredLock);
            auto it = answered.find(stream);
            if (it != answered.end())
            {
                answered.erase(it);
                fclose(stream);
                return 0; // (exit status 0)
            }
        }
        return LibcBridge::bridgePclose(stream);
    }

    FILE *bridgeRtPopen(const char *command, const char *type)
    {
        // A Teamplay game's sound daemon (./stvsnd) fed through a pipe: run
        // as a second loader process. Should it not start, the game gets a
        // sink instead (it exits with 'sndPlay prob' when popen fails).
        if (isTeamplayGame() && command && type && type[0] == 'w' && !strncmp(command, "./", 2))
        {
            // Its own loader process, on the game's folder, the daemon's
            // command as the program to run; its stdin is this pipe. Its
            // settings: [LL_SOUND_INI] (no guns), else the defaults.
            char exe[MAX_PATH], dir[MAX_PATH], line[3 * MAX_PATH + 512];
            const char *ini = getenv("LL_SOUND_INI");
            if (GetModuleFileNameA(NULL, exe, sizeof(exe)) && GetCurrentDirectoryA(sizeof(dir), dir))
            {
                // cmd.exe /c drops the outer quotes: the whole line is quoted once more.
                if (ini && *ini)
                    snprintf(line, sizeof(line), "\"\"%s\" -c \"%s\" -g \"%s\" \"%s\"\"", exe, ini, dir, command + 2);
                else
                    snprintf(line, sizeof(line), "\"\"%s\" -g \"%s\" \"%s\"\"", exe, dir, command + 2);
                log_info("Teamplay: sound daemon: %s", line);
                fflush(stdout);
                fflush(stderr);
                // LL_SOUND_TRACE: the daemon (only) traces its exceptions.
                int trace = getenv("LL_SOUND_TRACE") != NULL;
                if (trace)
                    _putenv("ROXOR_TRACE=1");
                FILE *pipe = _popen(line, "wb");
                if (trace)
                    _putenv("ROXOR_TRACE=");
                if (pipe)
                    return pipe;
                log_warn("Teamplay: cannot start the sound daemon, no sound");
            }
            FILE *sink = fopen("NUL", "wb");
            if (sink)
                return sink;
        }
        // The Namco ES1 games' root commands (WMMT4's ethtool, traceroute,
        // date...): not run, the output they would print (the cabinet's link
        // up, its router a hop away), else none (namcoEs1.c).
        if (isNamcoEs1Game() && command && type && namcoEs1DropCommand(command))
        {
            const char *output = namcoEs1CommandOutput(command);
            FILE *out = tmpfile();
            log_info("Namco: popen %s answered", command);
            if (out)
            {
                if (output && type[0] == 'r')
                    fputs(output, out);
                rewind(out);
                std::lock_guard<std::mutex> guard(answeredLock);
                answered.insert(out);
                return out;
            }
        }
        if (!isRawThrillsGame())
            return LibcBridge::bridgePopen(command, type);
        char buf[4096];
        const char *cmd = rtRedirectCommand(command, buf, sizeof(buf));
        log_info("Intercepted popen: %s %s", cmd, type);
        if (!strncmp(cmd, "sha1sum ", 8) && type[0] == 'r')
        {
            FILE *out = sha1sumOutput(cmd);
            if (out)
                return out;
        }
        // The kernel release for the info screen (g6's SysInfoKernel):
        // Windows has no uname. The cabinets' Ubuntu 14.04 kernel.
        if (!strcmp(cmd, "uname -r") && type[0] == 'r')
        {
            FILE *out = tmpfile();
            if (out)
            {
                fputs("3.13.0-24-generic\n", out);
                rewind(out);
                return out;
            }
        }
        return popen(cmd, type);
    }

    int bridgeRtSystem(const char *command)
    {
        if (!isRawThrillsGame())
            return LibcBridge::bridgeSystem(command);
        char buf[4096];
        const char *cmd = rtRedirectCommand(command, buf, sizeof(buf));
        log_info("Intercepted system: %s", cmd);
        // The cmgr IR gun manager's scan for its USB serial cameras (Big Buck
        // Safari), "find /sys/devices/ ... > list" then "rm list": Windows'
        // find reads stdin forever. The list is empty, as on a desktop.
        if (!strncmp(cmd, "find /sys/", 10))
        {
            const char *out = strrchr(cmd, '>');
            if (!out)
                return 0;
            for (out++; *out == ' '; out++)
                ;
            FILE *f = fopen(out, "w");
            if (f)
                fclose(f);
            return 0;
        }
        if (!strncmp(cmd, "rm ", 3))
        {
            const char *path = cmd + 3;
            if (!strncmp(path, "-f ", 3))
                path += 3;
            remove(path);
            return 0;
        }
        return system(cmd);
    }

    // ------------------------------------------------------------------
    // FORTIFY wrappers: the plain functions, the flag ignored.

    int bridgeAsprintfChk(char **ptr, int flag, const char *fmt, ...)
    {
        (void)flag;
        va_list args;
        va_start(args, fmt);
        int r = bridgeVasprintf(ptr, fmt, args);
        va_end(args);
        return r;
    }

    int bridgePrintfChk(int flag, const char *fmt, ...)
    {
        (void)flag;
        va_list args;
        va_start(args, fmt);
        int n = vprintf(fmt, args);
        va_end(args);
        return n;
    }

    int bridgeSprintfChk(char *s, int flag, size_t destlen, const char *fmt, ...)
    {
        (void)flag;
        (void)destlen;
        va_list args;
        va_start(args, fmt);
        int n = vsprintf(s, fmt, args);
        va_end(args);
        return n;
    }

    int bridgeFwprintfChk(FILE *f, int flag, const uint32_t *fmt, ...)
    {
        (void)flag;
        va_list args;
        va_start(args, fmt);
        int n = wide32Vfprintf(f, fmt, args);
        va_end(args);
        return n;
    }

    int bridgeSwprintfChk(uint32_t *s, size_t n, int flag, size_t destlen, const uint32_t *fmt, ...)
    {
        (void)flag;
        (void)destlen;
        va_list args;
        va_start(args, fmt);
        int r = wide32Vsnprintf(s, n, fmt, args);
        va_end(args);
        return r;
    }

    int bridgeVsnprintfChk(char *s, size_t n, int flag, size_t destlen, const char *fmt, va_list args)
    {
        (void)flag;
        (void)destlen;
        return _vsnprintf(s, n, fmt, args);
    }

    int bridgeVsprintfChk(char *s, int flag, size_t destlen, const char *fmt, va_list args)
    {
        (void)flag;
        (void)destlen;
        return _vsnprintf(s, 0, fmt, args);
    }

    char *bridgeStpcpy(char *dst, const char *src)
    {
        char *p = dst;
        while ((*p++ = *src++))
            ;
        return p - 1;
    }

    // glibc's _chk: (dest, src, destlen); the size is the destination's.
    char *bridgeStpcpyChk(char *dst, const char *src, size_t destlen)
    {
        (void)destlen;
        return bridgeStpcpy(dst, src);
    }

    char *bridgeStrcpyChk(char *dst, const char *src, size_t destlen)
    {
        (void)destlen;
        return strcpy(dst, src);
    }

    char *bridgeStrcatChk(char *dst, const char *src, size_t destlen)
    {
        (void)destlen;
        return strcat(dst, src);
    }

    uint32_t *bridgeWcscpyChk(uint32_t *dst, const uint32_t *src, size_t destlen)
    {
        (void)destlen;
        uint32_t *d = dst;
        while ((*d++ = *src++))
            ;
        return dst;
    }

    // glibc's __wcsncpy_chk: (dest, src, n, destlen), glibc's 4-byte wchar_t.
    uint32_t *bridgeWcsncpyChk(uint32_t *dst, const uint32_t *src, size_t n, size_t destlen)
    {
        (void)destlen;
        size_t i;
        for (i = 0; i < n && src[i] != 0; i++)
            dst[i] = src[i];
        for (; i < n; i++)
            dst[i] = 0;
        return dst;
    }

    // glibc's __strncpy_chk and __strncat_chk: (s1, s2, n, s1len).
    char *bridgeStrncpyChk(char *dst, const char *src, size_t n, size_t dstsz)
    {
        (void)dstsz;
        return strncpy(dst, src, n);
    }

    char *bridgeStrncatChk(char *dst, const char *src, size_t n, size_t dstsz)
    {
        (void)dstsz;
        return strncat(dst, src, n);
    }

    // glibc's __fread_chk: (ptr, destlen, size, n, stream).
    size_t bridgeFreadChk(void *ptr, size_t destlen, size_t size, size_t n, FILE *f)
    {
        (void)destlen;
        return fread(ptr, size, n, f);
    }

    int bridgeFdeltaChk(int fd)
    {
        // glibc's __fdelt_chk: how many __fd_mask words select() copies.
        // Inert on Windows (sharedSelect's select returns 0), kept for the import.
        if (fd < 0)
            return 0;
        if (fd >= FD_SETSIZE)
            return FD_SETSIZE;
        return fd + 1;
    }

    // ------------------------------------------------------------------
    // glibc internals, as the MinGW CRT's or plain stand-ins.

    int bridgeFinitef(float x)
    {
        return isfinite(x);
    }

    int bridgeIsoFscanf(FILE *f, const char *fmt, ...)
    {
        va_list args;
        va_start(args, fmt);
        int n = vfscanf(f, fmt, args);
        va_end(args);
        return n;
    }

    int bridgeIsoSscanf(const char *s, const char *fmt, ...)
    {
        va_list args;
        va_start(args, fmt);
        int n = vsscanf(s, fmt, args);
        va_end(args);
        return n;
    }

    int bridgeOpen2(const char *path, int flags, ...)
    {
        mode_t mode = 0;
        if (flags & O_CREAT)
        {
            va_list args;
            va_start(args, flags);
            mode = (mode_t)va_arg(args, int);
            va_end(args);
        }
        return open(path, flags, mode);
    }

    char *bridgeStrtokR(char *s, const char *delims, char **save)
    {
        char *start, *end;

        if (!s)
            s = save ? *save : NULL;
        if (!s)
            return NULL;
        start = s;
        while (*start && strpbrk(start, delims) == start)
            start++;
        if (!*start)
        {
            if (save)
                *save = start;
            return NULL;
        }
        end = start;
        while (*end && strpbrk(end, delims) != end)
            end++;
        if (*end)
        {
            *end = '\0';
            end++;
        }
        if (save)
            *save = end;
        return start;
    }

    int *bridgeHErrnoLocation(void)
    {
        static int h = 0;
        return &h;
    }

    int bridgeSigRtMin(void)
    {
        return 32;
    }

    void (*bridgeSysvSignal(int signum, void (*handler)(int)))(int)
    {
        return (void (*)(int))signal(signum, (void (*)(int))handler);
    }

    // ------------------------------------------------------------------
    // The CRT, looked up by the names the game was built with.

    char *bridgeAsctimeR(const struct tm *t, char *buf)
    {
        const char *s = asctime(t);
        if (buf && s)
            strcpy(buf, s);
        return buf;
    }

    long bridgeAtol(const char *s)
    {
        return atol(s);
    }

    long long bridgeAtoll(const char *s)
    {
        return atoll(s);
    }

    int bridgeBacktrace(void **buffer, int max)
    {
        (void)buffer;
        (void)max;
        return 0;
    }

    char **bridgeBacktraceSymbols(void *const *buffer, int n)
    {
        (void)buffer;
        static const char unknown[] = "?";
        char **r = (char **)calloc((size_t)(n > 0 ? n : 1), sizeof(char *));
        for (int i = 0; i < n; i++)
            r[i] = (char *)unknown;
        return r;
    }

    float bridgeCeilf(float x)
    {
        return (float)ceil(x);
    }

    float bridgeFloorf(float x)
    {
        return (float)floor(x);
    }

    // Linux's clock() counts microseconds (CLOCKS_PER_SEC 1000000), the
    // Windows CRT's milliseconds: a game timing itself by it ran 1000 times
    // slow (Pirate Revenge's fade-in). The time since start, in
    // microseconds (the games busy-loop: their CPU time is the time).
    clock_t bridgeClock(void)
    {
        static LARGE_INTEGER frequency, start;
        LARGE_INTEGER now;
        if (!frequency.QuadPart)
        {
            QueryPerformanceFrequency(&frequency);
            QueryPerformanceCounter(&start);
        }
        QueryPerformanceCounter(&now);
        return (clock_t)(int32_t)((now.QuadPart - start.QuadPart) * 1000000 / frequency.QuadPart);
    }

    // glibc's sysconf, for the names the games ask (Linux _SC_ values).
    long bridgeSysconf(int name)
    {
        SYSTEM_INFO si;
        MEMORYSTATUSEX ms;
        GetSystemInfo(&si);
        ms.dwLength = sizeof(ms);
        GlobalMemoryStatusEx(&ms);
        switch (name)
        {
        case 2: // _SC_CLK_TCK
            return 100;
        case 4: // _SC_OPEN_MAX
            return 1024;
        case 30: // _SC_PAGESIZE
            return 4096;
        case 68: // _SC_THREAD_SAFE_FUNCTIONS: readdir_r and co. are there
            return 200809; // (old boost::filesystem walks with readdir otherwise)
        case 83: // _SC_NPROCESSORS_CONF
        case 84: // _SC_NPROCESSORS_ONLN
            return (long)si.dwNumberOfProcessors;
        case 85: // _SC_PHYS_PAGES
            return (long)(ms.ullTotalPhys / 4096 > 0x7fffffff ? 0x7fffffff : ms.ullTotalPhys / 4096);
        case 86: // _SC_AVPHYS_PAGES
            return (long)(ms.ullAvailPhys / 4096 > 0x7fffffff ? 0x7fffffff : ms.ullAvailPhys / 4096);
        }
        log_warn("sysconf(%d): not answered", name);
        errno = EINVAL;
        return -1;
    }

    int bridgeClockGetres(clockid_t clockid, struct linux_timespec *res)
    {
        (void)clockid;
        if (res)
        {
            res->tv_sec = 0;
            res->tv_nsec = 10000000;
        }
        return 0;
    }

    // glibc's Dl_info, as of the 2.19 the games were built with.
    struct RtDlInfo
    {
        const char *dli_fname;
        void *dli_fbase;
        const char *dli_sname;
        void *dli_saddr;
    };

    int bridgeDladdr(void *addr, RtDlInfo *info)
    {
        (void)addr;
        if (info)
        {
            info->dli_fname = "linuxloader";
            info->dli_fbase = NULL;
            info->dli_sname = NULL;
            info->dli_saddr = NULL;
        }
        return 0;
    }

    void *bridgeDlvsym(void *handle, const char *name, const char *version)
    {
        (void)version;
        return sharedDlsym(handle, name);
    }

    int bridgeEndmntent(void *stream)
    {
        (void)stream;
        return 0;
    }

    int bridgeEndutent(void)
    {
        return 0;
    }

    // glibc's struct addrinfo (ai_addr before ai_canonname: Winsock has
    // them the other way round), one allocation per entry with its address
    // and name behind it.
    struct LinuxAddrinfo
    {
        int ai_flags, ai_family, ai_socktype, ai_protocol;
        uint32_t ai_addrlen;
        void *ai_addr;
        char *ai_canonname;
        LinuxAddrinfo *ai_next;
    };

    void bridgeFreeAddrInfo(struct addrinfo *ai)
    {
        // (null for the lookups refused, see bridgeGetAddrInfo)
        for (LinuxAddrinfo *entry = (LinuxAddrinfo *)ai, *next; entry; entry = next)
        {
            next = entry->ai_next;
            free(entry);
        }
    }

    int bridgeFgetpos(FILE *stream, fpos_t *pos)
    {
        return fgetpos(stream, pos);
    }

    int bridgeFsetpos(FILE *stream, const fpos_t *pos)
    {
        return fsetpos(stream, pos);
    }

    int bridgeFwprintf(FILE *stream, const uint32_t *fmt, ...)
    {
        va_list args;
        va_start(args, fmt);
        int n = wide32Vfprintf(stream, fmt, args);
        va_end(args);
        return n;
    }

    // glibc's values.
    enum
    {
        L_AF_INET6 = 10,
        L_AI_PASSIVE = 0x1,
        L_AI_CANONNAME = 0x2,
        L_AI_NUMERICHOST = 0x4,
        L_AI_V4MAPPED = 0x8,
        L_AI_ALL = 0x10,
        L_AI_ADDRCONFIG = 0x20,
        L_AI_NUMERICSERV = 0x400,
        L_EAI_BADFLAGS = -1,
        L_EAI_NONAME = -2,
        L_EAI_AGAIN = -3,
        L_EAI_FAIL = -4,
        L_EAI_FAMILY = -6,
        L_EAI_SOCKTYPE = -7,
        L_EAI_SERVICE = -8,
        L_EAI_MEMORY = -10,
    };

    static int linuxFamily(int family)
    {
        return family == AF_INET6 ? L_AF_INET6 : family;
    }

    static int linuxEai(int error)
    {
        switch (error)
        {
        case WSAEINVAL: return L_EAI_BADFLAGS;
        case WSATRY_AGAIN: return L_EAI_AGAIN;
        case WSANO_RECOVERY: return L_EAI_FAIL;
        case WSAEAFNOSUPPORT: return L_EAI_FAMILY;
        case WSAESOCKTNOSUPPORT: return L_EAI_SOCKTYPE;
        case WSATYPE_NOT_FOUND: return L_EAI_SERVICE;
        case WSA_NOT_ENOUGH_MEMORY: return L_EAI_MEMORY;
        default: return L_EAI_NONAME;
        }
    }

    // Name lookups for the Namco ES1 games (their online layer, the
    // loader's own servers on this machine, boost::asio's resolvers): the
    // Winsock answer in glibc's layout. The other games are refused, as
    // before (their network code is not ported: their offline branch),
    // with glibc's EAI_NONAME: asio reads an unknown code as errno, which
    // was 0, a success with no address (WMMT5DX+ crashed on it).
    int bridgeGetAddrInfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **result)
    {
        // The caller passes a 4-byte pointer slot, not an addrinfo object:
        // clear only the pointer, never the struct behind it.
        if (result)
            *result = NULL;
        if (!result || !isNamcoEs1Game())
            return L_EAI_NONAME;

        const LinuxAddrinfo *linuxHints = (const LinuxAddrinfo *)hints;
        struct addrinfo winHints = {};
        if (linuxHints)
        {
            int f = linuxHints->ai_flags;
            winHints.ai_flags = (f & L_AI_PASSIVE ? AI_PASSIVE : 0) | (f & L_AI_CANONNAME ? AI_CANONNAME : 0) |
                                (f & L_AI_NUMERICHOST ? AI_NUMERICHOST : 0) | (f & L_AI_NUMERICSERV ? AI_NUMERICSERV : 0) |
                                (f & L_AI_V4MAPPED ? AI_V4MAPPED : 0) | (f & L_AI_ALL ? AI_ALL : 0) |
                                (f & L_AI_ADDRCONFIG ? AI_ADDRCONFIG : 0);
            winHints.ai_family = linuxHints->ai_family == L_AF_INET6 ? AF_INET6 : linuxHints->ai_family;
            winHints.ai_socktype = linuxHints->ai_socktype;
            winHints.ai_protocol = linuxHints->ai_protocol;
        }
        struct addrinfo *found = NULL;
        int error = getaddrinfo(node, service, linuxHints ? &winHints : NULL, &found);
        if (error)
            return linuxEai(error);

        LinuxAddrinfo *first = NULL, **tail = &first;
        for (struct addrinfo *a = found; a; a = a->ai_next)
        {
            size_t nameSize = a->ai_canonname ? strlen(a->ai_canonname) + 1 : 0;
            LinuxAddrinfo *entry = (LinuxAddrinfo *)calloc(1, sizeof(LinuxAddrinfo) + a->ai_addrlen + nameSize);
            if (!entry)
            {
                freeaddrinfo(found);
                bridgeFreeAddrInfo((struct addrinfo *)first);
                return L_EAI_MEMORY;
            }
            entry->ai_flags = linuxHints ? linuxHints->ai_flags : 0;
            entry->ai_family = linuxFamily(a->ai_family);
            entry->ai_socktype = a->ai_socktype;
            entry->ai_protocol = a->ai_protocol;
            entry->ai_addrlen = (uint32_t)a->ai_addrlen;
            entry->ai_addr = entry + 1;
            memcpy(entry->ai_addr, a->ai_addr, a->ai_addrlen);
            // (sa_family: the first 16 bits of both sockaddrs)
            *(uint16_t *)entry->ai_addr = (uint16_t)linuxFamily(a->ai_addr->sa_family);
            if (nameSize)
            {
                entry->ai_canonname = (char *)entry->ai_addr + a->ai_addrlen;
                memcpy(entry->ai_canonname, a->ai_canonname, nameSize);
            }
            *tail = entry;
            tail = &entry->ai_next;
        }
        freeaddrinfo(found);
        if (!first)
            return L_EAI_NONAME;
        *result = (struct addrinfo *)first;
        return 0;
    }

    // Its error, as the games log it (glibc's texts).
    const char *bridgeGaiStrerror(int error)
    {
        switch (error)
        {
        case 0: return "Success";
        case L_EAI_BADFLAGS: return "Bad value for ai_flags";
        case L_EAI_AGAIN: return "Temporary failure in name resolution";
        case L_EAI_FAIL: return "Non-recoverable failure in name resolution";
        case L_EAI_FAMILY: return "ai_family not supported";
        case L_EAI_SOCKTYPE: return "ai_socktype not supported";
        case L_EAI_SERVICE: return "Servname not supported for ai_socktype";
        case L_EAI_MEMORY: return "Memory allocation failure";
        default: return "Name or service not known";
        }
    }

    // No network interfaces by name for the games (MotoGP's link code).
    unsigned int bridgeIfNametoindex(const char *name)
    {
        (void)name;
        return 0;
    }

    char *bridgeIfIndextoname(unsigned int index, char *name)
    {
        (void)index;
        (void)name;
        return NULL;
    }

    // POSIX getopt, on the game's own optind and optarg (its copies: copy
    // relocations): The Act starts without options. Short options only.
    int bridgeGetopt(int argc, char *const argv[], const char *options)
    {
        int *optindPtr = (int *)bridgeFindNativeSymbol("optind");
        char **optargPtr = (char **)bridgeFindNativeSymbol("optarg");
        static int optind0 = 1;
        static char *optarg0;
        int &optind = optindPtr ? *optindPtr : optind0;
        char *&optarg = optargPtr ? *optargPtr : optarg0;
        static int next; // the character within the current argument

        if (optind <= 0)
            optind = 1, next = 0;
        if (optind >= argc || !argv[optind] || argv[optind][0] != '-' || !argv[optind][1])
            return -1;
        if (!strcmp(argv[optind], "--"))
        {
            optind++;
            return -1;
        }
        const char *arg = argv[optind];
        if (!next)
            next = 1;
        char c = arg[next++];
        const char *spec = options ? strchr(options, c) : NULL;
        if (!arg[next])
            optind++, next = 0;
        if (!spec || c == ':')
            return '?';
        if (spec[1] == ':')
        {
            if (next)
            {
                optarg = (char *)arg + next;
                optind++, next = 0;
            }
            else if (optind < argc)
                optarg = argv[optind++];
            else
                return options[0] == ':' ? ':' : '?';
        }
        return c;
    }

    // glibc's sched CPU set count (CPU_COUNT), ffmpeg's thread count.
    int bridgeSchedCpucount(size_t size, const unsigned long *set)
    {
        int n = 0;
        for (size_t i = 0; i < size / sizeof(unsigned long); i++)
            n += __builtin_popcountl(set[i]);
        return n;
    }

    unsigned long bridgeGetauxval(unsigned long type)
    {
        (void)type;
        return 0;
    }

    double bridgeExp2(double x)
    {
        return exp2(x);
    }

    // POSIX strerror_r (glibc's __xpg_strerror_r, GameMaker's runner): the
    // message copied, 0.
    int bridgeXpgStrerrorR(int error, char *buffer, size_t size)
    {
        if (!buffer || !size)
            return 34; // ERANGE
        snprintf(buffer, size, "%s", strerror(error));
        return 0;
    }

    // glibc's malloc tuning (Orange County Choppers Pinball's): the C
    // runtime's heap has none, the setting is taken (1, success).
    int bridgeMallopt(int param, int value)
    {
        (void)param;
        (void)value;
        return 1;
    }

    // glibc's malloc debugging and gprof's profiling, which Orange County
    // Choppers Pinball's start code turns on and off: none here.
    void bridgeMtrace(void) {}
    void bridgeMoncontrol(int mode) { (void)mode; }

    // Advice on a mapping's use: taken, nothing done.
    int bridgeMadvise(void *address, size_t length, int advice)
    {
        (void)address;
        (void)length;
        (void)advice;
        return 0;
    }

    // The usable size of a block of the game's heap, the C runtime's.
    size_t bridgeMallocUsableSize(void *block)
    {
        return block ? _msize(block) : 0;
    }

    // getrlimit64: struct rlimit64, two 64-bit RLIM64_INFINITY.
    int bridgeGetrlimit64(int resource, void *rlim)
    {
        (void)resource;
        if (rlim)
        {
            uint64_t *r = (uint64_t *)rlim;
            r[0] = r[1] = ~0ULL;
        }
        return 0;
    }

    // execle (the cabinet's reboot and update scripts): nothing is run.
    int bridgeExecle(const char *path, const char *arg, ...)
    {
        (void)arg;
        printf("not run: %s\n", path ? path : "(null)");
        errno = ENOENT;
        return -1;
    }

    // POSIX basename (glibc's __xpg_basename, <libgen.h>): the last
    // component, trailing slashes dropped in place; "." for NULL or "",
    // "/" for slashes only (Rockin' Bowl-O-Rama).
    char *bridgeXpgBasename(char *path)
    {
        static char dot[] = ".", slash[] = "/";
        if (!path || !*path)
            return dot;
        size_t n = strlen(path);
        while (n > 1 && path[n - 1] == '/')
            path[--n] = '\0';
        if (n == 1 && path[0] == '/')
            return slash;
        char *last = strrchr(path, '/');
        return last ? last + 1 : path;
    }

    // POSIX dirname: the path up to its last component, in place.
    char *bridgeDirname(char *path)
    {
        static char dot[] = ".";
        if (!path || !*path)
            return dot;
        size_t n = strlen(path);
        while (n > 1 && path[n - 1] == '/')
            path[--n] = '\0';
        char *last = strrchr(path, '/');
        if (!last)
            return dot;
        while (last > path && last[-1] == '/')
            last--;
        if (last == path)
            last++; // "/" itself
        *last = '\0';
        return path;
    }

    // The cabinet's interfaces, as simulated (the host's are never the
    // game's): loopback and eth0 (Rockin' Bowl-O-Rama lists them). glibc's
    // struct if_nameindex: index, name; a zero entry ends the list.
    struct LinuxIfNameindex
    {
        unsigned int index;
        const char *name;
    };

    void *bridgeIfNameindex(void)
    {
        static LinuxIfNameindex list[] = {{1, "lo"}, {2, "eth0"}, {0, NULL}};
        return list;
    }

    void bridgeIfFreenameindex(void *list)
    {
        (void)list;
    }

    // struct in6_addr in6addr_any: 16 zero bytes.
    static unsigned char rtIn6addrAny[16];

    int bridgeGetGid(void)
    {
        return 0;
    }

    int bridgeGetloginR(char *buf, size_t size)
    {
        if (size)
        {
            strncpy(buf, "loader", size - 1);
            buf[size - 1] = '\0';
        }
        return 0;
    }

    void *bridgeGetmntent(void)
    {
        return NULL;
    }

    int bridgeGetPpid(void)
    {
        return (int)GetCurrentProcessId();
    }

    // Linux i386 struct passwd.
    struct RtPasswd
    {
        char *pw_name;
        char *pw_passwd;
        uint32_t pw_uid;
        uint32_t pw_gid;
        char *pw_gecos;
        char *pw_dir;
        char *pw_shell;
    };

    // The one user: root-like ids, its home the game's folder (what a game
    // keeps under ~ stays with it; Counter Strike NEO reads pw_dir).
    int bridgeGetPwuidR(unsigned int uid, RtPasswd *pwd, char *buf, size_t size, RtPasswd **result)
    {
        (void)buf;
        (void)size;
        (void)uid;
        static char name[] = "loader", passwd[] = "x", gecos[] = "", dir[] = ".", shell[] = "/bin/sh";
        RtPasswd pw = {name, passwd, 0, 0, gecos, dir, shell};
        if (!pwd)
        {
            if (result)
                *result = NULL;
            return 22; // EINVAL
        }
        *pwd = pw;
        if (result)
            *result = pwd;
        return 0;
    }

    int bridgeGetUtentR(void *ubuf, void *ubufec)
    {
        (void)ubuf;
        (void)ubufec;
        return -1;
    }

    const char *bridgeInetNtop(int af, const void *src, char *dst, int size)
    {
        return InetNtopA(af, (const IN_ADDR *)src, dst, (DWORD)size);
    }

    void *bridgeSetmntent(const char *file, const char *type)
    {
        (void)file;
        (void)type;
        return NULL;
    }

    void *bridgeSetutent(void)
    {
        return NULL;
    }

    // glibc's iconv, the cabinet's text decoder: there is no multibyte
    // conversion in the game's own data (its scripts are UTF-8), so the
    // conversions the engine asks for are the identity's.

    // iconv on Windows' code pages: Speed Rider's ranking names are Big5,
    // turned into UTF-8 for Ogre (whose UTFString throws on raw Big5). A
    // charset Windows has no page for keeps the identity copy (as before).
    struct IconvPage
    {
        UINT from, to; // 0: identity
    };

    static UINT iconvCodePage(const char *name)
    {
        char n[32];
        size_t i = 0;
        if (!name)
            return 0;
        for (; name[i] && name[i] != '/' && i < sizeof(n) - 1; i++)
            n[i] = (char)toupper((unsigned char)name[i]);
        n[i] = 0;
        if (!strcmp(n, "UTF-8") || !strcmp(n, "UTF8"))
            return CP_UTF8;
        if (!strcmp(n, "BIG5") || !strcmp(n, "BIG-5") || !strcmp(n, "CP950") || !strcmp(n, "BIG5-HKSCS"))
            return 950;
        if (!strcmp(n, "GB2312") || !strcmp(n, "GBK") || !strcmp(n, "CP936") || !strcmp(n, "EUC-CN"))
            return 936;
        if (!strcmp(n, "GB18030"))
            return 54936;
        if (!strcmp(n, "SHIFT_JIS") || !strcmp(n, "SJIS") || !strcmp(n, "CP932"))
            return 932;
        if (!strcmp(n, "EUC-KR") || !strcmp(n, "CP949"))
            return 949;
        if (!strcmp(n, "UCS-2LE") || !strcmp(n, "UTF-16LE") || !strcmp(n, "UCS-2") || !strcmp(n, "UTF-16"))
            return 1200;
        if (!strcmp(n, "ISO-8859-1") || !strcmp(n, "LATIN1"))
            return 28591;
        if (!strcmp(n, "CP1252") || !strcmp(n, "WINDOWS-1252"))
            return 1252;
        return 0;
    }

    void *bridgeIconvOpen(const char *tocode, const char *fromcode)
    {
        IconvPage *cd = (IconvPage *)malloc(sizeof(IconvPage));
        if (!cd)
            return (void *)-1;
        cd->from = iconvCodePage(fromcode);
        cd->to = iconvCodePage(tocode);
        if (!cd->from || !cd->to || cd->from == cd->to)
            cd->from = cd->to = 0;
        return cd;
    }

    int bridgeIconvClose(void *cd)
    {
        if (cd && cd != (void *)-1)
            free(cd);
        return 0;
    }

    // The input length of the character at in (0: incomplete).
    static size_t iconvCharLength(UINT page, const unsigned char *in, size_t left)
    {
        size_t n = 1;
        if (page == 1200)
            n = left >= 4 && (in[1] & 0xfc) == 0xd8 ? 4 : 2;
        else if (page == CP_UTF8)
            n = in[0] < 0x80 ? 1 : in[0] >= 0xf0 ? 4 : in[0] >= 0xe0 ? 3 : 2;
        else if (page == 54936)
            n = in[0] < 0x81 ? 1 : left >= 2 && in[1] >= 0x30 && in[1] <= 0x39 ? 4 : 2;
        else if (IsDBCSLeadByteEx(page, in[0]))
            n = 2;
        return n <= left ? n : 0;
    }

    size_t bridgeIconv(void *handle, char **inbuf, size_t *inbytesleft, char **outbuf, size_t *outbytesleft)
    {
        IconvPage *cd = (IconvPage *)handle;
        if (!inbuf || !*inbuf)
            return 0; // reset: no shift state kept
        if (!outbuf || !*outbuf)
        {
            errno = 22; // Linux EINVAL
            return (size_t)-1;
        }
        if (!cd || cd == (void *)-1 || !cd->from)
        {
            size_t n = *inbytesleft > *outbytesleft ? *outbytesleft : *inbytesleft;
            memcpy(*outbuf, *inbuf, n);
            *inbuf += n;
            *inbytesleft -= n;
            *outbuf += n;
            *outbytesleft -= n;
            if (*inbytesleft)
            {
                errno = 7; // Linux E2BIG
                return (size_t)-1;
            }
            return 0;
        }
        while (*inbytesleft)
        {
            const unsigned char *in = (const unsigned char *)*inbuf;
            size_t len = iconvCharLength(cd->from, in, *inbytesleft);
            wchar_t wide[4];
            int wn;
            if (!len)
            {
                errno = 22; // incomplete sequence at the end
                return (size_t)-1;
            }
            if (cd->from == 1200)
            {
                memcpy(wide, in, len);
                wn = (int)(len / 2);
            }
            else
                wn = MultiByteToWideChar(cd->from, MB_ERR_INVALID_CHARS, (const char *)in, (int)len, wide, 4);
            if (wn <= 0)
            {
                errno = 84; // Linux EILSEQ
                return (size_t)-1;
            }
            char out[16];
            int on;
            if (cd->to == 1200)
            {
                memcpy(out, wide, wn * 2);
                on = wn * 2;
            }
            else
            {
                BOOL lossy = FALSE;
                BOOL *lossyArg = cd->to == CP_UTF8 || cd->to == 54936 ? NULL : &lossy;
                on = WideCharToMultiByte(cd->to, 0, wide, wn, out, sizeof(out), NULL, lossyArg);
                if (on <= 0 || lossy)
                {
                    errno = 84;
                    return (size_t)-1;
                }
            }
            if ((size_t)on > *outbytesleft)
            {
                errno = 7;
                return (size_t)-1;
            }
            memcpy(*outbuf, out, on);
            *outbuf += on;
            *outbytesleft -= on;
            *inbuf += len;
            *inbytesleft -= len;
        }
        return 0;
    }

    double bridgeLdexp(double x, int exp)
    {
        return ldexp(x, exp);
    }

    long bridgeLrint(double x)
    {
        return (long)lrint(x);
    }

    // (edx:eax on i386, as glibc's: Speed Rider)
    long long bridgeLlrint(double x)
    {
        return llrint(x);
    }

    long long bridgeLlrintf(float x)
    {
        return llrintf(x);
    }

    // libvorbis' (ll-deps, Jurassic Park's music).
    double bridgeRint(double x)
    {
        return rint(x);
    }

    // glibc's sincos takes double outputs (the float one is sincosf, below).
    void bridgeSincos(double x, double *sin, double *cos)
    {
        double s, c;
        sincos(x, &s, &c);
        if (sin)
            *sin = s;
        if (cos)
            *cos = c;
    }

    void bridgeSincosf(float x, float *sin, float *cos)
    {
        double s, c;
        sincos(x, &s, &c);
        if (sin)
            *sin = (float)s;
        if (cos)
            *cos = (float)c;
    }

    unsigned long long bridgeStrtoull(const char *s, char **end, int base)
    {
        return strtoull(s, end, base);
    }

    int bridgeSwprintf(uint32_t *s, size_t n, const uint32_t *fmt, ...)
    {
        va_list args;
        va_start(args, fmt);
        int r = wide32Vsnprintf(s, n, fmt, args);
        va_end(args);
        return r;
    }

    // The guest's va_list is the i386 one, a pointer into its stack: MinGW's.
    int bridgeVswprintf(uint32_t *s, size_t n, const uint32_t *fmt, va_list args)
    {
        return wide32Vsnprintf(s, n, fmt, args);
    }

    int bridgeVswprintfChk(uint32_t *s, size_t n, int flag, size_t destlen, const uint32_t *fmt, va_list args)
    {
        (void)flag;
        (void)destlen;
        return wide32Vsnprintf(s, n, fmt, args);
    }

    int bridgeSwscanf(const uint32_t *s, const uint32_t *fmt, ...)
    {
        va_list args;
        va_start(args, fmt);
        int r = wide32Vsscanf(s, fmt, args);
        va_end(args);
        return r;
    }

    long bridgeSyscall(long number, ...)
    {
        (void)number;
        return -1;
    }

    // glibc's struct sysinfo, i386 layout (72 bytes): the game reads its
    // memory out of it, so the offsets and size must match exactly.
    struct RtSysInfo
    {
        long uptime;
        unsigned long loads[3];
        unsigned long totalram, freeram, sharedram, bufferram, totalswap, freeswap;
        unsigned short procs;
        unsigned short padding;
        unsigned long totalhigh, freehigh;
        char _f[20];
    };
    static_assert(sizeof(RtSysInfo) == 72, "RtSysInfo must match the i386 guest struct");
    static_assert(offsetof(RtSysInfo, totalhigh) == 44 && offsetof(RtSysInfo, freehigh) == 48,
                  "RtSysInfo field offsets");

    int bridgeSysinfo(RtSysInfo *info)
    {
        if (!info)
            return -1;
        memset(info, 0, sizeof(*info));
        MEMORYSTATUSEX ms;
        ms.dwLength = sizeof(ms);
        if (GlobalMemoryStatusEx(&ms))
        {
            info->totalram = (unsigned long)(ms.ullTotalPhys / 1024);
            info->freeram = (unsigned long)(ms.ullAvailPhys / 1024);
        }
        info->uptime = (long)(GetTickCount() / 1000);
        info->procs = 1;
        return 0;
    }

    int bridgeTimerfdCreate(int flags)
    {
        (void)flags;
        return -1;
    }

    int bridgeTimerfdSettime(int fd, int flags, const void *new_setting, void *old_setting)
    {
        (void)fd;
        (void)flags;
        (void)new_setting;
        (void)old_setting;
        return 0;
    }

    int bridgeTtynameR(int fd, char *buffer, size_t size)
    {
        (void)fd;
        if (size)
            buffer[0] = '\0';
        return -1;
    }

    int bridgeVasprintf(char **ptr, const char *fmt, va_list args)
    {
        int n = vsnprintf(NULL, 0, fmt, args);
        if (n < 0)
            return -1;
        char *s = (char *)malloc((size_t)n + 1);
        if (!s)
            return -1;
        vsnprintf(s, (size_t)n + 1, fmt, args);
        *ptr = s;
        return n;
    }

    int bridgeWcscasecmp(const uint32_t *a, const uint32_t *b)
    {
        return wide32Casecmp(a, b);
    }

    uint32_t *bridgeWcscat(uint32_t *dst, const uint32_t *src)
    {
        return wide32Cat(dst, src);
    }

    uint32_t *bridgeWcsdup(const uint32_t *s)
    {
        size_t size = sizeof(uint32_t);
        for (const uint32_t *p = s; *p; p++)
            size += sizeof(uint32_t);
        // The game frees it: its allocator's.
        uint32_t *copy = (uint32_t *)MemoryManager::customMalloc(size);
        if (copy)
            memcpy(copy, s, size);
        return copy;
    }

    uint32_t *bridgeWcsncat(uint32_t *dst, const uint32_t *src, size_t n)
    {
        return wide32Ncat(dst, src, n);
    }

    uint32_t *bridgeWcstok(uint32_t *s, const uint32_t *delims, uint32_t **save)
    {
        return wide32Tok(s, delims, save);
    }

    long long bridgeWcstoll(const uint32_t *s, uint32_t **end, int base)
    {
        return wide32Toll(s, end, base);
    }

    unsigned long long bridgeWcstoull(const uint32_t *s, uint32_t **end, int base)
    {
        return wide32Toull(s, end, base);
    }

    // ------------------------------------------------------------------
    // Signals and threads: the libc-side signal set is glibc's 16-byte one,
    // and Windows has no signal mask to keep, so those are no-ops; the
    // pthread-side ones go to winpthread's, which read and write only their
    // own 4-byte word of the set.

    // glibc's sigset_t: 1024 bits, signal n at bit n - 1. Nothing delivers
    // them here, but a set is still read back (sigismember, the masks).
    int bridgeSigaddset(void *set, int signum)
    {
        if (!set || signum <= 0 || signum > 1024)
        {
            errno = EINVAL;
            return -1;
        }
        ((uint32_t *)set)[(signum - 1) / 32] |= 1u << ((signum - 1) % 32);
        return 0;
    }

    int bridgeSigdelset(void *set, int signum)
    {
        if (!set || signum <= 0 || signum > 1024)
        {
            errno = EINVAL;
            return -1;
        }
        ((uint32_t *)set)[(signum - 1) / 32] &= ~(1u << ((signum - 1) % 32));
        return 0;
    }

    int bridgeSigprocmask(int how, void *set, void *oldset)
    {
        (void)how;
        (void)set;
        (void)oldset;
        return 0;
    }

    int bridgePthreadKill(pthread_t thread, int sig)
    {
        return pthread_kill(thread, sig);
    }

    int bridgePthreadSigmask(int how, const void *set, void *oldset)
    {
        return pthread_sigmask(how, (const _sigset_t *)set, (_sigset_t *)oldset);
    }

    int bridgePthreadAttrSetinheritsched(pthread_attr_t *attr, int inheritsched)
    {
        return pthread_attr_setinheritsched(attr, inheritsched);
    }

    // Linux threads have only PTHREAD_SCOPE_SYSTEM (0): set or read, that
    // one (Rockin' Bowl-O-Rama).
    int bridgePthreadAttrSetscope(void *attr, int scope)
    {
        (void)attr;
        return scope == 0 ? 0 : 95; // ENOTSUP
    }

    int bridgePthreadAttrGetscope(const void *attr, int *scope)
    {
        (void)attr;
        if (scope)
            *scope = 0;
        return 0;
    }

    // ------------------------------------------------------------------
    // udev, the cabinet's hotplug: none, the engine's poll finds nothing.

    void *bridgeUdevNew(void)
    {
        return NULL;
    }

    int bridgeUdevUnref(void *udev)
    {
        (void)udev;
        return 0;
    }

    void *bridgeUdevEnumerateNew(void *udev)
    {
        (void)udev;
        return NULL;
    }

    int bridgeUdevEnumerateAddMatchSubsystem(void *en, const char *subsystem)
    {
        (void)en;
        (void)subsystem;
        return 0;
    }

    int bridgeUdevEnumerateScanDevices(void *en)
    {
        (void)en;
        return 0;
    }

    void *bridgeUdevEnumerateGetListEntry(void *en)
    {
        (void)en;
        return NULL;
    }

    int bridgeUdevEnumerateUnref(void *en)
    {
        (void)en;
        return 0;
    }

    const char *bridgeUdevListEntryGetName(void *entry)
    {
        (void)entry;
        return NULL;
    }

    void *bridgeUdevListEntryGetNext(void *list)
    {
        (void)list;
        return NULL;
    }

    void *bridgeUdevDeviceNewFromSyspath(void *udev, const char *syspath)
    {
        (void)udev;
        (void)syspath;
        return NULL;
    }

    void *bridgeUdevDeviceNewFromDevnum(void *udev, char type, unsigned long major, unsigned long minor)
    {
        (void)udev;
        (void)type;
        (void)major;
        (void)minor;
        return NULL;
    }

    void *bridgeUdevDeviceGetParentWithSubsystemDevtype(void *device, const char *subsystem, const char *devtype)
    {
        (void)device;
        (void)subsystem;
        (void)devtype;
        return NULL;
    }

    const char *bridgeUdevDeviceGetAction(void *device)
    {
        (void)device;
        return NULL;
    }

    const char *bridgeUdevDeviceGetDevnode(void *device)
    {
        (void)device;
        return NULL;
    }

    const char *bridgeUdevDeviceGetSysname(void *device)
    {
        (void)device;
        return NULL;
    }

    const char *bridgeUdevDeviceGetSysattrValue(void *device, const char *sysattr)
    {
        (void)device;
        (void)sysattr;
        return NULL;
    }

    int bridgeUdevDeviceUnref(void *device)
    {
        (void)device;
        return 0;
    }

    void *bridgeUdevMonitorNewFromNetlink(void *udev, int type)
    {
        (void)udev;
        (void)type;
        return NULL;
    }

    int bridgeUdevMonitorEnableReceiving(void *monitor)
    {
        (void)monitor;
        return -1;
    }

    int bridgeUdevMonitorFilterAddMatchSubsystemDevtype(void *monitor, const char *subsystem, const char *devtype)
    {
        (void)monitor;
        (void)subsystem;
        (void)devtype;
        return 0;
    }

    int bridgeUdevMonitorGetFd(void *monitor)
    {
        (void)monitor;
        return -1;
    }

    void *bridgeUdevMonitorReceiveDevice(void *monitor, void **device)
    {
        (void)monitor;
        if (device)
            *device = NULL;
        return NULL;
    }

    int bridgeUdevMonitorUnref(void *monitor)
    {
        (void)monitor;
        return 0;
    }

    // ------------------------------------------------------------------
    // ogg/theora, the cabinet's video, when the game does not ship the
    // libraries (fallbacks: Jurassic Park's lib/ has them, and its
    // libvorbis needs the real libogg): the engine's player fails its
    // inits and takes its no-video path. The inits zero the state, a
    // dump's .bss being what it is.

    int bridgeOggSyncInit(void *state)
    {
        if (state)
            memset(state, 0, 256);
        return -1;
    }

    // A buffer all the same: the g3 engine's player (Big Buck World) copies
    // the movie into it unchecked, as it reads on to the movie's end.
    void *bridgeOggSyncBuffer(void *state, long size)
    {
        static void *buffer;
        static long bufferSize;
        (void)state;
        if (size > bufferSize)
        {
            void *bigger = realloc(buffer, size);
            if (!bigger)
                return NULL;
            buffer = bigger;
            bufferSize = size;
        }
        return buffer;
    }

    long bridgeOggSyncWrote(void *state, long size)
    {
        (void)state;
        (void)size;
        return 0;
    }

    int bridgeOggSyncClear(void *state)
    {
        (void)state;
        return 0;
    }

    int bridgeOggSyncPageout(void *state, void *page)
    {
        (void)state;
        (void)page;
        return -1;
    }

    int bridgeOggPageBos(void *page)
    {
        (void)page;
        return -1;
    }

    long long bridgeOggPageSerialno(void *page)
    {
        (void)page;
        return 0;
    }

    int bridgeOggStreamInit(void *state)
    {
        if (state)
            memset(state, 0, 512);
        return -1;
    }

    int bridgeOggStreamPagein(void *state, void *page)
    {
        (void)state;
        (void)page;
        return -1;
    }

    int bridgeOggStreamFlush(void *state, void *page)
    {
        (void)state;
        (void)page;
        return -1;
    }

    int bridgeOggStreamPageout(void *state, void *page)
    {
        (void)state;
        (void)page;
        return -1;
    }

    int bridgeOggStreamPacketin(void *state, void *packet)
    {
        (void)state;
        (void)packet;
        return -1;
    }

    int bridgeOggStreamPacketout(void *state, void *packet, long *eos)
    {
        (void)state;
        (void)packet;
        if (eos)
            *eos = 0;
        return -1;
    }

    int bridgeOggStreamClear(void *state)
    {
        (void)state;
        return 0;
    }

    int bridgeTheoraInfoInit(void *info)
    {
        if (info)
            memset(info, 0, 64);
        return 0;
    }

    void bridgeTheoraInfoClear(void *info)
    {
        if (info)
            memset(info, 0, 64);
    }

    int bridgeTheoraDecodeInit(void *dec)
    {
        if (dec)
            memset(dec, 0, 512);
        return -1;
    }

    int bridgeTheoraDecodeHeader(void *dec, void *info, void *comment)
    {
        (void)dec;
        (void)info;
        (void)comment;
        return -1;
    }

    int bridgeTheoraDecodePacketin(void *dec, void *packet)
    {
        (void)dec;
        (void)packet;
        return -1;
    }

    int bridgeTheoraDecodeYUVout(void *dec, void *img)
    {
        (void)dec;
        (void)img;
        return -1;
    }

    long long bridgeTheoraGranuleFrame(void *granule)
    {
        (void)granule;
        return 0;
    }

    int bridgeTheoraGranuleTime(void *granule)
    {
        (void)granule;
        return 0;
    }

    void bridgeTheoraCommentInit(void *comment)
    {
        if (comment)
            memset(comment, 0, 64);
    }

    void bridgeTheoraCommentClear(void *comment)
    {
        if (comment)
            memset(comment, 0, 64);
    }

    const char *bridgeTheoraCommentQuery(void *comment, const char *field, unsigned long *num)
    {
        (void)comment;
        (void)field;
        if (num)
            *num = 0;
        return NULL;
    }

    int bridgeTheoraCommentAdd(void *comment, const char *field, const char *values)
    {
        (void)comment;
        (void)field;
        (void)values;
        return -1;
    }

    int bridgeTheoraEncodeInit(void *enc)
    {
        if (enc)
            memset(enc, 0, 512);
        return -1;
    }

    int bridgeTheoraEncodeInit2(void *enc)
    {
        if (enc)
            memset(enc, 0, 512);
        return -1;
    }

    int bridgeTheoraEncodeHeader(void *enc, void *info, void *comment)
    {
        (void)enc;
        (void)info;
        (void)comment;
        return -1;
    }

    int bridgeTheoraEncodePacketout(void *enc, void *packet, int *end)
    {
        (void)enc;
        (void)packet;
        if (end)
            *end = 0;
        return -1;
    }

    void bridgeTheoraEncodeYUVin(void *enc, unsigned char Y, unsigned char U, unsigned char V)
    {
        (void)enc;
        (void)Y;
        (void)U;
        (void)V;
    }

    int bridgeTheoraEncodeComment(void *enc, void *comment)
    {
        (void)enc;
        (void)comment;
        return -1;
    }

    int bridgeTheoraEncodeTables(void *enc, void *buf, long size)
    {
        (void)enc;
        (void)buf;
        (void)size;
        return -1;
    }

    // Not in the public libtheora API (the engine's build has its own):
    // the decoder's clear, a no-op here.
    void bridgeTheoraClear(void *dec)
    {
        (void)dec;
    }

    // ------------------------------------------------------------------
    // NxCooking: the library's own entry, its functions come from the
    // cabinet's libNxCooking.so the loader loads as a native ELF. Only when
    // no library exports it: Tippin' Bloks' libPhysXLoader.so.1 does (its
    // cooking library, used from a static constructor).

    int bridgeNxGetCookingLib(void)
    {
        return 0;
    }

    // ------------------------------------------------------------------
    // Misc libc and glibc internals the games import: on Windows, or plain
    // stand-ins (the cabinet's on the cabinet; here enough not to crash).

    int bridgeMprotect(void *addr, size_t len, int prot)
    {
        DWORD newProt;
        if (prot & PROT_EXEC)
            newProt = (prot & PROT_WRITE) ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ;
        else if (prot & PROT_WRITE)
            newProt = PAGE_READWRITE;
        else if (prot & PROT_READ)
            newProt = PAGE_READONLY;
        else
            newProt = PAGE_NOACCESS;
        DWORD oldProt = 0;
        return VirtualProtect(addr, len, newProt, &oldProt) ? 0 : -1;
    }

    // The i386 guest struct rlimit: two 4-byte rlim_t (8 bytes total).
    struct RtRlimit
    {
        unsigned long rlim_cur;
        unsigned long rlim_max;
    };
    static_assert(sizeof(RtRlimit) == 8, "RtRlimit must match the i386 guest struct");

    int bridgeGetrlimit(int resource, void *rlim)
    {
        (void)resource;
        // RLIM_INFINITY for both.
        if (rlim)
        {
            RtRlimit *r = (RtRlimit *)rlim;
            r->rlim_cur = 0xFFFFFFFFUL;
            r->rlim_max = 0xFFFFFFFFUL;
        }
        return 0;
    }

    int bridgePtrace(int request, int pid, void *addr, void *data)
    {
        (void)request;
        (void)pid;
        (void)addr;
        (void)data;
        return 0;
    }

    int bridgeSetpriority(int which, int who, int prio)
    {
        (void)which;
        (void)who;
        (void)prio;
        return 0;
    }

    int bridgePrctl(int option, unsigned long a2, unsigned long a3, unsigned long a4, unsigned long a5)
    {
        (void)option;
        (void)a2;
        (void)a3;
        (void)a4;
        (void)a5;
        return 0;
    }

    time_t bridgeTimegm(struct tm *t)
    {
        // Broken-down UTC time to a time_t (the POSIX days-from-civil).
        long long y = t->tm_year + 1900;
        int m = t->tm_mon + 1;
        if (m <= 2)
            y -= 1;
        long long era = (y >= 0 ? y : y - 399) / 400;
        int yoe = (int)(y - era * 400);
        int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + t->tm_mday - 1;
        int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        long long days = era * 146097 + doe - 719468;
        return (time_t)(days * 86400LL + t->tm_hour * 3600 + t->tm_min * 60 + t->tm_sec);
    }

    double bridgeScalbn(double x, int exp)
    {
        return scalbn(x, exp);
    }

    float bridgeScalbnf(float x, int exp)
    {
        return scalbnf(x, exp);
    }

    long long bridgeStrtoll(const char *nptr, char **endptr, int base)
    {
        return strtoll(nptr, endptr, base);
    }

    int bridgeIsoVsscanf(const char *s, const char *fmt, va_list args)
    {
        return vsscanf(s, fmt, args);
    }

    char *bridgeGetlogin(void)
    {
        static const char *login = "root";
        return (char *)login;
    }

    char *bridgeTtyname(int fd)
    {
        (void)fd;
        static const char *tty = "/dev/tty";
        return (char *)tty;
    }

    void *bridgeGetutxent(void)
    {
        return NULL;
    }

    int bridgeSetutxent(void)
    {
        return 0;
    }

    void bridgeEndutxent(void)
    {
    }

    long bridgeGetpgid(int pid)
    {
        (void)pid;
        return (long)_getpid();
    }

    int bridgeSetpgid(int pid, int pgid)
    {
        (void)pid;
        (void)pgid;
        return 0;
    }

    unsigned int bridgeGnuDevMajor(unsigned long dev)
    {
        return (unsigned int)(((dev >> 8) & 0xff) | ((dev >> 16) & 0xffffff00));
    }

    unsigned int bridgeGnuDevMinor(unsigned long dev)
    {
        return (unsigned int)((dev & 0xff) | ((dev >> 8) & 0xffffff00));
    }

    unsigned long bridgeGnuMakedev(unsigned int major, unsigned int minor)
    {
        unsigned long dev = 0;
        dev |= (minor & 0xff);
        dev |= ((unsigned long)(major & 0xffff) << 8);
        dev |= ((unsigned long)(minor >> 8) << 12);
        return dev;
    }

    int bridgeSigqueue(int pid, int sig, void *value)
    {
        (void)pid;
        (void)sig;
        (void)value;
        return 0;
    }

    int bridgeGetifaddrs(void **ifap)
    {
        if (ifap)
            *ifap = NULL;
        return -1;
    }

    void bridgeFreeifaddrs(void *ifa)
    {
        (void)ifa;
    }

    int bridgeGetnameinfo(void *sa, int salen, char *host, size_t hostlen, char *serv, size_t servlen, int flags)
    {
        (void)sa;
        (void)salen;
        (void)flags;
        if (host && hostlen)
            host[0] = 0;
        if (serv && servlen)
            serv[0] = 0;
        return -1;
    }

    int bridgeSemTimedwait(void *sem, void *ts)
    {
        (void)ts;
        // Never block past the (unused) timeout: a ready semaphore is
        // consumed, an empty one times out, as the game's path expects.
        if (emuSemTrywait(sem) == 0)
            return 0;
        errno = ETIMEDOUT;
        return -1;
    }

    int bridgeStatvfs(const char *path, void *buf)
    {
        (void)path;
        if (buf)
            memset(buf, 0, 64);
        return 0;
    }

    int bridgeStatfs(const char *path, void *buf)
    {
        (void)path;
        if (buf)
            memset(buf, 0, 64);
        return 0;
    }

    int bridgeDlIteratePhdr(void *callback, void *data)
    {
        (void)callback;
        (void)data;
        return 0;
    }

    // ------------------------------------------------------------------
    // The remaining libc/libm names the 32-bit games import that MinGW
    // does not export under their Linux names.

    // The Namco ES1 games' (Nirin, Tank! Tank! Tank!, Dead Heat, Maximum Heat
    // 3D, Dead Heat Riders): threads pinned to a CPU, named, locked in RAM
    // (all answered done), the CPU count, the disk's free space.
    int bridgePthreadSetaffinityNp(unsigned long thread, size_t size, const void *set)
    {
        (void)thread, (void)size, (void)set;
        return 0;
    }

    // Every CPU, as a mask of size bytes.
    int bridgePthreadGetaffinityNp(unsigned long thread, size_t size, void *set)
    {
        (void)thread;
        if (!set)
            return 22; // EINVAL
        memset(set, 0, size);
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        for (DWORD i = 0; i < si.dwNumberOfProcessors && i / 8 < size; i++)
            ((unsigned char *)set)[i / 8] |= 1 << (i % 8);
        return 0;
    }

    int bridgePthreadSetnameNp(unsigned long thread, const char *name)
    {
        (void)thread, (void)name;
        return 0;
    }

    // Linux's struct sched_param: its priority only, 0 (SCHED_OTHER).
    int bridgePthreadAttrGetschedparam(const void *attr, int *param)
    {
        (void)attr;
        if (param)
            *param = 0;
        return 0;
    }

    int bridgeSchedGetcpu(void)
    {
        return (int)GetCurrentProcessorNumber();
    }

    int bridgeGetNprocs(void)
    {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        return (int)si.dwNumberOfProcessors;
    }

    int bridgeMlockall(int flags)
    {
        (void)flags;
        return 0;
    }

    int bridgeMunlockall(void)
    {
        return 0;
    }

    int bridgeAbs(int j)
    {
        return j < 0 ? -j : j;
    }

    float bridgeLog2f(float x)
    {
        return log2f(x);
    }

    int bridgeAsprintf(char **ptr, const char *fmt, ...)
    {
        va_list args;
        va_start(args, fmt);
        int r = bridgeVasprintf(ptr, fmt, args);
        va_end(args);
        return r;
    }

    // No message catalogs: catgets answers its default.
    void *bridgeCatopen(const char *name, int flag)
    {
        (void)name, (void)flag;
        return (void *)-1;
    }

    char *bridgeCatgets(void *catd, int set, int number, const char *message)
    {
        (void)catd, (void)set, (void)number;
        return (char *)message;
    }

    int bridgeIsoc23Sscanf(const char *s, const char *fmt, ...)
    {
        va_list args;
        va_start(args, fmt);
        int n = vsscanf(s, fmt, args);
        va_end(args);
        return n;
    }

    long bridgeIsoc23Strtol(const char *s, char **end, int base)
    {
        return strtol(s, end, base);
    }

    unsigned long bridgeIsoc23Strtoul(const char *s, char **end, int base)
    {
        return strtoul(s, end, base);
    }

    // No hard links: refused, as on a file system without them (EPERM).
    int bridgeLink(const char *from, const char *to)
    {
        (void)from, (void)to;
        errno = 1;
        return -1;
    }

    // _PC_NAME_MAX 255, _PC_PATH_MAX 4096, the rest unlimited (-1).
    long bridgePathconf(const char *path, int name)
    {
        (void)path;
        if (name == 3)
            return 255;
        if (name == 4)
            return 4096;
        return -1;
    }

    // Linux i386's struct statvfs64, filled from the current drive.
    struct LinuxStatvfs64
    {
        uint32_t f_bsize, f_frsize;
        uint64_t f_blocks, f_bfree, f_bavail, f_files, f_ffree, f_favail;
        uint32_t f_fsid, f_unused, f_flag, f_namemax;
        int32_t spare[6];
    };
    static_assert(sizeof(LinuxStatvfs64) == 96, "Linux i386 statvfs64");

    int bridgeStatvfs64(const char *path, LinuxStatvfs64 *buf)
    {
        (void)path;
        if (!buf)
        {
            errno = 14; // EFAULT
            return -1;
        }
        memset(buf, 0, sizeof(*buf));
        ULARGE_INTEGER avail, total, freeBytes;
        if (!GetDiskFreeSpaceExA(NULL, &avail, &total, &freeBytes))
            avail.QuadPart = total.QuadPart = freeBytes.QuadPart = 64ULL << 30;
        buf->f_bsize = buf->f_frsize = 4096;
        buf->f_blocks = total.QuadPart / 4096;
        buf->f_bfree = freeBytes.QuadPart / 4096;
        buf->f_bavail = avail.QuadPart / 4096;
        buf->f_files = buf->f_ffree = buf->f_favail = 1u << 20;
        buf->f_namemax = 255;
        return 0;
    }

    // A temporary file in the game's tmp folder, deleted when closed.
    FILE *bridgeTmpfile(void)
    {
        char dir[MAX_PATH], name[MAX_PATH];
        CreateDirectoryA("tmp", NULL);
        if (!GetFullPathNameA("tmp", sizeof(dir), dir, NULL) || !GetTempFileNameA(dir, "ll", 0, name))
            return NULL;
        return fopen(name, "w+bD");
    }

    // Speed Driver 3's libc (the game, its static OpenAL, its Ogre and
    // libraries): what the CRT lacks or names otherwise.
    static int bridgeIsgraph(int c)
    {
        return isgraph(c);
    }

    static long bridgeLrintf(float x)
    {
        return lrintf(x);
    }

    static float bridgeRintf(float x)
    {
        return rintf(x);
    }

    static int bridgeIoPutc(int c, FILE *f)
    {
        return putc(c, f);
    }

    static void *bridgeMemmem(const void *hay, size_t hayLen, const void *needle, size_t needleLen)
    {
        const char *h = (const char *)hay;
        if (!needleLen)
            return (void *)hay;
        for (size_t i = 0; i + needleLen <= hayLen; i++)
            if (h[i] == *(const char *)needle && !memcmp(h + i, needle, needleLen))
                return (void *)(h + i);
        return NULL;
    }

    static void *bridgeRawmemchr(const void *s, int c)
    {
        const unsigned char *p = (const unsigned char *)s;
        while (*p != (unsigned char)c)
            p++;
        return (void *)p;
    }

    static void *bridgeMemmoveChk(void *d, const void *s, size_t n, size_t dlen)
    {
        return memmove(d, s, n);
    }

    // (the "C" locale's: ASCII only; Linux's wchar_t is 32-bit)
    static int bridgeWctombChk(char *s, uint32_t wc, size_t len)
    {
        if (!s)
            return 0;
        if (wc > 0x7f)
        {
            errno = EILSEQ;
            return -1;
        }
        *s = (char)wc;
        return 1;
    }

    static unsigned long long bridgeStrtoullInternal(const char *s, char **e, int base, int group)
    {
        return strtoull(s, e, base);
    }

    static void bridgeSwab(const void *from, void *to, ssize_t n)
    {
        const char *f = (const char *)from;
        char *t = (char *)to;
        for (ssize_t i = 0; i + 1 < n; i += 2)
        {
            char a = f[i];
            t[i] = f[i + 1];
            t[i + 1] = a;
        }
    }

    static void *bridgeLfind(const void *key, const void *base, size_t *nmemb, size_t size,
                             int (*compar)(const void *, const void *))
    {
        for (size_t i = 0; i < *nmemb; i++)
            if (!compar(key, (const char *)base + i * size))
                return (void *)((const char *)base + i * size);
        return NULL;
    }

    static int bridgeFseeko(FILE *f, long offset, int whence)
    {
        return sharedFseek(f, offset, whence);
    }

    static long bridgeFtello(FILE *f)
    {
        return sharedFtell(f);
    }

    // i386 struct rusage: two timevals, then 14 longs. The process' CPU
    // times; the rest 0.
    static int bridgeGetrusage(int who, uint32_t *usage)
    {
        FILETIME c, e, k, u;
        memset(usage, 0, 18 * 4);
        if (GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u))
        {
            uint64_t user = (((uint64_t)u.dwHighDateTime << 32) | u.dwLowDateTime) / 10;
            uint64_t kernel = (((uint64_t)k.dwHighDateTime << 32) | k.dwLowDateTime) / 10;
            usage[0] = (uint32_t)(user / 1000000);
            usage[1] = (uint32_t)(user % 1000000);
            usage[2] = (uint32_t)(kernel / 1000000);
            usage[3] = (uint32_t)(kernel % 1000000);
        }
        return 0;
    }

    // No configuration strings: none asked here is needed.
    static size_t bridgeConfstr(int name, char *buf, size_t len)
    {
        errno = EINVAL;
        return 0;
    }

    // Growing a mapping in place: never (the callers then copy).
    static void *bridgeMremap(void *old, size_t oldSize, size_t newSize, int flags, ...)
    {
        errno = ENOMEM;
        return (void *)-1;
    }

    // The template's XXXXXX made unique, the file created there (the
    // loader's open: the game's path is redirected as for its other files).
    int bridgeMkstemp(char *tmpl)
    {
        size_t n = tmpl ? strlen(tmpl) : 0;
        if (n < 6 || strcmp(tmpl + n - 6, "XXXXXX"))
        {
            errno = 22;
            return -1;
        }
        static const char chars[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
        static unsigned seed;
        if (!seed)
            seed = GetTickCount() ^ GetCurrentProcessId();
        for (int attempt = 0; attempt < 100; attempt++)
        {
            for (int i = 0; i < 6; i++)
            {
                seed = seed * 1103515245 + 12345;
                tmpl[n - 6 + i] = chars[(seed >> 16) % (sizeof(chars) - 1)];
            }
            int fd = sharedOpen(tmpl, 2 | 0x40 | 0x80, 0600); // O_RDWR | O_CREAT | O_EXCL
            if (fd >= 0 || errno != EEXIST)
                return fd;
        }
        return -1;
    }

    // The program break (WMMT3 measures its memory with sbrk): a 64 MiB
    // region of its own, committed as it grows.
    static char *breakBase, *breakEnd;
    static const size_t BREAK_SIZE = 64u << 20;

    static int breakInit(void)
    {
        if (!breakBase)
        {
            breakBase = (char *)VirtualAlloc(NULL, BREAK_SIZE, MEM_RESERVE, PAGE_READWRITE);
            breakEnd = breakBase;
        }
        return breakBase != NULL;
    }

    int bridgeBrk(void *addr)
    {
        char *end = (char *)addr;
        if (!breakInit() || end < breakBase || end > breakBase + BREAK_SIZE)
        {
            errno = 12; // ENOMEM
            return -1;
        }
        if (end > breakEnd && !VirtualAlloc(breakEnd, (size_t)(end - breakEnd), MEM_COMMIT, PAGE_READWRITE))
        {
            errno = 12;
            return -1;
        }
        breakEnd = end;
        return 0;
    }

    void *bridgeSbrk(intptr_t increment)
    {
        if (!breakInit())
        {
            errno = 12;
            return (void *)-1;
        }
        char *old = breakEnd;
        if (increment && bridgeBrk(breakEnd + increment) != 0)
            return (void *)-1;
        return old;
    }

    int bridgeStubZero(void)
    {
        return 0;
    }

    void bridgeStubVoid(void)
    {
    }

    int bridgeFtruncate(int fd, int32_t length)
    {
        return _chsize(fd, length) == 0 ? 0 : -1;
    }

    int bridgeSetsid(void)
    {
        return (int)GetCurrentProcessId();
    }

    const char *bridgeGnuGetLibcVersion(void)
    {
        return "2.5";
    }

    void bridgeSetbuf(FILE *stream, char *buf)
    {
        setvbuf(stream, buf, buf ? _IOFBF : _IONBF, BUFSIZ);
    }

    // System V IPC keys: from the path (as glibc does from its inode and
    // device) and the project id; -1 when the path does not exist.
    int bridgeFtok(const char *path, int id)
    {
        char buf[MAX_PATH], winPath[MAX_PATH];
        if (!path)
            return -1;
        path = gameRedirectPath(path, buf, sizeof(buf));
        ConvertPath(winPath, path, sizeof(winPath));
        if (GetFileAttributesA(winPath) == INVALID_FILE_ATTRIBUTES)
        {
            errno = 2; // ENOENT
            return -1;
        }
        uint32_t h = 2166136261u;
        for (const char *p = winPath; *p; p++)
            h = (h ^ (unsigned char)tolower((unsigned char)*p)) * 16777619u;
        return (int)((h & 0xffffff) | ((uint32_t)(id & 0xff) << 24));
    }

    // ITIMER_REAL, for the threads that sigwait() for its SIGALRM (the
    // Namco N2 I/O thread ticks every 20 ms that way). No signal is sent:
    // sigwait() on SIGALRM sleeps until the timer's next expiry.
    struct LinuxTimeval
    {
        int32_t sec, usec;
    };
    struct LinuxItimerval
    {
        LinuxTimeval interval, value;
    };

    static SRWLOCK alarmLock = SRWLOCK_INIT;
    static int64_t alarmNext, alarmInterval; // QPC ticks; alarmNext 0 = disarmed

    static int64_t qpcNow(void)
    {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        return t.QuadPart;
    }

    static int64_t qpcFreq(void)
    {
        static int64_t f;
        if (!f)
        {
            LARGE_INTEGER t;
            QueryPerformanceFrequency(&t);
            f = t.QuadPart;
        }
        return f;
    }

    static int64_t toTicks(const LinuxTimeval &tv)
    {
        return ((int64_t)tv.sec * 1000000 + tv.usec) * qpcFreq() / 1000000;
    }

    static LinuxTimeval toTimeval(int64_t ticks)
    {
        int64_t us = ticks * 1000000 / qpcFreq();
        return {(int32_t)(us / 1000000), (int32_t)(us % 1000000)};
    }

    static void alarmGet(LinuxItimerval *out)
    {
        int64_t left = alarmNext ? alarmNext - qpcNow() : 0;
        out->interval = toTimeval(alarmInterval);
        out->value = toTimeval(left > 0 ? left : (alarmNext ? 1 : 0));
    }

    int bridgeSetitimer(int which, const LinuxItimerval *value, LinuxItimerval *old)
    {
        if (which != 0) // ITIMER_VIRTUAL / ITIMER_PROF: accepted, never fire
        {
            if (old)
                memset(old, 0, sizeof(*old));
            return 0;
        }
        AcquireSRWLockExclusive(&alarmLock);
        if (old)
            alarmGet(old);
        if (value)
        {
            int64_t first = toTicks(value->value);
            alarmInterval = toTicks(value->interval);
            alarmNext = first ? qpcNow() + first : 0;
        }
        ReleaseSRWLockExclusive(&alarmLock);
        return 0;
    }

    // alarm(): the ITIMER_REAL timer, one shot; the seconds left on the
    // previous one (rounded up).
    extern "C" unsigned int bridgeAlarm(unsigned int seconds)
    {
        unsigned int left = 0;
        AcquireSRWLockExclusive(&alarmLock);
        if (alarmNext)
        {
            int64_t ticks = alarmNext - qpcNow();
            left = ticks > 0 ? (unsigned int)((ticks + qpcFreq() - 1) / qpcFreq()) : 1;
        }
        alarmInterval = 0;
        alarmNext = seconds ? qpcNow() + (int64_t)seconds * qpcFreq() : 0;
        ReleaseSRWLockExclusive(&alarmLock);
        return left;
    }

    // sigsuspend(): waits for the one signal that comes here, the alarm's
    // (Puck Off's DNS thread sleeps alarm(n) + sigsuspend): when it is due,
    // SIGALRM's handler runs (as the signal's would) and -1 EINTR, as on
    // Linux. With no alarm armed it waits for one.
    extern "C" void *bridgeKeptSignalHandler(int signum);
    extern "C" int bridgeSigsuspend(const void *mask)
    {
        (void)mask;
        for (;;)
        {
            int64_t now = qpcNow(), wait = -1;
            bool due = false;
            AcquireSRWLockExclusive(&alarmLock);
            if (alarmNext)
            {
                if (now >= alarmNext)
                {
                    due = true;
                    alarmNext = alarmInterval ? alarmNext + alarmInterval : 0;
                }
                else
                    wait = (alarmNext - now) * 1000 / qpcFreq();
            }
            ReleaseSRWLockExclusive(&alarmLock);
            if (due)
            {
                void (*handler)(int) = (void (*)(int))bridgeKeptSignalHandler(14);
                if (handler)
                    handler(14);
                errno = 4; // EINTR
                return -1;
            }
            Sleep(wait < 0 || wait > 50 ? 50 : (DWORD)(wait + 1));
        }
    }

    // The milliseconds until the ITIMER_REAL alarm, -1 if none is armed:
    // what interrupts a blocking connect() on Linux (its SIGALRM, EINTR),
    // see networkBridge.cpp.
    extern "C" long long bridgeAlarmLeftMs(void)
    {
        long long ms = -1;
        AcquireSRWLockShared(&alarmLock);
        if (alarmNext)
        {
            int64_t left = alarmNext - qpcNow();
            ms = left > 0 ? left * 1000 / qpcFreq() : 0;
        }
        ReleaseSRWLockShared(&alarmLock);
        return ms;
    }

    int bridgeGetitimer(int which, LinuxItimerval *out)
    {
        memset(out, 0, sizeof(*out));
        if (which == 0)
        {
            AcquireSRWLockShared(&alarmLock);
            alarmGet(out);
            ReleaseSRWLockShared(&alarmLock);
        }
        return 0;
    }

    // Sleeps until the QPC time, to the timer's resolution (high-resolution
    // waitable timer, one per thread).
    static void sleepUntil(int64_t deadline)
    {
        static thread_local HANDLE timer;
        if (!timer)
        {
            timer = CreateWaitableTimerExW(NULL, NULL, 0x2 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
            if (!timer)
                timer = CreateWaitableTimerW(NULL, TRUE, NULL);
        }
        int64_t left = deadline - qpcNow();
        if (left <= 0)
            return;
        LARGE_INTEGER due;
        due.QuadPart = -(left * 10000000 / qpcFreq()); // 100 ns units, relative
        if (timer && SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE))
            WaitForSingleObject(timer, INFINITE);
        else
            Sleep((DWORD)(left * 1000 / qpcFreq()));
    }

    int bridgeSigwait(const uint32_t *set, int *sig)
    {
        const int SIGALRM_BIT = 1u << (14 - 1);
        for (;;)
        {
            if (set && (set[0] & SIGALRM_BIT))
            {
                AcquireSRWLockExclusive(&alarmLock);
                int64_t next = alarmNext;
                ReleaseSRWLockExclusive(&alarmLock);
                if (next)
                {
                    sleepUntil(next);
                    AcquireSRWLockExclusive(&alarmLock);
                    if (alarmNext == next) // not re-armed meanwhile
                    {
                        if (alarmInterval)
                        {
                            // The next expiry; ticks missed (a stall) are dropped.
                            alarmNext += alarmInterval;
                            int64_t now = qpcNow();
                            if (alarmNext <= now)
                                alarmNext = now + alarmInterval;
                        }
                        else
                            alarmNext = 0;
                    }
                    ReleaseSRWLockExclusive(&alarmLock);
                    if (sig)
                        *sig = 14;
                    return 0;
                }
            }
            // Nothing that can arrive (no signals here): wait, checking for
            // an alarm armed meanwhile.
            Sleep(10);
        }
    }

    // The game's time_t is i386 Linux's, 32 bits (the C runtime's is 64: it
    // read the next 4 bytes too, a date out of range, NULL: Puck Off's
    // strcpy of it faulted).
    char *bridgeCtime(const int32_t *t)
    {
        if (!t)
            return NULL;
        time_t wide = (time_t)*t;
        return ctime(&wide);
    }

    int bridgePutenv(const char *s)
    {
        return _putenv(s);
    }

    double bridgeTrunc(double x)
    {
        return trunc(x);
    }

    size_t bridgeStrnlen(const char *s, size_t max)
    {
        return strnlen(s, max);
    }

    int bridgeIsWalpha(wint_t wc)
    {
        return iswalpha(wc);
    }

    unsigned long bridgeWcstoul(const uint32_t *s, uint32_t **end_ptr, int base)
    {
        return (unsigned long)wide32Toull(s, end_ptr, base);
    }

    void bridgeTzset(void)
    {
        _tzset();
    }

    // BSD bcopy: (source, destination, count), unlike memcpy.
    void bridgeBcopy(const void *src, void *dst, size_t n)
    {
        memcpy(dst, src, n);
    }

    void *bridgeGetnetbyname(const char *name)
    {
        (void)name;
        return nullptr;
    }

    // glibc's FP_* values (NAN 0, INFINITE 1, ZERO 2, SUBNORMAL 3, NORMAL 4),
    // not MinGW's (0x100, 0x500, 0x4000, 0x4400, 0x400): with those, every
    // number the game checked was abnormal (Big Buck HD Wild's animals black).
    int bridgeFpclassifyf(float x)
    {
        switch (fpclassify(x))
        {
        case FP_NAN:
            return 0;
        case FP_INFINITE:
            return 1;
        case FP_ZERO:
            return 2;
        case FP_SUBNORMAL:
            return 3;
        default:
            return 4;
        }
    }

    int bridgeIsoc99Swscanf(const uint32_t *s, const uint32_t *format, ...)
    {
        va_list ap;
        va_start(ap, format);
        int result = wide32Vsscanf(s, format, ap);
        va_end(ap);
        return result;
    }

    // FORTIFY wrappers: same as the plain function, the size argument is a
    // canary glibc checks against; the game built fine without it.
    int bridgeVfprintfChk(FILE *stream, int flag, const char *format, va_list arg)
    {
        (void)flag;
        return vfprintf(stream, format, arg);
    }

    // glibc's __wcscat_chk: (dest, src, destlen).
    uint32_t *bridgeWcscatChk(uint32_t *dest, const uint32_t *src, size_t destlen)
    {
        (void)destlen;
        return wide32Cat(dest, src);
    }

    uint32_t *bridgeWcsncatChk(uint32_t *dest, const uint32_t *src, size_t n, size_t destlen)
    {
        (void)destlen;
        return wide32Ncat(dest, src, n);
    }

    void *bridgeMemsetChk(void *dest, int c, size_t n, size_t dstlen)
    {
        (void)dstlen;
        return memset(dest, c, n);
    }

    // glibc's strerror_r, GNU variant (the toolchain's is the XSI one):
    // writes into the caller's buffer and returns a pointer to the string.
    char *bridgeStrerrorRGlibc(int errnum, char *buf, size_t buflen)
    {
        if (buf && buflen > 0)
        {
            const char *msg = strerror(errnum);
            size_t i = 0;
            while (msg && msg[i] && i + 1 < buflen)
            {
                buf[i] = msg[i];
                i++;
            }
            buf[i] = '\0';
        }
        return buf;
    }

    // caca's versioned (libcaca.so.0) symbols: terminal diagnostics the g6
    // games draw to a canvas that is never shown on Windows.
    void *bridgeCaca0CreateBitmap(int width, int height)
    {
        (void)width;
        (void)height;
        return calloc(1, 256);
    }

    void bridgeCaca0End(void)
    {
    }

    void bridgeCaca0FreeBitmap(void *bitmap)
    {
        (void)bitmap;
    }

    int bridgeCaca0GetEvent(void *canvas, void *event, int timeout)
    {
        (void)canvas;
        (void)event;
        (void)timeout;
        return 0;
    }

    int bridgeCaca0Init(void)
    {
        return 0;
    }

    // The few OpenSSL symbols the 1.0.x imports list needs beyond the
    // certificate/PEM set below.
    const void *bridgeTLSv1_2_client_method(void)
    {
        static int s_dummySslMethod;
        return &s_dummySslMethod;
    }

    unsigned long bridgeRAND_SSLeay(void)
    {
        return 0x10001000UL; // "OpenSSL 1.0.1"
    }

    int bridgeRAND_bytes(unsigned char *buf, int num)
    {
        if (buf && num > 0)
            memset(buf, 0, num);
        return 0;
    }

    int bridgeRAND_seed(const void *buf, int num)
    {
        (void)buf;
        (void)num;
        return 0;
    }

    int bridgeRAND_set_rand_method(const void *meth)
    {
        (void)meth;
        return 1;
    }

    int bridgeASN1_INTEGER_set(void *a, long v)
    {
        (void)a;
        (void)v;
        return 1;
    }

    int bridgeASN1_UTCTIME_set(void *a, long t)
    {
        (void)a;
        (void)t;
        return 1;
    }

    // ------------------------------------------------------------------
    // OpenSSL / caca / csv: the g6 games' (Angry Birds, The Walking
    // Dead) telemetry and HTTPS subsystem. It builds a local self-signed
    // cert and posts stats; the network is stubbed out, so the objects
    // are dummies that let the subsystem run to completion with nothing
    // behind it, instead of hitting the crash stub. Fallbacks only: The
    // Walking Dead's lib/ has the real libraries, and its data files are
    // decrypted through OpenSSL's BIOs. Objects are left
    // allocated (freed by nothing): the process is short-lived, and
    // never freeing removes any double-free risk.

    static void *s_osslDummy(void)
    {
        return calloc(1, 1024);
    }

    static int s_dummyEvpMd[4] = {1, 2, 3, 4};
    static int s_dummyEvpCipher[6] = {1, 2, 3, 4, 5, 6};

    void bridgeOpenSSLAddAllAlgorithmsNoconf(void)
    {
    }

    void bridgeSSLLibraryInit(void)
    {
    }

    void bridgeErrLoadBIOStrings(void)
    {
    }

    void bridgeSSLLoadErrorStrings(void)
    {
    }

    unsigned long bridgeErrGetError(void)
    {
        return 0;
    }

    size_t bridgeErrErrorStringN(unsigned long e, char *buf, size_t n)
    {
        (void)e;
        if (buf && n)
        {
            size_t len = 2 < n ? 2 : n - 1;
            memcpy(buf, "ok", len);
            buf[len] = 0;
        }
        return 2;
    }

    void *bridgeBIO_new(const void *method)
    {
        (void)method;
        return s_osslDummy();
    }

    void *bridgeBIO_new_file(const char *filename, const char *mode)
    {
        (void)filename;
        (void)mode;
        return s_osslDummy();
    }

    void *bridgeBIO_new_mem_buf(const void *buf, int len)
    {
        (void)buf;
        (void)len;
        return s_osslDummy();
    }

    void *bridgeBIO_new_ssl_connect(void *ctx)
    {
        (void)ctx;
        return s_osslDummy();
    }

    void *bridgeBIO_s_mem(void)
    {
        return s_osslDummy();
    }

    void *bridgeBIO_s_null(void)
    {
        return s_osslDummy();
    }

    void *bridgeBIO_f_base64(void)
    {
        return s_osslDummy();
    }

    void *bridgeBIO_f_cipher(void)
    {
        return s_osslDummy();
    }

    void *bridgeBIO_f_md(void)
    {
        return s_osslDummy();
    }

    void *bridgeBIO_push(void *b, void *append)
    {
        (void)append;
        return b;
    }

    void *bridgeBIO_pop(void *b)
    {
        return b;
    }

    int bridgeBIO_read(void *bio, void *buf, int len)
    {
        (void)bio;
        (void)buf;
        (void)len;
        return 0;
    }

    int bridgeBIO_write(void *bio, const void *buf, int len)
    {
        (void)bio;
        (void)buf;
        return len;
    }

    long bridgeBIO_ctrl(void *bp, int cmd, long larg, void *parg)
    {
        (void)bp;
        (void)cmd;
        (void)larg;
        (void)parg;
        return 0;
    }

    int bridgeBIO_set_flags(void *b, int flags)
    {
        (void)b;
        (void)flags;
        return 1;
    }

    int bridgeBIO_test_flags(const void *s, int flags)
    {
        (void)s;
        (void)flags;
        return 0;
    }

    int bridgeBIO_set_cipher(void *b, const void *cipher, const void *key, const void *key2, const void *key3)
    {
        (void)b;
        (void)cipher;
        (void)key;
        (void)key2;
        (void)key3;
        return 1;
    }

    void bridgeBIO_free(void *a)
    {
        (void)a;
    }

    void bridgeBIO_free_all(void *a)
    {
        (void)a;
    }

    const void *bridgeEVP_md5(void)
    {
        return &s_dummyEvpMd[0];
    }

    const void *bridgeEVP_sha1(void)
    {
        return &s_dummyEvpMd[1];
    }

    const void *bridgeEVP_md_null(void)
    {
        return &s_dummyEvpMd[2];
    }

    const void *bridgeEVP_aes_128_cbc(void)
    {
        return &s_dummyEvpCipher[0];
    }

    const void *bridgeEVP_aes_256_cbc(void)
    {
        return &s_dummyEvpCipher[1];
    }

    const void *bridgeEVP_aes_256_cfb128(void)
    {
        return &s_dummyEvpCipher[2];
    }

    const void *bridgeEVP_aes_256_ofb(void)
    {
        return &s_dummyEvpCipher[3];
    }

    const void *bridgeEVP_bf_cbc(void)
    {
        return &s_dummyEvpCipher[4];
    }

    const void *bridgeEVP_enc_null(void)
    {
        return &s_dummyEvpCipher[5];
    }

    int bridgeEVP_MD_size(const void *md)
    {
        (void)md;
        return 16;
    }

    const void *bridgeEVP_MD_CTX_md(const void *ctx)
    {
        (void)ctx;
        return &s_dummyEvpMd[0];
    }

    int bridgeEVP_DigestFinal(unsigned char *md, void *ctx, const void *type)
    {
        (void)ctx;
        (void)type;
        if (md)
            memset(md, 0, 16);
        return 1;
    }

    int bridgeEVP_CIPHER_iv_length(const void *cipher)
    {
        (void)cipher;
        return 16;
    }

    int bridgeEVP_CIPHER_CTX_set_key_length(void *ctx, int len)
    {
        (void)ctx;
        (void)len;
        return 1;
    }

    void *bridgeEVP_PKEY_new(void)
    {
        return s_osslDummy();
    }

    int bridgeEVP_PKEY_assign(void *pkey, int type, void *key)
    {
        (void)pkey;
        (void)type;
        (void)key;
        return 1;
    }

    void bridgeEVP_PKEY_free(void *pkey)
    {
        (void)pkey;
    }

    void *bridgeRSA_generate_key(int bits, unsigned long e, void *callback, void *cb_data)
    {
        (void)bits;
        (void)e;
        (void)callback;
        (void)cb_data;
        return s_osslDummy();
    }

    int bridgeSSL_COMP_add_compression_method(int n, void *comp)
    {
        (void)n;
        (void)comp;
        return 0;
    }

    long bridgeSSL_ctrl(void *ssl, int cmd, long larg, void *parg)
    {
        (void)ssl;
        (void)cmd;
        (void)larg;
        (void)parg;
        return 0;
    }

    void *bridgeSSL_CTX_new(const void *method)
    {
        (void)method;
        return s_osslDummy();
    }

    int bridgeSSL_CTX_use_certificate(void *ctx, void *x)
    {
        (void)ctx;
        (void)x;
        return 1;
    }

    int bridgeSSL_CTX_use_certificate_chain_file(void *ctx, const char *file)
    {
        (void)ctx;
        (void)file;
        return 1;
    }

    int bridgeSSL_CTX_use_PrivateKey(void *ctx, void *pkey)
    {
        (void)ctx;
        (void)pkey;
        return 1;
    }

    int bridgeSSL_CTX_use_PrivateKey_file(void *ctx, const char *file, int type)
    {
        (void)ctx;
        (void)file;
        (void)type;
        return 1;
    }

    int bridgeSSL_CTX_check_private_key(const void *ctx)
    {
        (void)ctx;
        return 1;
    }

    int bridgeSSL_CTX_load_verify_locations(void *ctx, const char *file, const char *path)
    {
        (void)ctx;
        (void)file;
        (void)path;
        return 1;
    }

    int bridgeSSL_CTX_set_cipher_list(void *ctx, const char *str)
    {
        (void)ctx;
        (void)str;
        return 1;
    }

    void bridgeSSL_CTX_set_verify(void *ctx, int mode, void *callback)
    {
        (void)ctx;
        (void)mode;
        (void)callback;
    }

    void bridgeSSL_CTX_free(void *ctx)
    {
        (void)ctx;
    }

    void *bridgeSSL_get1_session(const void *ssl)
    {
        (void)ssl;
        return s_osslDummy();
    }

    int bridgeSSL_set_session(void *ssl, void *sess)
    {
        (void)ssl;
        (void)sess;
        return 1;
    }

    void bridgeSSL_SESSION_free(void *s)
    {
        (void)s;
    }

    void *bridgeX509_new(void)
    {
        return s_osslDummy();
    }

    void bridgeX509_free(void *x)
    {
        (void)x;
    }

    int bridgeX509_set_version(void *x, long version)
    {
        (void)x;
        (void)version;
        return 1;
    }

    int bridgeX509_set_issuer_name(void *x, void *name)
    {
        (void)x;
        (void)name;
        return 1;
    }

    int bridgeX509_set_pubkey(void *x, void *pkey)
    {
        (void)x;
        (void)pkey;
        return 1;
    }

    void *bridgeX509_get_serialNumber(void *x)
    {
        (void)x;
        return s_osslDummy();
    }

    void *bridgeX509_get_subject_name(void *x)
    {
        (void)x;
        return s_osslDummy();
    }

    int bridgeX509_NAME_add_entry_by_txt(void *name, const char *field, int type, const unsigned char *value, int len, int loc, int flag)
    {
        (void)name;
        (void)field;
        (void)type;
        (void)value;
        (void)len;
        (void)loc;
        (void)flag;
        return 1;
    }

    int bridgeX509_sign(void *x, void *pkey, const void *md)
    {
        (void)x;
        (void)pkey;
        (void)md;
        return 1;
    }

    int bridgeX509_STORE_CTX_get_error(void *ctx)
    {
        (void)ctx;
        return 0;
    }

    int bridgePEM_write_bio_PrivateKey(void *bp, void *x, const void *enc, void *kstr, int klen, void *callback, void *u)
    {
        (void)bp;
        (void)x;
        (void)enc;
        (void)kstr;
        (void)klen;
        (void)callback;
        (void)u;
        return 1;
    }

    int bridgePEM_write_bio_X509(void *bp, void *x)
    {
        (void)bp;
        (void)x;
        return 1;
    }

    int bridgeCaca_get_canvas_width(const void *cv)
    {
        (void)cv;
        return 80;
    }

    int bridgeCaca_get_canvas_height(const void *cv)
    {
        (void)cv;
        return 24;
    }

    int bridgeCaca_refresh_display(void)
    {
        return 0;
    }

    int bridgeCaca_dither_bitmap(const void *cv, int x, int y, int width, int height, int format, int pitch, const void *data)
    {
        (void)cv;
        (void)x;
        (void)y;
        (void)width;
        (void)height;
        (void)format;
        (void)pitch;
        (void)data;
        return 0;
    }

    int bridgeCsv_write2(void *csv, const char *format, ...)
    {
        (void)csv;
        (void)format;
        return 0;
    }

    void initBridges()
    {
        // No __gxx_personality_v0 here: the game's C++ needs its own
        // libstdc++'s (the native one), libgcc's C personality only runs
        // cleanups and never catches (every throw would terminate).

        MAP("popen", bridgeRtPopen);
        MAP("pclose", bridgeRtPclose);
        MAP("system", bridgeRtSystem);

        MAP("__asprintf_chk", bridgeAsprintfChk);
        MAP("__fwprintf_chk", bridgeFwprintfChk);
        MAP("__printf_chk", bridgePrintfChk);
        MAP("__sprintf_chk", bridgeSprintfChk);
        MAP("__stpcpy_chk", bridgeStpcpyChk);
        MAP("__strcat_chk", bridgeStrcatChk);
        MAP("__strcpy_chk", bridgeStrcpyChk);
        MAP("__swprintf_chk", bridgeSwprintfChk);
        MAP("__vsnprintf_chk", bridgeVsnprintfChk);
        MAP("__vsprintf_chk", bridgeVsprintfChk);
        MAP("__wcscpy_chk", bridgeWcscpyChk);
        MAP("__wcsncpy_chk", bridgeWcsncpyChk);
        MAP("__strncpy_chk", bridgeStrncpyChk);
        MAP("__strncat_chk", bridgeStrncatChk);
        MAP("__fread_chk", bridgeFreadChk);
        MAP("__fdelt_chk", bridgeFdeltaChk);

        MAP("__finitef", bridgeFinitef);
        MAP("__isoc99_fscanf", bridgeIsoFscanf);
        MAP("__isoc99_sscanf", bridgeIsoSscanf);
        MAP("__open_2", bridgeOpen2);
        MAP("__strtok_r", bridgeStrtokR);
        MAP("__h_errno_location", bridgeHErrnoLocation);
        MAP("__libc_current_sigrtmin", bridgeSigRtMin);
        MAP("__sysv_signal", bridgeSysvSignal);

        // Misc libc and glibc internals (see the definitions above).
        MAP("mprotect", bridgeMprotect);
        MAP("getrlimit", bridgeGetrlimit);
        MAP("ptrace", bridgePtrace);
        MAP("setpriority", bridgeSetpriority);
        MAP("prctl", bridgePrctl);
        MAP("timegm", bridgeTimegm);
        MAP("scalbn", bridgeScalbn);
        MAP("scalbnf", bridgeScalbnf);
        MAP("strtoll", bridgeStrtoll);
        MAP("__isoc99_vsscanf", bridgeIsoVsscanf);
        MAP("getlogin", bridgeGetlogin);
        MAP("ttyname", bridgeTtyname);
        MAP("getutxent", bridgeGetutxent);
        MAP("setutxent", bridgeSetutxent);
        MAP("endutxent", bridgeEndutxent);
        MAP("getpgid", bridgeGetpgid);
        MAP("setpgid", bridgeSetpgid);
        MAP("gnu_dev_major", bridgeGnuDevMajor);
        MAP("gnu_dev_minor", bridgeGnuDevMinor);
        MAP("gnu_dev_makedev", bridgeGnuMakedev);
        MAP("sigqueue", bridgeSigqueue);
        MAP("getifaddrs", bridgeGetifaddrs);
        MAP("freeifaddrs", bridgeFreeifaddrs);
        MAP("getnameinfo", bridgeGetnameinfo);
        MAP("sem_timedwait", bridgeSemTimedwait);
        MAP("statvfs", bridgeStatvfs);
        MAP("statfs", bridgeStatfs);
        MAP("dl_iterate_phdr", bridgeDlIteratePhdr);

        // Remaining libc/libm names.
        MAP("ctime", bridgeCtime);
        MAP("putenv", bridgePutenv);
        MAP("trunc", bridgeTrunc);
        MAP("strnlen", bridgeStrnlen);
        MAP("iswalpha", bridgeIsWalpha);
        MAP("wcstoul", bridgeWcstoul);
        MAP("tzset", bridgeTzset);
        MAP("bcopy", bridgeBcopy);
        MAP("getnetbyname", bridgeGetnetbyname);
        MAP("__fpclassifyf", bridgeFpclassifyf);
        MAP("__isoc99_swscanf", bridgeIsoc99Swscanf);
        MAP("__vfprintf_chk", bridgeVfprintfChk);
        MAP("__wcscat_chk", bridgeWcscatChk);
        MAP("__wcsncat_chk", bridgeWcsncatChk);
        MAP("__memset_chk", bridgeMemsetChk);
        MAP("strerror_r", bridgeStrerrorRGlibc);
        MAP("__caca0_create_bitmap", bridgeCaca0CreateBitmap);
        MAP("__caca0_end", bridgeCaca0End);
        MAP("__caca0_free_bitmap", bridgeCaca0FreeBitmap);
        MAP("__caca0_get_event", bridgeCaca0GetEvent);
        MAP_FALLBACK("__caca0_init", bridgeCaca0Init);
        MAP_FALLBACK("TLSv1_2_client_method", bridgeTLSv1_2_client_method);
        MAP_FALLBACK("RAND_SSLeay", bridgeRAND_SSLeay);
        MAP_FALLBACK("RAND_bytes", bridgeRAND_bytes);
        MAP_FALLBACK("RAND_seed", bridgeRAND_seed);
        MAP_FALLBACK("RAND_set_rand_method", bridgeRAND_set_rand_method);
        MAP_FALLBACK("ASN1_INTEGER_set", bridgeASN1_INTEGER_set);
        MAP_FALLBACK("ASN1_UTCTIME_set", bridgeASN1_UTCTIME_set);

        // OpenSSL / caca / csv: the g6 telemetry and HTTPS subsystem.
        MAP_FALLBACK("OPENSSL_add_all_algorithms_noconf", bridgeOpenSSLAddAllAlgorithmsNoconf);
        MAP_FALLBACK("SSL_library_init", bridgeSSLLibraryInit);
        MAP_FALLBACK("ERR_load_BIO_strings", bridgeErrLoadBIOStrings);
        MAP_FALLBACK("SSL_load_error_strings", bridgeSSLLoadErrorStrings);
        MAP_FALLBACK("ERR_get_error", bridgeErrGetError);
        MAP_FALLBACK("ERR_error_string_n", bridgeErrErrorStringN);
        MAP_FALLBACK("BIO_new", bridgeBIO_new);
        MAP_FALLBACK("BIO_new_file", bridgeBIO_new_file);
        MAP_FALLBACK("BIO_new_mem_buf", bridgeBIO_new_mem_buf);
        MAP_FALLBACK("BIO_new_ssl_connect", bridgeBIO_new_ssl_connect);
        MAP_FALLBACK("BIO_s_mem", bridgeBIO_s_mem);
        MAP_FALLBACK("BIO_s_null", bridgeBIO_s_null);
        MAP_FALLBACK("BIO_f_base64", bridgeBIO_f_base64);
        MAP_FALLBACK("BIO_f_cipher", bridgeBIO_f_cipher);
        MAP_FALLBACK("BIO_f_md", bridgeBIO_f_md);
        MAP_FALLBACK("BIO_push", bridgeBIO_push);
        MAP_FALLBACK("BIO_pop", bridgeBIO_pop);
        MAP_FALLBACK("BIO_read", bridgeBIO_read);
        MAP_FALLBACK("BIO_write", bridgeBIO_write);
        MAP_FALLBACK("BIO_ctrl", bridgeBIO_ctrl);
        MAP_FALLBACK("BIO_set_flags", bridgeBIO_set_flags);
        MAP_FALLBACK("BIO_test_flags", bridgeBIO_test_flags);
        MAP_FALLBACK("BIO_set_cipher", bridgeBIO_set_cipher);
        MAP_FALLBACK("BIO_free", bridgeBIO_free);
        MAP_FALLBACK("BIO_free_all", bridgeBIO_free_all);
        MAP_FALLBACK("EVP_md5", bridgeEVP_md5);
        MAP_FALLBACK("EVP_sha1", bridgeEVP_sha1);
        MAP_FALLBACK("EVP_md_null", bridgeEVP_md_null);
        MAP_FALLBACK("EVP_aes_128_cbc", bridgeEVP_aes_128_cbc);
        MAP_FALLBACK("EVP_aes_256_cbc", bridgeEVP_aes_256_cbc);
        MAP_FALLBACK("EVP_aes_256_cfb128", bridgeEVP_aes_256_cfb128);
        MAP_FALLBACK("EVP_aes_256_ofb", bridgeEVP_aes_256_ofb);
        MAP_FALLBACK("EVP_bf_cbc", bridgeEVP_bf_cbc);
        MAP_FALLBACK("EVP_enc_null", bridgeEVP_enc_null);
        MAP_FALLBACK("EVP_MD_size", bridgeEVP_MD_size);
        MAP_FALLBACK("EVP_MD_CTX_md", bridgeEVP_MD_CTX_md);
        MAP_FALLBACK("EVP_DigestFinal", bridgeEVP_DigestFinal);
        MAP_FALLBACK("EVP_CIPHER_iv_length", bridgeEVP_CIPHER_iv_length);
        MAP_FALLBACK("EVP_CIPHER_CTX_set_key_length", bridgeEVP_CIPHER_CTX_set_key_length);
        MAP_FALLBACK("EVP_PKEY_new", bridgeEVP_PKEY_new);
        MAP_FALLBACK("EVP_PKEY_assign", bridgeEVP_PKEY_assign);
        MAP_FALLBACK("EVP_PKEY_free", bridgeEVP_PKEY_free);
        MAP_FALLBACK("RSA_generate_key", bridgeRSA_generate_key);
        MAP_FALLBACK("SSL_COMP_add_compression_method", bridgeSSL_COMP_add_compression_method);
        MAP_FALLBACK("SSL_ctrl", bridgeSSL_ctrl);
        MAP_FALLBACK("SSL_CTX_new", bridgeSSL_CTX_new);
        MAP_FALLBACK("SSL_CTX_use_certificate", bridgeSSL_CTX_use_certificate);
        MAP_FALLBACK("SSL_CTX_use_certificate_chain_file", bridgeSSL_CTX_use_certificate_chain_file);
        MAP_FALLBACK("SSL_CTX_use_PrivateKey", bridgeSSL_CTX_use_PrivateKey);
        MAP_FALLBACK("SSL_CTX_use_PrivateKey_file", bridgeSSL_CTX_use_PrivateKey_file);
        MAP_FALLBACK("SSL_CTX_check_private_key", bridgeSSL_CTX_check_private_key);
        MAP_FALLBACK("SSL_CTX_load_verify_locations", bridgeSSL_CTX_load_verify_locations);
        MAP_FALLBACK("SSL_CTX_set_cipher_list", bridgeSSL_CTX_set_cipher_list);
        MAP_FALLBACK("SSL_CTX_set_verify", bridgeSSL_CTX_set_verify);
        MAP_FALLBACK("SSL_CTX_free", bridgeSSL_CTX_free);
        MAP_FALLBACK("SSL_get1_session", bridgeSSL_get1_session);
        MAP_FALLBACK("SSL_set_session", bridgeSSL_set_session);
        MAP_FALLBACK("SSL_SESSION_free", bridgeSSL_SESSION_free);
        MAP_FALLBACK("X509_new", bridgeX509_new);
        MAP_FALLBACK("X509_free", bridgeX509_free);
        MAP_FALLBACK("X509_set_version", bridgeX509_set_version);
        MAP_FALLBACK("X509_set_issuer_name", bridgeX509_set_issuer_name);
        MAP_FALLBACK("X509_set_pubkey", bridgeX509_set_pubkey);
        MAP_FALLBACK("X509_get_serialNumber", bridgeX509_get_serialNumber);
        MAP_FALLBACK("X509_get_subject_name", bridgeX509_get_subject_name);
        MAP_FALLBACK("X509_NAME_add_entry_by_txt", bridgeX509_NAME_add_entry_by_txt);
        MAP_FALLBACK("X509_sign", bridgeX509_sign);
        MAP_FALLBACK("X509_STORE_CTX_get_error", bridgeX509_STORE_CTX_get_error);
        MAP_FALLBACK("PEM_write_bio_PrivateKey", bridgePEM_write_bio_PrivateKey);
        MAP_FALLBACK("PEM_write_bio_X509", bridgePEM_write_bio_X509);
        MAP_FALLBACK("caca_get_canvas_width", bridgeCaca_get_canvas_width);
        MAP_FALLBACK("caca_get_canvas_height", bridgeCaca_get_canvas_height);
        MAP_FALLBACK("caca_refresh_display", bridgeCaca_refresh_display);
        MAP_FALLBACK("caca_dither_bitmap", bridgeCaca_dither_bitmap);
        MAP_FALLBACK("csv_write2", bridgeCsv_write2);

        MAP("asctime_r", bridgeAsctimeR);
        MAP("atol", bridgeAtol);
        MAP("atoll", bridgeAtoll);
        MAP("backtrace", bridgeBacktrace);
        MAP("backtrace_symbols", bridgeBacktraceSymbols);
        MAP("ceilf", bridgeCeilf);
        MAP("floorf", bridgeFloorf);
        MAP("clock", bridgeClock);
        MAP("clock_getres", bridgeClockGetres);
        MAP("sysconf", bridgeSysconf);
        MAP("dladdr", bridgeDladdr);
        MAP("dlvsym", bridgeDlvsym);
        MAP("endmntent", bridgeEndmntent);
        MAP("endutent", bridgeEndutent);
        MAP("fgetpos", bridgeFgetpos);
        MAP("fsetpos", bridgeFsetpos);
        MAP("fwprintf", bridgeFwprintf);
        MAP("freeaddrinfo", bridgeFreeAddrInfo);
        MAP("getaddrinfo", bridgeGetAddrInfo);
        MAP("gai_strerror", bridgeGaiStrerror);
        MAP("if_nametoindex", bridgeIfNametoindex);
        MAP("__xpg_basename", bridgeXpgBasename);
        MAP("mallopt", bridgeMallopt);
        MAP("getopt", bridgeGetopt);
        MAP("__sched_cpucount", bridgeSchedCpucount);
        MAP("getauxval", bridgeGetauxval);
        MAP("exp2", bridgeExp2);
        MAP("__xpg_strerror_r", bridgeXpgStrerrorR);
        MAP("mtrace", bridgeMtrace);
        MAP("muntrace", bridgeMtrace);
        MAP("moncontrol", bridgeMoncontrol);
        MAP("_mcleanup", bridgeMtrace);
        MAP("madvise", bridgeMadvise);
        MAP("malloc_usable_size", bridgeMallocUsableSize);
        MAP("getrlimit64", bridgeGetrlimit64);
        MAP("execle", bridgeExecle);
        // glibc's fpos64_t begins with the 64-bit offset, as fpos_t does.
        MAP("fgetpos64", bridgeFgetpos);
        MAP("fsetpos64", bridgeFsetpos);
        MAP("dirname", bridgeDirname);
        MAP("if_nameindex", bridgeIfNameindex);
        MAP("if_freenameindex", bridgeIfFreenameindex);
        MAP("if_indextoname", bridgeIfIndextoname);
        // (recvmsg and sendmsg: networkBridge.cpp's)
        MAP("in6addr_any", rtIn6addrAny);
        MAP("getgid", bridgeGetGid);
        MAP("getlogin_r", bridgeGetloginR);
        MAP("getmntent", bridgeGetmntent);
        MAP("getppid", bridgeGetPpid);
        MAP("getpwuid_r", bridgeGetPwuidR);
        MAP("getutent_r", bridgeGetUtentR);
        MAP("iconv", bridgeIconv);
        MAP("iconv_close", bridgeIconvClose);
        MAP("iconv_open", bridgeIconvOpen);
        MAP("inet_ntop", bridgeInetNtop);
        MAP("ldexp", bridgeLdexp);
        MAP("lrint", bridgeLrint);
        MAP("llrint", bridgeLlrint);
        MAP("llrintf", bridgeLlrintf);
        MAP("rint", bridgeRint);
        MAP("sincos", bridgeSincos);
        MAP("sincosf", bridgeSincosf);
        MAP("setmntent", bridgeSetmntent);
        MAP("setutent", bridgeSetutent);
        MAP("sigaddset", bridgeSigaddset);
        MAP("sigdelset", bridgeSigdelset);
        MAP("sigprocmask", bridgeSigprocmask);
        MAP("stpcpy", bridgeStpcpy);
        MAP("strtoull", bridgeStrtoull);
        MAP("swprintf", bridgeSwprintf);
        MAP("vswprintf", bridgeVswprintf);
        MAP("__vswprintf_chk", bridgeVswprintfChk);
        MAP("swscanf", bridgeSwscanf);
        MAP("syscall", bridgeSyscall);
        MAP("sysinfo", bridgeSysinfo);
        MAP("timerfd_create", bridgeTimerfdCreate);
        MAP("timerfd_settime", bridgeTimerfdSettime);
        MAP("ttyname_r", bridgeTtynameR);
        MAP("vasprintf", bridgeVasprintf);
        MAP("pthread_setaffinity_np", bridgePthreadSetaffinityNp);
        MAP("pthread_getaffinity_np", bridgePthreadGetaffinityNp);
        MAP("pthread_setname_np", bridgePthreadSetnameNp);
        MAP("pthread_attr_getschedparam", bridgePthreadAttrGetschedparam);
        MAP("sched_getcpu", bridgeSchedGetcpu);
        MAP("get_nprocs", bridgeGetNprocs);
        MAP("get_nprocs_conf", bridgeGetNprocs);
        MAP("mlockall", bridgeMlockall);
        MAP("munlockall", bridgeMunlockall);
        MAP("abs", bridgeAbs);
        MAP("log2f", bridgeLog2f);
        MAP("asprintf", bridgeAsprintf);
        MAP("catopen", bridgeCatopen);
        MAP("catgets", bridgeCatgets);
        MAP("__isoc23_sscanf", bridgeIsoc23Sscanf);
        MAP("__isoc23_strtol", bridgeIsoc23Strtol);
        MAP("__isoc23_strtoul", bridgeIsoc23Strtoul);
        MAP("link", bridgeLink);
        MAP("pathconf", bridgePathconf);
        MAP("statvfs64", bridgeStatvfs64);
        MAP("tmpfile", bridgeTmpfile);
        MAP("tmpfile64", bridgeTmpfile);
        MAP("isgraph", bridgeIsgraph);
        MAP("lrintf", bridgeLrintf);
        MAP("rintf", bridgeRintf);
        MAP("_IO_putc", bridgeIoPutc);
        MAP("memmem", bridgeMemmem);
        MAP("__rawmemchr", bridgeRawmemchr);
        MAP("__memmove_chk", bridgeMemmoveChk);
        MAP("__wctomb_chk", bridgeWctombChk);
        MAP("__strtoull_internal", bridgeStrtoullInternal);
        MAP("swab", bridgeSwab);
        MAP("lfind", bridgeLfind);
        MAP("fseeko", bridgeFseeko);
        MAP("ftello", bridgeFtello);
        MAP("getrusage", bridgeGetrusage);
        MAP("confstr", bridgeConfstr);
        MAP("mremap", bridgeMremap);
        MAP("mkstemp", bridgeMkstemp);
        MAP("mkstemp64", bridgeMkstemp);
        MAP("setitimer", bridgeSetitimer);
        MAP("getitimer", bridgeGetitimer);
        MAP("sigwait", bridgeSigwait);
        MAP("ftok", bridgeFtok);
        MAP("sbrk", bridgeSbrk);
        MAP("brk", bridgeBrk);
        MAP("ftruncate", bridgeFtruncate);
        MAP("mlock", bridgeStubZero);
        MAP("munlock", bridgeStubZero);
        MAP("msync", bridgeStubZero);
        MAP("setsid", bridgeSetsid);
        MAP("pthread_testcancel", bridgeStubVoid);
        MAP("gnu_get_libc_version", bridgeGnuGetLibcVersion);
        MAP("setbuf", bridgeSetbuf);
        MAP("__sigsetjmp", LibcBridge::bridgeSetjmp);
        MAP("siglongjmp", LibcBridge::bridgeLongjmp);
        // The x87 long double is the same 12-byte type in MinGW's i686 libm.
        MAP("logl", (long double (*)(long double))logl);
        MAP("log10l", (long double (*)(long double))log10l);
        MAP("expl", (long double (*)(long double))expl);
        MAP("powl", (long double (*)(long double, long double))powl);
        MAP("sqrtl", (long double (*)(long double))sqrtl);
        MAP("sinl", (long double (*)(long double))sinl);
        MAP("cosl", (long double (*)(long double))cosl);
        MAP("sinhl", (long double (*)(long double))sinhl);
        MAP("coshl", (long double (*)(long double))coshl);
        MAP("atan2l", (long double (*)(long double, long double))atan2l);
        MAP("floorl", (long double (*)(long double))floorl);
        MAP("ceill", (long double (*)(long double))ceill);
        MAP("fmodl", (long double (*)(long double, long double))fmodl);
        MAP("fabsl", (long double (*)(long double))fabsl);
        MAP("log2", (double (*)(double))log2);
        MAP("copysign", (double (*)(double, double))copysign);
        MAP("_longjmp", LibcBridge::bridgeLongjmp);
        MAP("wcscasecmp", bridgeWcscasecmp);
        MAP("wcscat", bridgeWcscat);
        MAP("wcsdup", bridgeWcsdup);
        MAP("wcsncat", bridgeWcsncat);
        MAP("wcstok", bridgeWcstok);
        MAP("wcstoll", bridgeWcstoll);
        MAP("wcstoull", bridgeWcstoull);

        MAP("pthread_attr_setinheritsched", bridgePthreadAttrSetinheritsched);
        MAP("pthread_attr_setscope", bridgePthreadAttrSetscope);
        MAP("pthread_attr_getscope", bridgePthreadAttrGetscope);
        MAP("pthread_kill", bridgePthreadKill);
        MAP("pthread_sigmask", bridgePthreadSigmask);

        MAP("udev_new", bridgeUdevNew);
        MAP("udev_unref", bridgeUdevUnref);
        MAP("udev_enumerate_new", bridgeUdevEnumerateNew);
        MAP("udev_enumerate_add_match_subsystem", bridgeUdevEnumerateAddMatchSubsystem);
        MAP("udev_enumerate_scan_devices", bridgeUdevEnumerateScanDevices);
        MAP("udev_enumerate_get_list_entry", bridgeUdevEnumerateGetListEntry);
        MAP("udev_enumerate_unref", bridgeUdevEnumerateUnref);
        MAP("udev_list_entry_get_name", bridgeUdevListEntryGetName);
        MAP("udev_list_entry_get_next", bridgeUdevListEntryGetNext);
        MAP("udev_device_new_from_syspath", bridgeUdevDeviceNewFromSyspath);
        MAP("udev_device_new_from_devnum", bridgeUdevDeviceNewFromDevnum);
        MAP("udev_device_get_parent_with_subsystem_devtype", bridgeUdevDeviceGetParentWithSubsystemDevtype);
        MAP("udev_device_get_action", bridgeUdevDeviceGetAction);
        MAP("udev_device_get_devnode", bridgeUdevDeviceGetDevnode);
        MAP("udev_device_get_sysname", bridgeUdevDeviceGetSysname);
        MAP("udev_device_get_sysattr_value", bridgeUdevDeviceGetSysattrValue);
        MAP("udev_device_unref", bridgeUdevDeviceUnref);
        MAP("udev_monitor_new_from_netlink", bridgeUdevMonitorNewFromNetlink);
        MAP("udev_monitor_enable_receiving", bridgeUdevMonitorEnableReceiving);
        MAP("udev_monitor_filter_add_match_subsystem_devtype", bridgeUdevMonitorFilterAddMatchSubsystemDevtype);
        MAP("udev_monitor_get_fd", bridgeUdevMonitorGetFd);
        MAP("udev_monitor_receive_device", bridgeUdevMonitorReceiveDevice);
        MAP("udev_monitor_unref", bridgeUdevMonitorUnref);

        MAP_FALLBACK("ogg_sync_init", bridgeOggSyncInit);
        MAP_FALLBACK("ogg_sync_buffer", bridgeOggSyncBuffer);
        MAP_FALLBACK("ogg_sync_wrote", bridgeOggSyncWrote);
        MAP_FALLBACK("ogg_sync_clear", bridgeOggSyncClear);
        MAP_FALLBACK("ogg_sync_pageout", bridgeOggSyncPageout);
        MAP_FALLBACK("ogg_page_bos", bridgeOggPageBos);
        MAP_FALLBACK("ogg_page_serialno", bridgeOggPageSerialno);
        MAP_FALLBACK("ogg_stream_init", bridgeOggStreamInit);
        MAP_FALLBACK("ogg_stream_pagein", bridgeOggStreamPagein);
        MAP_FALLBACK("ogg_stream_flush", bridgeOggStreamFlush);
        MAP_FALLBACK("ogg_stream_pageout", bridgeOggStreamPageout);
        MAP_FALLBACK("ogg_stream_packetin", bridgeOggStreamPacketin);
        MAP_FALLBACK("ogg_stream_packetout", bridgeOggStreamPacketout);
        MAP_FALLBACK("ogg_stream_clear", bridgeOggStreamClear);

        MAP_FALLBACK("theora_info_init", bridgeTheoraInfoInit);
        MAP_FALLBACK("theora_info_clear", bridgeTheoraInfoClear);
        MAP_FALLBACK("theora_decode_init", bridgeTheoraDecodeInit);
        MAP_FALLBACK("theora_decode_header", bridgeTheoraDecodeHeader);
        MAP_FALLBACK("theora_decode_packetin", bridgeTheoraDecodePacketin);
        MAP_FALLBACK("theora_decode_YUVout", bridgeTheoraDecodeYUVout);
        MAP_FALLBACK("theora_granule_frame", bridgeTheoraGranuleFrame);
        MAP_FALLBACK("theora_granule_time", bridgeTheoraGranuleTime);
        MAP_FALLBACK("theora_comment_init", bridgeTheoraCommentInit);
        MAP_FALLBACK("theora_comment_clear", bridgeTheoraCommentClear);
        MAP_FALLBACK("theora_comment_query", bridgeTheoraCommentQuery);
        MAP_FALLBACK("theora_comment_add", bridgeTheoraCommentAdd);
        MAP_FALLBACK("theora_encode_init", bridgeTheoraEncodeInit);
        MAP_FALLBACK("theora_encode_init2", bridgeTheoraEncodeInit2);
        MAP_FALLBACK("theora_encode_header", bridgeTheoraEncodeHeader);
        MAP_FALLBACK("theora_encode_packetout", bridgeTheoraEncodePacketout);
        MAP_FALLBACK("theora_encode_YUVin", bridgeTheoraEncodeYUVin);
        MAP_FALLBACK("theora_encode_comment", bridgeTheoraEncodeComment);
        MAP_FALLBACK("theora_encode_tables", bridgeTheoraEncodeTables);
        MAP_FALLBACK("theora_clear", bridgeTheoraClear);

        MAP_FALLBACK("NxGetCookingLib", bridgeNxGetCookingLib);
    }
} // namespace RtBridge

#endif
