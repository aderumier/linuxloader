// The 64-bit Raw Thrills g7 games' preload (see g7.h): what they share.
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <link.h>
#include <poll.h>
#include <pthread.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <linux/ethtool.h>
#include <linux/input.h>
#include <linux/sockios.h>
#include <glad/gl.h>
#include "g7.h"
#include "../../input/tcpInput.h"
#include "../../input/tcpNames.h"
#include "../../config/iniParser.h"
#include "../../graphics/borderFrame.h"
#include "../../graphics/frameScale.h"
#include "../../common/xScreenSize.h"

static const G7Game *game;

// ---------------------------------------------------------------------------
// Code patches.

void g7Detour(uintptr_t at, void *to)
{
    uint8_t *p = (uint8_t *)at;
    if (!at)
        return;
    p[0] = 0xff; p[1] = 0x25; memset(p + 2, 0, 4);   // jmp *0(%rip)
    memcpy(p + 6, &to, 8);
}

// Hooks reach the game through a page mapped near it (rel32 jumps).
static uint8_t *near;
static size_t nearUsed;
static void *nearAlloc(size_t n)
{
    if (!near)
    {
        near = mmap((void *)0x10000000, 0x10000, PROT_READ | PROT_WRITE | PROT_EXEC,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        if (near == MAP_FAILED) { g7Log("no near page\n"); near = NULL; return NULL; }
    }
    void *p = near + nearUsed;
    nearUsed += (n + 15) & ~15u;
    return p;
}
static void absJump(uint8_t *at, void *to)
{
    at[0] = 0xff; at[1] = 0x25; memset(at + 2, 0, 4);
    memcpy(at + 6, &to, 8);
}
static void relJump(uintptr_t at, void *to)
{
    uint8_t *p = (uint8_t *)at;
    int32_t rel = (int32_t)((intptr_t)to - (intptr_t)(at + 5));
    p[0] = 0xe9; memcpy(p + 1, &rel, 4);
}
void *g7HookNear(uintptr_t at, size_t len, void *to)
{
    uint8_t *tramp = nearAlloc(len + 14), *thunk = nearAlloc(14);
    memcpy(tramp, (void *)at, len);
    absJump(tramp + len, (void *)(at + len));
    absJump(thunk, to);
    relJump(at, thunk);
    return tramp;
}

// ---------------------------------------------------------------------------
// Settings.

long g7EnvNum(const char *name, long def)
{
    const char *v = getenv(name);
    return v && *v ? strtol(v, NULL, 0) : def;
}

long g7GameEnv(const char *name, long def)
{
    char full[128];
    snprintf(full, sizeof(full), "%s_%s", game->envPrefix, name);
    return g7EnvNum(full, def);
}

// The loader's configuration: the linuxloader.ini the 32-bit loader reads for
// the other games, named by LINUXLOADER_CONFIG (else linuxloader.ini in the
// game directory, if there is one).  The g7 games take from it:
//   [Display] WIDTH, HEIGHT, FULLSCREEN, KEEP_ASPECT_RATIO, BORDER_ENABLED,
//             WHITE_BORDER_PERCENTAGE, BLACK_BORDER_PERCENTAGE
//   [Input]   INPUT_MODE (2: the controls come from [EVDEV])
//   [Sound]   VOLUME (percent, the master bus's level; else the game's own)
//   [EVDEV]   the evdev input, read by the games' own hooks
static IniConfig *ini;
struct G7Config g7Config = {0, 0, 1, 0, 1, 1, 0, 0.02f, 0.0f};

void *g7Ini(void)
{
    return ini;
}

const char *g7IniValue(const char *section, const char *key)
{
    const char *v = ini ? iniGetValue(ini, section, key) : NULL;
    return v && *v ? v : NULL;
}
static int iniInt(const char *section, const char *key, int def)
{
    const char *v = g7IniValue(section, key);
    if (!v) return def;
    if (!strcasecmp(v, "true")) return 1;
    if (!strcasecmp(v, "false")) return 0;
    if (!strcasecmp(v, "auto")) return def;
    return atoi(v);
}
static float iniFloat(const char *section, const char *key, float def)
{
    const char *v = g7IniValue(section, key);
    return v ? (float)atof(v) : def;
}

static void loadConfig(void)
{
    const char *path = getenv("LINUXLOADER_CONFIG");
    if (!path || !*path)
    {
        if (access("linuxloader.ini", R_OK) != 0)
            return;
        path = "linuxloader.ini";
    }
    if (!(ini = iniLoad(path)))
        return;
    g7Config.width = iniInt("Display", "WIDTH", g7Config.width);
    g7Config.height = iniInt("Display", "HEIGHT", g7Config.height);
    g7Config.fullscreen = iniInt("Display", "FULLSCREEN", g7Config.fullscreen);
    // Full screen without a size: the X screen's, in a borderless window of
    // that size (the game's own full screen takes the monitor's mode, cropped
    // on a scaled screen), as on Windows the screen's resolution.
    if (g7Config.fullscreen && iniInt("Display", "WIDTH", 0) <= 0 && iniInt("Display", "HEIGHT", 0) <= 0 &&
        xScreenSize(&g7Config.width, &g7Config.height))
        g7Config.fullscreen = 0;
    g7Config.borderEnabled = iniInt("Display", "BORDER_ENABLED", g7Config.borderEnabled);
    g7Config.whiteBorder = iniFloat("Display", "WHITE_BORDER_PERCENTAGE", g7Config.whiteBorder * 100.f) / 100.f;
    g7Config.blackBorder = iniFloat("Display", "BLACK_BORDER_PERCENTAGE", g7Config.blackBorder * 100.f) / 100.f;
    g7Config.keepAspectRatio = iniInt("Display", "KEEP_ASPECT_RATIO", g7Config.keepAspectRatio);
    g7Config.inputMode = iniInt("Input", "INPUT_MODE", g7Config.inputMode);
    g7Config.volume = iniInt("Sound", "VOLUME", 0);
    g7Log("config %s: %dx%d%s, border %s, %s input\n", path, g7Config.width, g7Config.height,
          g7Config.fullscreen ? " fullscreen" : "", g7Config.borderEnabled ? "on" : "off",
          tcpInputEnabled() ? "the launcher's" : g7Config.inputMode == 2 ? "evdev" : "keyboard/mouse");
}

// ---------------------------------------------------------------------------
// The dongle (HASP HL, linked in).

static int haspOk(void) { return 0; }
static int haspLogin(uint32_t feature, const void *vc, uint32_t *handle)
{
    (void)vc;
    g7Log("hasp_login feature %#x\n", feature);
    *handle = 1;
    return 0;
}
static int haspSessionInfo(uint32_t h, const char *fmt, char **info)
{
    (void)h;
    g7Log("hasp_get_sessioninfo %.60s\n", fmt);
    *info = strdup("<?xml version=\"1.0\" encoding=\"UTF-8\" ?><hasp_info><hasp id=\"1234567\"><haspid>1234567</haspid></hasp></hasp_info>");
    return 0;
}
static int haspFree(void *p) { free(p); return 0; }

// The cabinet's identity lives in the dongle's memory file 0xfff4, and the g7
// runtime reads it before anything else: byte 40 is the factory setup flag
// (set by the test menu's factory setup, checked by the attract mode), 41 the
// cabinet type, 42 the region, 43..46 the serial number.  A dongle that reads
// back as zeroes leaves the cabinet type at 0 ("Unknown"): the game skips
// the configuration its cabinet type selects, and stops (Halo).
// <PREFIX>_FACTORY_SETUP, _CABINET_TYPE, _REGION and _SERIAL_NO set them.
// The memory is 0x1f0 bytes, as the dongle's; a whole image of it in the dump
// folder (dongle_memory.bin: Minecraft's card counters, bytes 50..58, live
// there, and a dongle with none authorized "needs to be authorized to
// dispense more cards") replaces those defaults, but for the cabinet type.
static uint8_t dongleMem[0x1f0];
static char dongleMemPath[PATH_MAX];

int g7CabinetType(void)
{
    return dongleMem[41];
}

// Reads that file over the memory, whole or its first bytes (an older, shorter
// save); 1 if there was one.
static int dongleMemRead(const char *path)
{
    uint8_t saved[sizeof(dongleMem)];
    size_t n;
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    n = fread(saved, 1, sizeof(saved), f);
    fclose(f);
    if (n < 64)
        return 0;
    saved[41] = dongleMem[41]; // the cabinet stays the one asked for
    memcpy(dongleMem, saved, n);
    return 1;
}

static void dongleMemLoad(void)
{
    uint32_t serial = (uint32_t)g7GameEnv("SERIAL_NO", 1234567);
    char image[PATH_MAX];
    dongleMem[40] = (uint8_t)g7GameEnv("FACTORY_SETUP", game->factorySetupDone);
    dongleMem[41] = (uint8_t)g7GameEnv("CABINET_TYPE", game->defaultCabinet);
    dongleMem[42] = (uint8_t)g7GameEnv("REGION", game->defaultRegion);
    memcpy(dongleMem + 43, &serial, sizeof(serial));
    snprintf(image, sizeof(image), "%s/dongle_memory.bin", g7DumpDir());
    if (dongleMemRead(image))
        g7Log("dongle memory from %s\n", image);
    dongleMemRead(dongleMemPath);
}
static int haspRead(uint32_t h, uint32_t file, uint32_t off, uint32_t len, void *buf)
{
    (void)h;
    memset(buf, 0, len);
    if (file == 0xfff4)
    {
        if (off < sizeof(dongleMem))
            memcpy(buf, dongleMem + off, len < sizeof(dongleMem) - off ? len : sizeof(dongleMem) - off);
    }
    g7Log("hasp_read file %#x off %u len %u -> %#x\n", file, off, len, *(const uint8_t *)buf);
    return 0;
}
// What the game writes there is kept, and saved in the game's folder
// (dongle_memory.dmp, loaded at start) for the next runs, as the loader does
// for the other games (rtDongle.c).
static int haspWrite(uint32_t h, uint32_t file, uint32_t off, uint32_t len, const void *buf)
{
    FILE *f;
    uint32_t n = len < sizeof(dongleMem) - off ? len : sizeof(dongleMem) - off;
    (void)h;
    g7Log("hasp_write file %#x off %u len %u\n", file, off, len);
    if (file != 0xfff4 || off >= sizeof(dongleMem) || !memcmp(dongleMem + off, buf, n))
        return 0;
    memcpy(dongleMem + off, buf, n);
    if (!(f = fopen(dongleMemPath, "wb")))
        return 0;
    fwrite(dongleMem, 1, sizeof(dongleMem), f);
    fclose(f);
    return 0;
}

// The recorded answers of the dongle's AES (dump/, as the usual dumps keep
// them): a file named by the SHA-256 of the input, else the only one of the
// size asked for (the games encrypt a fresh challenge at each start).
static unsigned char *(*sha256)(const unsigned char *, size_t, unsigned char *);
static char dumpDir[PATH_MAX];
const char *g7DumpDir(void)
{
    return dumpDir;
}
static int answerBySize(uint32_t len, char *name, size_t size)
{
    DIR *d = opendir(dumpDir);
    struct dirent *e;
    int found = 0;
    if (!d)
        return 0;
    while ((e = readdir(d)))
    {
        struct stat st;
        char path[PATH_MAX];
        if (e->d_name[0] == '.')
            continue;
        snprintf(path, sizeof(path), "%s/%s", dumpDir, e->d_name);
        if (stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size == (off_t)len)
        {
            if (found++)
                break;
            snprintf(name, size, "%s", path);
        }
    }
    closedir(d);
    return found == 1;
}
static int haspCrypt(const char *what, uint32_t h, uint8_t *buf, uint32_t len)
{
    unsigned char md[32];
    char name[PATH_MAX], hex[65];
    (void)h;
    if (!sha256)
    {
        void *c = dlopen("libcrypto.so.3", RTLD_NOW);
        if (c) *(void **)&sha256 = dlsym(c, "SHA256");
    }
    hex[0] = 0;
    if (sha256)
    {
        sha256(buf, len, md);
        for (int i = 0; i < 32; i++) sprintf(hex + 2 * i, "%02x", md[i]);
    }
    snprintf(name, sizeof(name), "%s/%s", dumpDir, hex);
    if (!hex[0] || access(name, R_OK) != 0)
        answerBySize(len, name, sizeof(name));
    FILE *f = fopen(name, "rb");
    size_t got = 0;
    if (f) { got = fread(buf, 1, len, f); fclose(f); }
    // G7_DONGLE_DUMPDIR: on a miss, capture the full input (ciphertext) so the
    // real plaintext can be computed later from a key/dongle (debug).
    if (!f)
    {
        const char *dd = getenv("G7_DONGLE_DUMPDIR");
        if (dd)
        {
            char dp[PATH_MAX];
            snprintf(dp, sizeof(dp), "%s/%s_%s_len%u.in", dd, what, hex[0] ? hex : "nohash", len);
            FILE *df = fopen(dp, "wb");
            if (df) { fwrite(buf, 1, len, df); fclose(df); }
        }
    }
    g7Log("%s len %u sha256 %s -> %s\n", what, len, hex, f ? (got == len ? "answered" : "size mismatch") : "no answer");
    return 0;
}
static int haspEncrypt(uint32_t h, uint8_t *b, uint32_t l) { return haspCrypt("encrypt", h, b, l); }
static int haspDecrypt(uint32_t h, uint8_t *b, uint32_t l) { return haspCrypt("decrypt", h, b, l); }

// ---------------------------------------------------------------------------
// Cabinet paths: /pm is the game's pm folder, and the game lives in
// /pm/g7/<game>. Either the install keeps that layout (the game started from
// pm/g7/<game>, /pm two levels up), or it is flattened: the game's folder is
// both /pm/g7/<game> and /pm (see init).
char g7Root[PATH_MAX], g7GameDir[PATH_MAX];

static const char *mapPath(const char *p, char *buf)
{
    const char *mapped;
    size_t n = strlen(game->cabinetDir);
    if (p && game->mapPath && (mapped = game->mapPath(p, buf)))
        return mapped;
    if (p && !strncmp(p, game->cabinetDir, n) && (p[n] == '/' || !p[n]))
    {
        snprintf(buf, PATH_MAX, "%s%s", g7GameDir, p + n);
        return buf;
    }
    if (p && !strncmp(p, "/pm", 3) && (p[3] == '/' || !p[3]))
    {
        snprintf(buf, PATH_MAX, "%s%s", g7Root, p + 3);
        return buf;
    }
    return p;
}
static char *mapCommand(const char *cmd, char *buf, size_t size)
{
    size_t o = 0, n = strlen(game->cabinetDir);
    for (const char *c = cmd; *c && o + 1 < size;)
    {
        if (!strncmp(c, "/pm/", 4) && (c == cmd || strchr(" \t\"'=", c[-1])))
        {
            int inGame = !strncmp(c, game->cabinetDir, n) && c[n] == '/';
            o += snprintf(buf + o, size - o, "%s", inGame ? g7GameDir : g7Root);
            c += inGame ? n : 3;
            continue;
        }
        buf[o++] = *c++;
    }
    buf[o] = 0;
    return buf;
}
// The game keeps the cabinet's network set up itself: its connection manager
// takes eth0/eth1/wlan0 down and up, gives them static addresses
// (192.168.128.1NN, 169.254.0.1 for the card reader), runs dhclient, pppd,
// the Wifi/cell scripts and a firewall that drops everything but its own
// ports (utils/pm_iptables.sh).  On a host, all as root on Batocera, that
// would wreck the machine's own network: the host's network is used as it is
// and none of those commands runs (the ioctl side is in gameIoctl).
static int netCommand(const char *cmd)
{
    static const char *const words[] = {
        "ifconfig", "ip", "route", "dhclient", "udhcpc", "pppd", "iptables", "killall", "modem_info", "iwconfig",
        "wpa_supplicant", "dhcp_client.sh", "connection_startup.sh", "clear_netcfg.sh", "pm_iptables.sh",
        "wifi_setup.sh", "wifi_connect.sh", "cell_setup.sh", "cell_connect.sh", "crpn_connsetup.sh",
    };
    for (const char *c = cmd; c && *c;)
    {
        size_t n = strcspn(c, " \t\n;&|()`\"'");
        const char *base = c;
        for (const char *s = c; s < c + n; s++)
            if (*s == '/')
                base = s + 1;
        for (size_t w = 0; w < sizeof(words) / sizeof(words[0]); w++)
            if (strlen(words[w]) == (size_t)(c + n - base) && !strncmp(base, words[w], c + n - base))
                return 1;
        c += n;
        c += *c != 0;
    }
    return 0;
}
static int netBlocked(const char *cmd)
{
    if (!netCommand(cmd))
        return 0;
    fprintf(stderr, "g7: network change not run: %s\n", cmd);
    return 1;
}
static FILE *gamePopen(const char *cmd, const char *type)
{
    char b[PATH_MAX * 2];
    if ((!game->webcam && strstr(cmd, "/dev/video")) || netBlocked(cmd))  // the room camera: none
        return popen("true", type);
    return popen(mapCommand(cmd, b, sizeof(b)), type);
}
static int gameSystem(const char *cmd)
{
    char b[PATH_MAX * 2];
    if (cmd && netBlocked(cmd))
        return 0;
    return system(mapCommand(cmd, b, sizeof(b)));
}
// dhcp_client.sh, wifi_connect.sh and cell_connect.sh are started by
// fork + execlp: the child of a blocked one just ends.
static int gameExeclp(const char *file, const char *arg, ...)
{
    char *argv[64];
    int n = 0;
    va_list ap;
    va_start(ap, arg);
    for (const char *a = arg; n < 63; a = va_arg(ap, const char *))
    {
        argv[n++] = (char *)a;
        if (!a)
            break;
    }
    va_end(ap);
    argv[n] = NULL;
    if (netBlocked(file))
        _exit(0);
    return execvp(file, argv);
}
static int gamePosixSpawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *fa,
                          const posix_spawnattr_t *attr, char *const argv[], char *const envp[])
{
    if (netBlocked(path))
        return posix_spawn(pid, "/bin/true", NULL, NULL, (char *const[]){"true", NULL}, envp);
    return posix_spawn(pid, path, fa, attr, argv, envp);
}
static int gamePosixSpawnp(pid_t *pid, const char *file, const posix_spawn_file_actions_t *fa,
                           const posix_spawnattr_t *attr, char *const argv[], char *const envp[])
{
    if (netBlocked(file))
        return posix_spawn(pid, "/bin/true", NULL, NULL, (char *const[]){"true", NULL}, envp);
    return posix_spawnp(pid, file, fa, attr, argv, envp);
}
static int gameOpen(const char *path, int flags, ...)
{
    char b[PATH_MAX];
    va_list ap; va_start(ap, flags); int mode = va_arg(ap, int); va_end(ap);
    if (!game->webcam && !strncmp(path, "/dev/video", 10)) { errno = ENOENT; return -1; }
    return open(mapPath(path, b), flags, mode);
}
static int gameOpen2(const char *path, int flags) { return gameOpen(path, flags, 0); }
static FILE *gameFopen(const char *path, const char *m) { char b[PATH_MAX]; return fopen(mapPath(path, b), m); }
static DIR *gameOpendir(const char *path) { char b[PATH_MAX]; return opendir(mapPath(path, b)); }
static int gameAccess(const char *path, int m) { char b[PATH_MAX]; return access(mapPath(path, b), m); }
static int gameChdir(const char *path) { char b[PATH_MAX]; return chdir(mapPath(path, b)); }
static int gameMkdir(const char *path, mode_t m) { char b[PATH_MAX]; return mkdir(mapPath(path, b), m); }
static int gameRmdir(const char *path) { char b[PATH_MAX]; return rmdir(mapPath(path, b)); }
static int gameUnlink(const char *path) { char b[PATH_MAX]; return unlink(mapPath(path, b)); }
static int gameRename(const char *a, const char *z) { char b[PATH_MAX], c[PATH_MAX]; return rename(mapPath(a, b), mapPath(z, c)); }
static ssize_t gameReadlink(const char *path, char *o, size_t n) { char b[PATH_MAX]; return readlink(mapPath(path, b), o, n); }
static int gameSymlink(const char *t, const char *path) { char b[PATH_MAX]; return symlink(t, mapPath(path, b)); }
static char *gameRealpath(const char *path, char *o, size_t n) { char b[PATH_MAX]; (void)n; return realpath(mapPath(path, b), o); }
// FMOD Studio opens the sound banks itself, on its loading thread, from the
// path the game gives it (FMOD::Studio::System::loadBankFile(path, flags,
// bank)): mapped here, since FMOD's own opens are not the game's.
#define FMOD_LOAD_BANK_FILE "_ZN4FMOD6Studio6System12loadBankFileEPKcjPPNS0_4BankE"
static int gameLoadBankFile(void *system, const char *path, unsigned flags, void **bank)
{
    static int (*real)(void *, const char *, unsigned, void **);
    char b[PATH_MAX];
    if (!real) *(void **)&real = dlsym(RTLD_DEFAULT, FMOD_LOAD_BANK_FILE);
    return real(system, mapPath(path, b), flags, bank);
}

