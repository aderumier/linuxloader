// Minimal display shim for Counter Strike NEO.
//
// Provides the symbols the engine needs that the standard libs don't have
// (SDL_ADM_GetDevice + the adm* API over GLX), and intercepts glXChooseFBConfig to
// relax the GL attribute matching so Mesa/GLX finds a visual.
//
// This is used INSTEAD of the full linuxloader.so when the goal is just to
// display the game (the full loader's libc interposers break the X11
// connection in the engine's SDL 1.2).
//
// Build: gcc -m32 -shared -fPIC -o libcsneo_display.so csneo_display.c -ldl -lGL -lX11
// (-lGL is load-bearing: it puts the system libGL in the global scope so the
// engine's gl* bind to it instead of the embedded NVIDIA driver.)

#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <GL/glx.h>
#include <stdlib.h>
#include <math.h>

// --- ADM (NVIDIA "Alchemy Display Manager") over GLX.
//
// engine_amd.so statically contains the cabinet's whole NVIDIA userspace GL
// driver (the _nv*adm functions, the gl* entry points in .writetext, the adm*
// API). The cabinet SDL had an ADM video driver; SDL_ADM_GetDevice handed the
// engine its device. Running that embedded driver on a PC is fatal: it builds
// an LDT entry (modify_ldt 666) and loads it into %gs, which is glibc's TLS
// register, so the next malloc/calloc faults.
//
// So the embedded driver must never run. Two halves:
//  - gl*: the engine reaches its GL through symbol relocations (PLT, PC32 and
//    data R_386_32 against its own exported gl*). This shim is linked against
//    the system libGL, which then sits in the global scope ahead of the
//    dlopen'ed engine, so every engine gl* binds to Mesa and works on the GLX
//    context the real SDL created. The few the engine names that libGL lacks
//    (SGIS multitexture etc.) are provided below.
//  - adm*: the only ADM users outside the driver are SDL_ADM_GetDevice, the
//    video memory queries, CMtSDL::SwapBuffer (admSwapInterval) and the Neo
//    renderer's CNeoPixelBufferADMImpl (render-to-texture). Those adm* calls
//    go through the engine's PLT, so the definitions here interpose them and
//    map them onto GLX: handles are plain GLX values (GLXContext pointers,
//    GLXDrawable XIDs, a malloc'ed GLXFBConfig array).
//
// ADM API as used by the engine (from CNeoPixelBufferADMImpl, 0x3b3000):
//   SDL_ADM_GetDevice(0) -> struct; +4 = device, +8 -> struct whose +0x18 is
//       the window's graphics context
//   admChooseFBConfigi(dev, n, attribs, max, int *count) -> config array
//   admCreatePbufferi(dev, config, attribs{0x802 w, 0x803 h, 0x900 ?, 0})
//   admCreateGraphicsContext(dev, config, windowCtx, shareCtx)
//   admMakeContextCurrent(ctx, draw, read) -> 1 on success
//   admGetDrawableAttribi(draw, 0x802/0x803, int *) width/height
//   admGetDeviceAttribi(dev, 0x200/0x207, int *) video memory total/used
//   admFree(config array)
#define ADM_WIDTH 0x802
#define ADM_HEIGHT 0x803

static int adm_trace(void)
{
    static int t = -1;
    if (t < 0)
        t = getenv("CSNEO_TRACE") != NULL;
    return t;
}

static Display *adm_dpy;    // SDL's display, captured from the current context
static GLXContext adm_wctx; // the SDL window's context

// Pick up SDL's display + window context the first time one is current.
static void adm_capture(void)
{
    if (adm_wctx)
        return;
    GLXContext c = glXGetCurrentContext();
    if (!c)
        return;
    adm_wctx = c;
    adm_dpy = glXGetCurrentDisplay();
    if (adm_trace())
        fprintf(stderr, "CSNeo ADM: window ctx=%p dpy=%p drawable=0x%lx\n",
                (void *)c, (void *)adm_dpy, (unsigned long)glXGetCurrentDrawable());
}

struct adm_window
{
    int pad[6];
    GLXContext ctx; // +0x18
};
static struct adm_window adm_window;
static struct
{
    int magic;
    void *device;               // +4
    struct adm_window *window;  // +8
} adm_sdl_device = {0x49564544, &adm_sdl_device, &adm_window};

void *SDL_ADM_GetDevice(int index)
{
    (void)index;
    adm_capture();
    adm_window.ctx = adm_wctx;
    return &adm_sdl_device;
}

void *admChooseFBConfigi(void *dev, int n, const int *attribs, int max, int *count)
{
    (void)dev;
    (void)n;
    (void)attribs;
    (void)max;
    adm_capture();
    *count = 0;
    if (!adm_dpy)
        return NULL;
    int screen = DefaultScreen(adm_dpy);
    GLXFBConfig *cfgs = NULL;
    int nc = 0;
    // Same config as the window, so the window context can also be made
    // current on the pbuffer (bind() copies from it with that context).
    int id = 0;
    if (adm_wctx && glXQueryContext(adm_dpy, adm_wctx, GLX_FBCONFIG_ID, &id) == Success)
    {
        int want[] = {GLX_FBCONFIG_ID, id, None};
        cfgs = glXChooseFBConfig(adm_dpy, screen, want, &nc);
    }
    int types = 0;
    if (cfgs && nc > 0)
        glXGetFBConfigAttrib(adm_dpy, cfgs[0], GLX_DRAWABLE_TYPE, &types);
    if (!(types & GLX_PBUFFER_BIT))
    {
        if (cfgs)
            XFree(cfgs);
        int want[] = {GLX_DRAWABLE_TYPE, GLX_PBUFFER_BIT | GLX_WINDOW_BIT, GLX_RENDER_TYPE, GLX_RGBA_BIT,
                      GLX_RED_SIZE, 8, GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8, GLX_ALPHA_SIZE, 8,
                      GLX_DEPTH_SIZE, 24, GLX_STENCIL_SIZE, 8, GLX_DOUBLEBUFFER, True, None};
        cfgs = glXChooseFBConfig(adm_dpy, screen, want, &nc);
    }
    if (!cfgs || nc <= 0)
        return NULL;
    GLXFBConfig *out = malloc(sizeof(*out));
    out[0] = cfgs[0];
    XFree(cfgs);
    *count = 1;
    if (adm_trace())
        fprintf(stderr, "CSNeo ADM: ChooseFBConfig -> %p (window cfg id 0x%x)\n", (void *)out[0], id);
    return out;
}

int admFree(void *p)
{
    free(p);
    return 1;
}

GLXPbuffer admCreatePbufferi(void *dev, GLXFBConfig cfg, const int *attribs)
{
    (void)dev;
    int w = 1024, h = 1024;
    for (int i = 0; attribs && attribs[i]; i += 2)
    {
        if (attribs[i] == ADM_WIDTH)
            w = attribs[i + 1];
        else if (attribs[i] == ADM_HEIGHT)
            h = attribs[i + 1];
    }
    if (!adm_dpy || !cfg)
        return 0;
    int pa[] = {GLX_PBUFFER_WIDTH, w, GLX_PBUFFER_HEIGHT, h, GLX_PRESERVED_CONTENTS, True, None};
    GLXPbuffer pb = glXCreatePbuffer(adm_dpy, cfg, pa);
    if (adm_trace())
        fprintf(stderr, "CSNeo ADM: CreatePbuffer %dx%d -> 0x%lx\n", w, h, (unsigned long)pb);
    return pb;
}

int admDestroyPbuffer(GLXPbuffer pb)
{
    if (adm_dpy && pb)
        glXDestroyPbuffer(adm_dpy, pb);
    return 1;
}

GLXContext admCreateGraphicsContext(void *dev, GLXFBConfig cfg, GLXContext window, GLXContext share)
{
    (void)dev;
    if (!adm_dpy || !cfg)
        return NULL;
    if (!share)
        share = window ? window : adm_wctx;
    GLXContext c = glXCreateNewContext(adm_dpy, cfg, GLX_RGBA_TYPE, share, True);
    if (adm_trace())
        fprintf(stderr, "CSNeo ADM: CreateGraphicsContext share=%p -> %p\n", (void *)share, (void *)c);
    return c;
}

int admDestroyContext(GLXContext c)
{
    if (adm_dpy && c && c != adm_wctx)
        glXDestroyContext(adm_dpy, c);
    return 1;
}

int admMakeContextCurrent(GLXContext ctx, GLXDrawable draw, GLXDrawable read)
{
    adm_capture();
    if (!adm_dpy)
        return 0;
    if (!ctx)
        draw = read = None;
    return glXMakeContextCurrent(adm_dpy, draw, read, ctx) ? 1 : 0;
}

GLXContext admGetCurrentContext(void)
{
    return glXGetCurrentContext();
}

GLXDrawable admGetCurrentDrawDrawable(void)
{
    return glXGetCurrentDrawable();
}

GLXDrawable admGetCurrentReadDrawable(void)
{
    return glXGetCurrentReadDrawable();
}

int admGetDrawableAttribi(GLXDrawable d, int attr, int *value)
{
    unsigned int v = 0;
    *value = 0;
    if (!adm_dpy || !d)
        return 0;
    if (attr == ADM_WIDTH)
        glXQueryDrawable(adm_dpy, d, GLX_WIDTH, &v);
    else if (attr == ADM_HEIGHT)
        glXQueryDrawable(adm_dpy, d, GLX_HEIGHT, &v);
    else
        return 0;
    *value = (int)v;
    return 1;
}

int admGetDeviceAttribi(void *dev, int attr, int *value)
{
    (void)dev;
    // 0x200 = video memory size, 0x207 = free video memory (in KB on the
    // cabinet); only used for the "video memory usage" debug readouts.
    switch (attr)
    {
    case 0x200:
        *value = 256 * 1024;
        return 1;
    case 0x207:
        *value = 128 * 1024;
        return 1;
    }
    *value = 0;
    return 0;
}

int admSwapInterval(int interval)
{
    typedef int (*SwapIntervalFn)(unsigned int);
    static SwapIntervalFn fn;
    static int looked;
    if (!looked)
    {
        looked = 1;
        fn = (SwapIntervalFn)glXGetProcAddressARB((const GLubyte *)"glXSwapIntervalMESA");
    }
    static int last = -1;
    if (fn && interval != last)
    {
        last = interval;
        fn((unsigned int)interval);
    }
    return 1;
}

