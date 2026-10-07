// Namco System N2 games (see namcoN2.h): the game's start, its /tmp, and the
// hooks the Wangan titles need (the Pacloader fork's n2Wmmt3.cpp).

#include <limits.h>
#include <locale.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#if !defined(_WIN32)
#include <dlfcn.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/mman.h>
#include <unistd.h>
#else
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <direct.h>
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
// MinGW's CRT has no glibc's setenv.
#define setenv(name, value, overwrite) _putenv_s(name, value)
#endif

#include "namcoN2.h"
#include "namcoEs1.h"
#include "../common/importHook.h"
#include "../config/config.h"
#include "../hardware/lindbergh/jvs.h"
#include "../log/log.h"

// Counter Strike NEO (namcoN2Csneo.c).
void namcoN2CsneoInstall(void);
int csneoOpenatRemap(int dirfd, const char *path, int flags, char *buf, size_t size);
const char *csneoRedirectPath(const char *path, char *buf, size_t size);

// The openat funnel (filesystemShared.c): the engine's raw openat(AT_FDCWD,
// ...) calls the loader's open(2) interposition never sees; only CS Neo
// remaps (its cabinet free disk), the other N2 games pass through.
int namcoN2Openat(int dirfd, const char *path, int flags, char *buf, size_t size)
{
    return isNamcoN2Game() && namcoN2CurrentGame()->crc32 == CSNEO_N2
                ? csneoOpenatRemap(dirfd, path, flags, buf, size)
                : 0;
}

#ifdef _WIN32
static int (*realSetSockopt)(int, int, int, const void *, int);
int namcoN2SetSockopt(int, int, int, const void *, int);
#endif

extern uint32_t gId;

static char gameDir[PATH_MAX];

const NamcoN2Game *namcoN2CurrentGame(void)
{
    static uint32_t cachedId;
    static const NamcoN2Game *game;

    if (cachedId != gId)
    {
        cachedId = gId;
        game = namcoN2GetGame(gId);
    }
    return game;
}

int isNamcoN2Game(void)
{
    return namcoN2CurrentGame() != NULL;
}

const char *namcoN2GameDir(void)
{
    return gameDir;
}

// /tmp/... -> <game>/tmp/... (but /tmp/.X11-unix and such, the host's).
const char *namcoN2RedirectPath(const char *path, char *buf, size_t size)
{
    // Counter Strike NEO: its cabinet free disk instead (namcoN2Csneo.c).
    if (isNamcoN2Game() && namcoN2CurrentGame()->crc32 == CSNEO_N2)
        return csneoRedirectPath(path, buf, size);
    // The game's NVIDIA nForce OpenAL (linked in) drives the cabinet's APU
    // through /dev/dsp: where a PC has one (Batocera's OSS emulation), its
    // register mapping fails and the game crashes. Without it, that back end
    // is off, as on a PC without /dev/dsp.
    if (isNamcoN2Game() && path && !strcmp(path, "/dev/dsp"))
        return "/dev/.namco-n2-no-dsp";
    if (!isNamcoN2Game() || !gameDir[0] || !path || strncmp(path, "/tmp", 4) != 0 ||
        (path[4] != '/' && path[4] != '\0') || path[5] == '.')
        return path;
    snprintf(buf, size, "%s%s", gameDir, path);
    return buf;
}

int namcoN2Wangan(void)
{
    return isNamcoN2Game() && namcoN2CurrentGame()->crc32 != CSNEO_N2;
}

int namcoN2LocalClock(void)
{
    return namcoN2Wangan();
}

int namcoN2Linked(void)
{
    const char *env = getenv("NAMCO_N2_LINK");
    if (!namcoN2Wangan())
        return 0;
    if (env && *env)
        return *env != '0';
    return getConfig()->linkedPlay != 0;
}

// ---------------------------------------------------------------------------
// The JVS board's analog inputs, in the cabinet's raw counts (the fork's
// n2AnalogueCount): the wheel swings its whole 16-bit range, the pedals stay
// inside the window clInputDeviceJamma calibrates them in.

static int window(int value, int max, int low, int high)
{
    if (value < 0)
        value = 0;
    if (value > max)
        value = max;
    return low + (int)((float)value * (high - low) / (max > 0 ? max : 1) + 0.5f);
}

void namcoN2Calibrate(int *channel)
{
    int max = getJVSIO()->analogueMax;
    channel[ANALOGUE_1] = window(channel[ANALOGUE_1], max, 0, 65535);
    channel[ANALOGUE_2] = window(channel[ANALOGUE_2], max, 35000, 55480);
    channel[ANALOGUE_3] = window(channel[ANALOGUE_3], max, 29000, 49480);
}

