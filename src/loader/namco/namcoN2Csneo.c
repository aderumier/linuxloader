// Counter Strike NEO (csneo2): a Namco System N2 title that is, unlike the
// Wangan games, not a Namco clSystemN2 app. The cabinet runs Valve's GoldSrc
// HLDS: hlds_amd (a stripped launcher, the one TeknoParrot runs) dlopen's
// engine_amd.so (the client + dedicated-server engine, the czero mod) from its
// working directory, and the two play over loopback.
//
// engine_amd.so is the rendering build: a full "Neo" OpenGL engine
// (Neo_RenderAll, CNeoOpenGLMaterialImpl, the NEO_CGFX_* Cg shader path) on
// SDL 1.2 + GL 1.x. The cabinet's display is a second, NVIDIA-only "Alchemy"
// SystemModule (not in this dump), but the engine's own GL window is enough to
// show the game on a PC's X display. The engine's Cg path needs NVIDIA's Cg;
// on a non-NVIDIA GPU the Cg/GL bridge (libCgGL.so) is replaced by a no-op
// shim (libs/linux_x86/libCgGL.so) whose cgGLLoadProgram / cgGLIsProfile-
// Supported answer "not loaded / not supported", steering the shader init down
// the engine's own GLSL fallback.
//
// The hardware it expects (the USB coin/hasp dongle, the magnetic card reader,
// the cabinet management network) is absent, so the install below keeps the
// boot from dying: the hasp login (hasp_login, which the USB class wraps), the
// card reader, and the cabinet management channel.
//
// The Wangan hooks (namcoN2.c) do not apply: clSystemN2, adm*, gRomInfo, the
// Alchemy ig* engine and clKickback are all absent. And unlike those, the
// symbols to patch live in the dlopen'd engine, not the main program (the
// launcher has only ~71 dynamic symbols), so they are looked up in the
// engine's own .dynsym below. The build is stripped, but its dynamic symbol
// table is complete (29 882 entries), so every hook goes by name; the few
// static helpers (CheckCSVLine / CheckCSVColumn) are the engine's own
// _Z12CheckCSVLine... / _Z14CheckCSVColumn... entries.
//
// On Windows the engine is a Linux shared object the loader loads natively
// (the game's dlopen goes through the loader's bridge, which maps its
// segments into this process): its dynamic symbols are the resolver's native
// exports, and the launcher's own dlopen import is hooked (importHook.h) to
// run the install when the engine appears.

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#if !defined(_WIN32)
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>
#else
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <direct.h>
#include <io.h>
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#endif

#include "../common/importHook.h"
#include "namcoN2.h"
#include "../config/config.h"
#include "../log/log.h"

#ifdef _WIN32
// The resolver's view of the natively loaded engine (see
// elfLoader/symbolResolver.cpp), and the import hook (common/importHook.h).
void *bridgeFindNativeSymbol(const char *name);
void *hookExecutableImport(const char *name, void *replacement);
#endif

// ---------------------------------------------------------------------------
// The dlopen'd engine: the object whose file name is engine_*.so. The launcher
// dlopen's it in main(), which runs after the loader's initMain() (where the
// install is requested), so the install runs when the engine appears in the
// process's loaded objects: the launcher NEEDs libdl, so its dlopen calls go
// through the libdl wrapper and can be interposed here.

void namcoN2CsneoInstall(void);

static void csneoInstallFromHandle(void *handle);

// The cabinet's free-disk remap, called from the loader's openat funnel
// (redirections/filesystemShared.c): the engine's opens are raw
// openat(AT_FDCWD, ...) syscalls, which the loader's open(2) interposition
// never sees. Only the cabinet's freespace paths are remapped (onto the
// dump's TeknoParrot/ copy); everything else falls through untouched.
// Writes are not remapped: the TeknoParrot tree is read-only config and the
// cabinet's writes (CloseTime, the player data) have nowhere to go.
const char *csneoMapFreespace(const char *path, int flags, char *buf, size_t size);

int csneoOpenatRemap(int dirfd, const char *path, int flags, char *buf, size_t size)
{
    (void)dirfd;
    return csneoMapFreespace(path, flags, buf, size) != NULL;
}

// Map the engine's cabinet free-disk path ("...freespace/contents2/...") onto
// the dump's copies. The game's own mod files (freespace/contents2/czero/*)
// are the real czero/ tree under the workdir; the cabinet config
// (freespace/contents2/setting.ini, CloseTime.ini, usercfg.ini, ...) is the
// TeknoParrot/ tree. Returns the mapped path in buf, or NULL if the path is
// not a freespace one (or is a write, which has nowhere to go).
const char *csneoMapFreespace(const char *path, int flags, char *buf, size_t size)
{
    static char workDir[PATH_MAX];
    const char *rest;
    const char *freespace;
    if (!workDir[0])
    {
#ifdef _WIN32
        if (!GetCurrentDirectoryA(sizeof(workDir), workDir))
            workDir[0] = '\0';
#else
        if (!getcwd(workDir, sizeof(workDir)))
            workDir[0] = '\0';
#endif
    }
    if (!strncmp(path, "freespace/", 10))
        rest = path + 10;
    else if (!strncmp(path, "/freespace/", 11))
        rest = path + 11;
    else if ((freespace = strstr(path, "/freespace/")) != NULL)
        rest = freespace + strlen("/freespace/");
    else
        return NULL;
    if (flags & (O_WRONLY | O_RDWR | O_CREAT | O_TRUNC | O_APPEND))
        return NULL; // writes have nowhere to go in the read-only dump
    // freespace/contents2/czero/<x> -> <workdir>/czero/<x> (the real mod),
    // falling back to <workdir>/valve/<x> (the base game) when the mod does
    // not override the file (gfx.wad, fonts.wad, decals.wad, ...).
    if (!strncmp(rest, "contents2/czero/", 16))
    {
        snprintf(buf, size, "%s/czero/%s", workDir, rest + 16);
        if (access(buf, F_OK) != 0)
            snprintf(buf, size, "%s/valve/%s", workDir, rest + 16);
    }
    else if (!strncmp(rest, "contents2/", 10))
    {
        // freespace/contents2/<config> -> <workdir>/TeknoParrot/<config>
        snprintf(buf, size, "%s/TeknoParrot/%s", workDir, rest + 10);
#ifdef _WIN32
        if (!strcmp(rest + 10, "setting.ini"))
            csneoFreeplay(buf);
#endif
    }
    else
        snprintf(buf, size, "%s/TeknoParrot/%s", workDir, rest);
    return buf;
}

#ifndef _WIN32
static int csneoInstalled;

// The cabinet's libSDL-1.2.so.0 / libCgGL.so (in csneo2/lib, found through
// the engine's RPATH "../lib", which beats LD_LIBRARY_PATH) route every GL
// call through the Alchemy "adm*" GPU driver - the cabinet's NVIDIA system
// module, absent on a PC. With them the engine cannot open a window (SDL_Init
// and the GLX visual match fail). A standard SDL 1.2 (and the CgGL shim) must
// be loaded into the global scope first: the engine's later dlopen resolves
// its SDL_*/cgGL* imports against them instead of the cabinet libs.
static void csneoPreloadStandardLibs(void *(*realDlopen)(const char *, int))
{
    const char *dir = getenv("CSNEO_LIBS");
    static char sdl[4096], cggl[4096], adm[4096];
    if (!dir)
        return;
    snprintf(sdl, sizeof(sdl), "%s/libSDL-1.2.so.0", dir);
    if (access(sdl, R_OK) == 0)
        realDlopen(sdl, RTLD_NOW | RTLD_GLOBAL);
    snprintf(cggl, sizeof(cggl), "%s/libCgGL.so", dir);
    if (access(cggl, R_OK) == 0)
        realDlopen(cggl, RTLD_NOW | RTLD_GLOBAL);
    snprintf(adm, sizeof(adm), "%s/libSDLAdm.so", dir);
    if (access(adm, R_OK) == 0)
        realDlopen(adm, RTLD_NOW | RTLD_GLOBAL);
}

