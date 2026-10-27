// Wangan Midnight Maximum Tune 4 (WMN4r, rev 1.10.18): what only this game
// needs, from the Pacloader fork's es1Wmmt4.cpp. The game is stripped and
// links the HASP HL API, its JVIO library and its own network diagnostic
// statically: these are found addresses, valid for this build only (the
// launcher knows it by its file CRC).

#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <sys/stat.h>
#include <time.h>

#include <glad/gl.h>
#ifdef _WIN32
#include "namcoWin.h"
#include "namcoWinX11.h"
#else
#include <arpa/inet.h>
#include <dlfcn.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/mman.h>
#include <GL/glx.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <unistd.h>
#endif

#include "namcoEs1.h"
#include "namcoEs1Wmmt4Server.h"
#include "../common/importHook.h"
#include "../config/config.h"
#include "../graphics/shaderPatches.h"
#include "../input/evdevFfb.h"
#include "../../minhook/include/MinHook.h"
#include "../log/log.h"

// Overwrite a function's entry with a jmp to the replacement, if its first
// bytes are the expected ones.
void namcoEs1Detour(uint32_t address, const uint8_t *expected, size_t n, void *replacement)
{
    uint8_t *target = (uint8_t *)(uintptr_t)address;
    uintptr_t page = address & ~(uintptr_t)0xfff;

    if (memcmp(target, expected, n) != 0)
    {
        log_error("Namco ES1: unexpected code at %#x, not hooked", address);
        return;
    }
    if (mprotect((void *)page, (address + 5 - page + 0xfff) & ~(uintptr_t)0xfff, PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
    {
        log_error("Namco ES1: cannot make %#x writable", address);
        return;
    }
    target[0] = 0xe9;
    *(int32_t *)(target + 1) = (int32_t)((uint8_t *)replacement - (target + 5));
}

// Overwrite code with other bytes, if it is the expected one.
void namcoEs1Patch(uint32_t address, const uint8_t *expected, const uint8_t *replacement, size_t n)
{
    uint8_t *target = (uint8_t *)(uintptr_t)address;
    uintptr_t page = address & ~(uintptr_t)0xfff;

    if (memcmp(target, expected, n) != 0)
    {
        log_error("Namco ES1: unexpected code at %#x, not patched", address);
        return;
    }
    if (mprotect((void *)page, (address + n - page + 0xfff) & ~(uintptr_t)0xfff, PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
    {
        log_error("Namco ES1: cannot make %#x writable", address);
        return;
    }
    memcpy(target, replacement, n);
}

// ---------------------------------------------------------------------------
// HASP HL: the game reads its dongle's memory file (3392 bytes): its points
// and their limits (big-endian, each with an MPEG-2 CRC32), and the system
// block, the cabinet's serial (its ALL.Net id is ABEN and its last seven
// digits) with a sum and its complement. Writes go to the image only. The
// sixth digit says drive cabinet (0) or terminal (1).

#define HASP_SIZE 3392
#define HASP_SYSTEM 3328
#define HASP_SERIAL "267610069420"

static uint8_t hasp[HASP_SIZE];

static uint32_t crc32Mpeg(const uint8_t *data, size_t n)
{
    uint32_t crc = 0xffffffff;
    for (size_t i = 0; i < n; i++)
    {
        crc ^= (uint32_t)data[i] << 24;
        for (int bit = 0; bit < 8; bit++)
            crc = crc & 0x80000000 ? crc << 1 ^ 0x04c11db7 : crc << 1;
    }
    return crc;
}

static void putBe32(uint8_t *p, uint32_t value)
{
    p[0] = value >> 24;
    p[1] = value >> 16;
    p[2] = value >> 8;
    p[3] = value;
}

static void haspImage(void)
{
    uint8_t sum = 0;

    memset(hasp, 0, sizeof(hasp));
    // Point limit: initialised, upper token 5, CRC of its first 12 bytes.
    hasp[0] = 1;
    putBe32(hasp + 4, 5);
    putBe32(hasp + 12, crc32Mpeg(hasp, 12));
    // Two points: cost 1, limit 9999, current 1.
    for (int i = 0; i < 2; i++)
    {
        uint8_t *point = hasp + 16 + 16 * i;
        putBe32(point, 1);
        putBe32(point + 4, 9999);
        putBe32(point + 8, 1);
        putBe32(point + 12, crc32Mpeg(point, 12));
    }
    memcpy(hasp + HASP_SYSTEM, HASP_SERIAL, 12);
    for (int i = 0; i < 62; i++)
        sum += hasp[HASP_SYSTEM + i];
    hasp[HASP_SYSTEM + 62] = sum;
    hasp[HASP_SYSTEM + 63] = ~sum;
}

__attribute__((force_align_arg_pointer)) static int haspLogin(uint32_t feature, const void *vendorCode, uint32_t *handle)
{
    (void)feature;
    (void)vendorCode;
    if (handle)
        *handle = 1;
    return 0;
}

__attribute__((force_align_arg_pointer)) static int haspNothing(uint32_t handle)
{
    (void)handle;
    return 0;
}

__attribute__((force_align_arg_pointer)) static int haspGetSize(uint32_t handle, uint32_t fileId, uint32_t *size)
{
    (void)handle;
    (void)fileId;
    if (size)
        *size = sizeof(hasp);
    return 0;
}

static int haspRange(uint32_t offset, uint32_t length)
{
    return offset <= sizeof(hasp) && length <= sizeof(hasp) - offset;
}

__attribute__((force_align_arg_pointer)) static int haspRead(uint32_t handle, uint32_t fileId, uint32_t offset,
                                                             uint32_t length, void *buffer)
{
    (void)handle;
    (void)fileId;
    if (!buffer || !haspRange(offset, length))
        return 1; // HASP_MEM_RANGE
    memcpy(buffer, hasp + offset, length);
    return 0;
}

__attribute__((force_align_arg_pointer)) static int haspWrite(uint32_t handle, uint32_t fileId, uint32_t offset,
                                                              uint32_t length, const void *buffer)
{
    (void)handle;
    (void)fileId;
    if (!buffer || !haspRange(offset, length))
        return 1;
    memcpy(hasp + offset, buffer, length);
    return 0;
}

// ---------------------------------------------------------------------------
// The JVIO library's monitor (a text dump of the board's state for the
// debug overlay): an empty string. Its send command (to the cabinet's
// althmand daemon, which is not run): done.

__attribute__((force_align_arg_pointer)) static char *jvioMonitor(int a, int b, char *buffer, size_t size)
{
    (void)a;
    (void)b;
    if (buffer && size)
        buffer[0] = '\0';
    return buffer;
}

__attribute__((force_align_arg_pointer)) static int sendCommand(int a, int b, int c, int d, char *e)
{
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    (void)e;
    return 0;
}

// The game's log (Sys::LogMes), which goes nowhere on the cabinet: on
// stderr with NAMCO_GAME_LOG set.
static int gameLog;

__attribute__((force_align_arg_pointer)) static void logMes(int type, const char *format, ...)
{
    char message[2048];
    va_list args;

    if (!gameLog)
        return;
    va_start(args, format);
    vsnprintf(message, sizeof(message), format ? format : "", args);
    va_end(args);
    size_t n = strlen(message);
    fprintf(stderr, "WMMT4 [%d]: %s%s", type, message, n && message[n - 1] == '\n' ? "" : "\n");
}

// ---------------------------------------------------------------------------
// The network diagnostic the game runs before going online (cable, gateway,
// shop router, hops...): eth0 is the host's interface, and the local checks
// pass. Authentication is left alone: the game finds itself offline by its
// own means.

enum
{
    NET_NONE,
    NET_INTERFACE,
    NET_CABLE,
    NET_GATEWAY,
    NET_SHOP_ADDRESS,
    NET_HOPS,
    NET_AUTH,
    NET_SYNC_DATE,
    NET_DONE,
    NET_RENEW,
    NET_TEST,
    NET_WIFI,
    NET_SET_DATE,
    NET_ONLINE,
    NET_CABLE_CHECK,
    NET_NTP,
    NET_PACKAGE_FILE,
};

#define STATE_GOOD 3

typedef struct __attribute__((packed))
{
    uint8_t pad0[436];
    uint32_t resolveState;
    uint8_t pad1[104];
    uint32_t renewState, syncDateState, cableState, gatewayState, contentRouterState, shopRouterState, hopsState;
    uint8_t pad2[4];
    uint32_t hops;
    uint32_t wifiRouterState, onlineState, setDateState, ntpState, packageFileState;
    uint8_t pad3[28];
    uint32_t check;
} NetworkImpl;

_Static_assert(__builtin_offsetof(NetworkImpl, check) == 628, "WMMT4 network state layout");

typedef struct __attribute__((packed))
{
    uint8_t pad0[8];
    uint8_t name[4]; // std::string
    uint32_t address, netmask, gateway;
    uint8_t pad1[12];
    uint8_t mac[4]; // std::string
} NetworkInterface;

_Static_assert(__builtin_offsetof(NetworkInterface, mac) == 36, "WMMT4 network interface layout");

#define NETWORK_GET_INSTANCE 0x080a5c60
#define NETWORK_APPLY_STATE 0x080a9b70
#define STRING_ASSIGN 0x080579c8 // std::string::assign(const char *), PLT

// Sys::Net::Interface::isAddressChange(): never.
__attribute__((force_align_arg_pointer)) static int addressChanged(void *self)
{
    (void)self;
    return 0;
}

static uint32_t pack(const unsigned char octets[4])
{
    return (uint32_t)octets[0] << 24 | (uint32_t)octets[1] << 16 | (uint32_t)octets[2] << 8 | octets[3];
}

// Sys::Net::Interface::update(): a cabinet's address on the shop's LAN
// (192.168.92.11/24, as the Pacloader fork gives it) and the host's MAC. The
// content router check wants the gateway at .254 of that network (E0502
// "Content Router mismatch" otherwise: the host's own network fails it).
__attribute__((force_align_arg_pointer)) static int interfaceUpdate(NetworkInterface *state)
{
    static int logged;
    unsigned char address[4], mask[4], mac[6];
    char macText[13];
    void (*assign)(void *, const char *) = (void (*)(void *, const char *))STRING_ASSIGN;

    if (!state)
        return 0;
    namcoEs1HostInterface(address, mask, mac);
    memcpy(address, namcoEs1CurrentGame()->eth0, 4);
    memcpy(mask, namcoEs1CurrentGame()->eth0 + 4, 4);
    state->address = pack(address);
    state->netmask = pack(mask);
    state->gateway = (pack(address) & pack(mask)) | 254;
    snprintf(macText, sizeof(macText), "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    assign(state->name, "eth0");
    assign(state->mac, macText);
    if (!logged)
    {
        logged = 1;
        log_info("WMMT4: eth0 is %u.%u.%u.%u/%u.%u.%u.%u, %s", address[0], address[1], address[2], address[3],
                 mask[0], mask[1], mask[2], mask[3], macText);
    }
    return 1;
}

// Sys::Network::UpdateState(): each local check passes before the game
// publishes the states.
__attribute__((force_align_arg_pointer)) static void networkUpdateState(void *states)
{
    static int cableVerified;
    void **(*getNetwork)(void) = (void **(*)(void))NETWORK_GET_INSTANCE;
    void (*apply)(NetworkImpl *, void *) = (void (*)(NetworkImpl *, void *))NETWORK_APPLY_STATE;
    void **network = getNetwork();
    NetworkImpl *impl = network ? *network : NULL;

    if (!impl)
        return;
    // The game re-checks the cable about once a second (Busy meanwhile): a
    // cable once found stays plugged in.
    if (impl->cableState == STATE_GOOD)
        cableVerified = 1;
    else if (cableVerified)
        impl->cableState = STATE_GOOD;
    switch (impl->check)
    {
    case NET_CABLE:
    case NET_CABLE_CHECK:
        impl->cableState = STATE_GOOD;
        break;
    case NET_GATEWAY:
        impl->gatewayState = STATE_GOOD;
        break;
    case NET_SHOP_ADDRESS:
        impl->resolveState = STATE_GOOD;
        break;
    case NET_HOPS:
        impl->hops = 1;
        impl->hopsState = STATE_GOOD;
        break;
    case NET_SYNC_DATE:
        impl->syncDateState = STATE_GOOD;
        break;
    case NET_RENEW:
        impl->renewState = STATE_GOOD;
        break;
    case NET_TEST:
        impl->cableState = impl->shopRouterState = impl->contentRouterState = impl->hopsState = STATE_GOOD;
        break;
    case NET_WIFI:
        impl->wifiRouterState = STATE_GOOD;
        break;
    case NET_SET_DATE:
        impl->setDateState = STATE_GOOD;
        break;
    case NET_ONLINE:
        impl->onlineState = STATE_GOOD;
        break;
    case NET_NTP:
        impl->ntpState = STATE_GOOD;
        break;
    case NET_PACKAGE_FILE:
        impl->packageFileState = STATE_GOOD;
        break;
    }
    apply(impl, states);
}

// ---------------------------------------------------------------------------
// The loader's GL wrappers (glViewport, glEnable...) call glad's entry
// points, loaded once a context of the game's is current. The game makes GL
// calls on its window before it has one (no-ops on the cabinet's driver):
// they are loaded beforehand, from a context of the loader's own on a
// pbuffer. The entry points are the GL library's dispatch, good for the
// game's context too.

static void loadGlEntryPoints(void)
{
    static const int attributes[] = {GLX_DRAWABLE_TYPE, GLX_PBUFFER_BIT, GLX_RENDER_TYPE, GLX_RGBA_BIT, None};
    static const int pbufferAttributes[] = {GLX_PBUFFER_WIDTH, 16, GLX_PBUFFER_HEIGHT, 16, None};
    GLXContext (*createNewContext)(Display *, GLXFBConfig, int, GLXContext, Bool) =
        (GLXContext(*)(Display *, GLXFBConfig, int, GLXContext, Bool))dlsym(RTLD_NEXT, "glXCreateNewContext");
    Bool (*makeContextCurrent)(Display *, GLXDrawable, GLXDrawable, GLXContext) =
        (Bool(*)(Display *, GLXDrawable, GLXDrawable, GLXContext))dlsym(RTLD_NEXT, "glXMakeContextCurrent");
    Display *(*openDisplay)(const char *) = (Display * (*)(const char *)) dlsym(RTLD_NEXT, "XOpenDisplay");
    Display *dpy = openDisplay ? openDisplay(NULL) : NULL;
    GLXFBConfig *configs;
    int n = 0;

    if (!dpy || !createNewContext || !makeContextCurrent)
        return;
    if ((configs = glXChooseFBConfig(dpy, DefaultScreen(dpy), attributes, &n)) && n > 0)
    {
        GLXPbuffer pbuffer = glXCreatePbuffer(dpy, configs[0], pbufferAttributes);
        GLXContext context = createNewContext(dpy, configs[0], GLX_RGBA_TYPE, NULL, True);
        if (context && makeContextCurrent(dpy, pbuffer, pbuffer, context))
        {
            if (!gladLoadGL((GLADloadfunc)glXGetProcAddressARB))
                log_error("WMMT4: cannot load the GL entry points");
            makeContextCurrent(dpy, None, None, NULL);
        }
        if (context)
            glXDestroyContext(dpy, context);
        glXDestroyPbuffer(dpy, pbuffer);
    }
    if (configs)
        XFree(configs);
    XCloseDisplay(dpy);
}

// ---------------------------------------------------------------------------
// The shaders: Cg programs compiled for NVIDIA's GeForce 8 profiles (gp4vp,
// gp4fp: NV_gpu_program4 assembly, data/Shader/SHD_ALL_*.BIN), loaded as
// objects with the latest profile Cg finds. A driver without NV_gpu_program4
// (Mesa) gets them rewritten as ARB programs (namcoEs1Gp4Translate), under
// the ARB profiles; one that cannot be (the loops of a few post-effect
// filters) is a copy of its source picture.

#define CG_OBJECT 0x1011
#define CG_PROFILE_ARBVP1 6150
#define CG_PROFILE_ARBFP1 7000
#define CG_GL_VERTEX 8

static int (*realGetLatestProfile)(int);
static void *(*realCreateProgram)(void *, int, const char *, int, const char *, const char **);

__attribute__((force_align_arg_pointer)) static int getLatestProfile(int profileClass)
{
    if (GLAD_GL_NV_gpu_program4)
        return realGetLatestProfile(profileClass);
    return profileClass == CG_GL_VERTEX ? CG_PROFILE_ARBVP1 : CG_PROFILE_ARBFP1;
}

__attribute__((force_align_arg_pointer)) static void *createProgram(void *context, int type, const char *program,
                                                                    int profile, const char *entry, const char **args)
{
    static int translated, stubbed;
    int vertex;

    if (GLAD_GL_NV_gpu_program4 || type != CG_OBJECT || !program ||
        (strncmp(program, "!!NVvp4.0", 9) && strncmp(program, "!!NVfp4.0", 9)))
        return realCreateProgram(context, type, program, profile, entry, args);
    vertex = program[4] == 'v';
    char *arb = namcoEs1Gp4Translate(program, strlen(program));
    if (arb)
        translated++;
    else
    {
        stubbed++;
        log_warn("WMMT4: a %s program could not be rewritten for this driver: its source picture instead",
                 vertex ? "vertex" : "fragment");
        arb = strdup(vertex ? "!!ARBvp1.0\nMOV result.position, vertex.position;\nEND\n"
                            : "!!ARBfp1.0\nTEX result.color, fragment.texcoord[0], texture[0], 2D;\nEND\n");
    }
    void *result = realCreateProgram(context, type, arb, vertex ? CG_PROFILE_ARBVP1 : CG_PROFILE_ARBFP1, entry, args);
    free(arb);
    if ((translated + stubbed) % 100 == 0)
        log_info("WMMT4: %d NV_gpu_program4 programs rewritten as ARB ones, %d replaced", translated, stubbed);
    return result;
}

// ---------------------------------------------------------------------------
// The window: the game covers the whole screen with an override-redirect
// window of the root's size (then resized to it again), and asks the window
// manager for full screen. Unless [Display]
// FULLSCREEN is set, it is an ordinary window of [Display] WIDTH x HEIGHT
// instead. The game draws at 1360x768 whatever its window's size (the
// picture was in a corner of a larger one): it is told its window is that
// size, and its frame is scaled into the window at each swap (scaleFrame).

#define FRAME_WIDTH 1360
#define FRAME_HEIGHT 768

// The game opens ":0.0" whatever $DISPLAY says: it gets the display the
// loader is run on (a virtual one in tests).
static Display *(*realOpenDisplay)(const char *);

__attribute__((force_align_arg_pointer)) static Display *openDisplay(const char *name)
{
    return realOpenDisplay(NULL);
}

static Window (*realCreateWindow)(Display *, Window, int, int, unsigned, unsigned, unsigned, int, unsigned, Visual *,
                                  unsigned long, XSetWindowAttributes *);
static int (*realMoveResizeWindow)(Display *, Window, int, int, unsigned, unsigned);
static Window gameWindow;
static int scaleTrace; // WANGAN_SCALE_TRACE: the window's and the frame's sizes
static const char *windowTitle = "Wangan Midnight Maximum Tune 4";

static void windowSize(unsigned *width, unsigned *height)
{
    int w = getConfig()->width, h = getConfig()->height;
    *width = w > 0 ? w : FRAME_WIDTH;
    *height = h > 0 ? h : FRAME_HEIGHT;
}

__attribute__((force_align_arg_pointer)) static Window createWindow(Display *dpy, Window parent, int x, int y,
                                                                    unsigned width, unsigned height, unsigned border,
                                                                    int depth, unsigned cls, Visual *visual,
                                                                    unsigned long mask,
                                                                    XSetWindowAttributes *attributes)
{
    int topLevel = parent == DefaultRootWindow(dpy);

    // (full screen: the screen's size, [Display] WIDTH x HEIGHT being it,
    // the game told 1360x768; its frame scaled into it at each swap)
    if (topLevel)
        windowSize(&width, &height);
    if (topLevel && !getConfig()->fullscreen)
    {
#ifndef _WIN32 // (no window manager there; the fake XSetWindowAttributes has no such field)
        if (attributes)
            attributes->override_redirect = False;
#endif
        mask &= ~CWOverrideRedirect;
    }
    Window window = realCreateWindow(dpy, parent, x, y, width, height, border, depth, cls, visual, mask, attributes);
    if (scaleTrace && topLevel)
        fprintf(stderr, "Wangan scale: window %#lx %ux%u depth %d\n", (unsigned long)window, width, height, depth);
    if (window && topLevel)
    {
        // This process's window, for the loader's quit watch (Esc).
        long pid = getpid();
        XChangeProperty(dpy, window, XInternAtom(dpy, "_NET_WM_PID", False), XA_CARDINAL, 32, PropModeReplace,
                        (unsigned char *)&pid, 1);
        XStoreName(dpy, window, windowTitle);
        gameWindow = window;
    }
    return window;
}

__attribute__((force_align_arg_pointer)) static int moveResizeWindow(Display *dpy, Window window, int x, int y,
                                                                     unsigned width, unsigned height)
{
    if (window == gameWindow)
    {
        windowSize(&width, &height);
        return XResizeWindow(dpy, window, width, height);
    }
    return realMoveResizeWindow(dpy, window, x, y, width, height);
}

// The size it renders at comes from the root window's attributes: its
// frame's, its window scaled at each swap (full screen too). On Windows: it draws
// into the loader's 1360x768 frame (frameFboMake), in full screen too (told
// the screen's size, it put its picture at the top left of a window that
// tall: in the frame, its bottom in the middle and its top cut off).
static Status (*realGetWindowAttributes)(Display *, Window, XWindowAttributes *);

__attribute__((force_align_arg_pointer)) static Status getWindowAttributes(Display *dpy, Window window,
                                                                           XWindowAttributes *attributes)
{
    Status status = realGetWindowAttributes(dpy, window, attributes);
    // (in full screen too: told the screen's size it still drew 1360x768,
    // in a corner of the screen, unscaled)
    if (status && attributes &&
        (window == DefaultRootWindow(dpy) || window == gameWindow))
    {
        attributes->width = FRAME_WIDTH;
        attributes->height = FRAME_HEIGHT;
    }
    return status;
}

// Its request to the window manager for full screen (_NET_WM_STATE), too.
static int (*realChangeProperty)(Display *, Window, Atom, Atom, int, int, const unsigned char *, int);

__attribute__((force_align_arg_pointer)) static int changeProperty(Display *dpy, Window window, Atom property,
                                                                   Atom type, int format, int mode,
                                                                   const unsigned char *data, int elements)
{
    if (window == gameWindow && !getConfig()->fullscreen && property == XInternAtom(dpy, "_NET_WM_STATE", False))
        return 1;
    return realChangeProperty(dpy, window, property, type, format, mode, data, elements);
}

// ---------------------------------------------------------------------------
// The frame pacing: the game waits for each vertical retrace with
// GLX_SGI_video_sync (got through glXGetProcAddress). Mesa's, on XWayland,
// blocks for good while the window is not being presented (behind another):
// the game stopped there. A 60 Hz clock of the loader's instead (the
// cabinet's monitor's rate, whatever the host's).

#define FRAME_RATE 60.0

// The clock in frames (doubles: the loader has no 64-bit division).
static double nowFrames(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (ts.tv_sec + ts.tv_nsec / 1e9) * FRAME_RATE;
}

__attribute__((force_align_arg_pointer)) static int getVideoSync(unsigned *count)
{
    if (count)
        *count = (unsigned)nowFrames();
    return 0;
}

__attribute__((force_align_arg_pointer)) static int waitVideoSync(int divisor, int remainder, unsigned *count)
{
    unsigned frame = (unsigned)nowFrames() + 1;

    if (divisor > 1)
        while (frame % (unsigned)divisor != (unsigned)remainder % (unsigned)divisor)
            frame++;
    double until = frame / FRAME_RATE;
    struct timespec ts = {(time_t)until, (long)((until - (time_t)until) * 1e9)};
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) != 0)
        ;
    if (count)
        *count = frame;
    return 0;
}

// NV_fence, which the game syncs its texture uploads with (its 2D layouts
// and menus came out as stale pieces of earlier frames): a driver without it
// (Mesa) gives functions that do nothing, a fence never completing. The
// loader's emulation on sync objects instead (graphics/shaderPatches.c),
// under a lock: the game's threads share it.
#define GL_FENCE_STATUS_NV 0x84F3
#define GL_FENCE_CONDITION_NV 0x84F4
#define GL_ALL_COMPLETED_NV 0x84F2

static pthread_mutex_t fenceLock = PTHREAD_MUTEX_INITIALIZER;

__attribute__((force_align_arg_pointer)) static void genFences(GLsizei n, GLuint *fences)
{
    pthread_mutex_lock(&fenceLock);
    bridgeglGenFencesNV(n, fences);
    pthread_mutex_unlock(&fenceLock);
}

__attribute__((force_align_arg_pointer)) static void deleteFences(GLsizei n, const GLuint *fences)
{
    pthread_mutex_lock(&fenceLock);
    bridgeglDeleteFencesNV(n, fences);
    pthread_mutex_unlock(&fenceLock);
}

__attribute__((force_align_arg_pointer)) static void setFence(GLuint fence, GLenum condition)
{
    pthread_mutex_lock(&fenceLock);
    bridgeglSetFenceNV(fence, condition);
    pthread_mutex_unlock(&fenceLock);
}

__attribute__((force_align_arg_pointer)) static GLboolean testFence(GLuint fence)
{
    pthread_mutex_lock(&fenceLock);
    GLboolean done = bridgeglTestFenceNV(fence);
    pthread_mutex_unlock(&fenceLock);
    return done;
}

__attribute__((force_align_arg_pointer)) static void finishFence(GLuint fence)
{
    pthread_mutex_lock(&fenceLock);
    bridgeglFinishFenceNV(fence);
    pthread_mutex_unlock(&fenceLock);
}

__attribute__((force_align_arg_pointer)) static GLboolean isFence(GLuint fence)
{
    pthread_mutex_lock(&fenceLock);
    GLboolean is = bridgeglIsFenceNV(fence);
    pthread_mutex_unlock(&fenceLock);
    return is;
}

__attribute__((force_align_arg_pointer)) static void getFenceiv(GLuint fence, GLenum name, GLint *value)
{
    if (!value)
        return;
    if (name == GL_FENCE_STATUS_NV)
        *value = testFence(fence);
    else if (name == GL_FENCE_CONDITION_NV)
        *value = GL_ALL_COMPLETED_NV;
}

static const struct
{
    const char *name;
    void *function;
} fenceFunctions[] = {
    {"glGenFencesNV", (void *)genFences},   {"glDeleteFencesNV", (void *)deleteFences},
    {"glSetFenceNV", (void *)setFence},     {"glTestFenceNV", (void *)testFence},
    {"glFinishFenceNV", (void *)finishFence}, {"glIsFenceNV", (void *)isFence},
    {"glGetFenceivNV", (void *)getFenceiv},
};

// NV_framebuffer_multisample_coverage (CSAA), which 5DX+ makes some of its
// offscreen buffers with: NVIDIA's only, NULL on Mesa (the garage's car then
// drawn without its depth buffer, seen through itself). Its color samples
// through the standard multisampled storage.
typedef void (*RenderbufferStorageMultisampleFn)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
static RenderbufferStorageMultisampleFn realStorageMultisample;
static int scaleTraceGl;

__attribute__((force_align_arg_pointer)) static void storageMultisampleCoverage(GLenum target, GLsizei coverage,
                                                                                GLsizei color, GLenum format,
                                                                                GLsizei width, GLsizei height)
{
    if (scaleTraceGl)
        fprintf(stderr, "Wangan GL: RenderbufferStorageMultisampleCoverageNV(%d coverage, %d color, %#x, %dx%d)\n",
                (int)coverage, (int)color, format, (int)width, (int)height);
    realStorageMultisample(target, color, format, width, height);
}

// NV_depth_buffer_float's double entry points (glClearDepthdNV,
// glDepthRangedNV), which 5DX+ sets its depth with: Mesa has no such
// extension and hands out functions doing nothing (the garage's car drawn
// against a depth never set, seen through itself). The standard calls, the
// values clamped to their range.
static double clampDepth(double v)
{
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

__attribute__((force_align_arg_pointer)) static void clearDepthd(double depth)
{
    static int logged;
    if (scaleTraceGl && logged++ < 5)
        fprintf(stderr, "Wangan GL: glClearDepthdNV(%g)\n", depth);
    glad_glClearDepth(clampDepth(depth));
}

__attribute__((force_align_arg_pointer)) static void depthRanged(double nearValue, double farValue)
{
    static int logged;
    if (scaleTraceGl && logged++ < 5)
        fprintf(stderr, "Wangan GL: glDepthRangedNV(%g, %g)\n", nearValue, farValue);
    glad_glDepthRange(clampDepth(nearValue), clampDepth(farValue));
}

#ifdef _WIN32
// (the frame on Windows: see frameFboMake)
static void (*realBindFramebufferEXT)(GLenum, GLuint);
static void (*realDrawBuffers)(GLsizei, const GLenum *);
static void bindFramebufferEXT(GLenum target, GLuint framebuffer);
static void drawBuffers(GLsizei n, const GLenum *buffers);
static void frameToWindow(void);
static void frameRebind(void);
static void frameBind(void);
#endif

static void *(*realGetProcAddress)(const char *);

__attribute__((force_align_arg_pointer)) static void *getProcAddress(const char *name)
{
    if (name && !GLAD_GL_NV_depth_buffer_float && !strcmp(name, "glClearDepthdNV"))
        return (void *)clearDepthd;
    if (name && !GLAD_GL_NV_depth_buffer_float && !strcmp(name, "glDepthRangedNV"))
        return (void *)depthRanged;
    if (name && !strcmp(name, "glRenderbufferStorageMultisampleCoverageNV"))
    {
        void *own = realGetProcAddress(name);
        if (own && GLAD_GL_NV_framebuffer_multisample_coverage)
            return own;
        realStorageMultisample = (RenderbufferStorageMultisampleFn)realGetProcAddress("glRenderbufferStorageMultisampleEXT");
        if (!realStorageMultisample)
            realStorageMultisample = (RenderbufferStorageMultisampleFn)realGetProcAddress("glRenderbufferStorageMultisample");
        return realStorageMultisample ? (void *)storageMultisampleCoverage : NULL;
    }
#ifdef _WIN32
    if (name && !strcmp(name, "glBindFramebufferEXT"))
    {
        *(void **)&realBindFramebufferEXT = realGetProcAddress(name);
        return realBindFramebufferEXT ? (void *)bindFramebufferEXT : NULL;
    }
    if (name && (!strcmp(name, "glDrawBuffers") || !strcmp(name, "glDrawBuffersARB")))
    {
        *(void **)&realDrawBuffers = realGetProcAddress(name);
        return realDrawBuffers ? (void *)drawBuffers : NULL;
    }
#endif
    if (name && !strcmp(name, "glXGetVideoSyncSGI"))
        return (void *)getVideoSync;
    if (name && !strcmp(name, "glXWaitVideoSyncSGI"))
        return (void *)waitVideoSync;
    for (size_t i = 0; name && !GLAD_GL_NV_fence && i < sizeof(fenceFunctions) / sizeof(fenceFunctions[0]); i++)
        if (!strcmp(name, fenceFunctions[i].name))
            return fenceFunctions[i].function;
    return realGetProcAddress(name);
}

// ---------------------------------------------------------------------------
// The cabinet LAN (multicast 225.0.0.1, the terminal's and other cabinets'
// announcements): kept on the loopback interface, where the loader's
// terminal sends. The game joins the group on the default interface, where a
// firewall drops the looped datagrams (and the LAN would reach the network):
// its sockets join on loopback too and send there.

static int (*realSetsockopt)(int, int, int, const void *, socklen_t);

// The game's (Linux) option values, which the import's target takes too
// (the Windows network bridge translates them).
#ifdef _WIN32
#define GAME_IP_MULTICAST_IF 32
#define GAME_IP_MULTICAST_LOOP 34
#define GAME_IP_ADD_MEMBERSHIP 35
#else
#define GAME_IP_MULTICAST_IF IP_MULTICAST_IF
#define GAME_IP_MULTICAST_LOOP IP_MULTICAST_LOOP
#define GAME_IP_ADD_MEMBERSHIP IP_ADD_MEMBERSHIP
#endif

__attribute__((force_align_arg_pointer)) static int gameSetsockopt(int fd, int level, int name, const void *value,
                                                                   socklen_t length)
{
    int result = realSetsockopt(fd, level, name, value, length);

    if (result == 0 && level == IPPROTO_IP && name == GAME_IP_ADD_MEMBERSHIP && value && length >= (socklen_t)sizeof(struct ip_mreq))
    {
        struct ip_mreq request = *(const struct ip_mreq *)value;
        struct in_addr loopback;
        loopback.s_addr = htonl(INADDR_LOOPBACK);
        unsigned char one = 1;
        if (request.imr_interface.s_addr != loopback.s_addr)
        {
            request.imr_interface = loopback;
            realSetsockopt(fd, IPPROTO_IP, GAME_IP_ADD_MEMBERSHIP, &request, sizeof(request));
        }
        realSetsockopt(fd, IPPROTO_IP, GAME_IP_MULTICAST_IF, &loopback, sizeof(loopback));
        realSetsockopt(fd, IPPROTO_IP, GAME_IP_MULTICAST_LOOP, &one, sizeof(one));
    }
    return result;
}

// On loopback every announcement comes from 127.0.0.1, while the cabinet
// tells its peers apart by address and recognises its own datagram by its
// eth0's (192.168.92.11, see interfaceUpdate): the source the game reads is
// that of the sender's PCB (the packet's second byte) on that network,
// 192.168.92.11 + id (the terminal, 4: .15).
#define LAN_PORT 50765
#ifdef _WIN32
int bridgeIsLocalAddress(uint32_t address);
#endif

static void lanSource(struct sockaddr_in *from, const uint8_t *data, ssize_t n)
{
    // WMMT4's group 1 from the LAN's port; 5DX+'s group 2, its terminal sending
    // from 127.0.0.4 (namcoEs1Wmmt5.c).
    if (!from || n < 2 || from->sin_family != AF_INET)
        return;
#ifdef _WIN32
    // Windows gives the loopback's multicast the host's own address as its
    // source (5DX+'s own announcements came back from 192.168.178.30: a
    // stranger, nobody joined, its attract never started): one of the
    // host's addresses is the loopback's too.
    if ((ntohl(from->sin_addr.s_addr) >> 24) != 127 && !bridgeIsLocalAddress(from->sin_addr.s_addr))
        return;
#else
    if ((ntohl(from->sin_addr.s_addr) >> 24) != 127)
        return;
#endif
    if (!(data[0] == 1 && from->sin_port == htons(LAN_PORT)) && data[0] != 2)
        return;
    from->sin_addr.s_addr = htonl(0xc0a85c0b + data[1]); // 192.168.92.11 + PCB id
}

static ssize_t (*realRecvfrom)(int, void *, size_t, int, struct sockaddr *, socklen_t *);
static ssize_t (*realRecvmsg)(int, struct msghdr *, int);

__attribute__((force_align_arg_pointer)) static ssize_t gameRecvmsg(int fd, struct msghdr *msg, int flags)
{
    ssize_t n = realRecvmsg(fd, msg, flags);
    if (n > 0 && msg && msg->msg_name && msg->msg_namelen >= (socklen_t)sizeof(struct sockaddr_in) && msg->msg_iovlen > 0)
        lanSource(msg->msg_name, msg->msg_iov[0].iov_base,
                  n < (ssize_t)msg->msg_iov[0].iov_len ? n : (ssize_t)msg->msg_iov[0].iov_len);
    return n;
}

__attribute__((force_align_arg_pointer)) static ssize_t gameRecvfrom(int fd, void *buffer, size_t size, int flags,
                                                                     struct sockaddr *from, socklen_t *length)
{
    ssize_t n = realRecvfrom(fd, buffer, size, flags, from, length);
    if (n > 0 && from && length && *length >= (socklen_t)sizeof(struct sockaddr_in))
        lanSource((struct sockaddr_in *)from, buffer, n);
    return n;
}

// ---------------------------------------------------------------------------
// The frame scaled into the window. The game draws its 1360x768 frame in the
// bottom left corner of the window's back buffer, from several contexts (an
// offscreen framebuffer standing for the window's would only be one
// context's): before each swap, that corner is copied to a texture and drawn
// over the whole window, letterboxed unless [Display] KEEP_ASPECT_RATIO is
// off. The window is multisampled (the cabinet's visual): no blits to or
// from it, a copy and a quad of the fixed pipeline, the game's state put
// back after. After the swap the frame goes back to the corner at its own
// size: the game's transitions copy its previous frame from the back buffer
// (the screens flying away), which would otherwise be the scaled one (a
// zoomed part of it, then copies of copies).

static GLXContext frameContext;
static GLuint frameTexture;

// The frame copied from the corner, the window cleared, the frame drawn at
// x, y, w x h; restoring, the last copy drawn back as it is.
static void drawFrame(int x, int y, int w, int h, int restore)
{
    GLXContext current = glXGetCurrentContext();
    if (restore && (current != frameContext || !frameTexture))
        return;
    GLint draw, read, program = 0, activeTexture = GL_TEXTURE0, bound = 0;
    glad_glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
    glad_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    glad_glPushAttrib(GL_ALL_ATTRIB_BITS);
    glad_glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (glad_glUseProgram)
    {
        glad_glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glad_glUseProgram(0);
    }
    if (glad_glActiveTexture)
    {
        glad_glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
        for (int unit = 3; unit >= 0; unit--)
        {
            glad_glActiveTexture(GL_TEXTURE0 + unit);
            glad_glDisable(GL_TEXTURE_2D);
        }
    }
    // Its Cg programs (assembly) and the targets taking precedence over 2D.
    if (GLAD_GL_ARB_vertex_program)
        glad_glDisable(GL_VERTEX_PROGRAM_ARB);
    if (GLAD_GL_ARB_fragment_program)
        glad_glDisable(GL_FRAGMENT_PROGRAM_ARB);
    if (GLAD_GL_NV_gpu_program4)
        glad_glDisable(GL_GEOMETRY_PROGRAM_NV);
    glad_glDisable(GL_TEXTURE_CUBE_MAP);
    glad_glDisable(GL_TEXTURE_3D);
    glad_glDisable(GL_TEXTURE_RECTANGLE);
    glad_glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);

    // The frame's texture, in the context that swaps.
    if (current != frameContext)
    {
        frameContext = current;
        glad_glGenTextures(1, &frameTexture);
        glad_glBindTexture(GL_TEXTURE_2D, frameTexture);
        glad_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, FRAME_WIDTH, FRAME_HEIGHT, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glad_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glad_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glad_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glad_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    else
        glad_glBindTexture(GL_TEXTURE_2D, frameTexture);
    glad_glDrawBuffer(GL_BACK);
    glad_glDisable(GL_SCISSOR_TEST);
    glad_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    if (!restore)
    {
        glad_glReadBuffer(GL_BACK);
        glad_glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, FRAME_WIDTH, FRAME_HEIGHT);
        glad_glClearColor(0.f, 0.f, 0.f, 1.f);
        glad_glClear(GL_COLOR_BUFFER_BIT);
    }
    glad_glMatrixMode(GL_TEXTURE);
    glad_glPushMatrix();
    glad_glLoadIdentity();
    glad_glMatrixMode(GL_PROJECTION);
    glad_glPushMatrix();
    glad_glLoadIdentity();
    glad_glMatrixMode(GL_MODELVIEW);
    glad_glPushMatrix();
    glad_glLoadIdentity();
    glad_glViewport(x, y, w, h);
    glad_glDisable(GL_DEPTH_TEST);
    glad_glDisable(GL_STENCIL_TEST);
    glad_glDisable(GL_BLEND);
    glad_glDisable(GL_ALPHA_TEST);
    glad_glDisable(GL_CULL_FACE);
    glad_glDisable(GL_LIGHTING);
    glad_glDisable(GL_FOG);
    glad_glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glad_glEnable(GL_TEXTURE_2D);
    glad_glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glad_glColor4f(1.f, 1.f, 1.f, 1.f);
    glad_glBegin(GL_QUADS);
    glad_glTexCoord2f(0.f, 0.f);
    glad_glVertex2f(-1.f, -1.f);
    glad_glTexCoord2f(1.f, 0.f);
    glad_glVertex2f(1.f, -1.f);
    glad_glTexCoord2f(1.f, 1.f);
    glad_glVertex2f(1.f, 1.f);
    glad_glTexCoord2f(0.f, 1.f);
    glad_glVertex2f(-1.f, 1.f);
    glad_glEnd();

    glad_glMatrixMode(GL_MODELVIEW);
    glad_glPopMatrix();
    glad_glMatrixMode(GL_PROJECTION);
    glad_glPopMatrix();
    glad_glMatrixMode(GL_TEXTURE);
    glad_glPopMatrix();
    glad_glBindTexture(GL_TEXTURE_2D, (GLuint)bound);
    if (glad_glActiveTexture)
        glad_glActiveTexture((GLenum)activeTexture);
    if (glad_glUseProgram)
        glad_glUseProgram((GLuint)program);
    glad_glPopAttrib();
    glad_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)draw);
    glad_glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)read);
}

