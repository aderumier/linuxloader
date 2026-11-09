// Raw Thrills (g5 engine) support: game detection, init and the filesystem
// and GL fixes those games need. See rawthrills.h.

#ifdef _WIN32
#include <direct.h>
#include <errno.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <x86intrin.h>

#ifndef PATH_MAX
#define PATH_MAX 260
#endif
#else
#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#endif

#include "rawthrills.h"
#include "../common/desktopInput.h"
#include "../common/hostNic.h"
#include "../config/config.h"
#include "../log/log.h"
#include "../namco/namcoEs1.h"
#include "../teamplay/teamplay.h"

extern uint32_t gId;

static const RtGame *game;
static char gameDir[PATH_MAX];
static char usbDir[PATH_MAX];
static char udevDir[PATH_MAX];
static char patchDir[PATH_MAX];

const RtGame *rtCurrentGame(void)
{
    static uint32_t cachedId;
    if (cachedId != gId)
    {
        cachedId = gId;
        game = rtGetGame(gId);
    }
    return game;
}

int isRawThrillsGame(void)
{
    return rtCurrentGame() != NULL;
}

uint32_t rtNowMs(void)
{
#ifdef _WIN32
    static LARGE_INTEGER perMs;
    LARGE_INTEGER now;

    if (!perMs.QuadPart)
    {
        LARGE_INTEGER freq;
        QueryPerformanceFrequency(&freq);
        perMs.QuadPart = freq.QuadPart / 1000;
    }
    QueryPerformanceCounter(&now);
    return (uint32_t)(now.QuadPart / perMs.QuadPart);
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint32_t)(now.tv_sec * 1000 + now.tv_nsec / 1000000);
#endif
}

double rtNowSeconds(void)
{
    return rtNowMs() / 1000.0;
}

void rtSleepMs(uint32_t ms)
{
#ifdef _WIN32
    Sleep(ms);
#else
    usleep(ms * 1000);
#endif
}

const char *rtGameDir(void)
{
    return gameDir;
}

// ---------------------------------------------------------------------------
// Network

// The game's view, Linux's i386 ABI whatever the host (the Windows loader
// runs the same game): the requests, and struct ifreq (a 16-byte name, then
// a struct sockaddr or the flags).
#define RT_SIOCGIFFLAGS 0x8913
#define RT_SIOCGIFADDR 0x8915
#define RT_SIOCGIFBRDADDR 0x8919
#define RT_SIOCGIFNETMASK 0x891b
#define RT_SIOCGIFHWADDR 0x8927
#define RT_IFF_UP_BROADCAST_RUNNING_MULTICAST (0x1 | 0x2 | 0x40 | 0x1000)
#define RT_AF_INET 2
#define RT_ARPHRD_ETHER 1

typedef struct
{
    char name[16];
    union
    {
        struct
        {
            uint16_t family;
            uint8_t data[14]; // AF_INET: port, then the address
        } addr;
        int16_t flags;
    } u;
} RtIfreq;

int rtEth0Ioctl(unsigned long request, void *arg)
{
    static unsigned char address[4] = {192, 168, 0, 100}, mask[4] = {255, 255, 255, 0}, mac[6] = {2, 0, 0, 0, 0, 1};
    static int read;
    RtIfreq *ifr = arg;
    unsigned char value[4];

    if (request != RT_SIOCGIFFLAGS && request != RT_SIOCGIFADDR && request != RT_SIOCGIFBRDADDR &&
        request != RT_SIOCGIFNETMASK && request != RT_SIOCGIFHWADDR)
        return -1;
    if (!ifr || strncmp(ifr->name, "eth0", sizeof(ifr->name)) != 0)
        return -1;
    if (!read)
    {
        read = 1;
        hostNicAddress(address, mask, mac);
        log_info("Raw Thrills: eth0 simulated as %u.%u.%u.%u/%u.%u.%u.%u", address[0], address[1], address[2],
                 address[3], mask[0], mask[1], mask[2], mask[3]);
    }
    switch (request)
    {
    case RT_SIOCGIFFLAGS:
        ifr->u.flags = RT_IFF_UP_BROADCAST_RUNNING_MULTICAST;
        return 0;
    case RT_SIOCGIFHWADDR:
        memset(&ifr->u.addr, 0, sizeof(ifr->u.addr));
        ifr->u.addr.family = RT_ARPHRD_ETHER;
        memcpy(ifr->u.addr.data, mac, 6);
        return 0;
    case RT_SIOCGIFADDR:
        memcpy(value, address, 4);
        break;
    case RT_SIOCGIFNETMASK:
        memcpy(value, mask, 4);
        break;
    default: // RT_SIOCGIFBRDADDR
        for (int i = 0; i < 4; i++)
            value[i] = address[i] | (unsigned char)~mask[i];
        break;
    }
    memset(&ifr->u.addr, 0, sizeof(ifr->u.addr));
    ifr->u.addr.family = RT_AF_INET;
    memcpy(ifr->u.addr.data + 2, value, 4);
    return 0;
}