// Preload only the shims (CgGL, SDLAdm) that the engine needs but that are
// not in the RPATH library's dependency chain. The standard SDL 1.2 is found
// via the RPATH swap in csneo2/lib/ and must NOT be preloaded a second time
// into the global scope (it breaks the X11 video driver init).
static void csneoPreloadShims(void *(*realDlopen)(const char *, int))
{
    const char *dir = getenv("CSNEO_LIBS");
    static char cggl[4096], adm[4096];
    if (!dir)
        return;
    snprintf(cggl, sizeof(cggl), "%s/libCgGL.so", dir);
    if (access(cggl, R_OK) == 0)
        realDlopen(cggl, RTLD_NOW | RTLD_GLOBAL);
    snprintf(adm, sizeof(adm), "%s/libSDLAdm.so", dir);
    if (access(adm, R_OK) == 0)
        realDlopen(adm, RTLD_NOW | RTLD_GLOBAL);
}

void *dlopen(const char *filename, int flags)
{
    static void *(*realDlopen)(const char *, int);
    if (!realDlopen)
        realDlopen = (void *(*)(const char *, int))dlsym(RTLD_NEXT, "dlopen");
    // Preload the shims (SDL_ADM_GetDevice, CgGL) into the global scope so
    // the engine's PLT resolves them. Do NOT preload libSDL-1.2.so.0: the
    // RPATH swap (csneo2/lib/libSDL-1.2.so.0 -> standard SDL) is sufficient,
    // and a second SDL 1.2 in the global scope breaks the X11 video driver.
    if (filename && strstr(filename, "engine_") != NULL)
        csneoPreloadShims(realDlopen);
    void *handle = realDlopen(filename, flags);
    if (handle && filename && strstr(filename, "engine_") != NULL)
        csneoInstallFromHandle(handle);
    if (handle && filename)
        dlopenObserved(filename, handle);
    return handle;
}

static uintptr_t engineBase;
static const Elf32_Sym *engineSymtab;
static const char *engineStrtab;
static const Elf32_Word *engineHash;
static uint32_t engineSymbolCount;
static void *engineHandle;

// The engine is the dlopen'd object whose file name is engine_*.so (the
// launcher's and the game dll's code is also RWE, so a flags match alone is
// ambiguous; and the .so has no DT_SONAME, a cabinet build artifact).
static int cacheEngine(struct dl_phdr_info *info, size_t size, void *data)
{
    (void)size;
    (void)data;
    const char *lpath = info->dlpi_name;
    if (!lpath || strstr(lpath, "engine_") == NULL || strstr(lpath, ".so") == NULL)
        return 1; // not the engine
    for (int i = 0; i < info->dlpi_phnum; i++)
    {
        const ElfW(Phdr) *ph = &info->dlpi_phdr[i];
        if (ph->p_type != PT_DYNAMIC)
            continue;
        for (const ElfW(Dyn) *d = (const ElfW(Dyn) *)(info->dlpi_addr + ph->p_vaddr); d->d_tag != DT_NULL; d++)
        {
            if (d->d_tag == DT_SYMTAB)
                engineSymtab = (const Elf32_Sym *)(uintptr_t)d->d_un.d_ptr;
            else if (d->d_tag == DT_STRTAB)
                engineStrtab = (const char *)(uintptr_t)d->d_un.d_ptr;
            else if (d->d_tag == DT_HASH)
                engineHash = (const Elf32_Word *)(uintptr_t)d->d_un.d_ptr;
        }
    }
    if (!engineSymtab)
        return 1;
    engineBase = (uintptr_t)info->dlpi_addr;
    return 0; // found it, stop
}

static void cacheEngineNow(void)
{
    if (!engineBase)
    {
        dl_iterate_phdr(cacheEngine, NULL);
        if (engineHash)
            engineSymbolCount = engineHash[1];
    }
}

// Called from the dlopen interposer when the engine is loaded: use dlinfo
// to get the engine's link_map, then walk its program headers for the
// dynamic segment. (RTLD_DI_LINKMAP returns a struct link_map *, not a
// dl_phdr_info.)
static void csneoInstallFromHandle(void *handle)
{
    struct link_map *map;
    if (csneoInstalled)
        return;
    engineHandle = handle;
    int ok = dlinfo(handle, RTLD_DI_LINKMAP, &map);
    if (ok != 0 || !map || !map->l_ld)
        return;
    engineBase = (uintptr_t)map->l_addr;
    for (const ElfW(Dyn) *d = map->l_ld; d->d_tag != DT_NULL; d++)
    {
        if (d->d_tag == DT_SYMTAB)
            engineSymtab = (const Elf32_Sym *)(uintptr_t)d->d_un.d_ptr;
        else if (d->d_tag == DT_STRTAB)
            engineStrtab = (const char *)(uintptr_t)d->d_un.d_ptr;
        else if (d->d_tag == DT_HASH)
            engineHash = (const Elf32_Word *)(uintptr_t)d->d_un.d_ptr;
    }
    if (engineSymtab && engineHash)
    {
        csneoInstalled = 1;
        namcoN2CsneoInstall();
    }
}

static unsigned long elfHash(const char *name)
{
    unsigned long h = 0, g;
    while (*name)
    {
        h = (h << 4) + (unsigned char)*name++;
        if ((g = h & 0xf0000000))
            h ^= g >> 24;
        h &= ~g;
    }
    return h;
}

static void *engineSymbol(const char *name)
{
    cacheEngineNow();
    if (engineSymtab && engineStrtab && engineHash)
    {
        uint32_t nbucket = engineHash[0];
        const Elf32_Word *bucket = engineHash + 2, *chain = bucket + nbucket;
        for (Elf32_Word i = bucket[elfHash(name) % nbucket]; i != STN_UNDEF; i = chain[i])
            if (engineSymtab[i].st_shndx != SHN_UNDEF && strcmp(engineStrtab + engineSymtab[i].st_name, name) == 0)
                return (void *)(uintptr_t)engineSymtab[i].st_value;
    }
    // The engine's SYSV hash (DT_HASH) covers only a subset of its dynamic
    // symbols; fall back to dlsym on the engine's dlopen handle for the rest.
    if (engineHandle)
        return dlsym(engineHandle, name);
    return NULL;
}

static int writable(void *address, size_t n)
{
    uintptr_t page = (uintptr_t)address & ~(uintptr_t)0xfff;
    size_t len = ((uintptr_t)address + n - page + 0xfff) & ~(size_t)0xfff;
    if (mprotect((void *)page, len, PROT_READ | PROT_WRITE | PROT_EXEC) == 0)
        return 1;
    if (getenv("CSNEO_TRACE"))
    {
        fprintf(stderr, "CSNeo: mprotect RWX failed on %p len=%zu errno=%d (%s)\n", (void *)page, len, errno, strerror(errno));
        FILE *f = fopen("/proc/self/maps", "r");
        if (f)
        {
            char line[512];
            while (fgets(line, sizeof(line), f))
                fprintf(stderr, "  %s", line);
            fclose(f);
        }
    }
    return 0;
}
#else
// Windows: the engine is loaded natively by the loader's dlopen bridge
// (bridgeLoadNeededLibrary), its dynamic symbols among the resolver's native
// exports. The launcher's own dlopen import is hooked so the install runs
// when the engine appears.

static int csneoEngineLoaded;
static void *(*csneoRealDlopen)(const char *, int);

static void csneoWindowsPreloadShims(void);

// The engine's display manager (adm*: NVIDIA's driver, linked into the
// engine and into libambizdev-nsl.so) builds an LDT segment for its thread
// data (modify_ldt), which Windows has not: its imports answer "no device"
// instead, before the engine's own definitions are registered.
void loaderRegisterNativeSymbol(const char *name, void *address);
#include <glad/gl.h>
GLADapiproc gladGlLoader(const char *name);

// The ADM calls the engine makes outside that driver (the Linux shim's,
// libs/linux_x86/csneo_display.c): SDL_ADM_GetDevice, the video memory
// queries, the swap interval, and the Neo renderer's render-to-texture
// (CNeoPixelBufferADMImpl: a pbuffer it draws into on a context of its own,
// then copies into a texture with the window's context made current on it).
// Here all in the one context SDL.dll gave the window: each pbuffer is a
// framebuffer object, "making a context current" on it binds it, on the
// window binds framebuffer 0; the engine's own contexts are that context.
#define ADM_WIDTH 0x802
#define ADM_HEIGHT 0x803
#define ADM_WINDOW 0x57494e44u // the window's drawable (pbuffers: their slot + 1)
#define ADM_CONTEXT 0x43545831u
#define ADM_PBUFFERS 32
#define ADM_FRAMEBUFFER 0x8D40
#define ADM_RENDERBUFFER 0x8D41
#define ADM_COLOR0 0x8CE0
#define ADM_DEPTH 0x8D00
#define ADM_STENCIL 0x8D20
#define ADM_DEPTH24_STENCIL8 0x88F0