// The master bus ("bus:/"), held at a level of the game's ([Sound] VOLUME,
// else the game's masterVolume): set once the game looks it up, and every
// volume the game gives it scaled by that level.
#define FMOD_GET_BUS "_ZNK4FMOD6Studio6System6getBusEPKcPPNS0_3BusE"
#define FMOD_BUS_SET_VOLUME "_ZN4FMOD6Studio3Bus9setVolumeEf"
static void *masterBus;
static float masterLevel(void)
{
    int percent = g7Config.volume > 0 ? g7Config.volume : game->masterVolume;
    return percent > 0 ? (float)percent / 100.f : 1.f;
}
static int (*realBusSetVolume)(void *, float);
static int gameBusSetVolume(void *bus, float volume)
{
    if (!realBusSetVolume) *(void **)&realBusSetVolume = dlsym(RTLD_DEFAULT, FMOD_BUS_SET_VOLUME);
    return realBusSetVolume(bus, bus && bus == masterBus ? volume * masterLevel() : volume);
}
static int gameGetBus(void *system, const char *path, void **bus)
{
    static int (*real)(void *, const char *, void **);
    int r;
    if (!real) *(void **)&real = dlsym(RTLD_DEFAULT, FMOD_GET_BUS);
    r = real(system, path, bus);
    if (r == 0 && bus && *bus && path && !strcmp(path, "bus:/") && masterLevel() != 1.f && *bus != masterBus)
    {
        masterBus = *bus;
        gameBusSetVolume(masterBus, 1.f);
        g7Log("FMOD master bus at %d%%\n", (int)(masterLevel() * 100.f + .5f));
    }
    return r;
}
static int (*xstat)(int, const char *, struct stat *), (*lxstat)(int, const char *, struct stat *);
static int gameXstat(int v, const char *path, struct stat *st) { char b[PATH_MAX]; return xstat(v, mapPath(path, b), st); }
static int gameLxstat(int v, const char *path, struct stat *st) { char b[PATH_MAX]; return lxstat(v, mapPath(path, b), st); }