// --- gl* names the engine's GL table points at that the system libGL does
// not export (otherwise they would bind to the dead embedded driver).
// SGIS_multitexture is mapped onto ARB_multitexture; the rest are no-ops.
#define SGIS_TEXTURE0 0x835F
typedef void (*ActiveTextureFn)(GLenum);
typedef void (*MultiTexCoord2fFn)(GLenum, GLfloat, GLfloat);

void glSelectTextureSGIS(GLenum target)
{
    static ActiveTextureFn fn;
    if (!fn)
        fn = (ActiveTextureFn)glXGetProcAddressARB((const GLubyte *)"glActiveTextureARB");
    fn(target - SGIS_TEXTURE0 + GL_TEXTURE0);
}

void glSelectTextureCoordSetSGIS(GLenum target)
{
    static ActiveTextureFn fn;
    if (!fn)
        fn = (ActiveTextureFn)glXGetProcAddressARB((const GLubyte *)"glClientActiveTextureARB");
    fn(target - SGIS_TEXTURE0 + GL_TEXTURE0);
}

void glMultiTexCoord2fSGIS(GLenum target, GLfloat s, GLfloat t)
{
    static MultiTexCoord2fFn fn;
    if (!fn)
        fn = (MultiTexCoord2fFn)glXGetProcAddressARB((const GLubyte *)"glMultiTexCoord2fARB");
    fn(target - SGIS_TEXTURE0 + GL_TEXTURE0, s, t);
}

void glAddSwapHintRectWIN(GLint x, GLint y, GLsizei w, GLsizei h)
{
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}

// --- glGetTexLevelParameteriv: CNeoGLTextureContextManager::getTextureLevelDetail
// (0x3aa310) reads GL_TEXTURE_INTERNAL_FORMAT back and only knows the sized
// formats NVIDIA reports (RGB8, RGBA8, LUMINANCE8, 0x803E for alpha); anything
// else is a Sys_Error. Mesa returns the unsized format the texture was created
// with, so map those to the sized ones.
typedef void (*GetTexLevelParameterivFn)(GLenum, GLint, GLenum, GLint *);

void glGetTexLevelParameteriv(GLenum target, GLint level, GLenum pname, GLint *params)
{
    static GetTexLevelParameterivFn real;
    if (!real)
        real = (GetTexLevelParameterivFn)dlsym(RTLD_NEXT, "glGetTexLevelParameteriv");
    real(target, level, pname, params);
    if (getenv("CSNEO_TRACE_TEX"))
        fprintf(stderr, "CSNeo tex: target 0x%x level %d pname 0x%x -> 0x%x\n", target, level, pname, *params);
    if (pname != GL_TEXTURE_INTERNAL_FORMAT)
        return;
    switch (*params)
    {
    case GL_RGB:
    case 3:
        *params = GL_RGB8;
        break;
    case GL_RGBA:
    case 4:
        *params = GL_RGBA8;
        break;
    case GL_LUMINANCE:
    case 1:
        *params = GL_LUMINANCE8;
        break;
    case GL_ALPHA:
    case GL_ALPHA8:
        *params = GL_ALPHA16;
        break;
    }
}

// --- Cg profiles: the Neo materials (.teq) and some precompiled programs ask
// for NVIDIA-only profiles (vp40/fp40, NV_vertex_program3/NV_fragment_program2
// assembly). Mesa has ARB_vertex_program/ARB_fragment_program, so remap those
// to arbvp1/arbfp1 everywhere a profile crosses the Cg API. CGprofile/CGenum
// are ints; handles are pointers.
typedef int CGprofile;
typedef void *CGcontext;
typedef void *CGprogram;

static void *cg_sym(const char *name)
{
    void *p = dlsym(RTLD_NEXT, name);
    if (!p)
        fprintf(stderr, "CSNeo: Cg symbol %s missing\n", name);
    return p;
}

static CGprofile cg_map(CGprofile prof)
{
    static CGprofile vp40, vp30, fp40, fp30, arbvp1, arbfp1;
    if (!arbvp1)
    {
        CGprofile (*get)(const char *) = (CGprofile(*)(const char *))cg_sym("cgGetProfile");
        vp40 = get("vp40");
        vp30 = get("vp30");
        fp40 = get("fp40");
        fp30 = get("fp30");
        arbvp1 = get("arbvp1");
        arbfp1 = get("arbfp1");
    }
    if (prof == vp40 || prof == vp30)
        return arbvp1;
    if (prof == fp40 || prof == fp30)
        return arbfp1;
    return prof;
}

int cgGLIsProfileSupported(CGprofile prof)
{
    static int (*real)(CGprofile);
    if (!real)
        real = cg_sym("cgGLIsProfileSupported");
    return real(cg_map(prof));
}

void cgGLEnableProfile(CGprofile prof)
{
    static void (*real)(CGprofile);
    if (!real)
        real = cg_sym("cgGLEnableProfile");
    real(cg_map(prof));
}

void cgGLDisableProfile(CGprofile prof)
{
    static void (*real)(CGprofile);
    if (!real)
        real = cg_sym("cgGLDisableProfile");
    real(cg_map(prof));
}

void cgGLSetOptimalOptions(CGprofile prof)
{
    static void (*real)(CGprofile);
    if (!real)
        real = cg_sym("cgGLSetOptimalOptions");
    real(cg_map(prof));
}

CGprogram cgCreateProgramFromFile(CGcontext ctx, int type, const char *file, CGprofile prof,
                                  const char *entry, const char **args)
{
    static CGprogram (*real)(CGcontext, int, const char *, CGprofile, const char *, const char **);
    if (!real)
        real = cg_sym("cgCreateProgramFromFile");
    CGprofile mapped = cg_map(prof);
    CGprogram p = NULL;
    // A precompiled object (CG_OBJECT) for vp40/fp40 is NVIDIA assembly
    // (OPTION NV_vertex_program3...) that Mesa refuses: the studio models
    // (weapon, players) then draw nothing but their shadows. Its header names
    // the Cg source and entry; compile that for arbvp1/arbfp1 instead.
    if (type == 4113 && mapped != prof && file)
    {
        FILE *f = fopen(file, "r");
        char line[512], src[512] = "", prog[128] = "";
        // The cgc header: "!!ARBvp1.0", "OPTION ...", then "#" comment lines.
        for (int n = 0; f && n < 40 && fgets(line, sizeof(line), f); n++)
        {
            if (!strncmp(line, "# source file: ", 15))
                sscanf(line + 15, "%511s", src);
            else if (!strncmp(line, "#program ", 9))
                sscanf(line + 9, "%127s", prog);
            if (*src && *prog)
                break;
        }
        if (f)
            fclose(f);
        if (*src && *prog)
        {
            // "../engine/cgfx/StudioModel.cg" -> the .cg beside the object.
            char path[1024];
            const char *base = strrchr(src, '/');
            const char *slash = strrchr(file, '/');
            snprintf(path, sizeof(path), "%.*s%s", slash ? (int)(slash - file + 1) : 0, file, base ? base + 1 : src);
            static const char *opts[] = {"-profileopts", "MaxLocalParams=256", NULL};
            p = real(ctx, 4112, path, mapped, prog, opts);
            if (!p)
                p = real(ctx, 4112, path, mapped, prog, NULL);
            if (!p || getenv("CSNEO_TRACE"))
            {
                const char *(*lastListing)(CGcontext) = (const char *(*)(CGcontext))cg_sym("cgGetLastListing");
                const char *l = lastListing ? lastListing(ctx) : NULL;
                fprintf(stderr, "CSNeo Cg: obj %s -> src %s:%s profile %d -> %p%s%s\n", file, path, prog, mapped, p,
                        l && !p ? "\n" : "", l && !p ? l : "");
            }
            if (p)
                return p;
        }
    }
    p = real(ctx, type, file, mapped, entry, mapped == prof ? args : NULL);
    if (!p || getenv("CSNEO_TRACE"))
    {
        const char *(*lastListing)(CGcontext) = (const char *(*)(CGcontext))cg_sym("cgGetLastListing");
        const char *l = lastListing ? lastListing(ctx) : NULL;
        fprintf(stderr, "CSNeo Cg: %s %s:%s profile %d->%d -> %p%s%s\n", type == 4113 ? "obj" : "src",
                file, entry ? entry : "-", prof, mapped, p, l && !p ? "\n" : "", l && !p ? l : "");
    }
    return p;
}

// --- powf: cs_amd.so (the game DLL) imports powf@GLIBCXX_3.4, which the
// cabinet's GCC 3.4-era libstdc++ exported and today's does not. An
// unversioned definition satisfies the versioned reference.
float powf(float base, float exponent)
{
    return (float)pow((double)base, (double)exponent);
}

// --- Cabinet store/DB server: every dbcommand (reset, getAreaList, ...) ends
// in DB_CONNECT_ERROR without the shop's management server, and Reset then
// shows "PC RESET ERROR" and parks the game. Commands post their result with
// DB::PushResult (result at cmd+0x14, name at cmd+4); answer a connect error
// as DB_COMPLETE, as if the server had acknowledged.
typedef void (*PushResultFn)(void *db, void *cmd);

void _ZN2DB10PushResultEPN9dbcommand9DBCommandE(void *db, void *cmd)
{
    static PushResultFn real;
    static int *connectError, *complete;
    if (!real)
    {
        Dl_info info;
        void *engine = NULL;
        if (dladdr(__builtin_return_address(0), &info) && info.dli_fname)
            engine = dlopen(info.dli_fname, RTLD_LAZY | RTLD_NOLOAD);
        if (!engine)
        {
            fprintf(stderr, "CSNeo: DB::PushResult: engine handle not found\n");
            return;
        }
        real = (PushResultFn)dlsym(engine, "_ZN2DB10PushResultEPN9dbcommand9DBCommandE");
        connectError = dlsym(engine, "_ZN9dbcommand16DB_CONNECT_ERRORE");
        complete = dlsym(engine, "_ZN9dbcommand11DB_COMPLETEE");
    }
    int *result = (int *)((char *)cmd + 0x14);
    if (connectError && complete && *result == *connectError)
    {
        if (getenv("CSNEO_TRACE"))
            fprintf(stderr, "CSNeo DB: %s: CONNECT_ERROR -> COMPLETE\n", *(const char **)((char *)cmd + 4));
        *result = *complete;
    }
    real(db, cmd);
}