typedef struct
{
    int used, width, height;
    GLuint fbo, color, depth;
} AdmPbuffer;

static AdmPbuffer admPbuffers[ADM_PBUFFERS];
static uint32_t admDraw = ADM_WINDOW;
static int admTrace = -1;

static int admTraced(void)
{
    if (admTrace < 0)
        admTrace = getenv("CSNEO_TRACE") != NULL;
    return admTrace;
}

static struct
{
    int pad[6];
    uint32_t context; // +0x18: the window's graphics context
} admWindow = {{0}, ADM_CONTEXT};

static struct
{
    int magic;
    void *device; // +4
    void *window; // +8
} admDevice = {0x49564544, &admDevice, &admWindow};

#define ADM __attribute__((force_align_arg_pointer))

ADM static void *admGetDevice(int index)
{
    (void)index;
    return &admDevice;
}

ADM static void *admChooseFBConfigi(void *dev, int n, const int *attribs, int max, int *count)
{
    static int config = 1;
    (void)dev;
    (void)n;
    (void)attribs;
    (void)max;
    if (count)
        *count = 1;
    int *out = malloc(sizeof(int));
    if (out)
        *out = config;
    return out;
}

ADM static int admFree(void *p)
{
    free(p);
    return 1;
}

static AdmPbuffer *admPbuffer(uint32_t handle)
{
    return handle >= 1 && handle <= ADM_PBUFFERS && admPbuffers[handle - 1].used ? &admPbuffers[handle - 1] : NULL;
}

ADM static uint32_t admCreatePbufferi(void *dev, void *config, const int *attribs)
{
    int width = 1024, height = 1024, slot = -1;
    GLint fbo = 0, renderbuffer = 0;
    (void)dev;
    (void)config;
    for (int i = 0; attribs && attribs[i]; i += 2)
        if (attribs[i] == ADM_WIDTH)
            width = attribs[i + 1];
        else if (attribs[i] == ADM_HEIGHT)
            height = attribs[i + 1];
    for (int i = 0; i < ADM_PBUFFERS && slot < 0; i++)
        if (!admPbuffers[i].used)
            slot = i;
    if (slot < 0 || !glad_glGenFramebuffersEXT)
        return 0;
    AdmPbuffer *pb = &admPbuffers[slot];
    glad_glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo);
    glad_glGetIntegerv(GL_RENDERBUFFER_BINDING, &renderbuffer);
    glad_glGenRenderbuffersEXT(1, &pb->color);
    glad_glBindRenderbufferEXT(ADM_RENDERBUFFER, pb->color);
    glad_glRenderbufferStorageEXT(ADM_RENDERBUFFER, GL_RGBA8, width, height);
    glad_glGenRenderbuffersEXT(1, &pb->depth);
    glad_glBindRenderbufferEXT(ADM_RENDERBUFFER, pb->depth);
    glad_glRenderbufferStorageEXT(ADM_RENDERBUFFER, ADM_DEPTH24_STENCIL8, width, height);
    glad_glGenFramebuffersEXT(1, &pb->fbo);
    glad_glBindFramebufferEXT(ADM_FRAMEBUFFER, pb->fbo);
    glad_glFramebufferRenderbufferEXT(ADM_FRAMEBUFFER, ADM_COLOR0, ADM_RENDERBUFFER, pb->color);
    glad_glFramebufferRenderbufferEXT(ADM_FRAMEBUFFER, ADM_DEPTH, ADM_RENDERBUFFER, pb->depth);
    glad_glFramebufferRenderbufferEXT(ADM_FRAMEBUFFER, ADM_STENCIL, ADM_RENDERBUFFER, pb->depth);
    GLenum status = glad_glCheckFramebufferStatusEXT(ADM_FRAMEBUFFER);
    glad_glBindRenderbufferEXT(ADM_RENDERBUFFER, renderbuffer);
    glad_glBindFramebufferEXT(ADM_FRAMEBUFFER, fbo);
    pb->used = 1;
    pb->width = width;
    pb->height = height;
    if (admTraced())
        log_info("CSNeo ADM: pbuffer %d %dx%d = framebuffer %u (status %#x)", slot + 1, width, height, pb->fbo,
                 status);
    return (uint32_t)slot + 1;
}

ADM static int admDestroyPbuffer(uint32_t handle)
{
    AdmPbuffer *pb = admPbuffer(handle);
    if (!pb)
        return 1;
    if (admDraw == handle)
    {
        glad_glBindFramebufferEXT(ADM_FRAMEBUFFER, 0);
        admDraw = ADM_WINDOW;
    }
    glad_glDeleteFramebuffersEXT(1, &pb->fbo);
    glad_glDeleteRenderbuffersEXT(1, &pb->color);
    glad_glDeleteRenderbuffersEXT(1, &pb->depth);
    memset(pb, 0, sizeof(*pb));
    return 1;
}

ADM static uint32_t admCreateGraphicsContext(void *dev, void *config, uint32_t window, uint32_t share)
{
    (void)dev;
    (void)config;
    (void)window;
    (void)share;
    return ADM_CONTEXT;
}

ADM static int admDestroyContext(uint32_t context)
{
    (void)context;
    return 1;
}

ADM static int admMakeContextCurrent(uint32_t context, uint32_t draw, uint32_t read)
{
    AdmPbuffer *pb = admPbuffer(draw);
    (void)read;
    if (!context || !glad_glBindFramebufferEXT)
        return 1;
    glad_glBindFramebufferEXT(ADM_FRAMEBUFFER, pb ? pb->fbo : 0);
    admDraw = pb ? draw : ADM_WINDOW;
    if (pb)
    {
        glad_glDrawBuffer(ADM_COLOR0);
        glad_glReadBuffer(ADM_COLOR0);
    }
    else
    {
        glad_glDrawBuffer(GL_BACK);
        glad_glReadBuffer(GL_BACK);
    }
    return 1;
}

ADM static uint32_t admGetCurrentContext(void)
{
    return ADM_CONTEXT;
}

ADM static uint32_t admGetCurrentDrawable(void)
{
    return admDraw;
}

ADM static int admGetDrawableAttribi(uint32_t draw, int attribute, int *value)
{
    AdmPbuffer *pb = admPbuffer(draw);
    GLint viewport[4] = {0, 0, 0, 0};

    if (!value)
        return 0;
    *value = 0;
    if (!pb)
    {
        static HDC(WINAPI * currentDc)(void);
        if (!currentDc)
            *(FARPROC *)&currentDc = GetProcAddress(GetModuleHandleA("opengl32.dll"), "wglGetCurrentDC");
        HDC dc = currentDc ? currentDc() : NULL;
        RECT rect;
        if (dc && WindowFromDC(dc) && GetClientRect(WindowFromDC(dc), &rect))
        {
            viewport[2] = rect.right - rect.left;
            viewport[3] = rect.bottom - rect.top;
        }
    }
    if (attribute == ADM_WIDTH)
        *value = pb ? pb->width : viewport[2];
    else if (attribute == ADM_HEIGHT)
        *value = pb ? pb->height : viewport[3];
    else
        return 0;
    return 1;
}

// 0x200: video memory, 0x207: free (KB; the "video memory usage" readouts).
ADM static int admGetDeviceAttribi(void *dev, int attribute, int *value)
{
    (void)dev;
    if (!value)
        return 0;
    *value = attribute == 0x200 ? 256 * 1024 : attribute == 0x207 ? 128 * 1024 : 0;
    return attribute == 0x200 || attribute == 0x207;
}

ADM static int admSwapInterval(int interval)
{
    (void)interval;
    return 1;
}

// Cg: the engine's cg*/cgGL* bind to NVIDIA's Windows Cg (cg.dll, cgGL.dll:
// cdecl, as the engine calls). The Neo materials and some precompiled
// programs ask for NVIDIA-only profiles (vp40/fp40); where the GL lacks them
// (Mesa) they become arbvp1/arbfp1, and a precompiled vp40/fp40 object is
// compiled from the Cg source its header names (the Linux shim's way,
// libs/linux_x86/csneo_display.c).
typedef int CgProfile;
static HMODULE csneoCg, csneoCgGl;

static void *cgSymbol(const char *name)
{
    void *p = NULL;
    if (csneoCgGl)
        p = (void *)GetProcAddress(csneoCgGl, name);
    if (!p && csneoCg)
        p = (void *)GetProcAddress(csneoCg, name);
    if (!p)
        log_error("CSNeo: Cg symbol %s missing", name);
    return p;
}