// ---------------------------------------------------------------------------
// Video mode: the settings the game's command-line parser fills ("-f<w>x<h>"
// a fullscreen w x h; without it a 1280x720 window), set to [Display]
// WIDTH/HEIGHT instead, which Batocera sets to the screen's, so the game
// renders at the monitor's own resolution and fills it. FULLSCREEN 0 gives a
// borderless window of that size, as the other games get.
//   +0x0 window mode   0 windowed, 1 borderless, 2 fullscreen
//   +0x4 width, +0x8 height, +0xc aspect (float)
//
// Past the game's maxAspect it draws 16:9 instead (see g7.h), its window kept
// at the screen's size (XCreateWindow below) and the frame letterboxed in it.
static int narrowWidth;   // the game's width when narrowed, else 0
static void (*parseArgsOrig)(int, char **);
static void parseArgs(int argc, char **argv)
{
    uint8_t *video = (uint8_t *)game->videoSettings;
    int width = g7Config.width;
    parseArgsOrig(argc, argv);
    if (width <= 0 || g7Config.height <= 0)
        return;
    if (game->maxAspect > 0.f && g7CabinetType() != game->wideCabinet && width > game->maxAspect * g7Config.height)
    {
        width = narrowWidth = (g7Config.height * 16 / 9 + 1) & ~1;
        frameScaleSetFrame(width, g7Config.height, NULL);
    }
    *(int32_t *)video = g7Config.fullscreen ? 2 : 1;
    *(int32_t *)(video + 4) = width;
    *(int32_t *)(video + 8) = g7Config.height;
    *(float *)(video + 12) = (float)width / (float)g7Config.height;
    g7Log("video mode %dx%d%s\n", width, g7Config.height, g7Config.fullscreen ? " fullscreen" : " borderless");
}
static unsigned long (*realCreateWindow)(void *, unsigned long, int, int, unsigned, unsigned, unsigned, int, unsigned,
                                         void *, unsigned long, void *);