// The window's size, read on a connection of the loader's own by a thread of
// its own (the GLX query can lag a resize behind; an X request on the game's
// connection from its render thread, while its main thread uses it too,
// broke the protocol now and then: a BadPixmap, Xlib's exit, the game's
// heap freed under its threads).
static volatile unsigned windowWidth, windowHeight;

static void *windowSizeThread(void *arg)
{
    (void)arg;
    Display *(*openDisplay)(const char *) = (Display * (*)(const char *)) dlsym(RTLD_NEXT, "XOpenDisplay");
    Display *dpy = openDisplay ? openDisplay(NULL) : NULL;
    if (!dpy)
        return NULL;
    for (;;)
    {
        XWindowAttributes a;
        Window w = gameWindow;
        if (w && realGetWindowAttributes(dpy, w, &a))
        {
            windowWidth = (unsigned)a.width;
            windowHeight = (unsigned)a.height;
        }
        usleep(200000);
    }
    return NULL;
}

static void drawableSize(Display *dpy, GLXDrawable drawable, unsigned *width, unsigned *height)
{
    static int started;
    *width = *height = 0;
    if (!started)
    {
        pthread_t thread;
        started = 1;
        if (pthread_create(&thread, NULL, windowSizeThread, NULL) == 0)
            pthread_detach(thread);
    }
    if (drawable == gameWindow && windowWidth && windowHeight)
    {
        *width = windowWidth;
        *height = windowHeight;
        return;
    }
    glXQueryDrawable(dpy, drawable, GLX_WIDTH, width);
    glXQueryDrawable(dpy, drawable, GLX_HEIGHT, height);
}