static CgProfile cgMap(CgProfile profile)
{
    static int ready;
    static CgProfile vp40, vp30, fp40, fp30, arbvp1, arbfp1;
    static int (*supported)(CgProfile);
    if (!ready)
    {
        CgProfile (*get)(const char *) = (CgProfile(*)(const char *))cgSymbol("cgGetProfile");
        ready = 1;
        supported = (int (*)(CgProfile))cgSymbol("cgGLIsProfileSupported");
        if (get)
        {
            vp40 = get("vp40");
            vp30 = get("vp30");
            fp40 = get("fp40");
            fp30 = get("fp30");
            arbvp1 = get("arbvp1");
            arbfp1 = get("arbfp1");
        }
    }
    if (supported && supported(profile))
        return profile;
    if (profile == vp40 || profile == vp30)
        return arbvp1;
    if (profile == fp40 || profile == fp30)
        return arbfp1;
    return profile;
}

ADM static int csneoCgIsProfileSupported(CgProfile profile)
{
    static int (*real)(CgProfile);
    if (!real && !(*(void **)&real = cgSymbol("cgGLIsProfileSupported")))
        return 0;
    return real(cgMap(profile));
}

ADM static void csneoCgEnableProfile(CgProfile profile)
{
    static void (*real)(CgProfile);
    if (real || (*(void **)&real = cgSymbol("cgGLEnableProfile")))
        real(cgMap(profile));
}

ADM static void csneoCgDisableProfile(CgProfile profile)
{
    static void (*real)(CgProfile);
    if (real || (*(void **)&real = cgSymbol("cgGLDisableProfile")))
        real(cgMap(profile));
}

ADM static void csneoCgSetOptimalOptions(CgProfile profile)
{
    static void (*real)(CgProfile);
    if (real || (*(void **)&real = cgSymbol("cgGLSetOptimalOptions")))
        real(cgMap(profile));
}

ADM static void *csneoCgCreateProgramFromFile(void *context, int type, const char *file, CgProfile profile,
                                              const char *entry, const char **args)
{
    static void *(*real)(void *, int, const char *, CgProfile, const char *, const char **);
    static const char *(*lastListing)(void *);
    CgProfile mapped;
    void *program = NULL;

    if (!real && !(*(void **)&real = cgSymbol("cgCreateProgramFromFile")))
        return NULL;
    if (!lastListing)
        *(void **)&lastListing = cgSymbol("cgGetLastListing");
    mapped = cgMap(profile);
    // A precompiled object (CG_OBJECT) for a remapped profile: its cgc
    // header ("# source file:", "#program") names the source to compile.
    if (type == 4113 && mapped != profile && file)
    {
        FILE *f = fopen(file, "r");
        char line[512], source[512] = "", name[128] = "";
        for (int n = 0; f && n < 40 && fgets(line, sizeof(line), f); n++)
        {
            if (!strncmp(line, "# source file: ", 15))
                sscanf(line + 15, "%511s", source);
            else if (!strncmp(line, "#program ", 9))
                sscanf(line + 9, "%127s", name);
            if (*source && *name)
                break;
        }
        if (f)
            fclose(f);
        if (*source && *name)
        {
            static const char *options[] = {"-profileopts", "MaxLocalParams=256", NULL};
            char path[1024];
            const char *base = strrchr(source, '/');
            const char *slash = strrchr(file, '/');
            snprintf(path, sizeof(path), "%.*s%s", slash ? (int)(slash - file + 1) : 0, file,
                     base ? base + 1 : source);
            if (!(program = real(context, 4112, path, mapped, name, options)))
                program = real(context, 4112, path, mapped, name, NULL);
            if (program)
                return program;
        }
    }
    program = real(context, type, file, mapped, entry, mapped == profile ? args : NULL);
    if (!program)
    {
        const char *listing = lastListing ? lastListing(context) : NULL;
        log_warn("CSNeo Cg: %s %s:%s profile %d->%d failed%s%s", type == 4113 ? "object" : "source", file,
                 entry ? entry : "-", profile, mapped, listing ? "\n" : "", listing ? listing : "");
    }
    return program;
}

static void csneoWindowsCg(void)
{
    static const struct
    {
        const char *name;
        void *function;
    } cg[] = {
        {"cgGLIsProfileSupported", (void *)csneoCgIsProfileSupported},
        {"cgGLEnableProfile", (void *)csneoCgEnableProfile},
        {"cgGLDisableProfile", (void *)csneoCgDisableProfile},
        {"cgGLSetOptimalOptions", (void *)csneoCgSetOptimalOptions},
        {"cgCreateProgramFromFile", (void *)csneoCgCreateProgramFromFile},
    };
    csneoCg = LoadLibraryA("cg.dll");
    csneoCgGl = LoadLibraryA("cgGL.dll");
    if (!csneoCg || !csneoCgGl)
    {
        log_error("CSNeo: cg.dll / cgGL.dll not found (ll-deps): no shaders");
        return;
    }
    for (size_t i = 0; i < sizeof(cg) / sizeof(cg[0]); i++)
        loaderRegisterNativeSymbol(cg[i].name, cg[i].function);
}

// The engine's window (SDL.dll's SDL_SetVideoMode): the loader's GL and GLU
// bridges call glad's pointers, set for its context before the engine draws.
static void *(*realSetVideoMode)(int, int, int, uint32_t);

static void *csneoSetVideoMode(int width, int height, int bpp, uint32_t flags)
{
    // Full screen as the loader's configuration says; the cursor hidden and
    // grabbed (relative motion for mouse look, CSNEO_SHOW_CURSOR keeps it).
    if (getConfig()->fullscreen)
        flags |= 0x80000000u; // SDL_FULLSCREEN
    void *surface = realSetVideoMode ? realSetVideoMode(width, height, bpp, flags) : NULL;
    if (surface && !getenv("CSNEO_SHOW_CURSOR"))
    {
        HMODULE sdl = GetModuleHandleA("SDL.dll");
        int (*showCursor)(int) = sdl ? (int (*)(int))(void *)GetProcAddress(sdl, "SDL_ShowCursor") : NULL;
        int (*grab)(int) = sdl ? (int (*)(int))(void *)GetProcAddress(sdl, "SDL_WM_GrabInput") : NULL;
        if (showCursor)
            showCursor(0);
        if (grab && !getenv("CSNEO_NO_GRAB"))
            grab(1);
    }
    if (surface && (flags & 0x2) /* SDL_OPENGL */ && !gladLoadGL((GLADloadfunc)gladGlLoader))
        log_error("CSNeo: OpenGL entry points not loaded");
    return surface;
}

static void csneoWindowsAdm(void)
{
    HMODULE sdl = GetModuleHandleA("SDL.dll");
    if (!sdl)
        sdl = LoadLibraryA("SDL.dll");
    if (sdl && (*(FARPROC *)&realSetVideoMode = GetProcAddress(sdl, "SDL_SetVideoMode")))
        loaderRegisterNativeSymbol("SDL_SetVideoMode", (void *)csneoSetVideoMode);

    static const struct
    {
        const char *name;
        void *function;
    } adm[] = {
        {"SDL_ADM_GetDevice", (void *)admGetDevice},
        {"admChooseFBConfigi", (void *)admChooseFBConfigi},
        {"admFree", (void *)admFree},
        {"admCreatePbufferi", (void *)admCreatePbufferi},
        {"admDestroyPbuffer", (void *)admDestroyPbuffer},
        {"admCreateGraphicsContext", (void *)admCreateGraphicsContext},
        {"admDestroyContext", (void *)admDestroyContext},
        {"admMakeContextCurrent", (void *)admMakeContextCurrent},
        {"admGetCurrentContext", (void *)admGetCurrentContext},
        {"admGetCurrentDrawDrawable", (void *)admGetCurrentDrawable},
        {"admGetCurrentReadDrawable", (void *)admGetCurrentDrawable},
        {"admGetDrawableAttribi", (void *)admGetDrawableAttribi},
        {"admGetDeviceAttribi", (void *)admGetDeviceAttribi},
        {"admSwapInterval", (void *)admSwapInterval},
    };
    for (size_t i = 0; i < sizeof(adm) / sizeof(adm[0]); i++)
        loaderRegisterNativeSymbol(adm[i].name, adm[i].function);
}