// --- I/O board (PCB) on /dev/ttyM0. PCB::PCB opens the serial port and a
// thread exchanges packets every 100 ms: the game writes 12 bytes (lamps,
// coin lockouts) and reads 8-byte input packets, byte 7 being the sum of
// bytes 0-6 & 0x7f. test_start (polled every frame) reads:
//   byte 0: error flags (bit 0 = "COIN0 choke"), kept 0
//   byte 1: bit 2 = TEST switch, bit 3 = SERVICE (both active low)
//   bytes 3-4 / 5-6: coin 1 / coin 2 counters, 7 bits per byte (lo, hi);
//   the game credits the increase.
// open("/dev/ttyM0") gets a pty whose master end is answered by
// pcb_thread; the keys come from the SDL event hooks below.
#include <fcntl.h>
#include <stdarg.h>
#include <pthread.h>
#include <termios.h>
#include <unistd.h>
// SDL 1.2's key and modifier numbers (SDL_keysym.h: fixed, its ABI), the
// ones used here.
enum
{
    KMOD_LALT = 0x0100,
    KMOD_LCTRL = 0x0040,
    KMOD_LSHIFT = 0x0001,
    KMOD_RSHIFT = 0x0002,
    SDLK_BACKQUOTE = 96,
    SDLK_BACKSLASH = 92,
    SDLK_BACKSPACE = 8,
    SDLK_CAPSLOCK = 301,
    SDLK_COMMA = 44,
    SDLK_DELETE = 127,
    SDLK_DOWN = 274,
    SDLK_END = 279,
    SDLK_EQUALS = 61,
    SDLK_ESCAPE = 27,
    SDLK_F1 = 282,
    SDLK_F10 = 291,
    SDLK_F11 = 292,
    SDLK_F12 = 293,
    SDLK_F2 = 283,
    SDLK_F3 = 284,
    SDLK_F4 = 285,
    SDLK_F5 = 286,
    SDLK_F6 = 287,
    SDLK_F7 = 288,
    SDLK_F8 = 289,
    SDLK_HOME = 278,
    SDLK_INSERT = 277,
    SDLK_LALT = 308,
    SDLK_LCTRL = 306,
    SDLK_LEFT = 276,
    SDLK_LEFTBRACKET = 91,
    SDLK_LSHIFT = 304,
    SDLK_MINUS = 45,
    SDLK_PAGEDOWN = 281,
    SDLK_PAGEUP = 280,
    SDLK_PERIOD = 46,
    SDLK_QUOTE = 39,
    SDLK_RALT = 307,
    SDLK_RCTRL = 305,
    SDLK_RETURN = 13,
    SDLK_RIGHT = 275,
    SDLK_RIGHTBRACKET = 93,
    SDLK_RSHIFT = 303,
    SDLK_SEMICOLON = 59,
    SDLK_SLASH = 47,
    SDLK_SPACE = 32,
    SDLK_TAB = 9,
    SDLK_UP = 273,
};
#include "../../src/loader/input/tcpClient.h"
#include "../../src/loader/input/tcpInput.h"

static volatile int pcb_coin[2], pcb_test, pcb_service;

static void *pcb_thread(void *arg)
{
    int master = (int)(intptr_t)arg;
    unsigned char in[64], out[8];
    for (;;)
    {
        // The game's own tcsetattr may turn on XON/XOFF; a 0x13 byte in a
        // packet would then stop its output (write() -> EAGAIN). Keep raw.
        struct termios t;
        if (tcgetattr(master, &t) == 0 && (t.c_iflag & (IXON | IXOFF) || t.c_lflag & (ICANON | ECHO)))
        {
            cfmakeraw(&t);
            tcsetattr(master, TCSANOW, &t);
            tcflow(master, TCOON);
        }
        while (read(master, in, sizeof(in)) > 0)
            ;
        memset(out, 0, sizeof(out));
        out[1] = (pcb_test ? 0 : 0x04) | (pcb_service ? 0 : 0x08);
        out[3] = pcb_coin[0] & 0x7f;
        out[4] = (pcb_coin[0] >> 7) & 0x7f;
        out[5] = pcb_coin[1] & 0x7f;
        out[6] = (pcb_coin[1] >> 7) & 0x7f;
        int sum = 0;
        for (int i = 0; i < 7; i++)
            sum += out[i];
        out[7] = sum & 0x7f;
        if (write(master, out, sizeof(out)) < 0)
            break;
        usleep(30000);
    }
    return NULL;
}

static int pcb_open(int flags)
{
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0 || grantpt(master) || unlockpt(master))
        return -1;
    int slave = open(ptsname(master), (flags & ~O_CREAT) | O_NOCTTY);
    if (slave < 0)
        return -1;
    struct termios t;
    if (tcgetattr(slave, &t) == 0)
    {
        cfmakeraw(&t);
        tcsetattr(slave, TCSANOW, &t);
    }
    fcntl(master, F_SETFL, fcntl(master, F_GETFL) | O_NONBLOCK);
    pthread_t th;
    pthread_create(&th, NULL, pcb_thread, (void *)(intptr_t)master);
    pthread_detach(th);
    fprintf(stderr, "CSNeo: /dev/ttyM0 -> emulated I/O board (%s)\n", ptsname(master));
    return slave;
}

// --- Network: the store server is <subnet>.241 (127.0.1.241 from the
// host's 127.0.1.1); it serves the LEDZONE SOAP services on port 80 and the
// APDU links on 21584/21585. csneo_server.c is that server, in this
// process, listening on 127.0.0.1 (18080 for the HTTP side: port 80 needs
// root); connections to x.x.x.241 go there. CSNEO_EXTERNAL_SERVER=1 keeps
// the address (an outside server; HTTP still moved to CSNEO_HTTP_PORT).
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include "csneo_server.c"

int connect(int fd, const struct sockaddr *sa, socklen_t len)
{
    static int (*real)(int, const struct sockaddr *, socklen_t);
    if (!real)
        real = (int (*)(int, const struct sockaddr *, socklen_t))dlsym(RTLD_NEXT, "connect");
    if (sa && sa->sa_family == AF_INET && len >= sizeof(struct sockaddr_in))
    {
        const struct sockaddr_in *in = (const struct sockaddr_in *)sa;
        if ((ntohl(in->sin_addr.s_addr) & 0xff) == 241)
        {
            struct sockaddr_in to = *in;
            const char *ext = getenv("CSNEO_EXTERNAL_SERVER");
            if (ntohs(in->sin_port) == 80)
            {
                const char *p = getenv("CSNEO_HTTP_PORT");
                to.sin_port = htons(p && *p ? atoi(p) : SRV_HTTP_PORT);
            }
            if (!ext || !*ext)
            {
                csneo_server_start();
                to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            }
            return real(fd, (const struct sockaddr *)&to, sizeof(to));
        }
    }
    return real(fd, sa, len);
}

// The cabinet's own names: localms1 (owari/net_namco.ini [SERVER] ADDRESS,
// the store server's APDU host) and temporouter (ALL.Net's router) are the
// store server, <subnet>.241, as on the shop LAN.
#include <netdb.h>

struct hostent *gethostbyname(const char *name)
{
    static struct hostent *(*real)(const char *);
    if (!real)
        real = (struct hostent *(*)(const char *))dlsym(RTLD_NEXT, "gethostbyname");
    if (name && (!strcmp(name, "localms1") || !strcmp(name, "temporouter")))
    {
        static struct in_addr addr;
        static char *addrs[2];
        static char *aliases[1];
        static struct hostent he;
        const char *ip = getenv("CSNEO_SERVER_IP");
        addr.s_addr = inet_addr(ip && *ip ? ip : "127.0.1.241");
        addrs[0] = (char *)&addr;
        he.h_name = (char *)name;
        he.h_aliases = aliases;
        he.h_addrtype = AF_INET;
        he.h_length = sizeof(addr);
        he.h_addr_list = addrs;
        return &he;
    }
    return real(name);
}

// --- Member card reader (MurPort, /dev/ttyM1). MUCard::MUCard calls
// MUR_Open(port, this), which stores a handle in *this and returns 0; its
// thread then polls M_ReadData(buf) every 0.5 s: status 0 and the card's 16
// ID bytes in buf[0..15]. idle() hands a non-zero ID to sys_cardCheck, which
// (with a credit in) logs the player in through DB::CardCheck: SOAP
// executeIDCommand(pcNo, mid = the ID in hex), the full game. Without a card
// the start button only offers TrialLogin (the tutorial-only trial mode).
// The card is touched to the reader for a few seconds after each coin and
// on F4, as a player does at the login screen (left on the reader, it logs
// in during the attract and the menu never follows). CSNEO_CARD = its ID in
// hex (default below), "off" = no card.
#include <time.h>
static unsigned char csneo_card[16];
static int csneo_card_on = -1;
static volatile time_t csneo_card_until;
static void *csneo_engine; // engine_amd.so (set by the SDL hooks)
static volatile time_t csneo_play_start; // a hosted match began (CSNEO_PLAYCMD)

static void csneo_card_touch(void)
{
    csneo_card_until = time(NULL) + 4;
}

static void csneo_card_init(void)
{
    if (csneo_card_on >= 0)
        return;
    const char *s = getenv("CSNEO_CARD");
    if (s && !strcmp(s, "off"))
    {
        csneo_card_on = 0;
        return;
    }
    if (!s || !*s)
        s = "4E454F0000000001";
    memset(csneo_card, 0, sizeof(csneo_card));
    for (int i = 0; i < 16 && s[2 * i] && s[2 * i + 1]; i++)
    {
        unsigned v;
        if (sscanf(s + 2 * i, "%2x", &v) != 1)
            break;
        csneo_card[i] = v;
    }
    csneo_card_on = 1;
}

short MUR_Open(const char *port, int *handle)
{
    (void)port;
    if (handle)
        *handle = 1;
    return 0;
}

short MUR_Close(void)
{
    return 0;
}

short M_ReadData(unsigned char *buf)
{
    csneo_card_init();
    if (!buf)
        return 0xff;
    memset(buf, 0, 16);
    // Also touched automatically on the login screen (scene START_LOGIN,
    // after the attract), unless CSNEO_CARD_AUTO=0.
    static const char *scene;
    if (!scene && csneo_engine)
        scene = (const char *)dlsym(csneo_engine, "cNowScene");
    const char *autoc = getenv("CSNEO_CARD_AUTO");
    int on_login = scene && !strcmp(scene, "START_LOGIN") && !(autoc && !strcmp(autoc, "0"));
    if (csneo_card_on && (on_login || time(NULL) < csneo_card_until))
        memcpy(buf, csneo_card, 16);
    return 0;
}