static unsigned long createWindow(void *display, unsigned long parent, int x, int y, unsigned width, unsigned height,
                                  unsigned border, int depth, unsigned cls, void *visual, unsigned long mask, void *attr)
{
    if (narrowWidth && width == (unsigned)narrowWidth && height == (unsigned)g7Config.height)
        width = (unsigned)g7Config.width;
    return realCreateWindow(display, parent, x, y, width, height, border, depth, cls, visual, mask, attr);
}

// The frame on its way to the screen: scaled to the window once the window
// no longer matches the game's size (see frameScale.h), and the light gun
// border ([Display] BORDER_ENABLED) drawn around it.  The game's statically
// linked SDL looks glXSwapBuffers up through glXGetProcAddressARB (and could
// through dlsym), and each X function through dlsym: both hand it the
// loader's swap instead, and the GL entry points the scaler redirects.
static void *(*realGetProcAddress)(const char *);
static void (*realSwap)(void *, unsigned long);
static int (*swapGetGeometry)(void *, unsigned long, unsigned long *, int *, int *,
                              unsigned int *, unsigned int *, unsigned int *, unsigned int *);
static unsigned long gameWindow;   // the drawable last presented
void (*g7OverlayDraw)(void *display, unsigned long drawable, int width, int height);

unsigned long g7GameWindow(void)
{
    return gameWindow;
}

static void gameSwap(void *display, unsigned long drawable)
{
    static int glLoaded;
    unsigned long root;
    int x, y, bordered = 0;
    unsigned int w = 0, h = 0, bw, depth;

    if (!glLoaded)
    {
        void *x11 = dlopen("libX11.so.6", RTLD_NOW);
        *(void **)&swapGetGeometry = x11 ? dlsym(x11, "XGetGeometry") : NULL;
        glLoaded = realGetProcAddress && swapGetGeometry && gladLoadGL((GLADloadfunc)realGetProcAddress) ? 1 : -1;
        if (glLoaded < 0)
            g7Log("cannot load the GL entry points, no border or scaling\n");
    }
    gameWindow = drawable;
    if (glLoaded > 0 && swapGetGeometry(display, drawable, &root, &x, &y, &w, &h, &bw, &depth) &&
        !frameScalePresent(0, 0, (int)w, (int)h, g7Config.borderEnabled, g7Config.whiteBorder, g7Config.blackBorder) &&
        g7Config.borderEnabled)
    {
        borderFrameBegin((int)w, (int)h, 1, g7Config.whiteBorder, g7Config.blackBorder);
        bordered = 1;
    }
    if (g7OverlayDraw && glLoaded > 0 && w && h)
        g7OverlayDraw(display, drawable, (int)w, (int)h);
    realSwap(display, drawable);
    if (bordered)
        borderFrameEnd();
}