// ---------------------------------------------------------------------------
// The Wangan hooks (n2Wmmt3InstallHooks).

static int one(void)
{
    return 1;
}

// clSystemN2::isError(), reported once when it becomes true (the test menu
// then shows PCB ERROR).
static int (*realSystemIsError)(void *);

static int systemIsError(void *self)
{
    static int reported;
    int r = realSystemIsError(self);
    if ((r & 0xff) && !reported)
    {
        reported = 1;
        log_warn("Namco N2: clSystemN2 reports a system error");
    }
    return r;
}

static int makeCodeWritable(uintptr_t page, uintptr_t end)
{
#ifdef _WIN32
    DWORD old;
    return VirtualProtect((void *)page, end - page, PAGE_EXECUTE_READWRITE, &old) != 0;
#else
    return mprotect((void *)page, end - page, PROT_READ | PROT_WRITE | PROT_EXEC) == 0;
#endif
}

// The link search: 1 s instead of 300 (the movl's immediate, if it is the
// expected instruction).
static void shortLinkSearch(uint32_t address)
{
    uint8_t *mov = (uint8_t *)(uintptr_t)address;
    uintptr_t page = address & ~(uintptr_t)0xfff;

    if (!address)
        return;
    if (mov[0] != 0xc7 || *(uint32_t *)(mov + 3) != 18000 ||
        !makeCodeWritable(page, page + 0x2000))
    {
        log_error("Namco N2: unexpected code at %#x, the link search not shortened", address);
        return;
    }
    *(uint32_t *)(mov + 3) = 60;
}

int namcoN2Init(void)
{
    const NamcoN2Game *g = namcoN2CurrentGame();
    char tmp[PATH_MAX];

    // The cabinet's locale is C: under another (a decimal comma), the game's
    // Lua reads "0.0" as a malformed number.
    setenv("LC_ALL", "C", 1);
    setlocale(LC_ALL, "C");

#ifdef _WIN32
    if (!GetCurrentDirectoryA(sizeof(gameDir), gameDir))
        gameDir[0] = '\0';
    snprintf(tmp, sizeof(tmp), "%s\\tmp", gameDir);
    _mkdir(tmp);
#else
    if (!getcwd(gameDir, sizeof(gameDir)))
        gameDir[0] = '\0';
    snprintf(tmp, sizeof(tmp), "%s/tmp", gameDir);
    mkdir(tmp, 0755);
#endif

#ifdef _WIN32
    // The Linux setsockopt interposer (below) as a hook on the game's own
    // import (see common/importHook.h).
    realSetSockopt = (int (*)(int, int, int, const void *, int))hookExecutableImport("setsockopt", namcoN2SetSockopt);
#endif

    // Counter Strike NEO is a GoldSrc HLDS, not a Namco clSystemN2 app: the
    // Wangan hooks (clSystemN2, adm*, gRomInfo, Alchemy) do not exist, so it
    // takes its own install (see namcoN2Csneo.c).
    if (g->crc32 == CSNEO_N2)
    {
        namcoN2CsneoInstall();
        return 0;
    }

    // gRomInfo: name, region, release type, date, time (32 bytes each), a
    // revision number, then its name.
    const char *rom = namcoN2Symbol("gRomInfo");
    const char *revision = rom ? rom + 164 : "";
    printf("  REVISION:    %.32s\n", revision);
    if (strncmp(revision, g->revision, strlen(g->revision)) != 0)
        log_warn("Namco N2: revision %.32s, expected %s...", revision, g->revision);

    namcoN2Hook("_ZN18clInputDeviceJamma8checkUseEv", one);
    namcoN2Hook("_ZN16clInputDevicePad12handleEventsEv", one);
    namcoN2HookOriginal("_ZN10clSystemN27isErrorEv", systemIsError, (void **)&realSystemIsError);
    // The card reader: its port, /dev/ttyM2, is namcoN2Card.c's.
    // Linked: the game's own search for the other cabinets (up to 300 s).
    if (namcoN2Linked())
        log_info("Namco N2: linked play on (LINKED_PLAY)");
    else
        shortLinkSearch(g->linkSearchMov);
    namcoN2HaspInit();
    namcoN2KickbackInit();
    namcoN2AudioInit();
    namcoN2GraphicsInit();
    return 0;
}