// --- 3DNow!: engine_amd.so is the cabinet's AMD build; its particle code
// (bullet impacts, CEffectParticleCtrl::CreateParticle) calls two vector
// helpers written in 3DNow! (femms/pfmul/pfrsqrt), which today's CPUs lack
// (SIGILL in the first firefight). Both are called through the PLT, so these
// C versions replace them.
void _Z17ApplyVectorMatrixPfS_S_(float *out, float *m, float *in)
{
    float v[4] = {in[0], in[1], in[2], in[3]};
    for (int k = 0; k < 4; k++)
        out[k] = v[0] * m[k] + v[1] * m[4 + k] + v[2] * m[8 + k] + v[3] * m[12 + k];
}

void _Z15NormalizeVectorPfS_(float *out, float *in)
{
    float w = in[3], len = sqrtf(in[0] * in[0] + in[1] * in[1] + in[2] * in[2]);
    float r = len > 0 ? 1.0f / len : 0;
    out[0] = in[0] * r;
    out[1] = in[1] * r;
    out[2] = in[2] * r;
    out[3] = w;
}

// --- Sound: the engine's al*/alc* calls go to the system's OpenAL Soft
// (preloaded after the shim, see runcsneo.sh); the engine opens its device
// by a Loki OpenAL config string, which OpenAL Soft does not know: fall back
// to the default device.
void *alcOpenDevice(const char *name)
{
    static void *(*real)(const char *);
    if (!real)
        real = (void *(*)(const char *))dlsym(RTLD_NEXT, "alcOpenDevice");
    if (!real)
        return NULL;
    void *dev = real(name);
    if (!dev && name)
    {
        fprintf(stderr, "CSNeo: alcOpenDevice(\"%s\") failed, default device\n", name);
        dev = real(NULL);
    }
    return dev;
}

// --- Event tracing (CSNEO_TRACE_EVENTS): the client DLL precaches and plays
// its weapon events through these engine functions (cl_enginefuncs, bound
// by symbol), so they can be watched here.
static void *csneo_engine_sym(const char *name)
{
    void *e = csneo_engine;
    if (!e)
    {
        Dl_info info;
        if (dladdr(__builtin_return_address(0), &info) && info.dli_fname)
            e = dlopen(info.dli_fname, RTLD_LAZY | RTLD_NOLOAD);
    }
    return e ? dlsym(e, name) : NULL;
}

unsigned short hudPrecacheEvent(int type, const char *name)
{
    static unsigned short (*real)(int, const char *);
    if (!real)
        real = (unsigned short (*)(int, const char *))csneo_engine_sym("hudPrecacheEvent");
    unsigned short idx = real ? real(type, name) : 0;
    if (getenv("CSNEO_TRACE_EVENTS"))
        fprintf(stderr, "CSNeo: hudPrecacheEvent(%d, %s) = %u\n", type, name ? name : "-", idx);
    return idx;
}

void hudPlaybackEvent(int flags, const void *invoker, unsigned short index, float delay, float *origin, float *angles,
                      float f1, float f2, int i1, int i2, int b1, int b2)
{
    static void (*real)(int, const void *, unsigned short, float, float *, float *, float, float, int, int, int, int);
    if (!real)
        real = (void (*)(int, const void *, unsigned short, float, float *, float *, float, float, int, int, int, int))
            csneo_engine_sym("hudPlaybackEvent");
    if (getenv("CSNEO_TRACE_EVENTS"))
        fprintf(stderr, "CSNeo: hudPlaybackEvent(flags %#x, index %u)\n", flags, index);
    if (real)
        real(flags, invoker, index, delay, origin, angles, f1, f2, i1, i2, b1, b2);
}

// Weapon prediction entry (engine -> client HUD_PostRunCmd); traced with
// CSNEO_TRACE_EVENTS: runfuncs, weapon id, m_flNextAttack, deadflag.
void ClientDLL_PostRunCmd(void *from, void *to, void *cmd, int runfuncs, double t, unsigned int seed)
{
    static void (*real)(void *, void *, void *, int, double, unsigned int);
    if (!real)
        real = (void (*)(void *, void *, void *, int, double, unsigned int))csneo_engine_sym("ClientDLL_PostRunCmd");
    static int n;
    if (getenv("CSNEO_TRACE_EVENTS") && (runfuncs || (n++ % 200) == 0))
    {
        static int last = -1;
        unsigned buttons = *(unsigned short *)((char *)cmd + 0x1e);
        if (runfuncs != last || (buttons & 1))
            fprintf(stderr, "CSNeo: PostRunCmd runfuncs %d weapon %d nextattack %.3f deadflag %d buttons %#x iuser1 %d\n",
                    runfuncs, *(int *)((char *)from + 0x1bc), *(float *)((char *)from + 0x1d0),
                    *(int *)((char *)from + 0x16c), buttons, *(int *)((char *)from + 0x1dc));
        last = runfuncs;
    }
    if (real)
        real(from, to, cmd, runfuncs, t, seed);
}

// --- Hosting. On the shop network a match runs on a cabinet that the store
// server picks (RUN_SERVER); the others "connect <ip>" to it (Taka_JoinGame,
// no port: the engine's default is the cabinet port 18259). With a single
// cabinet the store points it at itself, and "connect" to its own address
// only drops the menu map (nothing answers). Host instead, as the engine's
// own "MP" path does (serverRunCheck(mode, players, map): map loaded locally,
// match rules and bots set, local player joins). CSNEO_HOST_MODE (default 20,
// mercenary: setNEO2Rule(4), bot_quota 9), CSNEO_HOST_MAP (map index, 0).
int Taka_JoinGame(char *addr)
{
    static int (*real)(char *);
    static int (*runCheck)(int, int, int);
    if (!real)
    {
        // engine_amd.so is dlopen'd by hlds without RTLD_GLOBAL: RTLD_NEXT
        // does not see it; take its handle from the caller's address.
        Dl_info info;
        void *engine = NULL;
        if (dladdr(__builtin_return_address(0), &info) && info.dli_fname)
            engine = dlopen(info.dli_fname, RTLD_LAZY | RTLD_NOLOAD);
        if (engine)
        {
            real = (int (*)(char *))dlsym(engine, "Taka_JoinGame");
            runCheck = (int (*)(int, int, int))dlsym(engine, "_Z14serverRunCheckiii");
        }
    }
    if (getenv("CSNEO_TRACE"))
        fprintf(stderr, "CSNeo: Taka_JoinGame(%s) real=%p runCheck=%p\n", addr ? addr : "-", (void *)real, (void *)runCheck);
    if (addr && !strncmp(addr, "127.", 4) && runCheck && !getenv("CSNEO_NO_HOST"))
    {
        const char *m = getenv("CSNEO_HOST_MODE"), *p = getenv("CSNEO_HOST_MAP");
        int mode = m && *m ? atoi(m) : 20, map = p && *p ? atoi(p) : 0;
        fprintf(stderr, "CSNeo: join %s = this cabinet -> host (serverRunCheck %d, 1, %d)\n", addr, mode, map);
        runCheck(mode, 1, map);
        csneo_play_start = time(NULL);
        return 1;
    }
    return real ? real(addr) : 0;
}

// The engine's sound is OSS: it mmaps /dev/dsp's DMA buffer. ALSA's OSS
// emulation (Batocera has it) opens but refuses that mmap, and the engine
// then uses MAP_FAILED as the buffer (SIGSEGV at 0xffffffff right after
// init:PrepareMenu). Without /dev/dsp it runs silent, as on hosts lacking it.
static int csneo_no_dsp(const char *path)
{
    if (!path || strcmp(path, "/dev/dsp") != 0)
        return 0;
    errno = ENOENT;
    return 1;
}

// --- The engine's 32-bit stat (__xstat, __fxstat: GLIBC_2.0) fails with
// EOVERFLOW on an inode past 32 bits, which a FUSE overlay hands out (the
// launcher's fuse-overlayfs: "gfx.wad doesn't have WAD3 id"): the 64-bit
// call, its inode folded into 32 bits.
struct csneo_stat32 // i386 glibc's struct stat (_STAT_VER_LINUX 3)
{
    unsigned long long st_dev;
    unsigned short pad1;
    unsigned long st_ino;
    unsigned int st_mode, st_nlink, st_uid, st_gid;
    unsigned long long st_rdev;
    unsigned short pad2;
    long st_size, st_blksize, st_blocks;
    long st_atime_, st_atime_nsec, st_mtime_, st_mtime_nsec, st_ctime_, st_ctime_nsec;
    unsigned long unused4, unused5;
};

static int csneo_stat_fold(int r, const struct stat64 *s, void *out)
{
    struct csneo_stat32 *st = out;
    if (r != 0)
        return r;
    if (s->st_size > 0x7fffffffLL)
    {
        errno = EOVERFLOW;
        return -1;
    }
    memset(st, 0, sizeof(*st));
    st->st_dev = s->st_dev;
    st->st_ino = (unsigned long)(s->st_ino ^ (s->st_ino >> 32));
    st->st_mode = s->st_mode;
    st->st_nlink = s->st_nlink;
    st->st_uid = s->st_uid;
    st->st_gid = s->st_gid;
    st->st_rdev = s->st_rdev;
    st->st_size = (long)s->st_size;
    st->st_blksize = s->st_blksize;
    st->st_blocks = (long)s->st_blocks;
    st->st_atime_ = s->st_atim.tv_sec;
    st->st_atime_nsec = s->st_atim.tv_nsec;
    st->st_mtime_ = s->st_mtim.tv_sec;
    st->st_mtime_nsec = s->st_mtim.tv_nsec;
    st->st_ctime_ = s->st_ctim.tv_sec;
    st->st_ctime_nsec = s->st_ctim.tv_nsec;
    return 0;
}

int __xstat(int ver, const char *path, void *out)
{
    struct stat64 s;
    if (getenv("CSNEO_NO_STAT_FOLD"))
    {
        static int (*real)(int, const char *, void *);
        if (!real)
            real = (int (*)(int, const char *, void *))dlsym(RTLD_NEXT, "__xstat");
        return real(ver, path, out);
    }
    if (getenv("CSNEO_TRACE_STAT"))
        fprintf(stderr, "CSNeo: stat %s\n", path);
    return csneo_stat_fold(stat64(path, &s), &s, out);
}