// Before the swap; 1 when the frame was scaled.
static int scaleFrame(Display *dpy, GLXDrawable drawable)
{
    unsigned width = 0, height = 0;

    if (!glXGetCurrentContext() || !glad_glCopyTexSubImage2D || !glad_glBindFramebuffer)
        return 0;
    drawableSize(dpy, drawable, &width, &height);
    if (scaleTrace)
    {
        static unsigned lastW, lastH;
        if (width != lastW || height != lastH)
            fprintf(stderr, "Wangan scale: drawable %#lx (game window %#lx) %ux%u\n", (unsigned long)drawable,
                    (unsigned long)gameWindow, width, height);
        lastW = width;
        lastH = height;
    }
    if (!width || !height || (width == FRAME_WIDTH && height == FRAME_HEIGHT))
        return 0;

    int x = 0, y = 0, w = (int)width, h = (int)height;
    if (getConfig()->keepAspectRatio)
    {
        if ((long)w * FRAME_HEIGHT > (long)h * FRAME_WIDTH)
            w = (int)((long)h * FRAME_WIDTH / FRAME_HEIGHT);
        else
            h = (int)((long)w * FRAME_HEIGHT / FRAME_WIDTH);
        x = ((int)width - w) / 2;
        y = ((int)height - h) / 2;
    }
    drawFrame(x, y, w, h, 0);
    return 1;
}