// Core profile shaders calling texture2D (Halo's shield and sword ones):
// NVIDIA's compiler takes it, Mesa's does not; it is texture() there.
static void (*realShaderSource)(unsigned, int, const char *const *, const int *);
static void gameShaderSource(unsigned shader, int count, const char *const *strings, const int *lengths)
{
    size_t total = 1, o = 0;
    char *src, *version, *line, *core;
    for (int i = 0; i < count; i++)
        total += lengths && lengths[i] >= 0 ? (size_t)lengths[i] : strlen(strings[i]);
    if (!(src = malloc(total + 32)))
    {
        realShaderSource(shader, count, strings, lengths);
        return;
    }
    for (int i = 0; i < count; i++)
    {
        size_t n = lengths && lengths[i] >= 0 ? (size_t)lengths[i] : strlen(strings[i]);
        memcpy(src + o, strings[i], n);
        o += n;
    }
    src[o] = 0;
    if (!(version = strstr(src, "#version")) || !(line = strchr(version, '\n')) || !(core = strstr(version, "core")) ||
        core > line || !strstr(src, "texture2D(") || strstr(src, "define texture2D"))
        realShaderSource(shader, count, strings, lengths);
    else
    {
        static const char define[] = "#define texture2D texture\n";
        const char *one = src;
        line++;
        memmove(line + sizeof(define) - 1, line, strlen(line) + 1);
        memcpy(line, define, sizeof(define) - 1);
        realShaderSource(shader, 1, &one, NULL);
    }
    free(src);
}

static void *glEntry(const char *name, void *real)
{
    void *wrapper;
    if (!real || !name)
        return real;
    if (!strcmp(name, "glXSwapBuffers"))
    {
        realSwap = real;
        return (void *)gameSwap;
    }
    if (!strcmp(name, "glShaderSource") || !strcmp(name, "glShaderSourceARB"))
    {
        realShaderSource = real;
        return (void *)gameShaderSource;
    }
    wrapper = frameScaleWrapper(name);
    return wrapper ? wrapper : real;
}

static void *gameGetProcAddress(const char *name)
{
    return glEntry(name, realGetProcAddress(name));
}

// SDL pins a window it was not asked to make resizable at its size, with
// equal minimum and maximum size hints (XSetWMProperties, then
// XSetWMNormalHints): drop them, so that the window can be resized and the
// frame scales with it.
static int (*realSetWMNormalHints)(void *, unsigned long, long *);
static int setWMNormalHints(void *display, unsigned long window, long *hints)
{
    if (hints)
        hints[0] &= ~((1L << 4) | (1L << 5));   // XSizeHints.flags: PMinSize, PMaxSize
    return realSetWMNormalHints(display, window, hints);
}
// SDL sets them first with the other properties.
static void (*realSetWMProperties)(void *, unsigned long, void *, void *, char **, int, long *, void *, void *);
static void setWMProperties(void *display, unsigned long window, void *name, void *iconName, char **argv, int argc,
                            long *hints, void *wmHints, void *classHints)
{
    if (hints)
        hints[0] &= ~((1L << 4) | (1L << 5));
    realSetWMProperties(display, window, name, iconName, argv, argc, hints, wmHints, classHints);
}

void *(*g7GameDlsymHook)(const char *name);
static void *gameDlsym(void *handle, const char *name)
{
    if (g7GameDlsymHook && name)
    {
        void *o = g7GameDlsymHook(name);
        if (o)
            return o;
    }
    void *p = dlsym(handle, name);
    if (p && name && !strcmp(name, "XSetWMNormalHints"))
    {
        realSetWMNormalHints = p;
        return (void *)setWMNormalHints;
    }
    if (p && name && !strcmp(name, "XCreateWindow"))
    {
        realCreateWindow = p;
        return (void *)createWindow;
    }
    if (p && name && !strcmp(name, "XSetWMProperties"))
    {
        realSetWMProperties = p;
        return (void *)setWMProperties;
    }
    if (p && name && (!strcmp(name, "glXGetProcAddressARB") || !strcmp(name, "glXGetProcAddress")))
    {
        realGetProcAddress = p;
        return (void *)gameGetProcAddress;
    }
    return glEntry(name, p);
}

// The cabinet's network card is eth0: the games ask its address, mask, MAC
// and link (Nitro Trucks shows "No IP Address detected" without one, and its
// attract never lets START through).  The host's own network is used as it
// is: eth0's answers come from the interface of the host's default route
// (wired or Wifi, whatever its name), else from its first IPv4 interface that
// is up and running, else 192.168.1.2/24 (no network).  The LAN link itself
// is UDP broadcast on any address ([::]:28001), so it follows that network.
static int hostInterface(char name[IFNAMSIZ])
{
    struct ifaddrs *list, *a;
    char line[256], best[IFNAMSIZ] = "";
    unsigned dest, flags, metric, bestMetric = ~0u;
    FILE *f = fopen("/proc/net/route", "r");
    if (f)
    {
        while (fgets(line, sizeof(line), f))
        {
            char ifn[IFNAMSIZ + 1];
            if (sscanf(line, "%16s %x %*x %x %*d %*d %u", ifn, &dest, &flags, &metric) == 4 && !dest &&
                (flags & 1 /* RTF_UP */) && metric < bestMetric)
            {
                bestMetric = metric;
                snprintf(best, IFNAMSIZ, "%.15s", ifn);
            }
        }
        fclose(f);
    }
    if (getifaddrs(&list))
        return 0;
    int found = 0;
    for (int pass = 0; pass < 2 && !found; pass++)
        for (a = list; a && !found; a = a->ifa_next)
            if (a->ifa_addr && a->ifa_addr->sa_family == AF_INET && !(a->ifa_flags & IFF_LOOPBACK) &&
                (a->ifa_flags & (IFF_UP | IFF_RUNNING)) == (IFF_UP | IFF_RUNNING) &&
                (pass || (best[0] && !strcmp(a->ifa_name, best))))
            {
                snprintf(name, IFNAMSIZ, "%.15s", a->ifa_name);
                found = 1;
            }
    freeifaddrs(list);
    return found;
}