// The engine's GL entry points are NVIDIA's driver's, filled in at its
// start-up (empty in the file, in .writetext), and the engine's own GL calls
// bind to them: each still-empty one jumps to a cdecl front onto the host's
// (fetched at its first call, the window's context then current).
void loaderForeachNativeSymbol(const char *prefix, void (*callback)(const char *, void *, void *), void *data);
void *glImportFront(const char *name);

static void csneoGlEntry(const char *name, void *address, void *data)
{
    static const uint8_t empty[7];
    uint8_t *slot = (uint8_t *)address;
    void *to;
    DWORD old;

    if (memcmp(slot, empty, sizeof(empty)) != 0 || !(to = glImportFront(name)) ||
        !VirtualProtect(slot, 7, PAGE_EXECUTE_READWRITE, &old))
        return;
    slot[0] = 0xb8; // mov $to,%eax; jmp *%eax
    memcpy(slot + 1, &to, 4);
    slot[5] = 0xff;
    slot[6] = 0xe0;
    FlushInstructionCache(GetCurrentProcess(), slot, 7);
    (*(int *)data)++;
}

// Axis C++ (the cabinet DB client) reads $AXISCPP_DEPLOY/etc/axiscpp.conf for
// its XML parser and HTTP transport; the dump's points at the cabinet's
// /app/mnt paths, and without them the DB thread calls a NULL factory. Its
// "name:path" lines cannot hold a drive letter: paths relative to the
// engine's folder (csneo2\linux), the dump's own csneo2\lib copies.
static void csneoWindowsAxis(void)
{
    FILE *f;

    if (getenv("AXISCPP_DEPLOY"))
        return;
    _mkdir("../axis");
    _mkdir("../axis/etc");
    if ((f = fopen("../axis/etc/axiscpp.conf", "wb") /* no \r: Axis keeps it in the name */))
    {
        fprintf(f, "XMLParser:../lib/libaxis_xercesc.so.0\nTransport_http:../lib/libaxis2_transport.so.0\n");
        fclose(f);
        putenv("AXISCPP_DEPLOY=../axis");
    }
    else
        log_error("CSNeo: cannot write ..\\axis\\etc\\axiscpp.conf (the DB client then has no parser)");
}

static void *csneoWindowsDlopen(const char *filename, int flags)
{
    void *handle;
    if (filename && strstr(filename, "engine_") != NULL && !csneoEngineLoaded)
    {
        csneoWindowsAdm();
        csneoWindowsCg();
        namcoN2CsneoWinInstall();
        csneoWindowsAxis();
        csneoWindowsPreloadShims();
    }
    handle = csneoRealDlopen ? csneoRealDlopen(filename, flags) : NULL;
    if (handle && filename && strstr(filename, "engine_") != NULL && !csneoEngineLoaded)
    {
        int patched = 0;
        csneoEngineLoaded = 1;
        namcoN2CsneoWinEngine(handle);
        loaderForeachNativeSymbol("gl", csneoGlEntry, &patched);
        log_info("CSNeo: %d of the engine's OpenGL entry points on the host's", patched);
    }
    return handle;
}

// The engine's own libSDL-1.2.so.0 (in csneo2\lib) routes every GL call
// through the cabinet's Alchemy GPU driver (absent on a PC), as on Linux its
// RPATH "../lib" beats everything. The standard SDL 1.2 and the CgGL /
// SDLAdm shims must be loaded before the engine: the resolver keeps the
// first registration of a name, so the engine's SDL_*/cgGL* imports bind to
// them. The shims are the loader's own (ll-deps); the standard SDL 1.2 comes
// from the user's CSNEO_LIBS directory (as on Linux) or ll-deps too.
static void csneoWindowsPreloadShims(void)
{
    // (Not libCgGL.so, a stub answering "no profile": the engine's Cg binds
    // to cg.dll/cgGL.dll, see csneoWindowsCg.)
    static const char *const shims[] = {"libSDLAdm.so", "libSDL-1.2.so.0"};
    const char *dirs[2];
    static char envDir[4096];
    int nDirs = 0;

    const char *env = getenv("CSNEO_LIBS");
    if (env)
    {
        strncpy(envDir, env, sizeof(envDir) - 1);
        envDir[sizeof(envDir) - 1] = '\0';
        dirs[nDirs++] = envDir;
    }
    // The loader's own ll-deps, next to the exe (the game runs in its folder).
    static char depsDir[MAX_PATH];
    if (!depsDir[0])
    {
        char *slash;
        GetModuleFileNameA(NULL, depsDir, sizeof(depsDir) - 8);
        if ((slash = strrchr(depsDir, '\\')) != NULL)
            strcpy(slash + 1, "ll-deps");
        else
            strcpy(depsDir, "ll-deps");
    }
    dirs[nDirs++] = depsDir;

    for (size_t i = 0; i < sizeof(shims) / sizeof(shims[0]); i++)
    {
        int found = 0;
        for (int d = 0; d < nDirs && !found; d++)
        {
            char path[4096];
            snprintf(path, sizeof(path), "%s\\%s", dirs[d], shims[i]);
            if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES)
            {
                log_info("CSNeo: preloading %s", path);
                csneoRealDlopen(path, 0);
                found = 1;
            }
        }
        // (No ELF SDL 1.2: the loader's SDL.dll stands in for libSDL-1.2.so.0.)
        if (!found && strcmp(shims[i], "libSDL-1.2.so.0") != 0)
            log_warn("CSNeo: %s not found (CSNEO_LIBS or the loader's ll-deps)", shims[i]);
    }
}

static void *engineSymbol(const char *name)
{
    return bridgeFindNativeSymbol(name);
}

static int writable(void *address, size_t n)
{
    uintptr_t page = (uintptr_t)address & ~(uintptr_t)0xfff;
    size_t len = ((uintptr_t)address + n - page + 0xfff) & ~(size_t)0xfff;
    DWORD old;
    if (VirtualProtect((void *)page, len, PAGE_EXECUTE_READWRITE, &old) == 0)
    {
        if (getenv("CSNEO_TRACE"))
            fprintf(stderr, "CSNeo: VirtualProtect RWX failed on %p len=%zu (error %lu)\n", (void *)page, len, GetLastError());
        return 0;
    }
    return 1;
}
#endif

static void writeJump(uint8_t *from, const void *to)
{
    from[0] = 0xe9;
    *(int32_t *)(from + 1) = (int32_t)((const uint8_t *)to - (from + 5));
}

static int engineHook(const char *name, void *replacement)
{
    uint8_t *target = engineSymbol(name);
    if (!target)
    {
        log_debug("CSNeo: %s is not the engine's", name);
        return 0;
    }
    if (!writable(target, 5))
        return 0;
    writeJump(target, replacement);
    return 1;
}

// A jump to a fixed offset inside the engine, for symbols the build's dynamic
// table names differently (or not at all). The offset is stable for this
// build.
static int engineHookAt(uint32_t offset, void *replacement)
{
#ifdef _WIN32
    (void)offset;
    (void)replacement;
    // The engine's base is not known on Windows (its dynamic symbols are the
    // resolver's native exports, looked up by name above): the name-based
    // hooks cover the same symbols, the offset fallback is Linux-only.
    log_warn("CSNeo: the offset-based hook is not available on Windows (the name-based one was not found)");
    return 0;
#else
    if (!engineBase)
        return 0;
    uint8_t *target = (uint8_t *)(uintptr_t)(engineBase + offset);
    if (!writable(target, 5))
        return 0;
    writeJump(target, replacement);
    return 1;
#endif
}

// ---------------------------------------------------------------------------
// The replacements.

// 1: the hasp coin dongle is "present and logged in" (it is not: with no
// dongle the cabinet would refuse to boot). hasp_login is the engine's own
// HASP shim (menu/hasp.cpp, .dynsym), wrapped by the USB class the boot calls.
static int one(void)
{
    return 1;
}

// The magnetic card reader (lib_mucard.cpp): no reader is connected, so an
// open fails (the card check then finds no card).
static int muOpenFail(void)
{
    return -1;
}

// The cabinet's online management channel (the APDU/CRM client's connect to
// the master servers): there is no cabinet network, so TCP/IP connections get
// refused and the online play/clan features simply do not come up. AF_UNIX
// (Unix domain sockets) must be allowed through: SDL's X11 video driver and
// the engine's local loopback game server both use Unix sockets, and blocking
// them breaks the GL window and the client/server handshake. (AF_UNIX and
// AF_INET have the same values on Windows: 1 and 2.)
static int connectFail(int domain, const void *addr, int addrlen)
{
    (void)addr;
    (void)addrlen;
    if (domain == AF_UNIX)
        return 0; // allow local sockets (X11, loopback game server)
    return -1; // no cabinet network for TCP/IP
}