// ---------------------------------------------------------------------------
// Filesystem

static const char *join(char *buf, size_t size, const char *dir, const char *rest)
{
    snprintf(buf, size, "%s%s", dir, rest);
    return buf;
}

#ifdef _WIN32
// Windows has no /proc/cpuinfo, and the games dereference what they parse out
// of it: a file of our own, in the game's tmp/, with the "cpu MHz" their clocks
// divide TSC ticks by, the TSC's own rate over 100 ms.
static const char *procCpuinfo(char *buf, size_t size)
{
    static int written;

    join(buf, size, gameDir, "/tmp/proc-cpuinfo");
    if (!written)
    {
        LARGE_INTEGER freq, start, end;
        unsigned long long ticks = __rdtsc();
        FILE *f;

        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&start);
        Sleep(100);
        QueryPerformanceCounter(&end);
        ticks = __rdtsc() - ticks;
        if ((f = fopen(buf, "wb")))
        {
            fprintf(f, "processor\t: 0\ncpu MHz\t\t: %.3f\n",
                    ticks / ((double)(end.QuadPart - start.QuadPart) / freq.QuadPart) / 1e6);
            fclose(f);
        }
        written = 1;
    }
    return buf;
}

// Nor /proc/meminfo: The Walking Dead reads its MemTotal and shows its
// insufficient memory screen below 4 GB.
static const char *procMeminfo(char *buf, size_t size)
{
    static int written;

    join(buf, size, gameDir, "/tmp/proc-meminfo");
    if (!written)
    {
        MEMORYSTATUSEX mem = {.dwLength = sizeof(mem)};
        FILE *f;

        if (GlobalMemoryStatusEx(&mem) && (f = fopen(buf, "wb")))
        {
            fprintf(f, "MemTotal:       %llu kB\nMemFree:        %llu kB\nMemAvailable:   %llu kB\n",
                    mem.ullTotalPhys / 1024, mem.ullAvailPhys / 1024, mem.ullAvailPhys / 1024);
            fclose(f);
        }
        written = 1;
    }
    return buf;
}
#endif

// The patched copy of a data file (RtFilePatch), written in patchDir the
// first time the game opens it in this run; NULL if it cannot be made.
static const char *patchedFile(const RtFilePatch *patch, char *buf, size_t size)
{
#ifdef _WIN32
    static SRWLOCK lock = SRWLOCK_INIT;
#else
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
#endif
    static const RtFilePatch *made[16];
    const char *base = strrchr(patch->path, '/');
    const char *result = buf;
    size_t fromLen = strlen(patch->from), n = 0;
    char src[PATH_MAX];
    unsigned char *data = NULL;
    long len;
    FILE *f;

    base = base ? base + 1 : patch->path;
    snprintf(buf, size, "%s/%s", patchDir, base);
#ifdef _WIN32
    AcquireSRWLockExclusive(&lock);
#else
    pthread_mutex_lock(&lock);
#endif
    for (; n < sizeof(made) / sizeof(made[0]) && made[n]; n++)
        if (made[n] == patch)
            goto out;
    snprintf(src, sizeof(src), "%s/%s", gameDir, patch->path);
    if (!(f = fopen(src, "rb")) || fseek(f, 0, SEEK_END) != 0 || (len = ftell(f)) < 0 ||
        fseek(f, 0, SEEK_SET) != 0 || !(data = malloc(len ? len : 1)) || fread(data, 1, len, f) != (size_t)len)
    {
        log_warn("Raw Thrills: cannot read %s to patch it", src);
        result = NULL;
    }
    if (f)
        fclose(f);
    if (result)
    {
        int count = 0;
        for (long i = 0; fromLen && i + (long)fromLen <= len; i++)
            if (!memcmp(data + i, patch->from, fromLen))
            {
                memcpy(data + i, patch->to, fromLen);
                i += fromLen - 1;
                count++;
            }
#ifdef _WIN32
        _mkdir(patchDir);
#else
        // libc's own: the loader's mkdir pretends to make any /home path.
        int (*realMkdir)(const char *, mode_t) = (int (*)(const char *, mode_t))dlsym(RTLD_NEXT, "mkdir");
        if (realMkdir)
            realMkdir(patchDir, 0755);
#endif
        if (!(f = fopen(buf, "wb")) || fwrite(data, 1, len, f) != (size_t)len)
        {
            log_warn("Raw Thrills: cannot write %s (%s)", buf, strerror(errno));
            result = NULL;
        }
        else
            log_info("Raw Thrills: %s patched (%d \"%s\" -> \"%s\")", patch->path, count, patch->from, patch->to);
        if (f)
            fclose(f);
    }
    free(data);
    if (result && n < sizeof(made) / sizeof(made[0]))
        made[n] = patch;
out:
#ifdef _WIN32
    ReleaseSRWLockExclusive(&lock);
#else
    pthread_mutex_unlock(&lock);
#endif
    return result;
}