static int eth0Answer(int fd, unsigned long request, struct ifreq *ifr)
{
    static int (*realIoctl)(int, unsigned long, ...);
    char host[IFNAMSIZ];
    struct ifreq real;
    if (!realIoctl)
        realIoctl = dlsym(RTLD_NEXT, "ioctl");
    int have = hostInterface(host);
    if (have && !strcmp(host, "eth0"))
        return realIoctl(fd, request, ifr);
    memset(&real, 0, sizeof(real));
    snprintf(real.ifr_name, IFNAMSIZ, "%s", have ? host : "");
    switch (request)
    {
    case SIOCGIFFLAGS:
        ifr->ifr_flags = IFF_UP | IFF_RUNNING | IFF_BROADCAST | IFF_MULTICAST;
        break;
    case SIOCGIFADDR:
    case SIOCGIFNETMASK:
    case SIOCGIFBRDADDR:
    {
        struct sockaddr_in *sin = (struct sockaddr_in *)&ifr->ifr_addr;
        uint32_t addr = htonl(0xc0a80102), mask = htonl(0xffffff00);
        if (have && !realIoctl(fd, SIOCGIFADDR, &real))
            addr = ((struct sockaddr_in *)&real.ifr_addr)->sin_addr.s_addr;
        if (have && !realIoctl(fd, SIOCGIFNETMASK, &real))
            mask = ((struct sockaddr_in *)&real.ifr_netmask)->sin_addr.s_addr;
        memset(sin, 0, sizeof(*sin));
        sin->sin_family = AF_INET;
        sin->sin_addr.s_addr = request == SIOCGIFADDR ? addr : request == SIOCGIFNETMASK ? mask : (addr | ~mask);
        break;
    }
    case SIOCGIFHWADDR:
    {
        static const unsigned char fallback[6] = {0x00, 0x1b, 0x21, 0x12, 0x34, 0x56};
        memset(&ifr->ifr_hwaddr, 0, sizeof(ifr->ifr_hwaddr));
        ifr->ifr_hwaddr.sa_family = 1; // ARPHRD_ETHER
        memcpy(ifr->ifr_hwaddr.sa_data, fallback, 6);
        if (have && !realIoctl(fd, SIOCGIFHWADDR, &real))
            memcpy(ifr->ifr_hwaddr.sa_data, real.ifr_hwaddr.sa_data, 6);
        break;
    }
    case SIOCETHTOOL:
    {
        // A Wifi adapter has no ethtool link: the cable is always plugged in.
        uint32_t *cmd = (uint32_t *)ifr->ifr_data;
        if (!cmd)
            break;
        if (*cmd == ETHTOOL_GLINK)
            ((struct ethtool_value *)cmd)->data = 1;
        else if (*cmd == ETHTOOL_GSET)
        {
            struct ethtool_cmd *e = (struct ethtool_cmd *)cmd;
            memset((uint8_t *)e + 4, 0, sizeof(*e) - 4);
            ethtool_cmd_speed_set(e, SPEED_1000);
            e->duplex = DUPLEX_FULL;
            e->port = PORT_TP;
            e->autoneg = AUTONEG_ENABLE;
        }
        break;
    }
    }
    return 0;
}

// Requests that change an interface or the routes (up/down, address, mask,
// MAC, MTU, routes) and the Wifi set requests (SIOCSIW*: even numbers):
// they report success and change nothing.
static int netSetRequest(unsigned long r)
{
    switch (r)
    {
    case SIOCADDRT: case SIOCDELRT: case SIOCSIFFLAGS: case SIOCSIFADDR: case SIOCSIFDSTADDR:
    case SIOCSIFBRDADDR: case SIOCSIFNETMASK: case SIOCSIFMETRIC: case SIOCSIFMTU: case SIOCSIFNAME:
    case SIOCSIFHWADDR: case SIOCDIFADDR: case SIOCSIFHWBROADCAST: case SIOCSIFTXQLEN: case SIOCSIFMAP:
    case SIOCSIFPFLAGS: case SIOCADDMULTI: case SIOCDELMULTI:
        return 1;
    }
    return r >= 0x8b00 && r < 0x8c00 && !(r & 1);
}

static int gameIoctl(int fd, unsigned long request, void *arg)
{
    static int (*realIoctl)(int, unsigned long, ...);
    if (!realIoctl)
        realIoctl = dlsym(RTLD_NEXT, "ioctl");
    if (netSetRequest(request))
    {
        static int told;
        if (!told++)
            fprintf(stderr, "g7: network change not made (ioctl 0x%lx on %s)\n", request,
                    arg ? ((struct ifreq *)arg)->ifr_name : "?");
        return 0;
    }
    if (arg && !strncmp(((struct ifreq *)arg)->ifr_name, "eth0", IFNAMSIZ) &&
        (request == SIOCGIFFLAGS || request == SIOCGIFADDR || request == SIOCGIFNETMASK || request == SIOCGIFBRDADDR ||
         request == SIOCGIFHWADDR || request == SIOCETHTOOL))
        return eth0Answer(fd, request, arg);
    return realIoctl(fd, request, arg);
}

static const struct { const char *name; void *fn; } wrappers[] = {
    {"ioctl", gameIoctl},
    {"dlsym", gameDlsym},
    {"popen", gamePopen}, {"system", gameSystem}, {"execlp", gameExeclp},
    {"posix_spawn", gamePosixSpawn}, {"posix_spawnp", gamePosixSpawnp}, {"open", gameOpen}, {"open64", gameOpen}, {"__open_2", gameOpen2},
    {"fopen", gameFopen}, {"fopen64", gameFopen}, {"opendir", gameOpendir}, {"access", gameAccess},
    {"chdir", gameChdir}, {"mkdir", gameMkdir}, {"rmdir", gameRmdir}, {"unlink", gameUnlink},
    {"rename", gameRename}, {"readlink", gameReadlink}, {"symlink", gameSymlink}, {"__realpath_chk", gameRealpath},
    {"__xstat", gameXstat}, {"__xstat64", gameXstat}, {"__lxstat", gameLxstat}, {"__lxstat64", gameLxstat},
    {FMOD_LOAD_BANK_FILE, gameLoadBankFile}, {FMOD_GET_BUS, gameGetBus}, {FMOD_BUS_SET_VOLUME, gameBusSetVolume},
};

// ---------------------------------------------------------------------------
// Esc or Alt+F4 quits, as in the other games: a thread watches the
// keyboard with its own X connection.  The X server reports keys pressed in
// any window, so only while the focused window, or one of its parents,
// belongs to the game (_NET_WM_PID, which SDL sets).
static struct
{
    void *(*openDisplay)(const char *);
    int (*queryKeymap)(void *, char[32]);
    unsigned char (*keysymToKeycode)(void *, unsigned long);
    int (*getInputFocus)(void *, unsigned long *, int *);
    int (*queryTree)(void *, unsigned long, unsigned long *, unsigned long *, unsigned long **, unsigned int *);
    unsigned long (*internAtom)(void *, const char *, int);
    int (*getWindowProperty)(void *, unsigned long, unsigned long, long, long, int, unsigned long, unsigned long *,
                             int *, unsigned long *, unsigned long *, unsigned char **);
    int (*freeData)(void *);
} qx;

static int gameFocused(void *display, unsigned long pidAtom)
{
    unsigned long window, root, parent, *children;
    unsigned int nchildren;
    int revert;

    qx.getInputFocus(display, &window, &revert);
    // None or PointerRoot (gamescope): no other X window has the keyboard.
    if (window <= 1)
        return 1;
    for (int depth = 0; window > 1 && depth < 16; depth++)
    {
        unsigned long type, nitems, after;
        unsigned char *data = NULL;
        int format;

        if (qx.getWindowProperty(display, window, pidAtom, 0, 1, 0, 6 /* XA_CARDINAL */, &type, &format,
                                 &nitems, &after, &data) == 0 && data)
        {
            // Xlib returns 32-bit properties as longs.
            int ours = nitems == 1 && (pid_t)*(unsigned long *)data == getpid();
            qx.freeData(data);
            return ours;
        }
        if (!qx.queryTree(display, window, &root, &parent, &children, &nchildren))
            break;
        if (children)
            qx.freeData(children);
        if (parent == root)
            break;
        window = parent;
    }
    return 0;
}

static int keyDown(const char keys[32], unsigned char code)
{
    return code && (keys[code / 8] & (1 << (code % 8)));
}