#ifndef _WIN32
// ---------------------------------------------------------------------------
// SDL 1.2 interposers.
//
// The engine's CMtSDL::InitDraw and sdl_main set cabinet-specific GL
// attributes (SDL_GL_BUFFER_SIZE=1 for the 30-bit Alchemy panel) that have no
// matching GLX visual on a PC's Mesa/AMD server. Because the 32-bit process
// exhausts its virtual address space, mprotect(RWX) on the engine's code
// pages fails with ENOMEM and the engineHook byte-patch approach is unusable.
// Instead we interpose SDL_GL_SetAttribute here: the loader is LD_PRELOADed
// and its symbols are found before the SDL library's, so the engine's PLT
// call to SDL_GL_SetAttribute resolves to this wrapper. Invalid attribute
// values (BUFFER_SIZE <= 1) are dropped; everything else passes through.

static int (*realSDL_GL_SetAttribute)(int, int);
static int sdlGLAttrReal(void)
{
    if (!realSDL_GL_SetAttribute)
        realSDL_GL_SetAttribute = (int (*)(int, int))dlsym(RTLD_NEXT, "SDL_GL_SetAttribute");
    return realSDL_GL_SetAttribute ? 1 : 0;
}

// SDL 1.2 GL attribute indices:
// 0 = RED_SIZE, 1 = GREEN_SIZE, 2 = BLUE_SIZE, 3 = ALPHA_SIZE,
// 4 = DEPTH_SIZE, 5 = STENCIL_SIZE, 6 = ACCUM_RED_SIZE, ...
// 10 = DOUBLEBUFFER, 11 = ACCUM_SIZE, 12 = STENCIL_SIZE (old),
// 13 = AUX_BUFFERS, 14 = STEREO, 15 = DIRECT, 16 = REFRESH_RATE,
// 17 = PRESERVE_DRAW, 18 = PRESERVE_READ, 19 = MASK_RGB, 20 = BUFFER_SIZE,
// 21 = SAMPLE_BUFFERS, 22 = SAMPLES, 23 = GL_CONTEXT_MAJOR_VERSION, ...
// Wait - let me check the actual SDL 1.2 enum values.
// From SDL 1.2 sdl_opengl.h:
//   SDL_GL_BUFFER_SIZE = 0
//   SDL_GL_DEPTH_SIZE = 1
//   SDL_GL_STENCIL_SIZE = 2
//   SDL_GL_ACCUM_SIZE = 3
//   SDL_GL_ACCUM_RED_SIZE = 4
//   SDL_GL_ACCUM_GREEN_SIZE = 5
//   SDL_GL_ACCUM_BLUE_SIZE = 6
//   SDL_GL_ACCUM_ALPHA_SIZE = 7
//   SDL_GL_DOUBLEBUFFER = 8
//   SDL_GL_MULTISAMPLEBUFFERS = 9
//   SDL_GL_MULTISAMPLESAMPLES = 10
//   SDL_GL_STEREO = 11
//   SDL_GL_RESIZABLE = 12
//   SDL_GL_PRESERVE_DRAW_BUFFER = 13
//   SDL_GL_PRESERVE_READ_BUFFER = 14
//   SDL_GL_NO_ACCEL_SERIALIZED = 15
//   SDL_GL_CONTEXT_MAJOR_VERSION = 16
//   SDL_GL_CONTEXT_MINOR_VERSION = 17
//   SDL_GL_CONTEXT_EGL = 18
//   SDL_GL_CONTEXT_FLAGS = 19
//   SDL_GL_CONTEXT_PROFILE_MASK = 20
//   SDL_GL_CONTEXT_SHARE_WITH = 21
//
// So attribute 5 = SDL_GL_ACCUM_GREEN_SIZE, value 1. That's unusual but not
// fatal. Let me re-examine the disassembly: movl $0x5,(%esp) / movl $0x1,0x4(%esp)
// The calling convention is: first arg in %esp (5), second in 0x4(%esp) (1).
// So SDL_GL_SetAttribute(5, 1) = SDL_GL_ACCUM_GREEN_SIZE = 1.
// That's not really the problem for GLX. Let me check what actually fails.

// Disabled: the loader's SDL_GL_SetAttribute export shadows SDL 1.2's and
// breaks the engine's GL attribute setup. The mprotect approach for InitDraw
// doesn't work (ENOMEM), so we need a different strategy for the GL attrs.
// int SDL_GL_SetAttribute(int attr, int value)
// {
//     if (!sdlGLAttrReal())
//         return -1;
//     if (attr >= 8 && attr <= 12)
//         return 0;
//     return realSDL_GL_SetAttribute(attr, value);
// }

// Interpose SDL_Init to diagnose the video driver failure. The engine calls
// SDL_Init(0x100020) = SDL_INIT_VIDEO | SDL_INIT_NOPARACHUTE. If the video
// driver fails to init, SDL_GetVideoInfo() returns NULL and InitDraw dies.

#endif

// The cabinet's menu/main loop (menu/sdl_main.cpp): SDL_Init, the GL
// attributes, SDL_SetVideoMode, then the menuMain/SDL_PollEvent loop. It is
// the engine's own cabinet entry point (not the GoldSrc Host_Init), and it
// is where the game's GL window is created. The cabinet's display is a 30-bit
// (10 bits/channel) NVIDIA panel, so the original sets SDL_GL_BUFFER_SIZE to
// 5 (plus a stereo/30-bit attribute) before SDL_SetVideoMode; a PC's
// Mesa/AMD GLX server has no matching visual, so the window fails to create
// ("Couldn't find matching GLX visual").
//
// The engine's Neo renderer is fine with a standard 24-bit doublebuffered
// visual, so this reimplements sdl_main with Mesa-compatible attributes
// (SDL_GL_DOUBLEBUFFER, DEPTH 24, STENCIL 8, ALPHA 8) and the same
// SDL_SetVideoMode(1024, 768, 32, SDL_HWSURFACE), then runs the identical
// menu loop (initScreen, initialize, SDL_SetEventFilter, init_changeScene,
// SDL_PollEvent/menuMain/SDL_GL_SwapBuffers until menuMain returns non-zero,
// menuLogout). The menu/menuMain functions are the engine's own, found in its
// .dynsym; the SDL_* entry points are looked up by name (the engine's own
// libSDL-1.2.so.0 provides them; the loader's interposer for them is lost to
// the engine's PLT, so they are resolved directly here).
typedef int (*sdlFn)(void);
typedef int (*sdlInitFn)(int);
typedef int (*sdlGLAttrFn)(int, int);
typedef void *(*sdlVideoFn)(int, int, int, int);
typedef void (*sdlCaptionFn)(const char *, const char *);
typedef int (*sdlEventFn)(void *);
typedef int (*sdlPollFn)(void *);
typedef void (*sdlSwapFn)(void);

static void *engineDlsym(const char *name)
{
#ifndef _WIN32
    // The engine is the last object dlopen'd; its own libSDL-1.2.so.0 and its
    // menu functions are in the global scope by then. dlsym(RTLD_DEFAULT)
    // finds them (the loader's own SDL3 symbols have different names, so there
    // is no clash with the SDL 1.2 names).
    return dlsym(RTLD_DEFAULT, name);
#else
    // The engine and its SDL 1.2 are natively loaded shared objects: their
    // dynamic symbols are the resolver's native exports.
    return bridgeFindNativeSymbol(name);
#endif
}

