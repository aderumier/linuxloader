// FreeBSD libc on Windows (see fbsdWin.h): the shims of src/freebsd/fbsdLibc.c
// for the loader's Linux libc, where FreeBSD's ABI is not Linux's (open's
// flags, struct stat, __error, the pthread objects, termios, the cabinet's
// devices), bound on the game's own imports after the loader resolved them.
// The game's calls come with FreeBSD's 4-byte stack alignment: the shims
// realign theirs.

#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <ctype.h>
#include <glad/gl.h>
#include <winsock2.h>
#include <windows.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_GIF
#define STB_IMAGE_STATIC
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../../stb/stb_image.h"
#pragma GCC diagnostic pop

#include "fbsdWin.h"
#include "../../freebsd/fbsdCio.h"
#include "../../freebsd/fbsdCoastal.h"
#include "../../freebsd/fbsdLibc.h"
#include "../../freebsd/fbsdStdcxx.h"
#include "../common/winClock.h"
#include "../config/config.h"
#include "../elfLoader/glHooks.hpp"
#include "../input/tcpInput.h"
#include "../log/log.h"
#include "../redirections/filesystemShared.h"

void *bridgeResolveSymbol(const char *symbolName);
void *loaderLibrarySymbol(const char *name);

#define SHIM __attribute__((force_align_arg_pointer))

// A Linux libc function of the loader's (its bridges), or a library's.
#define BRIDGE(type, var, name, args)                                                                                 \
    static type(*var) args;                                                                                           \
    if (!var)                                                                                                         \
    *(void **)&var = bridgeResolveSymbol(name)

// The game's image (its ELF file, its mapping's bounds).
static uint8_t *image;
static size_t imageSize;
static uint32_t gameLow, gameHigh;

// --- errno ---

SHIM static int *fbsdError(void)
{
    BRIDGE(int *, location, "__errno_location", (void));
    return location ? location() : &errno;
}

SHIM static void fbsdInitTls(void)
{
}

SHIM static void fbsdAssert(const char *function, const char *file, int line, const char *expression)
{
    fprintf(stderr, "Assertion failed: (%s), function %s, file %s, line %d.\n", expression, function, file, line);
    abort();
}

// --- files ---

#define FBSD_O_ACCMODE 0x0003
#define FBSD_O_NONBLOCK 0x0004
#define FBSD_O_APPEND 0x0008
#define FBSD_O_NOFOLLOW 0x0100
#define FBSD_O_CREAT 0x0200
#define FBSD_O_TRUNC 0x0400
#define FBSD_O_EXCL 0x0800
#define FBSD_O_NOCTTY 0x8000
#define FBSD_O_DIRECTORY 0x20000

// FreeBSD's flags, Linux's (the loader's open takes those)
static int openFlags(int f)
{
    int flags = f & FBSD_O_ACCMODE;

    if (f & FBSD_O_NONBLOCK)
        flags |= 0x800;
    if (f & FBSD_O_APPEND)
        flags |= 0x400;
    if (f & FBSD_O_NOFOLLOW)
        flags |= 0x20000;
    if (f & FBSD_O_CREAT)
        flags |= 0x40;
    if (f & FBSD_O_TRUNC)
        flags |= 0x200;
    if (f & FBSD_O_EXCL)
        flags |= 0x80;
    if (f & FBSD_O_NOCTTY)
        flags |= 0x100;
    if (f & FBSD_O_DIRECTORY)
        flags |= 0x10000;
    return flags;
}

// Sea Wolf's installation (its "z4" engine's): its files under /usr, its
// settings and logs written to /rw and /var. In the game's directory (the
// current one), the writable ones in its rw/.
static const struct
{
    const char *from, *to;
} paths[] = {
    {"/usr/seawolf/", ""},
    {"/usr/seawolf", "."},
    {"/usr/shaders/", "shaders/"},
    {"/usr/z4/", "z4/"},
    {"/rw/", "rw/"},
    {"/var/", "rw/"},
};

static const char *gamePath(const char *path, char *buffer, size_t size)
{
    for (size_t i = 0; path && i < sizeof(paths) / sizeof(paths[0]); i++)
    {
        size_t n = strlen(paths[i].from);
        if (!strncmp(path, paths[i].from, n) && (paths[i].from[n - 1] == '/' || !path[n]))
        {
            if (!strcmp(paths[i].to, "rw/"))
                CreateDirectoryA("rw", NULL);
            snprintf(buffer, size, "%s%s", paths[i].to, path + n);
            return buffer;
        }
    }
    return path;
}

SHIM static void *fbsdFopen(const char *path, const char *mode)
{
    BRIDGE(void *, open, "fopen", (const char *, const char *));
    char buffer[4096];
    return open(gamePath(path, buffer, sizeof(buffer)), mode);
}

SHIM static void *fbsdRwFromFile(const char *path, const char *mode)
{
    BRIDGE(void *, rwFromFile, "SDL_RWFromFile", (const char *, const char *));
    char buffer[4096];
    return rwFromFile(gamePath(path, buffer, sizeof(buffer)), mode);
}

SHIM static int fbsdChdir(const char *path)
{
    BRIDGE(int, change, "chdir", (const char *));
    char buffer[4096];
    return change(gamePath(path, buffer, sizeof(buffer)));
}