static void *quitWatch(void *arg)
{
    void *x11 = dlopen("libX11.so.6", RTLD_NOW), *display;
    (void)arg;
    if (x11)
    {
        *(void **)&qx.openDisplay = dlsym(x11, "XOpenDisplay");
        *(void **)&qx.queryKeymap = dlsym(x11, "XQueryKeymap");
        *(void **)&qx.keysymToKeycode = dlsym(x11, "XKeysymToKeycode");
        *(void **)&qx.getInputFocus = dlsym(x11, "XGetInputFocus");
        *(void **)&qx.queryTree = dlsym(x11, "XQueryTree");
        *(void **)&qx.internAtom = dlsym(x11, "XInternAtom");
        *(void **)&qx.getWindowProperty = dlsym(x11, "XGetWindowProperty");
        *(void **)&qx.freeData = dlsym(x11, "XFree");
    }
    if (!qx.openDisplay || !qx.queryKeymap || !qx.keysymToKeycode || !qx.getInputFocus || !qx.queryTree ||
        !qx.internAtom || !qx.getWindowProperty || !qx.freeData || !(display = qx.openDisplay(NULL)))
    {
        g7Log("no X display, Esc/Alt+F4 quit disabled\n");
        return NULL;
    }
    unsigned char escape = qx.keysymToKeycode(display, 0xff1b), f4 = qx.keysymToKeycode(display, 0xffc1),
                  altL = qx.keysymToKeycode(display, 0xffe9), altR = qx.keysymToKeycode(display, 0xffea);
    unsigned long pidAtom = qx.internAtom(display, "_NET_WM_PID", 0);

    for (;;)
    {
        char keys[32];

        usleep(50000);
        qx.queryKeymap(display, keys);
        if (!keyDown(keys, escape) && !(keyDown(keys, f4) && (keyDown(keys, altL) || keyDown(keys, altR))))
            continue;
        if (!gameFocused(display, pidAtom))
            continue;
        g7Log("quit from the keyboard\n");
        _exit(0);
    }
    return NULL;
}

// [EVDEV] EXIT_GAME in INPUT_MODE 2, as the 32-bit loader reads it
// (evdevInput.c): a comma-separated list of keys or "+" combinations of keys,
// each "<device>:KEY:<code>". Watched here, apart from the games' own input
// (g7Pads.c, g7Halo.c, ...), none of which reads it.
#define EXIT_DEVICES 8
#define EXIT_COMBOS 4
#define EXIT_KEYS 4
static struct
{
    char path[256];
    int fd;
    unsigned char keys[KEY_CNT];
} exitDevices[EXIT_DEVICES];
static int exitDeviceCount;
static struct
{
    int device, code;
} exitCombo[EXIT_COMBOS][EXIT_KEYS];
static int exitKeys[EXIT_COMBOS], exitCombos;

static int exitKey(const char *text, int *device, int *code)
{
    char path[256];
    const char *k = strstr(text, ":KEY:");
    if (!k || k == text || (size_t)(k - text) >= sizeof(path))
        return 0;
    memcpy(path, text, k - text);
    path[k - text] = 0;
    *code = atoi(k + 5);
    if (*code < 0 || *code >= KEY_CNT)
        return 0;
    for (*device = 0; *device < exitDeviceCount; (*device)++)
        if (!strcmp(exitDevices[*device].path, path))
            return 1;
    if (exitDeviceCount == EXIT_DEVICES)
        return 0;
    snprintf(exitDevices[exitDeviceCount].path, sizeof(exitDevices[0].path), "%s", path);
    exitDevices[exitDeviceCount].fd = -1;
    *device = exitDeviceCount++;
    return 1;
}

static void exitParse(const char *value)
{
    char list[1024], *orSave, *orTok;
    snprintf(list, sizeof(list), "%s", value);
    for (orTok = strtok_r(list, ",", &orSave); orTok && exitCombos < EXIT_COMBOS; orTok = strtok_r(NULL, ",", &orSave))
    {
        char *andSave, *andTok;
        int n = 0, ok = 1;
        for (andTok = strtok_r(orTok, "+", &andSave); andTok && ok; andTok = strtok_r(NULL, "+", &andSave))
        {
            while (*andTok == ' ')
                andTok++;
            ok = n < EXIT_KEYS && exitKey(andTok, &exitCombo[exitCombos][n].device, &exitCombo[exitCombos][n].code);
            if (ok)
                n++;
            else
                g7Log("[EVDEV] EXIT_GAME: not a key: %s\n", andTok);
        }
        // A combination with a key left out would quit on less.
        if (ok && n)
            exitKeys[exitCombos++] = n;
    }
}

static int exitHeld(void)
{
    for (int c = 0; c < exitCombos; c++)
    {
        int all = 1;
        for (int k = 0; k < exitKeys[c] && all; k++)
            all = exitDevices[exitCombo[c][k].device].keys[exitCombo[c][k].code];
        if (all)
            return 1;
    }
    return 0;
}

static void *exitGameWatch(void *arg)
{
    int armed = 0; // let go once: not held from before the start
    (void)arg;
    for (int i = 0; i < exitDeviceCount; i++)
        if ((exitDevices[i].fd = open(exitDevices[i].path, O_RDONLY | O_NONBLOCK | O_CLOEXEC)) < 0)
            g7Log("EXIT_GAME: cannot open %s\n", exitDevices[i].path);
    for (;;)
    {
        struct pollfd fds[EXIT_DEVICES];
        int nfds = 0;
        for (int i = 0; i < exitDeviceCount; i++)
            if (exitDevices[i].fd >= 0)
            {
                fds[nfds].fd = exitDevices[i].fd;
                fds[nfds++].events = POLLIN;
            }
        if (!nfds)
            return NULL;
        poll(fds, nfds, 100);
        for (int i = 0; i < exitDeviceCount; i++)
        {
            struct input_event ev[64];
            ssize_t n;
            if (exitDevices[i].fd < 0)
                continue;
            while ((n = read(exitDevices[i].fd, ev, sizeof(ev))) > 0)
                for (size_t e = 0; e < (size_t)n / sizeof(ev[0]); e++)
                    if (ev[e].type == EV_KEY && ev[e].code < KEY_CNT)
                        exitDevices[i].keys[ev[e].code] = ev[e].value != 0;
            if (n < 0 && errno == ENODEV)
            {
                close(exitDevices[i].fd);
                exitDevices[i].fd = -1;
            }
        }
        if (!exitHeld())
            armed = 1;
        else if (armed)
        {
            g7Log("quit from [EVDEV] EXIT_GAME\n");
            _exit(0);
        }
    }
    return NULL;
}

// ---------------------------------------------------------------------------

static uintptr_t executableDynamic(void)
{
    struct link_map *exe = dlopen(NULL, RTLD_NOW);
    return exe ? (uintptr_t)exe->l_ld : 0;
}