int __fxstat(int ver, int fd, void *out)
{
    struct stat64 s;
    if (getenv("CSNEO_NO_STAT_FOLD"))
    {
        static int (*real)(int, int, void *);
        if (!real)
            real = (int (*)(int, int, void *))dlsym(RTLD_NEXT, "__fxstat");
        return real(ver, fd, out);
    }
    int r = csneo_stat_fold(fstat64(fd, &s), &s, out);
    if (getenv("CSNEO_TRACE_STAT"))
        fprintf(stderr, "CSNeo: fstat %d -> %d size %lld\n", fd, r, (long long)s.st_size);
    return r;
}

int open(const char *path, int flags, ...)
{
    static int (*real)(const char *, int, ...);
    if (!real)
        real = (int (*)(const char *, int, ...))dlsym(RTLD_NEXT, "open");
    int mode = 0;
    if (flags & O_CREAT)
    {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, int);
        va_end(ap);
    }
    if (!strcmp(path, "/dev/ttyM0"))
        return pcb_open(flags);
    if (csneo_no_dsp(path))
        return -1;
    return real(path, flags, mode);
}

// --- The operator data dir. The engine names it "../../../freespace"
// (string constants, from csneo2/linux: beside the game directory, where the
// cabinet mounted its writable partition). Rewrite those strings in place
// when engine_*.so is loaded so they name the dump's own freespace
// directory ("../.././/freespace", same length; Batocera mounts the
// squashfs with a writable overlay).
#include <link.h>
#include <sys/mman.h>
#include <sys/stat.h>

static const char csneo_fs_old[] = "../../../freespace";

static int csneo_fs_patch(struct dl_phdr_info *info, size_t size, void *data)
{
    (void)size;
    const char *want = data, *repl = data + strlen(data) + 1;
    if (!info->dlpi_name || !strstr(info->dlpi_name, want))
        return 0;
    size_t n = sizeof(csneo_fs_old) - 1, hits = 0;
    long pg = sysconf(_SC_PAGESIZE);
    for (int i = 0; i < info->dlpi_phnum; i++)
    {
        const ElfW(Phdr) *ph = &info->dlpi_phdr[i];
        if (ph->p_type != PT_LOAD)
            continue;
        char *seg = (char *)(info->dlpi_addr + ph->p_vaddr), *end = seg + ph->p_memsz;
        for (char *q = seg; (q = memmem(q, end - q, csneo_fs_old, n)); q += n)
        {
            uintptr_t a = (uintptr_t)q & ~(uintptr_t)(pg - 1);
            size_t len = ((uintptr_t)q + n - a + pg - 1) & ~(uintptr_t)(pg - 1);
            int prot = (ph->p_flags & PF_R ? PROT_READ : 0) | (ph->p_flags & PF_W ? PROT_WRITE : 0) |
                       (ph->p_flags & PF_X ? PROT_EXEC : 0);
            if (mprotect((void *)a, len, prot | PROT_WRITE) == 0)
            {
                memcpy(q, repl, n);
                mprotect((void *)a, len, prot);
                hits++;
            }
        }
    }
    fprintf(stderr, "CSNeo: freespace -> %.*s in %s (%zu strings)\n", (int)n, repl, info->dlpi_name, hits);
    return 1;
}

void *dlopen(const char *file, int mode)
{
    static void *(*real)(const char *, int);
    if (!real)
        real = (void *(*)(const char *, int))dlsym(RTLD_NEXT, "dlopen");
    void *h = real(file, mode);
    if (h && file && !(mode & RTLD_NOLOAD) && strstr(file, "engine_") && strstr(file, ".so"))
    {
        static int done;
        if (!done)
        {
            done = 1;
            char arg[64 + sizeof(csneo_fs_old)];
            const char *base = strrchr(file, '/') ? strrchr(file, '/') + 1 : file;
            const char *repl = "../.././/freespace";
            // The engine also joins these strings onto its writable game dir
            // freespace/contents2/czero, 3 levels below the game (the
            // cabinet's layout made ../../../ right from both places): from
            // there "../.././/freespace" is freespace/freespace, so make that
            // the same directory.
            struct stat st;
            if (lstat("../../freespace/freespace", &st) != 0 && symlink(".", "../../freespace/freespace") != 0)
                fprintf(stderr, "CSNeo: symlink freespace/freespace: %s\n", strerror(errno));
            snprintf(arg, sizeof(arg), "%s%c%s", base, 0, repl);
            dl_iterate_phdr(csneo_fs_patch, arg);
        }
    }
    return h;
}

// Free play by default: the operator settings (test menu) are
// ../../../freespace/contents2/setting.ini, read again on every check and
// rewritten by the test menu. Set FREEPLAY=1 in it whenever the game opens
// it for reading; CSNEO_FREEPLAY=0 keeps the cabinet's coin setting.
static void csneo_freeplay(const char *path, const char *mode)
{
    const char *fp = getenv("CSNEO_FREEPLAY");
    if (!path || !mode || !strchr(mode, 'r') || strchr(mode, '+') || (fp && !strcmp(fp, "0")))
        return;
    size_t n = strlen(path);
    if (n < 11 || strcmp(path + n - 11, "setting.ini") || !strstr(path, "freespace"))
        return;
    static FILE *(*real)(const char *, const char *);
    if (!real)
        real = (FILE * (*)(const char *, const char *)) dlsym(RTLD_NEXT, "fopen");
    FILE *f = real(path, "r");
    if (!f && errno == ENOENT && (f = real(path, "w")))
    {
        // First boot: the game reads its settings before it writes any.
        fputs("[COINSETTING]\nFREEPLAY=1\n", f);
        fclose(f);
        fprintf(stderr, "CSNeo: free play on (new %s)\n", path);
        return;
    }
    if (!f)
        return;
    char buf[8192];
    size_t len = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[len] = 0;
    char *v = strstr(buf, "FREEPLAY=");
    if (v && v[9] == '1')
        return;
    // A fresh file (no test menu save yet) holds only CREDITINIT: add the
    // key under [COINSETTING] (or the section itself).
    char out[sizeof(buf) + 64];
    size_t olen;
    if (v)
    {
        v[9] = '1';
        memcpy(out, buf, olen = len);
    }
    else
    {
        char *sec = strstr(buf, "[COINSETTING]");
        char *eol = sec ? strchr(sec, '\n') : NULL;
        size_t at = eol ? (size_t)(eol + 1 - buf) : sec ? len : 0;
        olen = (size_t)snprintf(out, sizeof(out), "%.*s%s%sFREEPLAY=1\n%s", (int)at, buf,
                                sec && !eol ? "\n" : "", sec ? "" : "[COINSETTING]\n", buf + at);
    }
    f = real(path, "w");
    if (f)
    {
        fwrite(out, 1, olen, f);
        fclose(f);
        fprintf(stderr, "CSNeo: free play on (%s)\n", path);
    }
}

FILE *fopen(const char *path, const char *mode)
{
    static FILE *(*real)(const char *, const char *);
    if (!real)
        real = (FILE * (*)(const char *, const char *)) dlsym(RTLD_NEXT, "fopen");
    csneo_freeplay(path, mode);
    return real(path, mode);
}

FILE *fopen64(const char *path, const char *mode)
{
    static FILE *(*real)(const char *, const char *);
    if (!real)
        real = (FILE * (*)(const char *, const char *)) dlsym(RTLD_NEXT, "fopen64");
    csneo_freeplay(path, mode);
    return real(path, mode);
}

// --- Full screen, scaled: sdl12-compat opens the 1024x768 SDL_FULLSCREEN
// mode as a desktop-sized window and renders the app into an FBO of the
// asked size, stretched to the window at SDL_GL_SwapBuffers (aspect kept).
// It keeps the app there by wrapping the GL calls that name the window's
// framebuffer, but only the ones apps get from SDL_GL_GetProcAddress: the
// engine's gl* bind to libGL directly (see the top), so its binds of
// framebuffer 0 would leave the FBO. These hand them to sdl12-compat's.
typedef void (*BindFramebufferFn)(GLenum, GLuint);
typedef void (*BufferFn)(GLenum);

static void *csneo_compat_gl(const char *name)
{
    void *sdl = dlopen("libSDL-1.2.real.so.0", RTLD_LAZY | RTLD_NOLOAD);
    void *(*get)(const char *) = sdl ? (void *(*)(const char *))dlsym(sdl, "SDL_GL_GetProcAddress") : NULL;
    void *fn = get ? get(name) : NULL;
    if (!fn)
        fn = dlsym(RTLD_NEXT, name);
    if (getenv("CSNEO_TRACE"))
        fprintf(stderr, "CSNeo: %s -> %s\n", name, get ? "sdl12-compat" : "libGL");
    return fn;
}