// The cabinet's disk, its serial read for the settings' key: a device of
// our own (any descriptor will do).
static int diskFd = -1;
// The PCI bus (Sea Wolf looks for its sound and network cards): none.
static int pciFd = -1;

SHIM static int fbsdOpen(const char *path, int flags, ...)
{
    BRIDGE(int, open, "open", (const char *, int, int));
    va_list ap;
    int mode, fd;
    char buffer[4096];

    path = gamePath(path, buffer, sizeof(buffer));
    va_start(ap, flags);
    mode = va_arg(ap, int);
    va_end(ap);

    if (path && !strncmp(path, "/dev/da", 7))
        return diskFd = _open("NUL", _O_RDONLY);
    if ((fd = fbsdCoastalOpen(path)) != -2)
        return fd;
    if ((fd = fbsdCioOpen(path)) != -2)
        return fd;
    if (path && !strcmp(path, "/dev/pci"))
        return pciFd = _open("NUL", _O_RDONLY);
    // (the second serial port: none)
    if (path && !strncmp(path, "/dev/cuau", 9))
    {
        *fbsdError() = ENOENT;
        return -1;
    }
    return open(path, openFlags(flags), mode);
}

// FreeBSD 9's struct stat (i386: 96 bytes).
struct fbsdStat
{
    uint32_t st_dev, st_ino;
    uint16_t st_mode, st_nlink;
    uint32_t st_uid, st_gid, st_rdev;
    int32_t atimeSec, atimeNsec, mtimeSec, mtimeNsec, ctimeSec, ctimeNsec;
    int64_t st_size, st_blocks;
    uint32_t st_blksize, st_flags, st_gen;
    int32_t st_lspare;
    int32_t birthtimeSec, birthtimeNsec;
    uint32_t pad[2];
};