// A game whose executable is a clean ELF (Nitro Trucks' game2: the envelope
// removed, its relocations kept) was linked by the dynamic linker: only the
// slots of the functions wrapped here are rebound, from its own relocations.
static void wrapOwnImports(void)
{
    const ElfW(Dyn) *dyn = (const ElfW(Dyn) *)game->dynamic;
    const ElfW(Sym) *symtab = NULL;
    const char *strtab = NULL;
    const ElfW(Rela) *rel[2] = {NULL, NULL};
    size_t relSize[2] = {0, 0};
    int wrapped = 0;

    for (; dyn->d_tag != DT_NULL; dyn++)
        switch (dyn->d_tag)
        {
        case DT_SYMTAB: symtab = (const ElfW(Sym) *)dyn->d_un.d_ptr; break;
        case DT_STRTAB: strtab = (const char *)dyn->d_un.d_ptr; break;
        case DT_RELA: rel[0] = (const ElfW(Rela) *)dyn->d_un.d_ptr; break;
        case DT_RELASZ: relSize[0] = dyn->d_un.d_val; break;
        case DT_JMPREL: rel[1] = (const ElfW(Rela) *)dyn->d_un.d_ptr; break;
        case DT_PLTRELSZ: relSize[1] = dyn->d_un.d_val; break;
        }
    if (!symtab || !strtab)
        return;
    for (int t = 0; t < 2; t++)
        for (size_t i = 0; rel[t] && i < relSize[t] / sizeof(ElfW(Rela)); i++)
        {
            unsigned type = ELF64_R_TYPE(rel[t][i].r_info);
            const char *name = strtab + symtab[ELF64_R_SYM(rel[t][i].r_info)].st_name;
            void **slot = (void **)rel[t][i].r_offset, *p = NULL;
            if (type != R_X86_64_GLOB_DAT && type != R_X86_64_JUMP_SLOT)
                continue;
            for (size_t w = 0; w < sizeof(wrappers) / sizeof(wrappers[0]); w++)
                if (!strcmp(name, wrappers[w].name))
                    p = wrappers[w].fn;
            if (!p && *slot && (!strcmp(name, "glXGetProcAddressARB") || !strcmp(name, "glXGetProcAddress")))
            {
                realGetProcAddress = *slot;
                p = gameGetProcAddress;
            }
            else if (!p)
                p = frameScaleWrapper(name);
            if (p)
            {
                *slot = p;
                wrapped++;
            }
        }
    g7Log("clean executable, %d imports wrapped\n", wrapped);
}

__attribute__((constructor)) static void init(void)
{
    int missing = 0;
    uintptr_t dynamic = executableDynamic();
    char cabinetGame[PATH_MAX];
    struct stat here, there;

    // Not a g7 game: one of the other 64-bit games (linuxloader64.so is
    // theirs too), or what a game starts.
    if (!(game = g7Find(dynamic)))
        return;
    // The cabinet's layout: the game is in g7/<game> two levels under /pm.
    // Otherwise the game's folder stands for all of /pm, with the recorded
    // answers in dump/ beside the game (or left in pm/g7/dump).
    snprintf(cabinetGame, sizeof(cabinetGame), "../..%s/game", game->cabinetDir + 3);
    if (stat("game", &here) == 0 && stat(cabinetGame, &there) == 0 && here.st_ino == there.st_ino &&
        here.st_dev == there.st_dev)
    {
        if (!realpath("../..", g7Root))
            strcpy(g7Root, "../..");
        snprintf(g7GameDir, sizeof(g7GameDir), "%s%s", g7Root, game->cabinetDir + 3);
        snprintf(dumpDir, sizeof(dumpDir), "%s/g7/dump", g7Root);
    }
    else
    {
        if (!realpath(".", g7Root))
            strcpy(g7Root, ".");
        strcpy(g7GameDir, g7Root);
        snprintf(dumpDir, sizeof(dumpDir), "%s",
                 access("dump", F_OK) == 0 || access("pm/g7/dump", F_OK) != 0 ? "dump" : "pm/g7/dump");
    }
    // The cabinet layout without its game's twin (Centipede's dump in
    // g7/centipede, answers in g7/dump): those answers.
    if (access(dumpDir, F_OK) != 0 && access("../dump", F_OK) == 0)
        strcpy(dumpDir, "../dump");
    *(void **)&xstat = dlvsym(RTLD_DEFAULT, "__xstat", "GLIBC_2.2.5");
    *(void **)&lxstat = dlvsym(RTLD_DEFAULT, "__lxstat", "GLIBC_2.2.5");
    snprintf(dongleMemPath, sizeof(dongleMemPath), "%s/dongle_memory.dmp", g7GameDir);
    dongleMemLoad();
    g7Log("%s: /pm is %s, the game's folder %s, answers in %s\n", game->name, g7Root, g7GameDir, dumpDir);
    loadConfig();
    for (size_t i = 0; i < game->importCount; i++)
    {
        const G7Import *imp = &game->imports[i];
        void *p = imp->version[0] ? dlvsym(RTLD_DEFAULT, imp->name, imp->version) : NULL;
        if (!imp->name[0])
            continue;
        for (size_t w = 0; w < sizeof(wrappers) / sizeof(wrappers[0]); w++)
            if (!strcmp(imp->name, wrappers[w].name))
                p = wrappers[w].fn;
        if (!p)
            p = dlsym(RTLD_DEFAULT, imp->name);
        if (p && !strcmp(imp->name, "glXGetProcAddressARB"))
        {
            realGetProcAddress = p;
            p = gameGetProcAddress;
        }
        else if (p && frameScaleWrapper(imp->name))
            p = frameScaleWrapper(imp->name);
        if (!p) { missing++; g7Log("missing import %s@%s (slot %#lx)\n", imp->name, imp->version, imp->slot); continue; }
        *(void **)imp->slot = p;
    }
    if (!game->importCount)
        wrapOwnImports();
    else
        g7Log("imports rebuilt, %d missing\n", missing);
    frameScaleInit(realGetProcAddress, g7Config.keepAspectRatio);
    g7Detour(game->hasp.login, haspLogin);
    g7Detour(game->hasp.logout, haspOk);
    g7Detour(game->hasp.encrypt, haspEncrypt);
    g7Detour(game->hasp.decrypt, haspDecrypt);
    g7Detour(game->hasp.free, haspFree);
    g7Detour(game->hasp.sessionInfo, haspSessionInfo);
    g7Detour(game->hasp.read, haspRead);
    g7Detour(game->hasp.write, haspWrite);
    if (game->parseArgs && game->videoSettings)
        *(void **)&parseArgsOrig = g7HookNear(game->parseArgs, game->parseArgsPrologue, parseArgs);
    // TCP input: the launcher's sticks, no device read here; it quits too.
    tcpNamesStart();
    if (game->install)
        game->install(game);
    if (tcpInputEnabled())
        return;

    pthread_t quitThread;
    if (pthread_create(&quitThread, NULL, quitWatch, NULL) == 0)
        pthread_detach(quitThread);
    if (g7Config.inputMode == 2 && g7IniValue("EVDEV", "EXIT_GAME"))
    {
        exitParse(g7IniValue("EVDEV", "EXIT_GAME"));
        if (exitCombos && pthread_create(&quitThread, NULL, exitGameWatch, NULL) == 0)
            pthread_detach(quitThread);
    }
}