// ---------------------------------------------------------------------------
// WMMT4_SHOT=<directory> (debugging): a frame every 4 s (WMMT4_SHOT_PERIOD,
// 0 for none) saved there as a PPM, read back before the swap (a capture of
// the window comes out black); touching <directory>/grab saves the next one
// as grab.ppm.

static const char *shotDir;
static int shotPeriod = 4; // WMMT4_SHOT_PERIOD, 0: on request only

static void shot(Display *dpy, GLXDrawable drawable)
{
    static double next;
    static int count;
    double now = nowFrames() / FRAME_RATE;
    unsigned width = 0, height = 0;

    char path[512];
    snprintf(path, sizeof(path), "%s/grab", shotDir);
    int grab = access(path, F_OK) == 0;
    if (grab)
        unlink(path);
    if ((grab || (shotPeriod && now >= next)) && glad_glReadPixels)
    {
        next = now + shotPeriod;
        glXQueryDrawable(dpy, drawable, GLX_WIDTH, &width);
        glXQueryDrawable(dpy, drawable, GLX_HEIGHT, &height);
        unsigned char *pixels = width && height ? malloc((size_t)width * height * 3) : NULL;
        if (grab)
            snprintf(path, sizeof(path), "%s/grab.ppm", shotDir);
        else
            snprintf(path, sizeof(path), "%s/wmmt4_%03d.ppm", shotDir, count++);
        FILE *f = pixels ? fopen(path, "wb") : NULL;
        if (f)
        {
            glad_glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glad_glReadBuffer(GL_BACK);
            glad_glReadPixels(0, 0, width, height, GL_RGB, GL_UNSIGNED_BYTE, pixels);
            fprintf(f, "P6\n%u %u\n255\n", width, height);
            for (unsigned y = height; y-- > 0;)
                fwrite(pixels + (size_t)y * width * 3, 1, (size_t)width * 3, f);
            fclose(f);
        }
        free(pixels);
    }
}