static int csneoSdlMain(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    typedef int (*initScreenFn)(void);
    typedef int (*initializeFn)(void);
    typedef int (*changeSceneFn)(void);
    typedef int (*menuMainFn)(void);
    typedef void (*menuLogoutFn)(void);
    typedef void (*eventFilterFn)(int, void *);

    sdlInitFn SDL_Init = (sdlInitFn)engineDlsym("SDL_Init");
    sdlGLAttrFn SDL_GL_SetAttribute = (sdlGLAttrFn)engineDlsym("SDL_GL_SetAttribute");
    sdlVideoFn SDL_SetVideoMode = (sdlVideoFn)engineDlsym("SDL_SetVideoMode");
    sdlCaptionFn SDL_WM_SetCaption = (sdlCaptionFn)engineDlsym("SDL_WM_SetCaption");
    sdlSwapFn SDL_GL_SwapBuffers = (sdlSwapFn)engineDlsym("SDL_GL_SwapBuffers");
    sdlEventFn SDL_SetEventFilter = (sdlEventFn)engineDlsym("SDL_SetEventFilter");
    sdlPollFn SDL_PollEvent = (sdlPollFn)engineDlsym("SDL_PollEvent");
    initScreenFn initScreen = (initScreenFn)engineDlsym("initScreen");
    initializeFn initialize = (initializeFn)engineDlsym("initialize");
    changeSceneFn init_changeScene = (changeSceneFn)engineDlsym("init_changeScene");
    menuMainFn menuMain = (menuMainFn)engineDlsym("menuMain");
    menuLogoutFn menuLogout = (menuLogoutFn)engineDlsym("menuLogout");
    eventFilterFn eventFilter = (eventFilterFn)engineDlsym("eventFilter");

    if (!SDL_Init || !SDL_SetVideoMode || !menuMain)
    {
        fprintf(stderr, "CSNeo: sdl_main: engine SDL/menu symbols not found\n");
        return -1;
    }
    if (SDL_Init(0x20 /* SDL_INIT_VIDEO */) < 0)
    {
        fprintf(stderr, "CSNeo: SDL_Init: %s\n", (const char *)engineDlsym("SDL_GetError") ? ((const char *(*)(void))engineDlsym("SDL_GetError"))() : "");
        if (menuLogout)
            menuLogout();
        return -1;
    }
    // Mesa-compatible GL attributes (the original's 5-bit/30-bit cabinet panel
    // attributes have no matching GLX visual on a PC).
    if (SDL_GL_SetAttribute)
    {
        SDL_GL_SetAttribute(1, 1); // SDL_GL_DOUBLEBUFFER
        SDL_GL_SetAttribute(3, 24); // SDL_GL_DEPTH_SIZE
        SDL_GL_SetAttribute(4, 8); // SDL_GL_STENCIL_SIZE
        SDL_GL_SetAttribute(2, 32); // SDL_GL_PIXEL_SIZE (bits) - 24-bit color + alpha
    }
    void *surface = SDL_SetVideoMode(1024, 768, 32, 0x2 /* SDL_HWSURFACE */);
    if (!surface)
    {
        fprintf(stderr, "CSNeo: SDL_SetVideoMode: %s\n", (const char *)engineDlsym("SDL_GetError") ? ((const char *(*)(void))engineDlsym("SDL_GetError"))() : "");
        if (menuLogout)
            menuLogout();
        return -1;
    }
    if (SDL_WM_SetCaption)
        SDL_WM_SetCaption("Counter Strike NEO", "Counter Strike NEO");
    if (initScreen)
        initScreen();
    if (SDL_GL_SwapBuffers)
        SDL_GL_SwapBuffers();
    if (initialize && !initialize())
    {
        if (menuLogout)
            menuLogout();
        return -1;
    }
    if (eventFilter)
    {
        // The original passes a callback (menu event filter); pass NULL to let
        // SDL's default (no filter) run - the menuMain loop drives input.
        // SDL_SetEventFilter's signature is (SDL_EventFilter, void *userdata).
        ((int (*)(void *, void *))engineDlsym("SDL_SetEventFilter"))(NULL, NULL);
    }
    if (init_changeScene)
        init_changeScene();
    // SDL 1.2's SDL_Event is about 256 bytes; keep it on the heap, sized
    // conservatively (the real struct is a tagged union, far smaller than
    // this on i386).
    char ev[1024];
    for (int r = menuMain(); r == 0; r = menuMain())
    {
        if (SDL_PollEvent)
            SDL_PollEvent(ev);
        if (SDL_GL_SwapBuffers)
            SDL_GL_SwapBuffers();
    }
    if (menuLogout)
        menuLogout();
    return 0;
}

// The Namco cabinet's menu/result-screen CSV parser (System::ReadMapCSV ->
// CheckCSVColumn, menu/system.cpp) aborts when a CSV row has as many fields
// as the table's column cap. The dump's owari/csv/drum3.csv header row has
// 7 fields against a cap of 5 ("column overflow 5"), so the boot dies in
// Host_Init before the server starts. A column overflow is a non-fatal data
// condition (the parser just wants to drop the extra fields), so this always
// returns "ok" and lets the engine continue.
static int csneoCsvOk(int column, int max, const char *file, int line, const char *text)
{
    (void)column;
    (void)max;
    (void)file;
    (void)line;
    (void)text;
    return 0;
}

// No-op: the function is skipped (its work is not wanted; see the install
// below).
static void csnoop(void)
{
}

// The engine's own GL window (CMtSDL::InitDraw, nsSdlWrap/CMtSDL.cpp): it
// creates the client's GL surface before the menu loop. The cabinet build
// sets SDL_GL_BUFFER_SIZE to 5 (the 30-bit Alchemy panel) and a stereo
// attribute, then SDL_SetVideoMode(1024, 768, ...) - a combination with no
// matching GLX visual on a PC's Mesa/AMD server, so the surface creation
// fails and the boot dies in PrepareMenu. Reimplemented with Mesa-compatible
// attributes (doublebuffer, 24-bit depth, 8-bit stencil) and the same
// SDL_SetVideoMode; the this->m_videoInfo / this->m_surface / this->m_flags
// members are written exactly as the original does (offsets 0xc98, 0xc94,
// 0xc90 respectively). Returns 0 on success, -1 on failure (the original's
// contract).
typedef void *(*sdlGetVideoInfoFn)(void);
typedef int (*sdlGLSetAttrFn2)(int, int);
typedef void *(*sdlSetVideoModeFn2)(int, int, int, int);

static int csneoInitDraw(void *self)
{
    sdlGetVideoInfoFn SDL_GetVideoInfo = (sdlGetVideoInfoFn)engineDlsym("SDL_GetVideoInfo");
    sdlGLSetAttrFn2 SDL_GL_SetAttribute = (sdlGLSetAttrFn2)engineDlsym("SDL_GL_SetAttribute");
    sdlSetVideoModeFn2 SDL_SetVideoMode = (sdlSetVideoModeFn2)engineDlsym("SDL_SetVideoMode");
    sdlInitFn SDL_Init = (sdlInitFn)engineDlsym("SDL_Init");
    if (!SDL_SetVideoMode)
        return -1;
    // Make sure the video subsystem is up (the engine's Initialize calls
    // SDL_Init with video+joystick+other flags; if any of those failed the
    // video may not be ready). A second SDL_Init(VIDEO) is idempotent.
    if (SDL_Init)
        SDL_Init(0x20 /* SDL_INIT_VIDEO */);
    // m_videoInfo: set if the video subsystem is up; NULL is tolerated by the
    // engine's callers (they only use it for capability queries).
    void *info = SDL_GetVideoInfo ? SDL_GetVideoInfo() : NULL;
    *(void **)((char *)self + 0xc98) = info; // m_videoInfo
    int flags = 0x20000017; // SDL_OPENGL | SDL_DOUBLEBUF | SDL_HWSURFACE | SDL_HWRCCPU (the original's base)
    if (SDL_GL_SetAttribute)
    {
        // Mesa-compatible GL attributes (the original's 5-bit/30-bit cabinet
        // panel attributes have no matching GLX visual on a PC).
        SDL_GL_SetAttribute(1, 1); // SDL_GL_DOUBLEBUFFER
        SDL_GL_SetAttribute(3, 24); // SDL_GL_DEPTH_SIZE
        SDL_GL_SetAttribute(4, 8); // SDL_GL_STENCIL_SIZE
    }
    *(int *)((char *)self + 0xc90) = flags;
    void *surface = SDL_SetVideoMode(0x400 /* 1024 */, 0x300 /* 768 */, 32, flags);
    *(void **)((char *)self + 0xc94) = surface; // m_surface
    return surface ? 0 : -1;
}