const char *rtRedirectPath(const char *path, char *buf, size_t size)
{
    const RtGame *g = rtCurrentGame();
    size_t rootLen;

    if (!g || !path || !gameDir[0])
        return path;

#ifdef _WIN32
    if (!strcmp(path, "/proc/cpuinfo"))
        return procCpuinfo(buf, size);
    if (!strcmp(path, "/proc/meminfo"))
        return procMeminfo(buf, size);
#endif

    // The scripts ship encrypted for the dongle; the dump comes with a
    // decrypted copy, which is what the game must load.
    if (g->encryptedScripts && g->decryptedScripts)
    {
        const char *enc = strstr(path, g->encryptedScripts);
        size_t encLen = strlen(g->encryptedScripts);
        if (enc && (enc[encLen] == '/' || enc[encLen] == '\0'))
        {
            snprintf(buf, size, "%s/%s%s", gameDir, g->decryptedScripts, enc + encLen);
            return buf;
        }
    }

    rootLen = strlen(g->rootPath);
    if (!strncmp(path, g->rootPath, rootLen) && (path[rootLen] == '/' || path[rootLen] == '\0'))
    {
        const char *rest = path + rootLen;
        for (const RtFilePatch *patch = g->filePatches; patch && patch->path; patch++)
        {
            const char *copy;
            if (rest[0] == '/' && !strcmp(rest + 1, patch->path) && (copy = patchedFile(patch, buf, size)))
                return copy;
        }
        for (const RtPathAlias *alias = g->pathAliases; alias && alias->from; alias++)
        {
            size_t fromLen = strlen(alias->from);
            if (rest[0] == '/' && !strncmp(rest + 1, alias->from, fromLen) &&
                (rest[1 + fromLen] == '/' || rest[1 + fromLen] == '\0'))
            {
                snprintf(buf, size, "%s/%s%s", gameDir, alias->to, rest + 1 + fromLen);
                return buf;
            }
        }
        return join(buf, size, gameDir, rest);
    }
    for (const RtPathAlias *alias = g->rootAliases; alias && alias->from; alias++)
    {
        size_t fromLen = strlen(alias->from);
        if (!strncmp(path, alias->from, fromLen) && (path[fromLen] == '/' || path[fromLen] == '\0'))
        {
            snprintf(buf, size, "%s/%s%s", gameDir, alias->to, path + fromLen);
            return buf;
        }
    }
    if (!strncmp(path, "/mnt/usbflash", 13))
        return join(buf, size, usbDir, path + 13);
    // The cabinet's serial boards: none (opening a real port, as root on
    // Batocera, leaves the game waiting for replies: Terminator Salvation
    // stalls at the start of a level).
    if (!strncmp(path, "/dev/ttyS", 9) || !strncmp(path, "/dev/ttyUSB", 11))
        return join(buf, size, gameDir, "/rawthrills/no-serial-port");
    // The game installs a USB automount rule at startup.
    if (!strncmp(path, "/etc/udev", 9))
        return join(buf, size, udevDir, path + 9);
    return path;
}