static void (*realSwapBuffers)(Display *, GLXDrawable);


__attribute__((force_align_arg_pointer)) static void swapBuffers(Display *dpy, GLXDrawable drawable)
{

#ifdef _WIN32
    // (Windows: the game draws into the loader's frame, scaled into the
    // window at the bridge's swap as the other ES1 games': the window's own
    // buffer, read here, holds nothing.)
    int scaled = 0;
    (void)scaleFrame;
#else
    // (its full-screen window too: the screen's size)
    int scaled = scaleFrame(dpy, drawable);
#endif
#ifdef _WIN32
    glad_glFlush();
    frameToWindow();
#endif
    if (shotDir)
        shot(dpy, drawable);
    realSwapBuffers(dpy, drawable);
    if (scaled)
        drawFrame(0, 0, FRAME_WIDTH, FRAME_HEIGHT, 1);
#ifdef _WIN32
    frameRebind();
#endif
}

// ---------------------------------------------------------------------------
// The network checks' commands (run as root, not here): the link is up and
// the shop's router answers one hop away, else the game stays offline
// ("cable/gateway is unknown").

const char *namcoEs1Wmmt4CommandOutput(const char *command)
{
    if (strstr(command, "ethtool"))
        return "Settings for eth0:\n\tSpeed: 100Mb/s\n\tDuplex: Full\n\tLink detected: yes\n";
    if (strstr(command, "traceroute"))
    {
        static char hop[128];
        const char *target = strstr(command, "-m 99 ");
        unsigned a, b, c, d;
        if (!target || sscanf(target + 6, "%u.%u.%u.%u", &a, &b, &c, &d) != 4)
            return NULL;
        snprintf(hop, sizeof(hop), " 1  %u.%u.%u.%u  0.215 ms  0.180 ms  0.172 ms\n", a, b, c, d);
        return hop;
    }
    return NULL;
}

// ---------------------------------------------------------------------------
// The panel (as the Pacloader fork maps it): the loader's player 1 buttons
// become the cabinet's switches. Button 1 is Enter, 2 view change (switch
// 9), 5 intrude (switch 10); 3 and 4 shift up and down a gear. The cabinet's
// shifter is an H pattern whose gears each close two switches: 5 the left
// column (1, 2), 6 the right one (5, 6), 3 the top row (1, 3, 5), 4 the
// bottom one (2, 4, 6); neutral closes none. It starts in neutral; shifting
// up first selects first, and down never goes below it. Switch 2 (a terminal
// cabinet) stays open.
// An H-pattern shifter: player 2's buttons 1 to 6 (PLAYER_2_BUTTON_1..6, a
// button per gear, no second player on these cabinets) put that gear in
// while held, neutral once released; shifting up or down afterwards goes on
// from where the lever left it. The N2 Wangan titles have the same switches
// (namcoEs1.c runs this for them too).

static const int gearButtons[6] = {BUTTON_1, BUTTON_2, BUTTON_3, BUTTON_4, BUTTON_5, BUTTON_6};

void namcoEs1Wmmt4Panel(JVSIO *io)
{
    static int gear, lastUp, lastDown, lever;
    int in = io->state.inputSwitch[PLAYER_1], held = 0;
    int up = (in & BUTTON_3) != 0, down = (in & BUTTON_4) != 0;

    for (int i = 0; i < 6 && !held; i++)
        if (io->state.inputSwitch[PLAYER_2] & gearButtons[i])
            held = i + 1;
    io->state.inputSwitch[PLAYER_2] &= ~(BUTTON_1 | BUTTON_2 | BUTTON_3 | BUTTON_4 | BUTTON_5 | BUTTON_6);
    if (held)
    {
        gear = held;
        lever = 1;
    }
    else if (lever)
    {
        gear = 0;
        lever = 0;
    }
    if (up && !lastUp && gear < 6)
        gear++;
    if (down && !lastDown && gear > 1)
        gear--;
    lastUp = up;
    lastDown = down;

    int out = in & ~(BUTTON_2 | BUTTON_3 | BUTTON_4 | BUTTON_5 | BUTTON_6 | BUTTON_7 | BUTTON_8 | BUTTON_9 | BUTTON_10);
    if (in & BUTTON_2)
        out |= BUTTON_9;
    if (in & BUTTON_5)
        out |= BUTTON_10;
    if (gear == 1 || gear == 2)
        out |= BUTTON_5;
    if (gear == 5 || gear == 6)
        out |= BUTTON_6;
    if (gear == 1 || gear == 3 || gear == 5)
        out |= BUTTON_3;
    if (gear == 2 || gear == 4 || gear == 6)
        out |= BUTTON_4;
    io->state.inputSwitch[PLAYER_1] = out;
}