SHIM static int fbsdStatCall(const char *path, struct fbsdStat *out)
{
    struct _stat64 st;
    char buffer[4096], winPath[4096];

    path = gamePath(path, buffer, sizeof(buffer));
    ConvertPath(winPath, path, sizeof(winPath));
    if (_stat64(winPath, &st) != 0)
    {
        *fbsdError() = ENOENT;
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->st_ino = 1;
    // (the mode's type bits are POSIX's on both)
    out->st_mode = (uint16_t)st.st_mode;
    out->st_nlink = 1;
    out->atimeSec = (int32_t)st.st_atime;
    out->mtimeSec = (int32_t)st.st_mtime;
    out->ctimeSec = (int32_t)st.st_ctime;
    out->birthtimeSec = out->ctimeSec;
    out->st_size = st.st_size;
    out->st_blocks = (st.st_size + 511) / 512;
    out->st_blksize = 4096;
    return 0;
}

// ATA's IDENTIFY (FreeBSD's IOCATAGPARMS, struct ata_params: 256 bytes, as
// the request says): the disk's serial at word 10.
#define FBSD_IOCATAGPARMS 0x41006489u
#define FBSD_PCIOCGETCONF 0xc0247001u
#define ATA_PARAMS_SIZE 0x100

void fbsdDiskIdentity(uint8_t *params)
{
    static const char serial[] = "0000COASTALTEMPLERUN"; // (20 characters)

    memset(params, 0, ATA_PARAMS_SIZE);
    // ATA strings: byte-swapped words
    for (int i = 0; i < 20; i += 2)
    {
        params[20 + i] = (uint8_t)serial[i + 1];
        params[20 + i + 1] = (uint8_t)serial[i];
    }
}

SHIM static int fbsdRead(int fd, void *buf, size_t count)
{
    BRIDGE(int, readFd, "read", (int, void *, size_t));
    if (fbsdCoastalIsFd(fd))
        return (int)fbsdCoastalRead(buf, count);
    if (fbsdCioIsFd(fd))
        return (int)fbsdCioRead(buf, count);
    return readFd(fd, buf, count);
}

SHIM static int fbsdWrite(int fd, const void *buf, size_t count)
{
    BRIDGE(int, writeFd, "write", (int, const void *, size_t));
    if (fbsdCoastalIsFd(fd))
        return (int)fbsdCoastalWrite(buf, count);
    if (fbsdCioIsFd(fd))
        return (int)fbsdCioWrite(buf, count);
    return writeFd(fd, buf, count);
}

SHIM static int fbsdClose(int fd)
{
    BRIDGE(int, closeFd, "close", (int));
    if (fbsdCoastalIsFd(fd))
        fbsdCoastalClose();
    if (fbsdCioIsFd(fd))
        fbsdCioClose();
    if (fd >= 0 && fd == pciFd)
        pciFd = -1;
    if (fd >= 0 && fd == diskFd)
        diskFd = -1;
    return closeFd(fd);
}

// FreeBSD's crt1 registers rtld's clean-up (%edx at the entry, whatever the
// loader left there) and the game's _fini: only the game's own.
SHIM static int fbsdAtexit(void (*function)(void))
{
    if ((uint32_t)(uintptr_t)function < gameLow || (uint32_t)(uintptr_t)function >= gameHigh)
        return 0;
    return atexit(function);
}

// err(3): the message, then exit
SHIM static void fbsdErr(int status, const char *format, ...)
{
    va_list ap;
    int error = *fbsdError();

    fprintf(stderr, "%s: ", fbsdWinGameName());
    if (format)
    {
        va_start(ap, format);
        vfprintf(stderr, format, ap);
        va_end(ap);
        fprintf(stderr, ": ");
    }
    fprintf(stderr, "%s\n", strerror(error));
    exit(status);
}

SHIM static int fbsdIoctl(int fd, unsigned long request, ...)
{
    va_list ap;
    void *arg;

    va_start(ap, request);
    arg = va_arg(ap, void *);
    va_end(ap);
    if (fd >= 0 && fd == diskFd && request == FBSD_IOCATAGPARMS && arg)
    {
        fbsdDiskIdentity(arg);
        return 0;
    }
    if (fd >= 0 && fd == pciFd && request == FBSD_PCIOCGETCONF && arg)
    {
        // struct pci_conf_io: num_matches at 16, status at 32 (the last
        // match: no device)
        ((uint32_t *)arg)[4] = 0;
        ((uint32_t *)arg)[8] = 0;
        return 0;
    }
    if (fbsdCoastalIsFd(fd) || fbsdCioIsFd(fd))
        return 0;
    *fbsdError() = ENOTTY;
    return -1;
}

// The game's USB stick (its updates): none.
SHIM static int fbsdMount(const char *type, const char *dir, int flags, void *data)
{
    (void)type;
    (void)dir;
    (void)flags;
    (void)data;
    *fbsdError() = ENODEV;
    return -1;
}

SHIM static int fbsdUnmount(const char *dir, int flags)
{
    (void)dir;
    (void)flags;
    return 0;
}

// --- termios: FreeBSD's struct (44 bytes); the serial ports are the I/O
// board's, the loader's to stand in for: set-up accepted ---

SHIM static void fbsdCfmakeraw(void *t)
{
    (void)t;
}

SHIM static int fbsdCfsetspeed(void *t, unsigned int speed)
{
    (void)t;
    (void)speed;
    return 0;
}

SHIM static int fbsdTcgetattr(int fd, void *t)
{
    (void)fd;
    memset(t, 0, 44);
    return 0;
}

SHIM static int fbsdTcsetattr(int fd, int action, const void *t)
{
    (void)fd;
    (void)action;
    (void)t;
    return 0;
}

SHIM static int fbsdTcflush(int fd, int queue)
{
    (void)fd;
    (void)queue;
    return 0;
}

SHIM static int fbsdTcflow(int fd, int action)
{
    (void)fd;
    (void)action;
    return 0;
}

// --- pthread: FreeBSD's mutex is a pointer (static ones NULL, or 1 for
// the adaptive initialiser), its once a {state, mutex} pair; the objects
// behind them the loader's Linux ones (room for them made here) ---

static SRWLOCK creating = SRWLOCK_INIT;

static void *newMutex(void)
{
    BRIDGE(int, init, "pthread_mutex_init", (void *, const void *));
    void *mutex = calloc(1, 64);
    init(mutex, NULL);
    return mutex;
}

static void *mutexOf(void **m)
{
    if ((uintptr_t)*m <= 1)
    {
        AcquireSRWLockExclusive(&creating);
        if ((uintptr_t)*m <= 1)
            *m = newMutex();
        ReleaseSRWLockExclusive(&creating);
    }
    return *m;
}

SHIM static int fbsdMutexLock(void **m)
{
    BRIDGE(int, lock, "pthread_mutex_lock", (void *));
    return lock(mutexOf(m));
}

SHIM static int fbsdMutexUnlock(void **m)
{
    BRIDGE(int, unlock, "pthread_mutex_unlock", (void *));
    return unlock(mutexOf(m));
}

struct fbsdOnce
{
    int state;
    void *mutex;
};

SHIM static int fbsdOnce(struct fbsdOnce *once, void (*routine)(void))
{
    void **m = &once->mutex;

    fbsdMutexLock(m);
    if (once->state == 0)
    {
        once->state = 1;
        routine();
        once->state = 2;
    }
    fbsdMutexUnlock(m);
    return 0;
}

// FreeBSD 6's pthread attributes, mutexes and their attributes: pointers
// too, made here.
SHIM static int fbsdMutexInit(void **m, void **attr)
{
    (void)attr;
    *m = newMutex();
    return 0;
}

SHIM static int fbsdMutexattrInit(void **attr)
{
    *attr = NULL;
    return 0;
}

SHIM static int fbsdAttrInit(void **attr)
{
    BRIDGE(int, init, "pthread_attr_init", (void *));
    void *a = calloc(1, 64);
    init(a);
    *attr = a;
    return 0;
}

SHIM static int fbsdAttrGetschedparam(void **attr, int *param)
{
    if (!attr || !*attr)
        return EINVAL;
    *param = 0;
    return 0;
}

// (a priority asked for: the threads inherit the game's scheduling)
SHIM static int fbsdAttrSetschedparam(void **attr, const int *param)
{
    (void)attr;
    (void)param;
    return 0;
}

SHIM static int fbsdCreate(uint32_t *thread, void **attr, void *(*start)(void *), void *arg)
{
    BRIDGE(int, create, "pthread_create", (uint32_t *, void *, void *(*)(void *), void *));
    return create(thread, attr && *attr ? *attr : NULL, start, arg);
}

// --- what Sea Wolf (FreeBSD 6) imports besides ---

// FreeBSD's ctype table (_CurrentRuneLocale, a pointer to its _RuneLocale):
// the game's inline toupper reads __mapupper (at 0x834), the classes and
// lower case made too.
static struct
{
    char magic[8], encoding[32];
    void *sgetrune, *sputrune;
    int32_t invalidRune;
    uint32_t runetype[256];
    int32_t maplower[256], mapupper[256];
    uint8_t rest[64];
} runeLocale;

static void makeRuneLocale(void)
{
    memcpy(runeLocale.magic, "RuneMagi", 8);
    strcpy(runeLocale.encoding, "NONE");
    runeLocale.invalidRune = 0xfffd;
    for (int c = 0; c < 256; c++)
    {
        uint32_t t = 0;
        if (c < 128)
        {
            if (isalpha(c))
                t |= 0x100;
            if (iscntrl(c))
                t |= 0x200;
            if (isdigit(c))
                t |= 0x400 | (uint32_t)(c - '0');
            if (isgraph(c))
                t |= 0x800;
            if (islower(c))
                t |= 0x1000;
            if (ispunct(c))
                t |= 0x2000;
            if (isspace(c))
                t |= 0x4000;
            if (isupper(c))
                t |= 0x8000;
            if (isxdigit(c))
                t |= 0x10000;
            if (c == ' ' || c == '\t')
                t |= 0x20000;
            if (isprint(c))
                t |= 0x40000;
        }
        runeLocale.runetype[c] = t;
        runeLocale.maplower[c] = c < 128 ? tolower(c) : c;
        runeLocale.mapupper[c] = c < 128 ? toupper(c) : c;
    }
}

SHIM static int fbsdToupper(int c)
{
    return c >= 0 && c < 128 ? toupper(c) : c;
}

SHIM static char *fbsdInetNtoa(uint32_t in)
{
    BRIDGE(char *, ntoa, "inet_ntoa", (uint32_t));
    return ntoa(in);
}

// sysctl (the memory in use, for the game's diagnostics): zeros.
SHIM static int fbsdSysctl(const int *name, unsigned int length, void *old, size_t *oldLength, const void *new,
                           size_t newLength)
{
    (void)name;
    (void)length;
    (void)new;
    (void)newLength;
    if (old && oldLength)
        memset(old, 0, *oldLength);
    return 0;
}

// system(): the cabinet's own commands (the mixer, its USB stick's updates
// copied over the disk, reboot), none of them run.
SHIM static int fbsdSystem(const char *command)
{
    fprintf(stderr, "freebsd: system(\"%s\") not run\n", command ? command : "");
    return command ? 0 : 1;
}

// SDL 1.2's events: with the cio board's controls (Sea Wolf), the game's
// key events are its debugging keys (pause, the camera, its test toggles on
// the function keys): the keys are left to the board.
SHIM static int fbsdPollEvent(uint8_t *event)
{
    BRIDGE(int, pollEvent, "SDL_PollEvent", (uint8_t *));
    int got;

    for (;;)
    {
        got = pollEvent(event);
        if (!got || !event || (event[0] != 2 && event[0] != 3))
            return got;
        // the launcher's input (tcpInput.h): no key but the board's own
        if (!fbsdCioIsOpen() && (!tcpInputEnabled() || event[1] == FBSD_BOARD_KEY))
            return got;
    }
}

// --- GL: the system's, cdecl (as roxor/roxor.c binds Tux Racer's) ---

static void *glProc(const char *name)
{
    static HMODULE gl;
    static void *(WINAPI * wglProc)(const char *);
    void *p;

    if (!gl && (gl = LoadLibraryA("opengl32.dll")) != NULL)
        *(void **)&wglProc = (void *)GetProcAddress(gl, "wglGetProcAddress");
    if (!gl)
        return NULL;
    p = wglProc ? wglProc(name) : NULL;
    if ((uintptr_t)p <= 3 || (intptr_t)p == -1)
        p = (void *)GetProcAddress(gl, name);
    return p;
}

// The extensions' entry points the game looks up itself: cdecl too.
SHIM static void *fbsdGlGetProcAddress(const char *name)
{
    void *gl = GLHooks_RealGlProc(name);
    return gl ? gl : GLHooks_CdeclThunk(glProc(name));
}

SHIM static void *fbsdSetVideoMode(int width, int height, int bpp, uint32_t flags)
{
    BRIDGE(void *, setVideoMode, "SDL_SetVideoMode", (int, int, int, uint32_t));
    static int glLoaded;
    void *surface;

    // FULLSCREEN=0 (or FBSD_WINDOWED=1): a window, not the full screen the
    // game asks for
    if (!getConfig()->fullscreen || (getenv("FBSD_WINDOWED") && atoi(getenv("FBSD_WINDOWED"))))
        flags &= ~0x80000000u; // SDL_FULLSCREEN
    log_info("FreeBSD: video mode %dx%d %d 0x%x", width, height, bpp, flags);
    surface = setVideoMode(width, height, bpp, flags);
    // the loader's passthroughs (GLHooks_RealGlProc) call through glad:
    // loaded once the game's context is made
    if (surface && !glLoaded)
    {
        glLoaded = 1;
        if (!gladLoadGL((GLADloadfunc)glProc))
            log_error("FreeBSD: cannot load the GL entry points");
    }
    return surface;
}

// --- libpng: the game's is 1.5, the Linux one 1.6 (the same API for what
// the game uses), whose read struct refuses another version's string ---

SHIM static void *fbsdPngCreateReadStruct(const char *version, void *error, void *errorFn, void *warningFn)
{
    BRIDGE(void *, create, "png_create_read_struct", (const char *, void *, void *, void *));
    BRIDGE(const char *, libpngVersion, "png_get_libpng_ver", (void *));

    (void)version;
    if (!create || !libpngVersion)
        return NULL;
    return create(libpngVersion(NULL), error, errorFn, warningFn);
}

// FBSD_ROTATE=ccw (or cw): the frame turned a quarter turn at each swap,
// fitted in the window with its shape kept: games drawing for a monitor on
// its side (Temple Run's portrait cabinet) upright on a landscape screen.
//
// A bezel over the window then: FBSD_BEZEL, the path of a PNG (bezel.png
// in the game's directory by default, none with 0). The turned frame fits
// in its hole, the transparent run of pixels through its centre.
static struct
{
    int width, height;
    unsigned char *pixels;
    // the hole, as fractions of the image from its bottom left
    float left, bottom, right, top;
} bezel;

#define BEZEL_CLEAR(p) ((p)[3] < 32)

static void bezelLoad(void)
{
    const char *path = getenv("FBSD_BEZEL");
    int w, h, channels;

    if (!path)
        path = "bezel.png";
    if (!*path || !strcmp(path, "0") || _access(path, 4))
        return;
    if (!(bezel.pixels = stbi_load(path, &w, &h, &channels, 4)))
    {
        log_warn("FreeBSD: cannot load the bezel %s: %s", path, stbi_failure_reason());
        return;
    }
    bezel.width = w;
    bezel.height = h;
    int cx = w / 2, cy = h / 2, x0 = cx, x1 = cx, y0 = cy, y1 = cy;
    const unsigned char *row = bezel.pixels + (size_t)cy * w * 4;
    bezel.left = bezel.bottom = 0;
    bezel.right = bezel.top = 1;
    if (BEZEL_CLEAR(row + cx * 4))
    {
        while (x0 > 0 && BEZEL_CLEAR(row + (x0 - 1) * 4))
            x0--;
        while (x1 < w - 1 && BEZEL_CLEAR(row + (x1 + 1) * 4))
            x1++;
        while (y0 > 0 && BEZEL_CLEAR(bezel.pixels + ((size_t)(y0 - 1) * w + cx) * 4))
            y0--;
        while (y1 < h - 1 && BEZEL_CLEAR(bezel.pixels + ((size_t)(y1 + 1) * w + cx) * 4))
            y1++;
        bezel.left = (float)x0 / w;
        bezel.right = (float)(x1 + 1) / w;
        bezel.bottom = 1 - (float)(y1 + 1) / h;
        bezel.top = 1 - (float)y0 / h;
    }
    log_info("FreeBSD: bezel %s %dx%d, the game in %d,%d %dx%d of it", path, w, h, x0, y0, x1 + 1 - x0, y1 + 1 - y0);
}

static void rotateFrame(int clockwise)
{
    static unsigned int texture, bezelTexture;
    static int loaded;
    int vp[4], bound = 0, active = GL_TEXTURE0, program = 0;
    BRIDGE(void *, getVideoSurface, "SDL_GetVideoSurface", (void));

    if (!loaded)
    {
        loaded = glad_glGenTextures && glad_glCopyTexImage2D && glad_glBegin && glad_glActiveTexture ? 1 : -1;
        if (loaded < 0)
            log_warn("FreeBSD: no GL entry points to turn the frame with");
        if (loaded > 0)
            glGenTextures(1, &texture);
        bezelLoad();
        if (loaded > 0 && bezel.pixels)
        {
            int alignment = 4;
            glGenTextures(1, &bezelTexture);
            glBindTexture(GL_TEXTURE_2D, bezelTexture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, bezel.width, bezel.height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                         bezel.pixels);
            glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
        }
        stbi_image_free(bezel.pixels);
        bezel.pixels = NULL;
    }
    if (loaded < 0)
        return;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    if (glad_glUseProgram)
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    // (turned in the framebuffer bound: sdl12-compat's own, which its swap
    // shows, scaled to the window)
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    if (glad_glUseProgram)
        glUseProgram(0);
    glActiveTexture(GL_TEXTURE1);
    glDisable(GL_TEXTURE_2D);
    glActiveTexture(GL_TEXTURE0);
    {
        // the game's frame: its viewport (1366x768, in the corner of a
        // larger full screen window), turned and fitted in the window
        int w, h, ww, wh, dw, dh, hx = 0, hy = 0, hw, hh;
        glGetIntegerv(GL_VIEWPORT, vp);
        w = vp[2];
        h = vp[3];
        // (a portrait frame is upright already: the game's window mode,
        // "fullscreen" = 0 in tr.cfg, draws 768x1366)
        if (w <= 0 || h <= 0 || h > w)
            goto done;
        ww = vp[0] + w;
        wh = vp[1] + h;
        if (getVideoSurface && getVideoSurface())
        {
            // SDL 1.2's SDL_Surface: flags, format, w, h
            const int *surface = getVideoSurface();
            ww = surface[2];
            wh = surface[3];
        }
        glBindTexture(GL_TEXTURE_2D, texture);
        glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, vp[0], vp[1], w, h, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        // the turned picture (h x w) fitted in the window (ww x wh), or in
        // the bezel's hole
        hw = ww;
        hh = wh;
        if (bezelTexture)
        {
            hx = (int)(bezel.left * ww + .5f);
            hy = (int)(bezel.bottom * wh + .5f);
            hw = (int)(bezel.right * ww + .5f) - hx;
            hh = (int)(bezel.top * wh + .5f) - hy;
        }
        if ((double)h * hh > (double)w * hw)
        {
            dw = hw;
            dh = (int)((double)hw * w / h);
        }
        else
        {
            dh = hh;
            dw = (int)((double)hh * h / w);
        }
        glViewport(0, 0, ww, wh);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glViewport(hx + (hw - dw) / 2, hy + (hh - dh) / 2, dw, dh);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glDisable(GL_ALPHA_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_LIGHTING);
        glDisable(GL_FOG);
        glEnable(GL_TEXTURE_2D);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
        glColor4f(1, 1, 1, 1);
        glMatrixMode(GL_TEXTURE);
        glPushMatrix();
        glLoadIdentity();
        glMatrixMode(GL_PROJECTION);
        glPushMatrix();
        glLoadIdentity();
        glMatrixMode(GL_MODELVIEW);
        glPushMatrix();
        glLoadIdentity();
        // screen corners (bottom left, counterclockwise) and the frame's
        // point shown there: anticlockwise, (x, y) shows (y, 1 - x)
        static const float corner[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
        static const float ccw[4][2] = {{0, 1}, {0, 0}, {1, 0}, {1, 1}};
        static const float cw[4][2] = {{1, 0}, {1, 1}, {0, 1}, {0, 0}};
        glBegin(GL_QUADS);
        for (int i = 0; i < 4; i++)
        {
            const float *t = clockwise ? cw[i] : ccw[i];
            glTexCoord2f(t[0], t[1]);
            glVertex2f(corner[i][0], corner[i][1]);
        }
        glEnd();
        if (bezelTexture)
        {
            // the bezel over the whole window, its top row the texture's first
            static const float picture[4][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
            glViewport(0, 0, ww, wh);
            glBindTexture(GL_TEXTURE_2D, bezelTexture);
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glBegin(GL_QUADS);
            for (int i = 0; i < 4; i++)
            {
                glTexCoord2f(picture[i][0], picture[i][1]);
                glVertex2f(corner[i][0], corner[i][1]);
            }
            glEnd();
        }
        glMatrixMode(GL_MODELVIEW);
        glPopMatrix();
        glMatrixMode(GL_PROJECTION);
        glPopMatrix();
        glMatrixMode(GL_TEXTURE);
        glPopMatrix();
    }
done:
    glPopAttrib();
    glBindTexture(GL_TEXTURE_2D, (unsigned int)bound);
    glActiveTexture((unsigned int)active);
    if (glad_glUseProgram)
        glUseProgram((unsigned int)program);
}

static double monotonicNow(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

// FBSD_FPS: frames a second at most (0: no limit). Sea Wolf's engine counts
// its time in frames, for its cabinet's 60 Hz monitor: 60 with its board.
// FBSD_FPS_LOG=1 (debugging): the frame rate every 5 seconds.
static void frameLimit(void)
{
    static double next, logFrom;
    static int frames;
    const char *value = getenv("FBSD_FPS");
    int fps = value ? atoi(value) : fbsdCioIsOpen() ? 60 : 0, log = getenv("FBSD_FPS_LOG") != NULL;
    double now = monotonicNow();

    if (fps > 0)
    {
        if (next > now && next - now < 1)
        {
            struct timespec until = {(time_t)next, (long)((next - (time_t)next) * 1e9)};
            clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &until, NULL);
            now = next;
        }
        next = (next > now - 1.0 / fps && next < now + 1) ? next + 1.0 / fps : now + 1.0 / fps;
    }
    frames++;
    if (log && now - logFrom >= 5)
    {
        if (logFrom)
            log_info("FreeBSD: %.1f frames a second", frames / (now - logFrom));
        logFrom = now;
        frames = 0;
    }
}

// The swap: Esc quits (the cabinet has no way out), the frame turned first
// (FBSD_ROTATE), then paced.
SHIM static void fbsdSwap(void)
{
    BRIDGE(void, swap, "SDL_GL_SwapBuffers", (void));
    BRIDGE(void, pumpEvents, "SDL_PumpEvents", (void));
    BRIDGE(uint8_t *, getKeyState, "SDL_GetKeyState", (int *));
    const char *rotate = getenv("FBSD_ROTATE");

    if (pumpEvents && getKeyState)
    {
        pumpEvents();
        if (!tcpInputEnabled() && getKeyState(NULL)[27 /* SDLK_ESCAPE */])
            ExitProcess(0);
    }
    if (rotate && (!strcmp(rotate, "ccw") || !strcmp(rotate, "cw")))
        rotateFrame(!strcmp(rotate, "cw"));
    if (swap)
        swap();
    frameLimit();
}

static const struct
{
    const char *name;
    void *shim;
} shims[] = {
    {"__error", (void *)fbsdError},
    {"_init_tls", (void *)fbsdInitTls},
    {"__assert", (void *)fbsdAssert},
    {"open", (void *)fbsdOpen},
    {"read", (void *)fbsdRead},
    {"write", (void *)fbsdWrite},
    {"close", (void *)fbsdClose},
    {"atexit", (void *)fbsdAtexit},
    {"err", (void *)fbsdErr},
    {"png_create_read_struct", (void *)fbsdPngCreateReadStruct},
    {"SDL_GL_SwapBuffers", (void *)fbsdSwap},
    {"SDL_SetVideoMode", (void *)fbsdSetVideoMode},
    {"SDL_GL_GetProcAddress", (void *)fbsdGlGetProcAddress},
    {"stat", (void *)fbsdStatCall},
    {"ioctl", (void *)fbsdIoctl},
    {"mount", (void *)fbsdMount},
    {"unmount", (void *)fbsdUnmount},
    {"cfmakeraw", (void *)fbsdCfmakeraw},
    {"cfsetspeed", (void *)fbsdCfsetspeed},
    {"tcgetattr", (void *)fbsdTcgetattr},
    {"tcsetattr", (void *)fbsdTcsetattr},
    {"tcflush", (void *)fbsdTcflush},
    {"tcflow", (void *)fbsdTcflow},
    {"pthread_mutex_lock", (void *)fbsdMutexLock},
    {"pthread_mutex_unlock", (void *)fbsdMutexUnlock},
    {"pthread_once", (void *)fbsdOnce},
    {"pthread_mutex_init", (void *)fbsdMutexInit},
    {"pthread_mutexattr_init", (void *)fbsdMutexattrInit},
    {"pthread_attr_init", (void *)fbsdAttrInit},
    {"pthread_attr_getschedparam", (void *)fbsdAttrGetschedparam},
    {"pthread_attr_setschedparam", (void *)fbsdAttrSetschedparam},
    {"pthread_create", (void *)fbsdCreate},
    {"___toupper", (void *)fbsdToupper},
    {"__inet_ntoa", (void *)fbsdInetNtoa},
    {"sysctl", (void *)fbsdSysctl},
    {"system", (void *)fbsdSystem},
    {"SDL_PollEvent", (void *)fbsdPollEvent},
    {"fopen", (void *)fbsdFopen},
    {"SDL_RWFromFile", (void *)fbsdRwFromFile},
    {"chdir", (void *)fbsdChdir},
};

void *fbsdShim(const char *name)
{
    for (size_t i = 0; i < sizeof(shims) / sizeof(shims[0]); i++)
        if (!strcmp(name, shims[i].name))
            return shims[i].shim;
    return NULL;
}

// --- the game's image (32-bit ELF: its structures, as <elf.h> has them) ---

typedef struct
{
    uint8_t ident[16];
    uint16_t type, machine;
    uint32_t version, entry, phoff, shoff, flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} ElfHeader;

typedef struct
{
    uint32_t type, offset, vaddr, paddr, filesz, memsz, flags, align;
} ElfProgram;

typedef struct
{
    uint32_t name, type, flags, addr, offset, size, link, info, addralign, entsize;
} ElfSection;

typedef struct
{
    uint32_t name, value, size;
    uint8_t info, other;
    uint16_t shndx;
} ElfSymbol;

typedef struct
{
    uint32_t offset, info;
} ElfRel;

// A symbol of the game's symbol table (.symtab: main is not exported).
uint32_t fbsdGameSymbol(const char *wanted)
{
    const ElfHeader *ehdr = (const ElfHeader *)image;
    const ElfSection *sh;

    if (!image || !ehdr->shoff || ehdr->shoff + (size_t)ehdr->shnum * sizeof(ElfSection) > imageSize)
        return 0;
    sh = (const ElfSection *)(image + ehdr->shoff);
    for (int i = 0; i < ehdr->shnum; i++)
    {
        if (sh[i].type != 2 /* SHT_SYMTAB */)
            continue;
        const ElfSymbol *sym = (const ElfSymbol *)(image + sh[i].offset);
        const char *names = (const char *)image + sh[sh[i].link].offset;
        for (size_t j = 0; j < sh[i].size / sizeof(*sym); j++)
            if (sym[j].name && !strcmp(names + sym[j].name, wanted))
                return sym[j].value;
    }
    return 0;
}

static const char *gameName = "FreeBSD game";

const char *fbsdWinGameName(void)
{
    return gameName;
}

// The game's relocations (in its mapping, at its own addresses): its imports
// whose ABI FreeBSD makes different to the shims, its GL to the system's
// (cdecl), its copies of FreeBSD's libc data (stderr, the ctype table) made.
// The streams' copies (name, where in the game).
#define MAX_COPIES 16
static const char *copyName[MAX_COPIES];
static uint32_t copyWhere[MAX_COPIES];
static int copies;

static void bindTable(const ElfRel *rel, uint32_t size, const ElfSymbol *symtab, const char *strtab)
{
    static void *stderrPointer;

    if (!stderrPointer)
    {
        // the loader's Linux stderr (a FILE pointer, as its libc reads it)
        void **linuxStderr = bridgeResolveSymbol("stderr");
        stderrPointer = linuxStderr ? *linuxStderr : NULL;
    }
    for (uint32_t i = 0; rel && i < size / sizeof(*rel); i++)
    {
        uint32_t type = rel[i].info & 0xff, symbol = rel[i].info >> 8;
        uint32_t *where = (uint32_t *)(uintptr_t)rel[i].offset;
        const char *name = strtab + symtab[symbol].name;
        void *target = NULL;

        if (!symbol)
            continue;
        if (type == 5 /* R_386_COPY */)
        {
            if (!strcmp(name, "__stderrp"))
                *(void **)where = stderrPointer;
            else if (!strcmp(name, "_CurrentRuneLocale"))
                *(void **)where = &runeLocale;
            // the file streams' vtables and VTTs, as FreeBSD lays them out
            // (src/freebsd/fbsdStdcxx.c), over the library's the loader
            // copied
            else if (!strncmp(name, "_ZT", 3))
            {
                const void *library = loaderLibrarySymbol(name);
                if (library && fbsdStdcxxCopy(name, where, library, symtab[symbol].size) && copies < MAX_COPIES)
                {
                    copyName[copies] = name;
                    copyWhere[copies++] = rel[i].offset;
                }
            }
            continue;
        }
        if (type != 6 /* R_386_GLOB_DAT */ && type != 7 /* R_386_JMP_SLOT */)
            continue;
        if ((target = fbsdShim(name)) == NULL)
            target = fbsdStdcxxShim(name);
        if (!target && name[0] == 'g' && name[1] == 'l' && name[2] != 'u')
        {
            // the loader's passthroughs onto glad, else the system's entry
            // point behind a cdecl thunk: not opengl32's own (stdcall, it
            // pops its arguments off the game's stack), nor the loader's
            // Lindbergh wrappers
            target = GLHooks_RealGlProc(name);
            if (!target)
                target = GLHooks_CdeclThunk(glProc(name));
        }
        if (target)
            *where = (uint32_t)(uintptr_t)target;
    }
}

void fbsdWinBind(const char *elfPath)
{
    FILE *f = fopen(elfPath, "rb");
    const ElfHeader *ehdr;
    const ElfProgram *ph;
    const uint32_t *dynamic = NULL;
    const ElfSymbol *symtab = NULL;
    const char *strtab = NULL;
    uint32_t rel = 0, relSize = 0, jmpRel = 0, jmpRelSize = 0;
    const char *slash;

    if (!f)
    {
        log_error("FreeBSD: cannot read %s", elfPath);
        return;
    }
    fseek(f, 0, SEEK_END);
    imageSize = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    image = malloc(imageSize);
    if (!image || fread(image, 1, imageSize, f) != imageSize)
    {
        fclose(f);
        log_error("FreeBSD: cannot read %s", elfPath);
        return;
    }
    fclose(f);
    slash = strrchr(elfPath, '\\');
    if (!slash)
        slash = strrchr(elfPath, '/');
    slash = slash ? slash + 1 : elfPath;
    if (!strcmp(slash, "tr"))
        gameName = "Temple Run";
    else if (!strcmp(slash, "seawolf"))
        gameName = "Sea Wolf: The Next Mission";

    ehdr = (const ElfHeader *)image;
    ph = (const ElfProgram *)(image + ehdr->phoff);
    gameLow = UINT32_MAX;
    for (int i = 0; i < ehdr->phnum; i++)
    {
        if (ph[i].type == 1 /* PT_LOAD */)
        {
            if (ph[i].vaddr < gameLow)
                gameLow = ph[i].vaddr & ~0xfffu;
            if (ph[i].vaddr + ph[i].memsz > gameHigh)
                gameHigh = (ph[i].vaddr + ph[i].memsz + 0xfff) & ~0xfffu;
        }
        else if (ph[i].type == 2 /* PT_DYNAMIC */)
            dynamic = (const uint32_t *)(uintptr_t)ph[i].vaddr;
    }
    if (!dynamic)
    {
        log_error("FreeBSD: %s has no dynamic section", elfPath);
        return;
    }
    for (const uint32_t *d = dynamic; d[0] != 0 /* DT_NULL */; d += 2)
        switch (d[0])
        {
        case 5: strtab = (const char *)(uintptr_t)d[1]; break;
        case 6: symtab = (const ElfSymbol *)(uintptr_t)d[1]; break;
        case 17: rel = d[1]; break;
        case 18: relSize = d[1]; break;
        case 23: jmpRel = d[1]; break;
        case 2: jmpRelSize = d[1]; break;
        }
    if (!strtab || !symtab)
    {
        log_error("FreeBSD: %s has no dynamic symbols", elfPath);
        return;
    }
    makeRuneLocale();
    bindTable((const ElfRel *)(uintptr_t)rel, relSize, symtab, strtab);
    bindTable((const ElfRel *)(uintptr_t)jmpRel, jmpRelSize, symtab, strtab);
    // the streams' VTTs: their complete vtables are the game's copies
    for (int i = 0; i < copies; i++)
        if (!strncmp(copyName[i], "_ZTV", 4))
            for (int j = 0; j < copies; j++)
                if (!strncmp(copyName[j], "_ZTT", 4) && !strcmp(copyName[j] + 4, copyName[i] + 4))
                    fbsdStdcxxFixVtt(copyWhere[i], copyWhere[j], copyName[i]);
    log_info("FreeBSD: %s (%08x-%08x), its imports bound", gameName, gameLow, gameHigh);
}