// Looked up on first use: after SDL_SetVideoMode, once the context exists.
#define CSNEO_COMPAT_GL(type, name, args, call)                                                                       \
    void name args                                                                                                     \
    {                                                                                                                  \
        static type fn;                                                                                                \
        if (!fn)                                                                                                       \
            fn = (type)csneo_compat_gl(#name);                                                                         \
        if (fn)                                                                                                        \
            fn call;                                                                                                   \
    }
CSNEO_COMPAT_GL(BindFramebufferFn, glBindFramebuffer, (GLenum target, GLuint fb), (target, fb))
CSNEO_COMPAT_GL(BindFramebufferFn, glBindFramebufferEXT, (GLenum target, GLuint fb), (target, fb))
CSNEO_COMPAT_GL(BufferFn, glDrawBuffer, (GLenum mode), (mode))
CSNEO_COMPAT_GL(BufferFn, glReadBuffer, (GLenum mode), (mode))

// The game draws its own cursor in the menus: hide the desktop's.
void *SDL_SetVideoMode(int w, int h, int bpp, unsigned flags)
{
    static void *(*real)(int, int, int, unsigned);
    static int (*show)(int);
    if (!real)
    {
        real = (void *(*)(int, int, int, unsigned))dlsym(RTLD_NEXT, "SDL_SetVideoMode");
        show = (int (*)(int))dlsym(RTLD_NEXT, "SDL_ShowCursor");
        if (!show)
        {
            // Not in the wrapper's list: the real SDL it loaded.
            void *sdl = dlopen("libSDL-1.2.real.so.0", RTLD_LAZY | RTLD_NOLOAD);
            if (sdl)
                show = (int (*)(int))dlsym(sdl, "SDL_ShowCursor");
        }
    }
    // Full screen (no gamescope): sdl12-compat scales the fixed 1024x768 GL
    // frame to the desktop's mode, aspect kept, on X11 and Wayland alike.
    // CSNEO_WINDOWED=1 keeps the cabinet's window (desktop test runs).
    const char *win = getenv("CSNEO_WINDOWED");
    if (!win || !*win || *win == '0')
        flags |= 0x80000000u; // SDL_FULLSCREEN
    void *surface = real ? real(w, h, bpp, flags) : NULL;
    if (surface && show && !getenv("CSNEO_SHOW_CURSOR"))
    {
        show(0);
        // Hidden and grabbed, SDL 1.2 keeps the pointer centred (relative
        // mode): mouse look is not stopped by the screen edge, and the
        // motion events still carry a window-clamped position for the menus.
        static int (*grab)(int);
        void *sdl = dlopen("libSDL-1.2.real.so.0", RTLD_LAZY | RTLD_NOLOAD);
        if (!grab)
            grab = (int (*)(int))(sdl ? dlsym(sdl, "SDL_WM_GrabInput") : dlsym(RTLD_NEXT, "SDL_WM_GrabInput"));
        if (grab && !getenv("CSNEO_NO_GRAB"))
            grab(1); // SDL_GRAB_ON
    }
    if (getenv("CSNEO_TRACE"))
    {
        GLint fb = -1;
        unsigned int dw = 0, dh = 0;
        glGetIntegerv(0x8CA6 /* GL_FRAMEBUFFER_BINDING */, &fb);
        Display *d = glXGetCurrentDisplay();
        GLXDrawable dr = glXGetCurrentDrawable();
        if (d && dr)
        {
            glXQueryDrawable(d, dr, GLX_WIDTH, &dw);
            glXQueryDrawable(d, dr, GLX_HEIGHT, &dh);
        }
        fprintf(stderr, "CSNeo: SDL_SetVideoMode %dx%d flags 0x%x, cursor %s, framebuffer %d, drawable %ux%u\n", w, h,
                flags, show ? "hidden" : "kept (no SDL_ShowCursor)", fb, dw, dh);
    }
    return surface;
}

int open64(const char *path, int flags, ...)
{
    static int (*real)(const char *, int, ...);
    if (!real)
        real = (int (*)(const char *, int, ...))dlsym(RTLD_NEXT, "open64");
    int mode = 0;
    if (flags & O_CREAT)
    {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, int);
        va_end(ap);
    }
    if (csneo_no_dsp(path))
        return -1;
    return real(path, flags, mode);
}

// --- Keys: the cabinet's SDL reported Linux evdev key codes as the scancode
// (key_mapSDL's table is evdev); rebuild it from the keysym. Also the
// board's keys: F5/F6 coin 1/2, F2 test (held), F3 service (held); F7/F8
// console and map (below).
#define SDL12_KEYDOWN 2
#define SDL12_KEYUP 3

// SDL 1.2 keysym -> Linux evdev code (sdl12-compat leaves the scancode 0
// for most keys).
static int sdl_to_evdev(int sym)
{
    // Printable keys: the physical key, from the X keymap (X keycode =
    // evdev + 8), so the layout (AZERTY...) does not move the bindings.
    if (sym > ' ' && sym < 0x7f)
    {
        static Display *dpy;
        if (!dpy)
            dpy = XOpenDisplay(NULL);
        KeyCode kc = dpy ? XKeysymToKeycode(dpy, (KeySym)sym) : 0;
        if (kc >= 8)
            return kc - 8;
    }
    if (sym >= SDLK_F1 && sym <= SDLK_F10)
        return 59 + sym - SDLK_F1;
    switch (sym)
    {
    case '0': return 11;
    case SDLK_ESCAPE: return 1;
    case SDLK_MINUS: return 12;
    case SDLK_EQUALS: return 13;
    case SDLK_BACKSPACE: return 14;
    case SDLK_TAB: return 15;
    case SDLK_LEFTBRACKET: return 26;
    case SDLK_RIGHTBRACKET: return 27;
    case SDLK_RETURN: return 28;
    case SDLK_LCTRL: return 29;
    case SDLK_SEMICOLON: return 39;
    case SDLK_QUOTE: return 40;
    case SDLK_BACKQUOTE: return 41;
    case SDLK_LSHIFT: return 42;
    case SDLK_BACKSLASH: return 43;
    case SDLK_COMMA: return 51;
    case SDLK_PERIOD: return 52;
    case SDLK_SLASH: return 53;
    case SDLK_RSHIFT: return 54;
    case SDLK_LALT: return 56;
    case SDLK_SPACE: return 57;
    case SDLK_CAPSLOCK: return 58;
    case SDLK_F11: return 87;
    case SDLK_F12: return 88;
    case SDLK_RCTRL: return 97;
    case SDLK_RALT: return 100;
    case SDLK_HOME: return 102;
    case SDLK_UP: return 103;
    case SDLK_PAGEUP: return 104;
    case SDLK_LEFT: return 105;
    case SDLK_RIGHT: return 106;
    case SDLK_END: return 107;
    case SDLK_DOWN: return 108;
    case SDLK_PAGEDOWN: return 109;
    case SDLK_INSERT: return 110;
    case SDLK_DELETE: return 111;
    }
    return 0;
}

// Console commands into the engine (Cbuf_AddText). The console's own key
// (ALT+F7) is GNOME's "move window", and display mode has no auto-start of
// a match map (the cabinet's management server, or the full loader's
// thread, does that): F7 toggles the console, F8 loads $CSNEO_MAP
// (default neo_01collision, the first gameplay map).
static void csneo_command(const char *cmd)
{
    static void (*addText)(const char *);
    if (!addText && csneo_engine)
        addText = (void (*)(const char *))dlsym(csneo_engine, "Cbuf_AddText");
    if (addText)
        addText(cmd);
    if (getenv("CSNEO_TRACE"))
        fprintf(stderr, "CSNeo: command %s", cmd);
}

// --- Mouse look. The client's IN_MouseMove reads the cursor with the
// engine's GetMousePos and recenters it with SetMousePos (cl_enginefuncs).
// On Linux these only work in the engine's "DInput" mode (positions summed
// from mouse motion), which nothing turns on; otherwise GetMousePos calls a
// Windows placeholder that writes nothing, and the client computes its
// mouse delta from stack garbage: the view yaw runs to huge values or NaN,
// the player looks out of the map and, with NaN angles, cannot move. The
// shim keeps that position itself from the SDL motion events (xrel/yrel).
static volatile int csneo_mouse_x, csneo_mouse_y; // motion since the last read

// The client never recenters the cursor (its IN_ResetMouse is empty on
// Linux) and takes cursor - window centre as the delta: return the centre
// plus the motion since the last call, as if the cursor were warped back.
void GetMousePos(int *pt)
{
    static int traced, *cx, *cy;
    if (!cx && csneo_engine)
    {
        cx = (int *)dlsym(csneo_engine, "window_center_x");
        cy = (int *)dlsym(csneo_engine, "window_center_y");
    }
    if (!traced++ && getenv("CSNEO_TRACE"))
        fprintf(stderr, "CSNeo: GetMousePos used (mouse look), centre %d %d\n", cx ? *cx : -1, cy ? *cy : -1);
    if (getenv("CSNEO_TRACE_MOUSE") && (csneo_mouse_x || csneo_mouse_y))
    {
        static void (*va)(float *);
        float a[3] = {0};
        if (!va && csneo_engine)
            va = (void (*)(float *))dlsym(csneo_engine, "hudGetViewAngles");
        if (va)
            va(a);
        fprintf(stderr, "CSNeo: GetMousePos delta %d %d angles %f %f %f\n", csneo_mouse_x, csneo_mouse_y, a[0], a[1], a[2]);
    }
    if (pt)
    {
        pt[0] = (cx ? *cx : 0) + csneo_mouse_x;
        pt[1] = (cy ? *cy : 0) + csneo_mouse_y;
    }
    csneo_mouse_x = csneo_mouse_y = 0;
}

void SetMousePos(int x, int y)
{
    (void)x;
    (void)y;
    csneo_mouse_x = csneo_mouse_y = 0;
}

static void *csneo_quit_thread(void *arg)
{
    (void)arg;
    sleep(3);
    fprintf(stderr, "CSNeo: Esc: exit\n");
    _exit(0);
}

static void csneo_key_event(unsigned char *e)
{
    if (e[0] == 4) // SDL_MOUSEMOTION: type, which, state, x, y, xrel, yrel
    {
        // Seen once: the filter and the queue get the same event.
        if (e[1] != 0x5a)
        {
            // Relative mode reports raw motion; the cabinet's mouse was a
            // high-resolution one (GetMouseSensitivity looks for a Razer).
            static int scale;
            if (!scale)
            {
                const char *m = getenv("CSNEO_MOUSE_SCALE");
                scale = m && atoi(m) > 0 ? atoi(m) : 3;
            }
            csneo_mouse_x += *(short *)(e + 8) * scale;
            csneo_mouse_y += *(short *)(e + 10) * scale;
            if (getenv("CSNEO_TRACE_MOUSE"))
                fprintf(stderr, "CSNeo: motion x %u y %u rel %d %d\n", *(unsigned short *)(e + 4),
                        *(unsigned short *)(e + 6), *(short *)(e + 8), *(short *)(e + 10));
            e[1] = 0x5a;
        }
        return;
    }
    if (e[0] != SDL12_KEYDOWN && e[0] != SDL12_KEYUP)
        return;
    // Seen by the filter already (it hands the same event to the queue).
    if (e[1] == 0x5a)
        return;
    e[1] = 0x5a;
    int down = e[0] == SDL12_KEYDOWN;
    int sym = *(int *)(e + 8);
    int code = sdl_to_evdev(sym);
    if (getenv("CSNEO_TRACE"))
        fprintf(stderr, "CSNeo key: %s sym %d scancode %d -> %d\n", down ? "down" : "up", sym, e[4], code);
    e[4] = code;
    switch (sym)
    {
    case SDLK_F5:
        if (down)
        {
            pcb_coin[0]++;
            csneo_card_touch();
        }
        break;
    case SDLK_F6:
        if (down)
        {
            pcb_coin[1]++;
            csneo_card_touch();
        }
        break;
    case SDLK_F4:
        if (down)
            csneo_card_touch();
        break;
    case SDLK_ESCAPE:
        // Quit (the cabinet had no way out): the engine's quit, then a hard
        // exit if it hangs.
        if (down && !getenv("CSNEO_NO_ESC_QUIT"))
        {
            pthread_t th;
            csneo_command("quit\n");
            if (pthread_create(&th, NULL, csneo_quit_thread, NULL) == 0)
                pthread_detach(th);
        }
        break;
    case SDLK_F2:
        pcb_test = down;
        break;
    case SDLK_F3:
        pcb_service = down;
        break;
    case SDLK_F7:
        if (down)
            csneo_command("toggleconsole\n");
        break;
    case SDLK_F8:
        if (down)
        {
            char cmd[128];
            const char *map = getenv("CSNEO_MAP");
            snprintf(cmd, sizeof(cmd), "map %s\n", map && *map ? map : "neo_01collision");
            csneo_command(cmd);
        }
        break;
    }
}