#ifndef _WIN32
// The game finds the other cabinets of its link through multicast
// (225.0.0.1:50765), then TCP 50765 to each. It also hears itself wherever
// the host loops multicast back to its sender (Batocera's wired eth0): it
// then links with itself and waits for its own ghost data ("cannot
// send/receive the ghost data, restart all the linked cabinets"). Its
// multicast sockets get no loopback, so a single cabinet only ever finds
// itself alone. Linked (namcoN2Linked()), its multicast goes out and is
// heard on the cabinet's interface (namcoEs1HostInterface: NIC_NAME, or the
// first one with an IPv4 address), not wherever the routes say.
static int (*realSetsockopt)(int, int, int, const void *, socklen_t);

static void multicastInterface(int fd)
{
    unsigned char address[4], mask[4], mac[6];
    struct in_addr nic;

    namcoEs1HostInterface(address, mask, mac);
    memcpy(&nic, address, 4);
    realSetsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &nic, sizeof(nic));
}

int socket(int domain, int type, int protocol)
{
    static int (*real)(int, int, int);
    if (!real)
        real = (int (*)(int, int, int))dlsym(RTLD_NEXT, "socket");
    if (!realSetsockopt)
        realSetsockopt = (int (*)(int, int, int, const void *, socklen_t))dlsym(RTLD_NEXT, "setsockopt");
    int fd = real(domain, type, protocol);
    if (fd >= 0 && domain == AF_INET && (type & 0xf) == SOCK_DGRAM && namcoN2Linked())
        multicastInterface(fd);
    return fd;
}

int setsockopt(int fd, int level, int name, const void *value, socklen_t length)
{
    if (!realSetsockopt)
        realSetsockopt = (int (*)(int, int, int, const void *, socklen_t))dlsym(RTLD_NEXT, "setsockopt");
    struct ip_mreq membership;
    if (level == IPPROTO_IP && name == IP_ADD_MEMBERSHIP && value && length >= sizeof(membership) &&
        namcoN2Linked())
    {
        memcpy(&membership, value, sizeof(membership));
        if (membership.imr_interface.s_addr == INADDR_ANY)
        {
            unsigned char address[4], mask[4], mac[6];
            namcoEs1HostInterface(address, mask, mac);
            memcpy(&membership.imr_interface, address, 4);
            value = &membership;
            length = sizeof(membership);
        }
    }
    int r = realSetsockopt(fd, level, name, value, length);
    if (r == 0 && level == IPPROTO_IP && name == IP_ADD_MEMBERSHIP && isNamcoN2Game())
    {
        unsigned char off = 0;
        realSetsockopt(fd, IPPROTO_IP, IP_MULTICAST_LOOP, &off, sizeof(off));
        if (getenv("NAMCO_N2_TRACE"))
            fprintf(stderr, "Namco N2: multicast socket %d without loopback\n", fd);
    }
    return r;
}
#else
// The Linux IP-level option names (include/linux/in.h) and the Windows'
// (winsock2.h): they differ, and the game passes the Linux ones.
static int winIpOption(int name)
{
    switch (name)
    {
    case 0:
        return 0x15; // IP_OPTIONS
    case 1:
        return 0x03; // IP_TOS
    case 2:
        return 0x02; // IP_TTL
    case 3:
        return 0x14; // IP_MULTICAST_IF
    case 4:
        return 0x13; // IP_MULTICAST_TTL
    case 5:
        return 0x11; // IP_MULTICAST_LOOP
    case 6:
        return 0x10; // IP_ADD_MEMBERSHIP
    case 7:
        return 0x12; // IP_DROP_MEMBERSHIP
    case 8:
        return 0x06; // IP_HDRINCL
    }
    return name;
}

// A single cabinet: as the Linux interposer (above), the multicast sockets
// get no loopback, so the game only ever finds itself alone.
int namcoN2SetSockopt(int fd, int level, int name, const void *value, int length)
{
    if (level == IPPROTO_IP)
        name = winIpOption(name);
    int r = realSetSockopt ? realSetSockopt(fd, level, name, value, length) : -1;
    if (r == 0 && level == IPPROTO_IP && name == IP_ADD_MEMBERSHIP)
    {
        unsigned char off = 0;
        realSetSockopt(fd, IPPROTO_IP, IP_MULTICAST_LOOP, &off, sizeof(off));
        if (getenv("NAMCO_N2_TRACE"))
            fprintf(stderr, "Namco N2: multicast socket %d without loopback\n", fd);
    }
    return r;
}
#endif