// ---------------------------------------------------------------------------
// The steering wheel's force feedback, as the Pacloader fork takes it
// (es1Wmmt4Ffb.cpp): the game's force feedback object hands its output to
// its steering board driver once a frame (force, spring, damper and
// vibration, floats), which goes to the evdev wheel while the game has the
// motor powered. Its power on/off is the board's motor power too (the
// cabinet switches it through its I/O board: State_PowerOffWait fails with
// E2212 otherwise), and its self-check start completes the driver's check.
// The vibration is not played (no such effect on evdev here).
// NAMCO_FFB_TRACE set: the output on stderr every second.

typedef void (*FfbApply)(void *, float, float, float, float);
typedef void (*FfbPower)(void *, int);
typedef void (*FfbSelfCheck)(void *);

static FfbApply realFfbApply;
static FfbPower realFfbPowerOn, realFfbPowerOff;
static FfbSelfCheck realFfbSelfCheck;
static volatile int ffbPowered, ffbTrace;

static float clampUnit(float value)
{
    return value > 1.0f ? 1.0f : value < -1.0f ? -1.0f : value;
}

static void ffbOff(void)
{
    evdevFfbConstant(0);
    evdevFfbSpring(0);
    evdevFfbDamper(0);
}

__attribute__((force_align_arg_pointer)) static void ffbApply(void *object, float force, float spring, float damper,
                                                              float vibration)
{
    static unsigned frames;

    realFfbApply(object, force, spring, damper, vibration);
    if (ffbTrace && frames++ % 60 == 0)
        fprintf(stderr, "WMMT4 FFB: %s force %.3f spring %.3f damper %.3f vibration %.3f\n",
                ffbPowered ? "on" : "off", force, spring, damper, vibration);
    if (!ffbPowered)
        return;
    evdevFfbConstant(clampUnit(force));
    evdevFfbSpring(clampUnit(spring < 0 ? 0 : spring));
    evdevFfbDamper(clampUnit(damper < 0 ? 0 : damper));
}

__attribute__((force_align_arg_pointer)) static void ffbPowerOn(void *object, int running)
{
    namcoEs1KickbackReportMotorPower(1);
    realFfbPowerOn(object, running);
    ffbPowered = (running & 0xff) != 0;
}

__attribute__((force_align_arg_pointer)) static void ffbPowerOff(void *object, int running)
{
    namcoEs1KickbackReportMotorPower(0);
    realFfbPowerOff(object, running);
    ffbPowered = 0;
    ffbOff();
}

// The driver's check, completed as the board's own answer would (the
// fork's completeVirtualSelfCheck): its driver is at +4 in the object.
__attribute__((force_align_arg_pointer)) static void ffbSelfCheck(void *object)
{
    static const uint8_t completeEntry[] = {0x55, 0x89, 0xe5, 0x8b, 0x45, 0x08, 0xc6, 0x40, 0x40, 0x00};
    int (*complete)(void *) = (int (*)(void *))0x08366230;

    realFfbSelfCheck(object);
    if (object && *(void **)((uint8_t *)object + 4) &&
        !memcmp((const void *)(uintptr_t)0x08366230, completeEntry, sizeof(completeEntry)))
    {
        complete(*(void **)((uint8_t *)object + 4));
        ((uint8_t *)object)[0x50] = 0;
    }
    namcoEs1KickbackReportSelfCheck();
}

void namcoEs1HookOriginal(uint32_t address, const uint8_t *expected, size_t n, void *replacement, void *original)
{
    if (memcmp((const void *)(uintptr_t)address, expected, n) != 0)
    {
        log_error("Namco ES1: unexpected code at %#x, not hooked", address);
        return;
    }
    if (MH_CreateHook((void *)(uintptr_t)address, replacement, (void **)original) != MH_OK ||
        MH_EnableHook((void *)(uintptr_t)address) != MH_OK)
        log_error("Namco ES1: cannot hook %#x", address);
}

static void installFfb(void)
{
    static const uint8_t applyEntry[] = {0x55, 0x89, 0xe5, 0x8b, 0x45, 0x08, 0x8b, 0x40,
                                         0x04, 0x89, 0x45, 0x08, 0x5d, 0xe9};
    static const uint8_t powerEntry[] = {0x55, 0x89, 0xe5, 0x83, 0xec, 0x08, 0x0f, 0xb6,
                                         0x45, 0x0c, 0x89, 0x45, 0x0c, 0x8b, 0x45, 0x08};
    static const uint8_t selfCheckEntry[] = {0x55, 0x89, 0xe5, 0x83, 0xec, 0x08, 0x8b, 0x45,
                                             0x08, 0xc6, 0x40, 0x50, 0x01, 0x8b, 0x40, 0x04};

    ffbTrace = getenv("NAMCO_FFB_TRACE") != NULL;
    MH_Initialize(); // already done is fine
    namcoEs1HookOriginal(0x08366e30, applyEntry, sizeof(applyEntry), (void *)ffbApply, &realFfbApply);
    namcoEs1HookOriginal(0x08367aa0, powerEntry, sizeof(powerEntry), (void *)ffbPowerOn, &realFfbPowerOn);
    namcoEs1HookOriginal(0x08367ac0, powerEntry, sizeof(powerEntry), (void *)ffbPowerOff, &realFfbPowerOff);
    namcoEs1HookOriginal(0x08367ee0, selfCheckEntry, sizeof(selfCheckEntry), (void *)ffbSelfCheck, &realFfbSelfCheck);
    evdevFfbOpen("WMMT4");
}

// ---------------------------------------------------------------------------
// The test menu's settings (save/setting00/Setting.lua, a checksummed file):
// with the loader's server the cabinet is not in offline mode (mOfflineMode,
// set in the dump) and has its card reader (mIcCardRw). They are read, with
// the other yes/no settings, by two readers of the game's (one per copy of
// the file), which store a byte: called, then the byte set for those two.

typedef void (*SettingRead)(void *, uint8_t *, const char *);

static void settingOverride(const char *key, uint8_t *setting)
{
    if (!key || !setting)
        return;
    if (!strcmp(key, "mOfflineMode"))
        *setting = 0;
    else if (!strcmp(key, "mIcCardRw"))
        *setting = 1;
}

static SettingRead realReadSetting1, realReadSetting2;

__attribute__((force_align_arg_pointer)) static void readSetting1(void *self, uint8_t *setting, const char *key)
{
    realReadSetting1(self, setting, key);
    settingOverride(key, setting);
}

__attribute__((force_align_arg_pointer)) static void readSetting2(void *self, uint8_t *setting, const char *key)
{
    realReadSetting2(self, setting, key);
    settingOverride(key, setting);
}

static void installSettings(void);

// Sys::Network::SetOfflineMode(int), which the game calls with that
// setting: online with the loader's server.
static void (*realSetOffline)(int);

__attribute__((force_align_arg_pointer)) static void setOffline(int offline)
{
    realSetOffline(getConfig()->wmmt4Server ? 0 : offline);
}

static void installSettings(void)
{
    static const uint8_t entry[] = {0x55, 0x89, 0xe5, 0x57, 0x56};
    namcoEs1HookOriginal(0x08144b90, entry, sizeof(entry), (void *)readSetting1, &realReadSetting1);
    namcoEs1HookOriginal(0x08144600, entry, sizeof(entry), (void *)readSetting2, &realReadSetting2);
}

// ---------------------------------------------------------------------------
// The GL configs. The cabinet's visual asks 4x multisampling: on Mesa,
// 5DX+'s contexts made multisampled crashed while loading; there they are
// single-sampled (NVIDIA keeps the cabinet's).

static int singleSampled(void)
{
    static int answer = -1;
    if (answer < 0)
        answer = access("/proc/driver/nvidia", F_OK) != 0;
    return answer;
}

// The attributes without GLX_SAMPLE_BUFFERS / GLX_SAMPLES (pairs; the
// visual's booleans have no value).
static const int *withoutSamples(const int *list, int *out, int size, int visualStyle)
{
    int n = 0;
    if (!list || !singleSampled())
        return list;
    for (int i = 0; list[i] != None && n < size - 3; i++)
    {
        int name = list[i];
        int boolean = visualStyle && (name == GLX_USE_GL || name == GLX_RGBA || name == GLX_DOUBLEBUFFER ||
                                      name == GLX_STEREO);
        if (name != GLX_SAMPLE_BUFFERS && name != GLX_SAMPLES)
        {
            out[n++] = name;
            if (!boolean)
                out[n++] = list[i + 1];
        }
        if (!boolean)
            i++;
    }
    out[n] = None;
    return out;
}

// The visual the game's window is made with (glXChooseVisual's answer), and
// its config.
static VisualID windowVisual;

__attribute__((force_align_arg_pointer)) static XVisualInfo *chooseVisual(Display *dpy, int screen, int *list)
{
    // The loader's own (graphics/glxBridge.c: without the aux and accumulation
    // buffers Mesa lacks).
    int reduced[128];
    XVisualInfo *v = glXChooseVisual(dpy, screen, (int *)withoutSamples(list, reduced, 128, 1));
    if (v)
        windowVisual = v->visualid;
    return v;
}