// The game handles its input in an SDL event filter (HandleEvent, set by
// sdl_main), which sees each event before the queue and swallows most keys,
// so the fix-up has to run in front of it.
typedef int (*EventFilter)(const void *event);
static EventFilter game_filter;

// --- TCP input (the launcher's, src/loader/input/tcpClient.c): with
// TCP_PORT set the keyboard and the mouse are the launcher's frames, the
// real ones ignored. TCP_MAP names each virtual input's key (`up=Key_w`,
// `b1=Key_Mouse1`: X keysym names, Mouse1..3 the buttons, WheelUp/Down);
// coin, test, service and card are the cabinet's PCB and card reader. The
// mouse rolls a counter on the pedal axes (input.mouse_wrap,
// mouse_screen [32768, 32768]: two counts a pixel), the right stick turns
// at CSNEO_STICK_SPEED pixels a second at full tilt (default 1500).
// --- Axis C++ (the cabinet DB client) reads $AXISCPP_DEPLOY/etc/axiscpp.conf;
// the dump's own names the cabinet's /app/mnt/contents2 paths, and without a
// parser and transport its DB thread calls a NULL factory. Unset (a launcher
// that does not write one): a configuration in /tmp naming the dump's
// csneo2/lib ones, from csneo2/linux (the game's folder, the current one).
__attribute__((constructor)) static void csneo_axis(void)
{
    char lib[4096], dir[256], path[4400];
    if (getenv("AXISCPP_DEPLOY") || !realpath("../lib", lib))
        return;
    snprintf(dir, sizeof(dir), "/tmp/csneo-axis-%u", (unsigned)getuid());
    static const char *const sub[] = {"", "/etc", "/lib"};
    for (int i = 0; i < 3; i++)
    {
        snprintf(path, sizeof(path), "%s%s", dir, sub[i]);
        mkdir(path, 0755);
    }
    static const char *const libs[] = {"libaxis_xercesc.so.0", "libaxis2_transport.so.0"};
    for (int i = 0; i < 2; i++)
    {
        char target[4400];
        snprintf(path, sizeof(path), "%s/lib/%s", dir, libs[i]);
        snprintf(target, sizeof(target), "%s/%s", lib, libs[i]);
        unlink(path);
        if (symlink(target, path) != 0)
            return;
    }
    snprintf(path, sizeof(path), "%s/etc/axiscpp.conf", dir);
    FILE *f = fopen(path, "w");
    if (!f)
        return;
    fprintf(f, "XMLParser:%s/lib/%s\nTransport_http:%s/lib/%s\n", dir, libs[0], dir, libs[1]);
    fclose(f);
    setenv("AXISCPP_DEPLOY", dir, 1);
}

#define TCP_EVENT 0x33 // an event made here (its `which`)
static int csneo_tcp = -1;
static unsigned char tcp_queue[64][32];
static int tcp_head, tcp_tail;

static int tcp_enabled(void)
{
    if (csneo_tcp < 0)
    {
        const char *port = getenv("TCP_PORT");
        csneo_tcp = port && atoi(port) > 0;
        if (csneo_tcp)
            csneo_tcp = tcpClientStart(NULL, NULL) == 0;
        fprintf(stderr, "CSNeo: TCP input %s\n", csneo_tcp ? "on" : "off");
    }
    return csneo_tcp;
}

// An X keysym name as SDL 1.2's key, or a mouse button (-1..-5); 0: none.
static int tcp_key(const char *name)
{
    static const struct
    {
        const char *name;
        int sym;
    } keys[] = {{"space", SDLK_SPACE}, {"Return", SDLK_RETURN}, {"Tab", SDLK_TAB}, {"BackSpace", SDLK_BACKSPACE},
                {"Escape", SDLK_ESCAPE}, {"Shift_L", SDLK_LSHIFT}, {"Shift_R", SDLK_RSHIFT},
                {"Control_L", SDLK_LCTRL}, {"Control_R", SDLK_RCTRL}, {"Alt_L", SDLK_LALT}, {"Alt_R", SDLK_RALT},
                {"Up", SDLK_UP}, {"Down", SDLK_DOWN}, {"Left", SDLK_LEFT}, {"Right", SDLK_RIGHT},
                {"Insert", SDLK_INSERT}, {"Delete", SDLK_DELETE}, {"Home", SDLK_HOME}, {"End", SDLK_END},
                {"Prior", SDLK_PAGEUP}, {"Next", SDLK_PAGEDOWN}, {"comma", SDLK_COMMA}, {"period", SDLK_PERIOD},
                {"minus", SDLK_MINUS}, {"equal", SDLK_EQUALS}, {"grave", SDLK_BACKQUOTE},
                {"Mouse1", -1}, {"Mouse2", -3}, {"Mouse3", -2}, {"WheelUp", -4}, {"WheelDown", -5}};
    if (name[0] && !name[1])
        return name[0] >= 'A' && name[0] <= 'Z' ? name[0] + 32 : (unsigned char)name[0];
    if (name[0] == 'F' && atoi(name + 1) >= 1 && atoi(name + 1) <= 15)
        return SDLK_F1 + atoi(name + 1) - 1;
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
        if (!strcmp(name, keys[i].name))
            return keys[i].sym;
    return 0;
}

// The cursor (the game's 1024x768 screen), where the clicks land.
static int tcp_x = 512, tcp_y = 384;

static void tcp_push(int type, int code, int mod)
{
    unsigned char *e = tcp_queue[tcp_head];
    if ((tcp_head + 1) % 64 == tcp_tail)
        return;
    memset(e, 0, sizeof(tcp_queue[0]));
    e[0] = type;
    e[1] = TCP_EVENT;
    if (type == SDL12_KEYDOWN || type == SDL12_KEYUP)
    {
        e[2] = type == SDL12_KEYDOWN;
        *(int *)(e + 8) = code;
        *(int *)(e + 12) = mod;
        *(unsigned short *)(e + 16) = code < 128 ? code : 0;
    }
    else if (type == 4) // SDL_MOUSEMOTION: state, x, y, xrel, yrel (code: the motion)
    {
        int dx = (short)(code & 0xffff), dy = (short)(code >> 16);
        tcp_x = tcp_x + dx < 0 ? 0 : tcp_x + dx > 1023 ? 1023 : tcp_x + dx;
        tcp_y = tcp_y + dy < 0 ? 0 : tcp_y + dy > 767 ? 767 : tcp_y + dy;
        e[2] = mod; // the buttons held
        *(unsigned short *)(e + 4) = tcp_x;
        *(unsigned short *)(e + 6) = tcp_y;
        *(short *)(e + 8) = dx;
        *(short *)(e + 10) = dy;
    }
    else // SDL_MOUSEBUTTONDOWN / UP: button, state, x, y (the cursor's)
    {
        e[2] = code;
        e[3] = type == 5;
        *(unsigned short *)(e + 4) = tcp_x;
        *(unsigned short *)(e + 6) = tcp_y;
    }
    tcp_head = (tcp_head + 1) % 64;
}

// The launcher's latest frame, as events (queued) and the PCB's state.
static void tcp_poll(void)
{
    static int held[32], heldCount;
    static uint32_t lastButtons;
    static int16_t lastAccel, lastBrake;
    static int first = 1;
    static struct timespec last;
    const char *names[32];
    int now[32], n = 0;

    int count = tcpClientKeys(names, 32);
    for (int i = 0; i < count; i++)
    {
        int k = tcp_key(names[i]);
        if (k)
            now[n++] = k;
    }
    int mod = 0;
    for (int i = 0; i < n; i++)
        mod |= now[i] == SDLK_LSHIFT ? KMOD_LSHIFT : now[i] == SDLK_RSHIFT ? KMOD_RSHIFT
             : now[i] == SDLK_LCTRL ? KMOD_LCTRL : now[i] == SDLK_LALT ? KMOD_LALT : 0;
    for (int i = 0; i < heldCount; i++)
    {
        int still = 0;
        for (int j = 0; j < n; j++)
            still |= now[j] == held[i];
        if (!still)
            held[i] < 0 ? tcp_push(6, -held[i], 0) : tcp_push(SDL12_KEYUP, held[i], mod);
    }
    for (int j = 0; j < n; j++)
    {
        int was = 0;
        for (int i = 0; i < heldCount; i++)
            was |= now[j] == held[i];
        if (!was)
            now[j] < 0 ? tcp_push(5, -now[j], 0) : tcp_push(SDL12_KEYDOWN, now[j], mod);
    }
    memcpy(held, now, sizeof(now[0]) * n);
    heldCount = n;

    uint32_t b1 = tcpInputButtons(0), b2 = tcpInputButtons(1);
    uint32_t pressed = b1 & ~lastButtons;
    if (pressed & TCP_COIN)
    {
        pcb_coin[0]++;
        csneo_card_touch();
    }
    if (pressed & TCP_CARD)
        csneo_card_touch();
    static uint32_t last2;
    if (b2 & ~last2 & TCP_COIN)
    {
        pcb_coin[1]++;
        csneo_card_touch();
    }
    last2 = b2;
    pcb_test = !!(b1 & TCP_TEST);
    pcb_service = !!(b1 & TCP_SERVICE);
    lastButtons = b1;

    // the mouse: the counter's motion (wrapping), the right stick's rate, as
    // SDL motion events (the menus' cursor, the mouse look: csneo_key_event)
    static float speed, restX, restY;
    if (!speed)
    {
        const char *v = getenv("CSNEO_STICK_SPEED");
        speed = v && atof(v) > 0 ? atof(v) : 1500;
    }
    int16_t accel = tcpInputAxis(0, TCP_ACCEL), brake = tcpInputAxis(0, TCP_BRAKE);
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    if (!first)
    {
        int dx = (int16_t)(accel - lastAccel) / 2, dy = (int16_t)(brake - lastBrake) / 2;
        float dt = (t.tv_sec - last.tv_sec) + (t.tv_nsec - last.tv_nsec) / 1e9f;
        if (dt > 0.1f)
            dt = 0.1f;
        float sx = tcpInputAxis(0, TCP_RX) / 32768.f, sy = tcpInputAxis(0, TCP_RY) / 32768.f;
        // past a deadzone, squared: slow and precise when tilted a little
        sx = fabsf(sx) < 0.15f ? 0 : sx * fabsf(sx);
        sy = fabsf(sy) < 0.15f ? 0 : sy * fabsf(sy);
        restX += sx * speed * dt;
        restY += sy * speed * dt;
        dx += (int)restX;
        dy += (int)restY;
        restX -= (int)restX;
        restY -= (int)restY;
        if (dx || dy)
        {
            int buttons = 0;
            for (int i = 0; i < heldCount; i++)
                if (held[i] < 0 && held[i] >= -3)
                    buttons |= 1 << (-held[i] - 1);
            tcp_push(4, (dx & 0xffff) | (dy << 16), buttons);
        }
    }
    first = 0;
    last = t;
    lastAccel = accel;
    lastBrake = brake;
}