// Commands the games run (sha1sum "/pm/..." for The Walking Dead's file
// check): the cabinet paths in them, as for the game's own file calls.
// Paths start a word (after a space, a quote or '=') and end at a space or
// a quote.
const char *rtRedirectCommand(const char *command, char *buf, size_t size)
{
    size_t out = 0;
    int changed = 0;

    if (!rtCurrentGame() || !command || !gameDir[0])
        return command;
    for (const char *p = command; *p && out + 1 < size;)
    {
        if (*p == '/' && (p == command || strchr(" \t\"'=", p[-1])))
        {
            char path[PATH_MAX], mapped[PATH_MAX];
            size_t n = strcspn(p, " \t\"'");
            const char *r;

            if (n < sizeof(path))
            {
                memcpy(path, p, n);
                path[n] = '\0';
                r = rtRedirectPath(path, mapped, sizeof(mapped));
                if (r != path)
                    changed = 1;
                out += snprintf(buf + out, size - out, "%s", r);
                p += n;
                continue;
            }
        }
        buf[out++] = *p++;
    }
    if (out >= size)
        return command;
    buf[out] = '\0';
    return changed ? buf : command;
}

// The games' popen and system: the cabinet's paths in their commands, as for
// the game's own file calls. (Windows: the loader's popen bridge does it,
// see elfLoader/libcBridge.cpp; __pow_finite and pthread_join, the
// loader's bridge, too.)
#ifndef _WIN32
FILE *popen(const char *command, const char *type)
{
    static FILE *(*real)(const char *, const char *);
    char buf[PATH_MAX * 2];

    if (!real)
        real = dlsym(RTLD_NEXT, "popen");
    // The Namco ES1 games' root commands (WMMT4: sudo date, hwclock, reboot,
    // dhclient...) are not run: the game reads an empty output.
    if (namcoEs1DropCommand(command))
    {
        // What it would have printed, through a pipe (pclose is fclose).
        const char *output = namcoEs1CommandOutput(command);
        int fds[2];
        if (output && type && type[0] == 'r' && pipe(fds) == 0)
        {
            if (write(fds[1], output, strlen(output)) < 0)
                log_warn("Namco: cannot answer %s", command);
            close(fds[1]);
            return fdopen(fds[0], "r");
        }
        return real("true", type);
    }
    command = teamplayRedirectCommand(command, buf, sizeof(buf));
    return real(rtRedirectCommand(command, buf, sizeof(buf)), type);
}

// Gone from glibc 2.31 but as a versioned compat symbol, which the
// unversioned imports of TeknoParrot's rebuilt executables (MotoGP) cannot
// bind to.
double __pow_finite(double x, double y)
{
    static double (*real)(double, double);
    if (!real)
        real = dlsym(RTLD_NEXT, "pow");
    return real(x, y);
}

// MotoGP's worker threads start "finished" with no thread (handle 0), and
// restarting one joins the old thread first: glibc reads through the null
// handle. There is no such thread.
int pthread_join(pthread_t thread, void **ret)
{
    static int (*real)(pthread_t, void **);
    if (!real)
        real = dlsym(RTLD_NEXT, "pthread_join");
    if (thread == 0 && isRawThrillsGame())
        return ESRCH;
    return real(thread, ret);
}
#endif

// ---------------------------------------------------------------------------
// GL: shader sources NVIDIA accepts but not Mesa, applied in place to the
// (already concatenated) source by the glShaderSource interposer
// (graphics/shaderPatches.c).
// - g5 engine: the glow shaders write gl_FragData[] but also pull in a bloom
//   include that declares "out vec4 out_Bloom". GLSL forbids mixing
//   gl_FragData with user-defined outputs; NVIDIA tolerates it, Mesa refuses
//   to link. Those shaders never write out_Bloom, so it is demoted to a
//   plain global.
// - g3 engine: shaders without a #version directive (GLSL 1.10) use GLSL
//   1.20 features (matrix casts, transpose()): they are compiled as 1.20.
//   Some index gl_TexCoord[] with a variable, which needs it redeclared
//   with a size.
// - g6 engine (MotoGP): "#version 150" shaders initialise vectors with an
//   initializer list ("uniform vec2 uPixelSize = { 1.0, 2.0 };"), GLSL 4.20
//   syntax: written as a constructor ("vec2(1.0, 2.0)") instead. Some index
//   a sampler array with a uniform (MotoGP's decals), which GLSL 1.30 on
//   forbids but GL_ARB_gpu_shader5 allows: enabled for shaders declaring
//   one.
// - g6 engine (Big Buck Hunter Reloaded): shaders compiled as "#version
//   <the driver's GLSL> core" still call texture2D() and its kin, which
//   the core profile removed (NVIDIA keeps them): each is defined as its
//   GLSL 1.30 replacement.