__attribute__((force_align_arg_pointer)) static GLXFBConfig *chooseFBConfig(Display *dpy, int screen, const int *list,
                                                                           int *n)
{
    int reduced[128];
    GLXFBConfig *c = glXChooseFBConfig(dpy, screen, withoutSamples(list, reduced, 128, 0), n);
    if (scaleTrace && c && n && *n > 0)
    {
        int db = 0, depth = 0, stencil = 0, samples = 0;
        glXGetFBConfigAttrib(dpy, c[0], GLX_DOUBLEBUFFER, &db);
        glXGetFBConfigAttrib(dpy, c[0], GLX_DEPTH_SIZE, &depth);
        glXGetFBConfigAttrib(dpy, c[0], GLX_STENCIL_SIZE, &stencil);
        glXGetFBConfigAttrib(dpy, c[0], GLX_SAMPLES, &samples);
        fprintf(stderr, "Wangan scale: first of %d configs: double %d depth %d stencil %d samples %d\n", *n, db, depth,
                stencil, samples);
    }
    return c;
}

#ifdef _WIN32
// The frame on Windows: the game draws it on its render thread's context into
// the window's back buffer and swaps on another thread's (main, 0x8432a70).
// Under Wine each context has its own back buffer for the window: the swap
// showed one nothing drew into (black). The game's framebuffer 0 is instead
// one of the loader's (an EXT framebuffer: Mesa shares those within the share
// group, as the game's own), copied into the swapping context's back buffer at
// each swap.
#define WIN_GL_FRAMEBUFFER_EXT 0x8D40
#define WIN_GL_READ_FRAMEBUFFER 0x8CA8
#define WIN_GL_DRAW_FRAMEBUFFER 0x8CA9
#define WIN_GL_RENDERBUFFER_EXT 0x8D41
#define WIN_GL_COLOR_ATTACHMENT0 0x8CE0
#define WIN_GL_DEPTH_ATTACHMENT 0x8D00
#define WIN_GL_STENCIL_ATTACHMENT 0x8D20
#define WIN_GL_DEPTH24_STENCIL8 0x88F0

// Framebuffer objects are per context on NVIDIA's and AMD's drivers (Mesa
// shares EXT ones within the share group): each context has its own,
// attached to the same two renderbuffers (shared by all drivers). With one
// for all, the game's other contexts bound a name that is not a framebuffer
// there (GL_INVALID_FRAMEBUFFER_OPERATION on each draw, black picture).
#define FRAME_CONTEXTS 16
static GLuint frameColor, frameDepth;
static struct
{
    void *context;
    GLuint fbo;
} frameFbos[FRAME_CONTEXTS];
static unsigned frameWidth, frameHeight;
static void (*realReadBuffer)(GLenum);

// The current context's frame framebuffer (0: none yet, or no context).
static GLuint frameFboHere(void)
{
    void *context = (void *)glXGetCurrentContext();
    for (int i = 0; context && i < FRAME_CONTEXTS; i++)
        if (frameFbos[i].context == context)
            return frameFbos[i].fbo;
    return 0;
}
#define frameFbo frameFboHere()

static void frameFboMake(void)
{
    GLuint fbo;
    GLint drawFbo = 0, readFbo = 0, renderbuffer = 0;
    void *context = (void *)glXGetCurrentContext();
    int slot = -1;

    if (!context || frameFboHere() || !glad_glGenFramebuffersEXT || !glad_glGenRenderbuffersEXT)
        return;
    for (int i = 0; i < FRAME_CONTEXTS && slot < 0; i++)
        if (!frameFbos[i].context)
            slot = i;
    if (slot < 0)
        return;
    glad_glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo);
    glad_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFbo);
    glad_glGetIntegerv(GL_RENDERBUFFER_BINDING, &renderbuffer);
    if (!frameColor)
    {
        // (the game draws at 1360x768 whatever its window's size)
        frameWidth = FRAME_WIDTH;
        frameHeight = FRAME_HEIGHT;
        glad_glGenRenderbuffersEXT(1, &frameColor);
        glad_glBindRenderbufferEXT(WIN_GL_RENDERBUFFER_EXT, frameColor);
        glad_glRenderbufferStorageEXT(WIN_GL_RENDERBUFFER_EXT, GL_RGBA8, frameWidth, frameHeight);
        glad_glGenRenderbuffersEXT(1, &frameDepth);
        glad_glBindRenderbufferEXT(WIN_GL_RENDERBUFFER_EXT, frameDepth);
        glad_glRenderbufferStorageEXT(WIN_GL_RENDERBUFFER_EXT, WIN_GL_DEPTH24_STENCIL8, frameWidth, frameHeight);
    }
    glad_glGenFramebuffersEXT(1, &fbo);
    glad_glBindFramebufferEXT(WIN_GL_FRAMEBUFFER_EXT, fbo);
    glad_glFramebufferRenderbufferEXT(WIN_GL_FRAMEBUFFER_EXT, WIN_GL_COLOR_ATTACHMENT0, WIN_GL_RENDERBUFFER_EXT,
                                      frameColor);
    glad_glFramebufferRenderbufferEXT(WIN_GL_FRAMEBUFFER_EXT, WIN_GL_DEPTH_ATTACHMENT, WIN_GL_RENDERBUFFER_EXT,
                                      frameDepth);
    glad_glFramebufferRenderbufferEXT(WIN_GL_FRAMEBUFFER_EXT, WIN_GL_STENCIL_ATTACHMENT, WIN_GL_RENDERBUFFER_EXT,
                                      frameDepth);
    glad_glDrawBuffer(WIN_GL_COLOR_ATTACHMENT0);
    glad_glReadBuffer(WIN_GL_COLOR_ATTACHMENT0);
    if (slot == 0)
        glad_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    GLenum status = glad_glCheckFramebufferStatusEXT(WIN_GL_FRAMEBUFFER_EXT);
    glad_glBindRenderbufferEXT(WIN_GL_RENDERBUFFER_EXT, renderbuffer);
    glad_glBindFramebufferEXT(WIN_GL_DRAW_FRAMEBUFFER, drawFbo);
    glad_glBindFramebufferEXT(WIN_GL_READ_FRAMEBUFFER, readFbo);
    frameFbos[slot].fbo = fbo;
    frameFbos[slot].context = context;
    log_info("Wangan: the game's frame is framebuffer %u in context %p (%ux%u, status %#x)", fbo, context, frameWidth,
             frameHeight, status);
}

static GLuint frameTarget(GLuint framebuffer)
{
    return framebuffer == 0 && frameFbo ? frameFbo : framebuffer;
}

__attribute__((force_align_arg_pointer)) static void bindFramebufferEXT(GLenum target, GLuint framebuffer)
{
    realBindFramebufferEXT(target, frameTarget(framebuffer));
}

static int frameBound(GLenum binding)
{
    GLint fbo = 0;
    glad_glGetIntegerv(binding, &fbo);
    return frameFbo && (GLuint)fbo == frameFbo;
}

static GLenum frameBuffer(GLenum mode)
{
    return mode == GL_BACK || mode == GL_FRONT || mode == GL_BACK_LEFT || mode == GL_FRONT_LEFT ? WIN_GL_COLOR_ATTACHMENT0
                                                                                              : mode;
}

__attribute__((force_align_arg_pointer)) static void drawBuffers(GLsizei n, const GLenum *buffers)
{
    GLenum own[16];
    if (n > 0 && n <= 16 && buffers && frameBound(GL_DRAW_FRAMEBUFFER_BINDING))
    {
        for (GLsizei i = 0; i < n; i++)
            own[i] = frameBuffer(buffers[i]);
        buffers = own;
    }
    realDrawBuffers(n, buffers);
}

__attribute__((force_align_arg_pointer)) static void readBuffer(GLenum mode)
{
    if (frameBound(GL_READ_FRAMEBUFFER_BINDING))
        mode = frameBuffer(mode);
    realReadBuffer(mode);
}

// A context made current on the window: its framebuffer 0 is the frame.
static void frameBind(void)
{
    frameFboMake();
    if (!frameFbo)
        return;
    glad_glBindFramebufferEXT(WIN_GL_FRAMEBUFFER_EXT, frameFbo);
}

// At the swap, in the swapping context: the frame into its back buffer.
static void frameToWindow(void)
{
    GLboolean scissor = glad_glIsEnabled(GL_SCISSOR_TEST), mask[4];
    unsigned width, height;

    if (!frameFbo || !glad_glBlitFramebufferEXT)
        return;
    glad_glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    glad_glDisable(GL_SCISSOR_TEST);
    glad_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glad_glBindFramebufferEXT(WIN_GL_READ_FRAMEBUFFER, frameFbo);
    glad_glBindFramebufferEXT(WIN_GL_DRAW_FRAMEBUFFER, 0);
    glad_glDrawBuffer(GL_BACK);
    windowSize(&width, &height);
    glad_glBlitFramebufferEXT(0, 0, frameWidth, frameHeight, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    // (the bridge's swap reads the window's back buffer: left bound)
    glad_glColorMask(mask[0], mask[1], mask[2], mask[3]);
    if (scissor)
        glad_glEnable(GL_SCISSOR_TEST);
}

// After the swap: the frame again as the swapping context's framebuffer 0.
static void frameRebind(void)
{
    if (frameFbo)
        glad_glBindFramebufferEXT(WIN_GL_FRAMEBUFFER_EXT, frameFbo);
}
#endif



// The game's contexts. 5DX+ asks for any config (GLX_FBCONFIG_ID
// GLX_DONT_CARE) and makes its contexts with the first: on Mesa a
// single-buffered one, its contexts drawing into the window's front buffer,
// which Mesa shows as they flush (the frame never scaled, in a corner). It
// composes its frame from several contexts (its render and loading threads,
// all bound to the window): each draws into the window's back buffer, which
// the swap shows. (The window's double-buffered config for them instead
// broke Mesa's heap more often; only the render context on the back buffer
// left the frame black.) Known: on Mesa a boot in a few still crashes while
// loading (heap corruption, four threads on the window's buffers).
static Bool (*realMakeContextCurrent)(Display *, GLXDrawable, GLXDrawable, GLXContext);

__attribute__((force_align_arg_pointer)) static Bool makeContextCurrent(Display *dpy, GLXDrawable draw, GLXDrawable read,
                                                                     GLXContext c)
{
    Bool ok = realMakeContextCurrent(dpy, draw, read, c);
#ifdef _WIN32
    if (ok && c && draw != None)
        frameBind();
#endif
    if (ok && c && gameWindow && draw == gameWindow && glad_glDrawBuffer)
    {
        GLint drawBuffer = 0, fbo = 0;
        glad_glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbo);
        glad_glGetIntegerv(GL_DRAW_BUFFER, &drawBuffer);
        if (!fbo && (drawBuffer == GL_FRONT || drawBuffer == GL_FRONT_LEFT))
        {
            glad_glDrawBuffer(GL_BACK);
            glad_glReadBuffer(GL_BACK);
            if (scaleTrace)
                fprintf(stderr, "Wangan scale: context %p draws into the back buffer\n", (void *)c);
        }
    }
    return ok;
}