// The engine's cabinet FS build (filesystem_stdio_amd.so) can return a bogus
// value from FS_Size (the virtual FS_Size implementation is broken). This
// breaks LoadEntityDLLs (Mem_Malloc of garbage size -> Sys_Error -> exit) and
// Decal_Init (FS_Read with NULL buffer and negative size -> SIGSEGV). The
// file handle is a FILE* (the stdio FS implementation uses FILE*), so it is
// fstat'ed to get the real size.
// The COpenedFile struct in the cabinet FS stdio module contains a FILE* at
// an unknown offset. Try the common ones (0..16) and validate by checking
// that fileno() succeeds on the candidate pointer. (The FILE* is the host
// CRT's: the cabinet module's fopen goes through the loader's bridge.)
static int fsSizeReal(void *file)
{
    if (!file)
        return 0;
    for (int off = 0; off <= 16; off += 4)
    {
        void *candidate = *(void **)((char *)file + off);
        if (!candidate)
            continue;
#ifdef _WIN32
        int fd = _fileno((FILE *)candidate);
        if (fd >= 0)
        {
            struct _stat st;
            if (_fstat(fd, &st) == 0 && st.st_size > 0)
#else
        int fd = fileno((FILE *)candidate);
        if (fd >= 0)
        {
            struct stat st;
            if (fstat(fd, &st) == 0 && st.st_size > 0)
#endif
            {
                off_t sz = st.st_size;
                if (sz > 0x7fffffff)
                    return 0x7fffffff;
                return (int)sz;
            }
        }
    }
    return 0;
}

// The cabinet's free disk (setting.ini, CloseTime.ini, the player data) is
// /freespace/contents2; the dump has it under the game's TeknoParrot/ (the
// config the loader writes) and the engine also FileCopies CloseTime.ini
// there. Without it the engine's 18 retries of a missing setting.ini abort
// the boot, so the cabinet path is mapped onto the dump's. The loader's open/
// open64 interposition (redirections/filesystemShared.c) calls this through
// namcoN2RedirectPath (common/gamePath.c).
const char *csneoRedirectPath(const char *path, char *buf, size_t size)
{
    return csneoMapFreespace(path, 0, buf, size) ? buf : path;
}

// Background thread: after the server is ready (10 s), start the
// attract-mode map. The cabinet management server would normally trigger
// this via Taka_DedicatedMap, but that uses a hardcoded map name
// (weapon_test_s) not present in this dump. Instead, execute the
// `map neo_01collision` console command (the first entry in mapcycle.txt)
// via Cbuf_InsertText (its dynamic symbol; the engine is single-threaded,
// so the command queue is safe to feed from another thread).
static void *csneoAutoStartThread(void *arg)
{
    (void)arg;
#ifdef _WIN32
    Sleep(10 * 1000);
#else
    sleep(10);
#endif
    void *(*cbufInsertText)(const char *) = engineSymbol("Cbuf_InsertText");
    if (cbufInsertText)
        cbufInsertText("map neo_01collision\n");
    return NULL;
}

void namcoN2CsneoInstall(void)
{
#ifndef _WIN32
    cacheEngineNow();
    if (!engineBase)
    {
        // The engine is not dlopen'd yet: it comes up in main(), after
        // initMain() ran, so the dlopen() interposer above re-enters this
        // function from the right moment.
        log_info("CSNeo: engine not loaded yet; the stubs install at dlopen");
        return;
    }
#else
    if (!csneoEngineLoaded)
    {
        // The engine is not loaded yet: the launcher dlopen's it in main(),
        // after initMain() ran, so the hook on the launcher's own dlopen
        // import re-enters this function from the right moment. (The hlds
        // launcher imports dlopen: it dlopen's the engine; the hook's
        // original is the loader's dlopen bridge.)
        if (!csneoRealDlopen)
        {
            // The launcher dlopen's the engine; its import may be dlopen or
            // its glibc alias dlopen64.
            csneoRealDlopen = (void *(*)(const char *, int))hookExecutableImport("dlopen", (void *)csneoWindowsDlopen);
            if (!csneoRealDlopen)
                csneoRealDlopen = (void *(*)(const char *, int))hookExecutableImport("dlopen64", (void *)csneoWindowsDlopen);
            if (!csneoRealDlopen)
            {
                log_error("CSNeo: the launcher's dlopen import was not found; the engine cannot be hooked");
                return;
            }
            log_info("CSNeo: engine not loaded yet; the stubs install at dlopen");
        }
        return;
    }
#endif

    // The coin/hasp USB dongle: present, logged in, empty. hasp_login (the
    // engine's HASP shim) is what the USB class wraps; with it answering 1,
    // the boot's "dongle is logged in" checks all pass.
    if (engineHook("hasp_login", one))
        log_info("CSNeo: hasp_login stubbed (no USB/hasp dongle)");

    // The dongle's "check" flag: with it false the engine re-checks the
    // dongle on each frame and exits. Set it true (logged in, never again).
    {
        int32_t *check = engineSymbol("g_usbCheck");
        if (check)
        {
            if (writable(check, 4))
            {
                *check = 1;
                log_info("CSNeo: g_usbCheck set (fake dongle logged in)");
            }
        }
    }

    // The magnetic card reader: not connected (a card is never present).
    if (engineHook("_Z7MU_Opens", muOpenFail))
        log_info("CSNeo: MU_Opens stubbed (no card reader)");

    // The cabinet management channel: no cabinet network (no master servers).
    if (engineHook("connect", connectFail))
        log_info("CSNeo: connect stubbed (offline)");

    // The menu/result-screen CSV: a column overflow in the dump's drum*.csv
    // would abort the boot (see csneoCsvOk above). The build's dynamic table
    // names them _Z12CheckCSVLine... / _Z14CheckCSVColumn... (mangled, the
    // engine's own static helpers, not in the stock GoldSrc).
    if (engineHook("_Z12CheckCSVLineiPcS0_iS0_", csneoCsvOk) || engineHookAt(0x688228, csneoCsvOk))
        log_info("CSNeo: CheckCSVLine tolerated (csv line overflow)");
    if (engineHook("_Z14CheckCSVColumniPcS0_iS0_", csneoCsvOk) || engineHookAt(0x688284, csneoCsvOk))
        log_info("CSNeo: CheckCSVColumn tolerated (csv column overflow)");

    // FS_Size: the cabinet FS stdio module's virtual FS_Size can return a
    // bogus value. Replace with a real fstat: find the FILE* inside the
    // COpenedFile handle by scanning for a pointer that fileno() accepts.
    if (engineHook("FS_Size", fsSizeReal))
        log_info("CSNeo: FS_Size fixed (cabinet FS stdio returns bogus size)");

    // Decal_Init (engine/decals.c) loads the decals wad files (gfx.wad,
    // fonts.wad, decals.wad, ...) into the wad cache. In this 32-bit build
    // the cumulative wad data exhausts the process's address space and the
    // subsequent malloc for the cache index aborts. Decals are sprite
    // effects, not critical for the game to boot and render.
    if (engineHook("Decal_Init", csnoop))
        log_info("CSNeo: Decal_Init skipped (32-bit wad cache OOM)");

    // CMtSDL::InitDraw (nsSdlWrap/CMtSDL.cpp): the engine's own GL surface,
    // created before the menu loop. Its cabinet GL attributes (5-bit buffer,
    // 30-bit stereo panel) have no matching GLX visual on a PC, so the
    // surface creation fails and the boot dies in PrepareMenu. Replaced with
    // the same flow and Mesa-compatible attributes (see csneoInitDraw above).
    {
        void *id = engineSymbol("_ZN9nsSdlWrap6CMtSDL8InitDrawEv");
        int wr = id ? writable(id, 5) : -1;
        if (getenv("CSNEO_TRACE"))
            fprintf(stderr, "CSNeo: InitDraw symbol=%p writable=%d\n", id, wr);
        if (engineHook("_ZN9nsSdlWrap6CMtSDL8InitDrawEv", csneoInitDraw))
            log_info("CSNeo: InitDraw replaced (Mesa-compatible GL attributes)");
    }

    // sdl_main (menu/sdl_main.cpp): the cabinet's GL window and menu loop.
    // Its GL attributes (5-bit buffer, 30-bit stereo panel) have no matching
    // GLX visual on a PC, so SDL_SetVideoMode fails. Replaced with the same
    // flow and Mesa-compatible attributes (see csneoSdlMain above).
    if (engineHook("_Z8sdl_mainiPPc", csneoSdlMain))
        log_info("CSNeo: sdl_main replaced (Mesa-compatible GL attributes)");

    // The cabinet management server (localms1) normally sends the "start
    // game" APDU after the server is ready. Without it the engine idles
    // forever. A background thread executes the `map neo_01collision`
    // console command (the first entry in mapcycle.txt) after a short delay
    // so the server is fully up.
    pthread_t tid;
    if (pthread_create(&tid, NULL, csneoAutoStartThread, NULL) == 0)
        pthread_detach(tid);
}