#define BLOOM_OUTPUT "out vec4 out_Bloom;"
#define GLSL_120 "#version 120\n"
#define TEXCOORD_SIZED "varying vec4 gl_TexCoord[gl_MaxTextureCoords];\n"

// gl_TexCoord[] indexed by something else than a number.
static int texCoordIndexed(const char *src)
{
    for (const char *p = strstr(src, "gl_TexCoord["); p; p = strstr(p + 1, "gl_TexCoord["))
    {
        const char *i = p + strlen("gl_TexCoord[");
        while (*i == ' ')
            i++;
        if (*i < '0' || *i > '9')
            return 1;
    }
    return 0;
}

// The vector types an initializer list is rewritten for.
static int vectorType(const char *type, size_t n)
{
    static const char *const types[] = {"vec2", "vec3", "vec4", "ivec2", "ivec3", "ivec4",
                                        "uvec2", "uvec3", "uvec4", "bvec2", "bvec3", "bvec4"};
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++)
        if (strlen(types[i]) == n && strncmp(types[i], type, n) == 0)
            return 1;
    return 0;
}

static int identChar(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

// "<vecN> <name> = { a, b }" -> "<vecN> <name> = vecN( a, b )". The source
// has room for the few bytes each one grows by (see shaderPatches.c).
static void initializerLists(char *src, size_t room)
{
    for (char *brace = strchr(src, '{'); brace; brace = strchr(brace + 1, '{'))
    {
        char *p = brace - 1, *close, *nameEnd, *typeEnd, *type;
        while (p > src && (*p == ' ' || *p == '\t'))
            p--;
        if (p <= src || *p != '=')
            continue;
        p--;
        while (p > src && (*p == ' ' || *p == '\t'))
            p--;
        nameEnd = p + 1;
        while (p > src && identChar(*p))
            p--;
        if (p + 1 == nameEnd)
            continue;
        while (p > src && (*p == ' ' || *p == '\t'))
            p--;
        typeEnd = p + 1;
        while (p > src && identChar(p[-1]))
            p--;
        type = p;
        close = strchr(brace, '}');
        if (!close || memchr(brace + 1, '{', close - brace - 1) || !vectorType(type, typeEnd - type))
            continue;
        size_t typeLen = typeEnd - type, grow = typeLen;
        if (grow > room)
            return;
        room -= grow;
        memmove(brace + 1 + grow, brace + 1, strlen(brace + 1) + 1);
        close += grow;
        memcpy(brace, type, typeLen);
        brace[typeLen] = '(';
        *close = ')';
        brace += typeLen;
    }
}

#define GPU_SHADER5 "#extension GL_ARB_gpu_shader5 : enable\n"

// A sampler array declared: "uniform sampler<type> <name>[".
static int samplerArray(const char *src)
{
    for (const char *p = strstr(src, "uniform sampler"); p; p = strstr(p + 1, "uniform sampler"))
    {
        const char *end = strpbrk(p, ";\n");
        const char *bracket = strchr(p, '[');
        if (bracket && (!end || bracket < end))
            return 1;
    }
    return 0;
}

#define CORE_TEXTURE_DEFINES                                                                                    \
    "#define texture2D texture\n#define texture2DLod textureLod\n#define texture2DProj textureProj\n"          \
    "#define textureCube texture\n#define shadow2D texture\n"

// A core profile #version line: "#version <n> core".
static int coreVersion(const char *version, const char *line)
{
    const char *core = strstr(version, " core");
    return core && core < line;
}

// The engine's fixes, on the (already concatenated) source.
void rtPatchShaderSource(char *src)
{
    initializerLists(src, 160);
    char *version = strstr(src, "#version");
    char *line = version ? strchr(version, '\n') : NULL;
    if (line && coreVersion(version, line) && (strstr(src, "texture2D") || strstr(src, "textureCube") || strstr(src, "shadow2D")))
    {
        size_t n = strlen(CORE_TEXTURE_DEFINES);
        memmove(line + 1 + n, line + 1, strlen(line + 1) + 1);
        memcpy(line + 1, CORE_TEXTURE_DEFINES, n);
    }
    if (line && samplerArray(src) && !strstr(src, "GL_ARB_gpu_shader5"))
    {
        size_t n = strlen(GPU_SHADER5);
        memmove(line + 1 + n, line + 1, strlen(line + 1) + 1);
        memcpy(line + 1, GPU_SHADER5, n);
    }
    char *decl = strstr(src, BLOOM_OUTPUT);
    if (decl && strstr(src, "gl_FragData"))
        memset(decl, ' ', 4); // "out " -> a plain global
    if (!strstr(src, "#version"))
    {
        const char *prefix = texCoordIndexed(src) ? GLSL_120 TEXCOORD_SIZED : GLSL_120;
        size_t n = strlen(prefix);
        memmove(src + n, src, strlen(src) + 1);
        memcpy(src, prefix, n);
    }
}

// ---------------------------------------------------------------------------

int rtInit(void)
{
    const RtGame *g = rtCurrentGame();
    if (!g)
        return -1;

    // The launcher starts the game from its directory, which stands in for
    // the cabinet's root (e.g. /pm).
#ifdef _WIN32
    if (!_getcwd(gameDir, sizeof(gameDir)))
#else
    if (!getcwd(gameDir, sizeof(gameDir)))
#endif
        strcpy(gameDir, ".");
    snprintf(usbDir, sizeof(usbDir), "%s/rawthrills/usbflash", gameDir);
    snprintf(udevDir, sizeof(udevDir), "%s/rawthrills/udev", gameDir);
    snprintf(patchDir, sizeof(patchDir), "%s/rawthrills/patched", gameDir);
#ifdef _WIN32
    _mkdir(join((char[PATH_MAX]){0}, PATH_MAX, gameDir, "/rawthrills"));
    _mkdir(usbDir);
    _mkdir(udevDir);
    _mkdir(join((char[PATH_MAX]){0}, PATH_MAX, udevDir, "/rules.d"));
#else
    mkdir(join((char[PATH_MAX]){0}, PATH_MAX, gameDir, "/rawthrills"), 0755);
    mkdir(usbDir, 0755);
    mkdir(udevDir, 0755);
    mkdir(join((char[PATH_MAX]){0}, PATH_MAX, udevDir, "/rules.d"), 0755);
#endif
    if (g->workDir)
    {
        char dir[PATH_MAX];
        snprintf(dir, sizeof(dir), "%s/%s", gameDir, g->workDir);
#ifdef _WIN32
        if (_chdir(dir) != 0)
#else
        if (chdir(dir) != 0)
#endif
            log_warn("Raw Thrills: cannot enter %s", dir);
    }

    // sdl12-compat's GL scaling renders into its own FBO and relies on
    // catching glBindFramebuffer through SDL_GL_GetProcAddress; the game
    // links GL directly, so the swap would blit an empty FBO (black screen).
#ifdef _WIN32
    SetEnvironmentVariableA("SDL12COMPAT_OPENGL_SCALING", "0");
#else
    setenv("SDL12COMPAT_OPENGL_SCALING", "0", 1);
#endif

    // The launcher's stack limit is for the main thread, but glibc gives
    // every thread that much too: games with many threads run out of their
    // 32-bit address space with it.
    if (g->threadStackSize)
    {
#ifdef _WIN32
        rtSetDefaultThreadStackSize(g->threadStackSize);
#else
        pthread_attr_t attr;
        if (pthread_getattr_default_np(&attr) == 0)
        {
            pthread_attr_setstacksize(&attr, g->threadStackSize);
            pthread_setattr_default_np(&attr);
            pthread_attr_destroy(&attr);
        }
#endif
    }

    rtClearBss(g);
    for (const RtHeapPointer *h = g->staleHeapPointers; h && h->address; h++)
        *(void **)(uintptr_t)h->address = calloc(1, h->size);
    rtFixImports(g);
    if (rtReplaceLib(g) != 0)
        return -1;
    rtInstallDongle(g);
    rtInstallIo(g);
    rtInstallInput(g);
    rtInstallJamma(g);
    rtInstallFfb(g);
    rtInstallStaticSdl(g);
    rtInstallVideo(g);
    desktopStartQuitWatch();
    return 0;
}