#ifdef _WIN32
// main() forks first (0x80612df) and runs the game in the parent; each frame
// it polls the child with waitpid(WNOHANG) and shuts the game down once that
// reports it gone (0x8061448). No fork on Windows: the loader's fake child
// (pid 1000) never exits.
__attribute__((force_align_arg_pointer)) static int winWaitpid(int pid, int *status, int options)
{
    (void)pid;
    if (status)
        *status = 0;
    if (options & 1) // WNOHANG
        return 0;
    errno = ECHILD;
    return -1;
}
#endif

#ifdef _WIN32
// The child is the system monitor's server: a singleton made then served
// (WMMT4's main at 0x806151c: 0x8284b30 then 0x8284e90; 5DX+'s at 0x805a496:
// 0x81ac8d0 then 0x81acbc0, after a thread watching its parent, not needed
// here), the game's client talking to it over the POSIX queues
// /Sys.Monitor.Command and /Sys.Monitor.Reply (network cable, date,
// shutdown...). Here it runs on a thread of the game's (its pthread_create:
// the game's TLS), on the memory as it is at the fork, before main made
// anything. Each game's two calls are checked where its child makes them.
typedef struct
{
    uintptr_t site; // the child's call of the constructor; the server's 8 bytes on
    uintptr_t make, serve;
} MonitorServer;

static const MonitorServer monitorServers[] = {
    {0x08061526, 0x08284b30, 0x08284e90}, // WMMT4
    {0x0805a496, 0x081ac8d0, 0x081acbc0}, // WMMT5DX+
};

static const MonitorServer *monitorServerHere(void)
{
    for (size_t i = 0; i < sizeof(monitorServers) / sizeof(monitorServers[0]); i++)
    {
        const MonitorServer *m = &monitorServers[i];
        const uint8_t *call = (const uint8_t *)m->site;
        // call make; mov %ebx,(%esp) (3 bytes); call serve
        if (call[0] == 0xe8 && m->site + 5 + *(const int32_t *)(call + 1) == m->make && call[8] == 0xe8 &&
            m->site + 13 + *(const int32_t *)(call + 9) == m->serve)
            return m;
    }
    return NULL;
}

__attribute__((force_align_arg_pointer)) static void *monitorServer(void *arg)
{
    const MonitorServer *m = arg;
    uint32_t holder[2] = {0, 0}; // (its shared_ptr)

    ((void (*)(void *))m->make)(holder);
    ((void (*)(void *))m->serve)(holder); // (returns: its own threads serve)
    log_info("Wangan: the monitor server is running");
    return NULL;
}

__attribute__((force_align_arg_pointer)) static int winFork(void)
{
    static int started;
    int (*createThread)(pthread_t *, const void *, void *(*)(void *), void *) =
        (int (*)(pthread_t *, const void *, void *(*)(void *), void *))loaderBridgedSymbol("pthread_create");
    const MonitorServer *m = monitorServerHere();
    pthread_t thread;

    if (!started && m && createThread && createThread(&thread, NULL, monitorServer, (void *)m) == 0)
        started = 1;
    if (!started)
        log_error("Wangan: the monitor server did not start");
    return 1000; // (the parent: the game)
}
#endif

// ---------------------------------------------------------------------------
// What the Wangan games share, at no address of theirs (WMMT4 and 5DX+): the
// display, frame pacing, GL fences and shaders, the cabinet LAN on loopback.
// title: the window's name (NULL: WMMT4's).

void namcoEs1Wangan(const char *title)
{
    // The game's threads share its X connection (its window and cursor on
    // the main one, GL contexts on its loaders): Xlib made thread-safe
    // before anything uses it (an X error now and then at startup, a
    // BadPixmap, then Xlib's exit under the running threads).
    XInitThreads();
    scaleTrace = getenv("WANGAN_SCALE_TRACE") != NULL;
    scaleTraceGl = scaleTrace;
    if (title)
        windowTitle = title;
    loadGlEntryPoints();
    *(void **)&realOpenDisplay = hookExecutableImport("XOpenDisplay", (void *)openDisplay);
#ifdef _WIN32
    hookExecutableImport("waitpid", (void *)winWaitpid);
    hookExecutableImport("fork", (void *)winFork);
    *(void **)&realReadBuffer = hookExecutableImport("glReadBuffer", (void *)readBuffer);
#endif
    hookExecutableImport("glXChooseVisual", (void *)chooseVisual);
    *(void **)&realMakeContextCurrent = hookExecutableImport("glXMakeContextCurrent", (void *)makeContextCurrent);
    hookExecutableImport("glXChooseFBConfig", (void *)chooseFBConfig);
    *(void **)&realCreateWindow = hookExecutableImport("XCreateWindow", (void *)createWindow);
    *(void **)&realSetsockopt = hookExecutableImport("setsockopt", (void *)gameSetsockopt);
    *(void **)&realRecvmsg = hookExecutableImport("recvmsg", (void *)gameRecvmsg);
    *(void **)&realRecvfrom = hookExecutableImport("recvfrom", (void *)gameRecvfrom);
    *(void **)&realGetProcAddress = hookExecutableImport("glXGetProcAddress", (void *)getProcAddress);
    *(void **)&realGetWindowAttributes = hookExecutableImport("XGetWindowAttributes", (void *)getWindowAttributes);
    if (getenv("WMMT4_SHOT_PERIOD"))
        shotPeriod = atoi(getenv("WMMT4_SHOT_PERIOD"));
    shotDir = getenv("WMMT4_SHOT");
    *(void **)&realSwapBuffers = hookExecutableImport("glXSwapBuffers", (void *)swapBuffers);
    *(void **)&realChangeProperty = hookExecutableImport("XChangeProperty", (void *)changeProperty);
    *(void **)&realMoveResizeWindow = hookExecutableImport("XMoveResizeWindow", (void *)moveResizeWindow);
    *(void **)&realGetLatestProfile = hookExecutableImport("cgGLGetLatestProfile", (void *)getLatestProfile);
    *(void **)&realCreateProgram = hookExecutableImport("cgCreateProgram", (void *)createProgram);
}

// ---------------------------------------------------------------------------

// Its own server (namcoEs1Wmmt4Rpc.c): the game server's RPCs and resources,
// behind ALL.Net and Mucha (namcoEs1Net.h).
static void wmmt4Requests(const char *host, const char *path, const uint8_t *body, size_t length,
                          NamcoEs1Response *response)
{
    (void)host;
    if (strstr(path, "/method/") || strstr(path, "/resource/"))
        wmmt4RpcHandle(path, body, length, response);
}

static const NamcoEs1NetGame wmmt4Net = {.handle = wmmt4Requests};

void namcoEs1Wmmt4Install(void)
{
    static const uint8_t haspEntry[] = {0x83, 0xec}; // sub $imm8,%esp
    static const uint8_t frameEntry[] = {0x55, 0x89, 0xe5}; // push %ebp; mov %esp,%ebp

    gameLog = getenv("NAMCO_GAME_LOG") != NULL;
    namcoEs1Wangan(NULL);
    haspImage();
    namcoEs1Detour(0x08921fd0, haspEntry, sizeof(haspEntry), haspLogin);
    namcoEs1Detour(0x08922070, haspEntry, sizeof(haspEntry), haspNothing);  // hasp_logout
    namcoEs1Detour(0x0892215c, haspEntry, sizeof(haspEntry), haspNothing);  // hasp_encrypt
    namcoEs1Detour(0x08922248, haspEntry, sizeof(haspEntry), haspNothing);  // hasp_decrypt
    namcoEs1Detour(0x08922f60, haspEntry, sizeof(haspEntry), haspGetSize);
    namcoEs1Detour(0x08922dc8, haspEntry, sizeof(haspEntry), haspRead);
    namcoEs1Detour(0x08922e94, haspEntry, sizeof(haspEntry), haspWrite);
    namcoEs1Detour(0x08390ba0, frameEntry, sizeof(frameEntry), jvioMonitor);
    namcoEs1Detour(0x089e5c80, frameEntry, sizeof(frameEntry), sendCommand);
    namcoEs1Detour(0x0809ddb0, frameEntry, sizeof(frameEntry), logMes);
    namcoEs1Detour(0x0821c920, (const uint8_t[]){0x55}, 1, addressChanged);
    namcoEs1Detour(0x0821d4f0, frameEntry, sizeof(frameEntry), interfaceUpdate);
    namcoEs1Detour(0x080aa7d0, frameEntry, sizeof(frameEntry), networkUpdateState);
    // The default ghosts (a ghost battle's opponents where the server gives
    // none) are read from the "JP" table, loaded only by the English and
    // Chinese locales (a Japanese server always gives them all): loaded
    // whatever the locale (je skipped; the file: fileFallbacks).
    namcoEs1Patch(0x08432bce, (const uint8_t[]){0x74, 0x15}, (const uint8_t[]){0x90, 0x90}, 2);
    MH_Initialize(); // already done is fine
    static const uint8_t setOfflineEntry[] = {0x55, 0x89, 0xe5, 0x83, 0xec, 0x08, 0xe8};
    namcoEs1HookOriginal(0x080a5f40, setOfflineEntry, sizeof(setOfflineEntry), (void *)setOffline, &realSetOffline);
    installFfb();
    if (getConfig()->wmmt4Server)
    {
        installSettings();
        namcoEs1NetInstall(&wmmt4Net);
        namcoEs1Wmmt4CardInstall();
    }
    namcoEs1Wmmt4StartTerminal(HASP_SERIAL);
    log_info("WMMT4: dongle serial %s", HASP_SERIAL);
}