static int csneo_filter(const void *event)
{
    const unsigned char *e = event;
    // TCP input: the real keyboard and mouse are not the game's
    if (tcp_enabled() && e[0] >= SDL12_KEYDOWN && e[0] <= 6 && e[1] != TCP_EVENT && e[1] != 0x5a)
        return 0;
    csneo_key_event((unsigned char *)event);
    return game_filter ? game_filter(event) : 1;
}

void SDL_SetEventFilter(EventFilter filter)
{
    static void (*real)(EventFilter);
    if (!real)
    {
        void *sdl = dlopen("libSDL-1.2.so.0", RTLD_LAZY | RTLD_NOLOAD);
        real = (void (*)(EventFilter))dlsym(sdl ? sdl : RTLD_NEXT, "SDL_SetEventFilter");
    }
    game_filter = filter;
    if (getenv("CSNEO_TRACE"))
        fprintf(stderr, "CSNeo: SDL_SetEventFilter(%p) wrapped\n", (void *)filter);
    real(csneo_filter);
}

int SDL_PollEvent(void *event)
{
    static int (*real)(void *);
    if (!real)
    {
        void *sdl = dlopen("libSDL-1.2.so.0", RTLD_LAZY | RTLD_NOLOAD);
        real = (int (*)(void *))dlsym(sdl ? sdl : RTLD_NEXT, "SDL_PollEvent");
    }
    if (!csneo_engine)
    {
        Dl_info info;
        if (dladdr(__builtin_return_address(0), &info) && info.dli_fname)
            csneo_engine = dlopen(info.dli_fname, RTLD_LAZY | RTLD_NOLOAD);
    }
    // TCP input: the launcher's events first, through the game's filter as
    // SDL's own would go
    if (tcp_enabled())
    {
        if (tcp_tail == tcp_head)
            tcp_poll();
        while (tcp_tail != tcp_head)
        {
            unsigned char e[32];
            memcpy(e, tcp_queue[tcp_tail], sizeof(e));
            tcp_tail = (tcp_tail + 1) % 64;
            if (csneo_filter(e))
            {
                if (event)
                    memcpy(event, e, 24);
                return 1;
            }
        }
    }
    // Frame cap: czero/config.cfg (re-run at every map load) says fps_max
    // 1000. The cabinet's display sync held it at 60; uncapped here, frames
    // of ~1 ms break GoldSrc's player movement (the local player cannot
    // move, only look around; bots, run by the server, are fine). Keep
    // fps_max at CSNEO_FPS_MAX (default 100), checked once a second.
    static time_t fps_checked;
    if (csneo_engine && time(NULL) != fps_checked)
    {
        static float (*getv)(const char *);
        static void (*setv)(const char *, float);
        fps_checked = time(NULL);
        if (!getv)
        {
            getv = (float (*)(const char *))dlsym(csneo_engine, "Cvar_VariableValue");
            setv = (void (*)(const char *, float))dlsym(csneo_engine, "Cvar_SetValue");
        }
        const char *f = getenv("CSNEO_FPS_MAX");
        float cap = f && *f ? atof(f) : 100;
        if (getv && setv && cap > 0 && getv("fps_max") > cap)
            setv("fps_max", cap);
    }
    // CSNEO_PLAYCMD="cmd|cmd|...": console commands sent 10 s apart once a
    // hosted match is up (renderer tests in headless runs).
    static int playcmd_next;
    const char *pc = getenv("CSNEO_PLAYCMD");
    if (pc && csneo_play_start && time(NULL) >= csneo_play_start + 10 * (playcmd_next + 1))
    {
        int i = 0;
        for (const char *c = pc; *c; i++)
        {
            size_t n = strcspn(c, "|");
            if (i == playcmd_next)
            {
                char cmd[256];
                snprintf(cmd, sizeof(cmd), "%.*s\n", (int)n, c);
                if (!strncmp(cmd, "@pos", 4))
                {
                    // The local player's server entity (edict 1): origin at
                    // +0x88 (entvars_t at +0x80, HLSDK layout).
                    void *(*edict)(int) = (void *(*)(int))dlsym(csneo_engine, "EDICT_NUM");
                    float (*cv)(const char *) = (float (*)(const char *))dlsym(csneo_engine, "Cvar_VariableValue");
                    static const char *names[] = {"sensitivity", "m_yaw", "m_pitch", "zoom_sensitivity_ratio", "m_filter",
                                                  "cl_forwardspeed", "cl_yawspeed", "fps_max", "host_framerate", "sv_battle_start", NULL};
                    for (int k = 0; cv && names[k]; k++)
                        fprintf(stderr, "CSNeo: cvar %s = %f\n", names[k], cv(names[k]));
                    float *rd = (float *)dlsym(csneo_engine, "r_refdef");
                    if (rd)
                    {
                        fprintf(stderr, "CSNeo: r_refdef");
                        for (int k = 0; k < 64; k++)
                            fprintf(stderr, " %d:%.1f", k, rd[k]);
                        fprintf(stderr, "\n");
                    }
                    for (int e = 1; edict && e <= 10; e++)
                    {
                        char *v = (char *)edict(e) + 0x80; // entvars_t
                        float *o = (float *)(v + 8), *va = (float *)(v + 116), *vo = (float *)(v + 372);
                        fprintf(stderr, "CSNeo: edict %d origin %.1f %.1f %.1f v_angle %.1f %.1f movetype %d solid %d flags %#x button %#x view_ofs %.1f deadflag %d health %.0f\n",
                                e, o[0], o[1], o[2], va[0], va[1], *(int *)(v + 264), *(int *)(v + 268), *(int *)(v + 420),
                                *(int *)(v + 384), vo[2], *(int *)(v + 368), *(float *)(v + 352));
                        if (e > 2)
                            break;
                    }
                }
                else
                    csneo_command(cmd);
                fprintf(stderr, "CSNeo: playcmd %s", cmd);
            }
            c += n + (c[n] == '|');
        }
        playcmd_next++;
    }
    for (;;)
    {
        int r = real(event);
        const unsigned char *e = event;
        // TCP input: a real key or mouse event the filter did not see (none
        // set yet) is dropped too
        if (r && e && csneo_tcp > 0 && e[0] >= SDL12_KEYDOWN && e[0] <= 6 && e[1] != TCP_EVENT && e[1] != 0x5a)
            continue;
        if (r && event)
            csneo_key_event(event);
        return r;
    }
}

// --- glXChooseFBConfig: relax the attribute matching for Mesa.
// SDL 1.2's X11 driver calls this with the GL attributes set by the engine.
// If the exact match fails, retry with a minimal attribute list (just
// doublebuffer) so Mesa finds a visual.
typedef GLXFBConfig *(*ChooseFBConfigFn)(Display *, int, const int *, int *);

GLXFBConfig *glXChooseFBConfig(Display *dpy, int screen, const int *attrib_list, int *nelements)
{
    static ChooseFBConfigFn real;
    if (!real)
        real = (ChooseFBConfigFn)dlsym(RTLD_NEXT, "glXChooseFBConfig");
    if (!real)
        return NULL;

    GLXFBConfig *configs = real(dpy, screen, attrib_list, nelements);
    if (getenv("CSNEO_TRACE"))
    {
        fprintf(stderr, "CSNeo: glXChooseFBConfig full attrs result=%p nelements=%d\n", (void *)configs, nelements ? *nelements : 0);
        for (int i = 0; attrib_list && attrib_list[i] != None; i += 2)
            fprintf(stderr, "  attr[%d]=%d val=%d\n", i / 2, attrib_list[i], attrib_list[i + 1]);
    }
    if (configs)
        return configs;

    // No match with the full attribute list. Retry with just doublebuffer
    // so Mesa finds a standard 24-bit visual.
    int minimal[] = {GLX_DOUBLEBUFFER, 1, None};
    configs = real(dpy, screen, minimal, nelements);
    if (getenv("CSNEO_TRACE"))
        fprintf(stderr, "CSNeo: glXChooseFBConfig minimal attrs result=%p nelements=%d\n", (void *)configs, nelements ? *nelements : 0);
    if (configs && nelements)
        *nelements = 1;
    return configs;
}

// glXChooseFBConfigSGIX: same relaxation.
typedef GLXFBConfig *(*ChooseFBConfigSGIXFn)(Display *, int, int *, int *);
GLXFBConfig *glXChooseFBConfigSGIX(Display *dpy, int screen, int *attrib_list, int *nelements)
{
    static ChooseFBConfigSGIXFn real;
    if (!real)
        real = (ChooseFBConfigSGIXFn)dlsym(RTLD_NEXT, "glXChooseFBConfigSGIX");
    if (getenv("CSNEO_TRACE"))
        fprintf(stderr, "CSNeo: glXChooseFBConfigSGIX called\n");
    if (!real)
        return NULL;

    GLXFBConfig *configs = real(dpy, screen, attrib_list, nelements);
    if (configs)
        return configs;

    int minimal[] = {GLX_DOUBLEBUFFER, 1, None};
    configs = real(dpy, screen, minimal, nelements);
    if (configs && nelements)
        *nelements = 1;
    return configs;
}
