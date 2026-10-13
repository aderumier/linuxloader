// Rebuild the import tables of a Raw Thrills game dump and patch its code.
//
// The dumps were taken from running HASP Envelope-protected binaries: their
// GOTs still hold the cabinet's library addresses, and the envelope stripped
// or encrypted the relocation info that would let ld.so fix them. Each slot
// is resolved again by name (rtGame.h tables) before the game code runs.

#ifdef _WIN32
// Windows: the same tables, resolved through the loader's symbol resolver
// (the bridges, the native Linux ELFs, the Windows DLLs, the GL), and the
// game's code patched in place.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "rawthrills.h"
#include "../config/config.h"
#include "../graphics/frameScale.h"
#include "../log/log.h"
#include "../elfLoader/glHooks.hpp"

// The loader's symbol resolver (elfLoader/symbolResolver.cpp).
void *bridgeResolveSymbol(const char *symbolName);
void bridgeLoadNeededLibrary(const char *filename);
void *bridgeGetLoadedLibrary(const char *dllName);
int loaderImportSlots(const char **names, uint32_t **slots, int max);
// The loaded game's own symbols and code (elfLoader/elfLoader.cpp).
void *rtMainSymbol(const char *name);
uint32_t rtMainSymbolSize(const char *name);
void *rtMainDynamic(void);
// The game's GL library (opengl32.dll or its stand-in, mainW.cpp).
HMODULE rtGlDll(void);

// The loader's GL and X11 wrappers patch Lindbergh games (resolution,
// shaders, its own window) and need state set up by the Lindbergh init; Raw
// Thrills games get the real GL/GLU/glut/GLX and Xlib functions, apart from
// the loader's Raw Thrills shader fix.
static int bypassPreloaded(const char *name)
{
    if (!strncmp(name, "gl", 2))
        return strcmp(name, "glShaderSource") != 0;
    return name[0] == 'X' && name[1] >= 'A' && name[1] <= 'Z';
}

// A window SDL was not asked to make resizable is pinned at its size, with
// equal minimum and maximum size hints (The Walking Dead): drop them, so the
// window can be resized and the frame scales with it (see frameScale.h).
static int setWMNormalHints(void *display, unsigned long window, long *hints)
{
    (void)display;
    (void)window;
    if (hints)
        hints[0] &= ~((1L << 4) | (1L << 5)); // XSizeHints.flags: PMinSize, PMaxSize
    return 0;
}

// Functions the games get in place of the real ones, wherever they look
// them up: the window scaling's GL entry points and the size hints above.
static void *rtOverride(const char *name)
{
    if (name && !strcmp(name, "XSetWMNormalHints"))
        return (void *)setWMNormalHints;
    if (name && !strcmp(name, "SDL_ShowCursor"))
        return (void *)rtSdlShowCursor;
    if (name && rtFrameOverride(name))
        return rtFrameOverride(name);
    if (name && rtCurrentGame() && rtCurrentGame()->override && rtCurrentGame()->override(name))
        return rtCurrentGame()->override(name);
    return frameScaleWrapper(name);
}

// The game's own dlsym (the envelope's): the resolver's, which finds the
// same things the game's imports find.
static void *rtGlxGetProcAddress(const char *name);
static int isGlName(const char *name);
static void *rtGlProcAddress(const char *name);

void *gameDlsym(void *handle, const char *name)
{
    (void)handle;
    if (name && (!strcmp(name, "glXGetProcAddressARB") || !strcmp(name, "glXGetProcAddress")))
        return (void *)rtGlxGetProcAddress;
    if (name && isGlName(name))
        return rtGlProcAddress(name); // as glXGetProcAddress's
    return bridgeResolveSymbol(name);
}

// ---------------------------------------------------------------------------
// The ICD's entry points, for the GL imports without a loader passthrough.
//
// The ICD's wglGetProcAddress may not answer before a GL context exists,
// so these are fetched on the first call (the game then has a context), and
// a function the ICD truly lacks no-ops, logged once. The game calls them
// cdecl, the ICD's entry points are stdcall: see glFront below.
// ---------------------------------------------------------------------------

static void *glWgl(const char *name)
{
    static void *WINAPI (*wglGetProc)(const char *);
    if (!wglGetProc)
        wglGetProc = (void *WINAPI (*)(const char *))GetProcAddress(rtGlDll(), "wglGetProcAddress");
    return wglGetProc ? (void *)wglGetProc(name) : NULL;
}

// One warning per name, for the ICD entry points that stay unfetchable.
static void glFrontMissing(const char *name)
{
    static const char *warned[64];
    int i;
    for (i = 0; warned[i]; i++)
    {
        if (!strcmp(warned[i], name))
            return;
        if (i == 63)
            break;
    }
    if (i < 64)
        warned[i] = name;
    log_warn("Raw Thrills: ICD has no %s, the call does nothing", name);
}

// Generic cdecl fronts onto the ICD's stdcall entry points, for the GL
// imports without a typed adapter: on its first call (the game then has a
// context) a front fetches its entry point, then each call copies the
// caller's argument area and calls it; whatever the callee pops, the
// caller's stack is restored. The argument count need not be known: GL
// functions take at most 11 4-byte words (glTexSubImage3D), 16 are copied.

typedef struct
{
    void *target;
    const char *name;
} GlFront;

static void glFrontNoop(void)
{
}

// Called by a front, cdecl: its entry point, or a no-op when the ICD has none.
static void *__cdecl glFrontResolve(GlFront *front)
{
    void *p = glWgl(front->name);
    if (!p)
        p = (void *)GetProcAddress(rtGlDll(), front->name);
    if (!p)
    {
        glFrontMissing(front->name);
        p = (void *)glFrontNoop;
    }
    front->target = p;
    return p;
}

static void *glFront(const char *name)
{
    static uint8_t *page;
    static size_t used;
    enum
    {
        CODE_SIZE = 64
    };
    const size_t size = sizeof(GlFront) + CODE_SIZE;

    if (!page || used + size > 65536)
    {
        page = (uint8_t *)VirtualAlloc(NULL, 65536, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        used = 0;
        if (!page)
            return NULL;
    }
    GlFront *front = (GlFront *)(page + used);
    uint8_t *c = page + used + sizeof(GlFront), *code = c;
    used += size;
    front->target = NULL;
    front->name = strdup(name);

    uint32_t frontAddr = (uint32_t)(uintptr_t)front, targetAddr = (uint32_t)(uintptr_t)&front->target;
    *c++ = 0x55;                         // push %ebp
    *c++ = 0x89, *c++ = 0xe5;            // mov %esp,%ebp
    *c++ = 0x56;                         // push %esi
    *c++ = 0x57;                         // push %edi
    *c++ = 0xa1;                         // mov target,%eax
    memcpy(c, &targetAddr, 4), c += 4;
    *c++ = 0x85, *c++ = 0xc0;            // test %eax,%eax
    *c++ = 0x75, *c++ = 0x0d;            // jnz have (13 bytes on)
    *c++ = 0x68;                         // push $front
    memcpy(c, &frontAddr, 4), c += 4;
    *c++ = 0xe8;                         // call glFrontResolve
    int32_t rel = (int32_t)((uintptr_t)glFrontResolve - (uintptr_t)(c + 4));
    memcpy(c, &rel, 4), c += 4;
    *c++ = 0x83, *c++ = 0xc4, *c++ = 0x04; // add $4,%esp
    // have:
    *c++ = 0x83, *c++ = 0xec, *c++ = 0x40; // sub $64,%esp
    *c++ = 0x8d, *c++ = 0x75, *c++ = 0x08; // lea 8(%ebp),%esi
    *c++ = 0x89, *c++ = 0xe7;            // mov %esp,%edi
    *c++ = 0xb9;                         // mov $16,%ecx
    *c++ = 16, *c++ = 0, *c++ = 0, *c++ = 0;
    *c++ = 0xfc;                         // cld
    *c++ = 0xf3, *c++ = 0xa5;            // rep movsl
    *c++ = 0xff, *c++ = 0xd0;            // call *%eax
    *c++ = 0x8d, *c++ = 0x65, *c++ = 0xf8; // lea -8(%ebp),%esp
    *c++ = 0x5f;                         // pop %edi
    *c++ = 0x5e;                         // pop %esi
    *c++ = 0x5d;                         // pop %ebp
    *c++ = 0xc3;                         // ret
    if (c - code > CODE_SIZE)
        abort();
    return code;
}

// The games call their GL imports cdecl, while the system opengl32's entry
// points are stdcall: they get the loader's pure-GL passthroughs (the
// __cdecl front onto glad, see glHooks.cpp), and for the rest the generic
// fronts above. Never a raw entry point.
// The game's blend state, as its own GL calls set it (see
// sdl12GlSwapBuffers): GL_BLEND on, and its function.
static int gameBlend = -1;
static unsigned gameBlendSrc = 1, gameBlendDst = 0;
static void (*glEnableReal)(unsigned), (*glDisableReal)(unsigned), (*glBlendFuncReal)(unsigned, unsigned);

static void gameGlEnable(unsigned cap)
{
    if (cap == 0x0be2) // GL_BLEND
        gameBlend = 1;
    glEnableReal(cap);
}

static void gameGlDisable(unsigned cap)
{
    if (cap == 0x0be2)
        gameBlend = 0;
    glDisableReal(cap);
}

static void gameGlBlendFunc(unsigned src, unsigned dst)
{
    gameBlendSrc = src;
    gameBlendDst = dst;
    glBlendFuncReal(src, dst);
}

static void *rtGlImport(const char *name)
{
    void *p = GLHooks_RealGlProc(name);
    return p ? p : glFront(name);
}

static unsigned (*dbgGetErrorReal)(void); // TEMP
static unsigned dbgGetError(void)
{
    unsigned e = dbgGetErrorReal();
    static int n;
    if (e && n++ < 40)
        fprintf(stderr, "GLERR %x\n", e);
    return e;
}

// The game's imports: its blend calls are tracked on the way.
static void *rtGameGlImport(const char *name)
{
    void *p = rtGlImport(name);
    if (getenv("LL_GLERR") && !strcmp(name, "glGetError"))
        return *(void **)&dbgGetErrorReal = p, (void *)dbgGetError;
    if (!strcmp(name, "glEnable"))
        return *(void **)&glEnableReal = p, (void *)gameGlEnable;
    if (!strcmp(name, "glDisable"))
        return *(void **)&glDisableReal = p, (void *)gameGlDisable;
    if (!strcmp(name, "glBlendFunc"))
        return *(void **)&glBlendFuncReal = p, (void *)gameGlBlendFunc;
    return p;
}

// The GL names of glXGetProcAddress, as the imports get them (the loader's
// window bridges, the Lindbergh wrappers, are not for these games): the
// frame hooks, then the cdecl fronts onto the ICD, NULL when the ICD has no
// such function (the games test for the extensions that way).
static int isGlName(const char *name)
{
    return name[0] == 'g' && name[1] == 'l' && name[2] != 'X' && !(name[2] == 'u' && name[3] == 't');
}

// Any game's GL import the loader has no bridge for (symbolResolver.cpp):
// a front onto the ICD, fetched on its first call, instead of a crash stub.
void *glImportFront(const char *name)
{
    if (!name || !isGlName(name) || name[2] < 'A' || name[2] > 'Z')
        return NULL;
    return glFront(name);
}

static void *rtGlProcAddress(const char *name)
{
    void *p;
    if ((p = rtOverride(name)) || (p = GLHooks_RealGlProc(name)))
        return p;
    return rtRealGlProc(name) ? glFront(name) : NULL;
}

// The glX ones the loader's GLX bridge has (NULL for the others, as its
// glXGetProcAddress answers).
void *bridgeGlxGetProcAddress(const char *procName);

static void *rtGlxGetProcAddress(const char *name)
{
    if (!name)
        return NULL;
    return isGlName(name) ? rtGlProcAddress(name) : bridgeGlxGetProcAddress(name);
}

// The FMOD Studio games' (Cruis'n Blast): without FMOD's profiler and live
// update. Both start a TCP server for FMOD's tools, which the socket bridge
// does not serve (the banks then fail to load, FMOD_ERR_NOTREADY), and it
// would raise a firewall prompt for a cabinet-only tool.
#define RT_FMOD_STUDIO_INIT_LIVEUPDATE 0x1
#define RT_FMOD_INIT_PROFILE_ENABLE 0x10000

static int (*fmodStudioInitializeReal)(void *, int, unsigned, unsigned, void *);

static int fmodStudioInitialize(void *system, int maxChannels, unsigned studioFlags, unsigned flags, void *extra)
{
    return fmodStudioInitializeReal(system, maxChannels, studioFlags & ~RT_FMOD_STUDIO_INIT_LIVEUPDATE,
                                    flags & ~RT_FMOD_INIT_PROFILE_ENABLE, extra);
}

static void *resolveImport(const char *name, const char *version)
{
    (void)version; // glibc versions, meaningless here
    if (!strcmp(name, "FMOD_Studio_System_Initialize"))
    {
        *(void **)&fmodStudioInitializeReal = bridgeResolveSymbol(name);
        return fmodStudioInitializeReal ? (void *)fmodStudioInitialize : NULL;
    }
    if (!strcmp(name, "dlsym"))
        return (void *)gameDlsym;
    if (!strcmp(name, "glXGetProcAddressARB") || !strcmp(name, "glXGetProcAddress"))
        return (void *)rtGlxGetProcAddress;
    if (rtOverride(name))
        return rtOverride(name);
    // GL and GLU come from the ICD's passthroughs; glX and glut are the
    // loader's own bridges (graphicsBridge), which the resolver finds.
    if (name[0] == 'g' && name[1] == 'l' && name[2] != 'X' && !(name[2] == 'u' && name[3] == 't') &&
        strcmp(name, "glShaderSource"))
        return rtGameGlImport(name);
    return bridgeResolveSymbol(name);
}

// The resolver already filled the main executable's imports as it loaded it:
// send them the Raw Thrills hooks of rtOverride (the loader's GL and X11
// wrappers are for the Lindbergh games, as below).
static void *rtWrapper(const char *name)
{
    if (!strcmp(name, "glutSwapBuffers"))
        return (void *)rtGlutSwapBuffers;
    return NULL;
}

static void rebindImportsWindows(void)
{
    const RtGame *game = rtCurrentGame();
    static char *names[4096];
    static uint32_t *slots[4096];
    int n, i;

    if (!game || game->envelopeGot)
        return; // a dump: its tables below say all
    n = loaderImportSlots((const char **)names, slots, 4096);
    for (i = 0; i < n; i++)
    {
        const char *name = names[i];
        void *next;

        if (!strcmp(name, "dlsym"))
            *slots[i] = (uint32_t)(uintptr_t)gameDlsym;
        else if (!strcmp(name, "glXGetProcAddressARB") || !strcmp(name, "glXGetProcAddress"))
            *slots[i] = (uint32_t)(uintptr_t)rtGlxGetProcAddress;
        // glX and glut stay the loader's bridges, as for a dump's imports.
        else if (isGlName(name) && strcmp(name, "glShaderSource"))
            *slots[i] = (uint32_t)(uintptr_t)((next = rtOverride(name)) ? next : rtGameGlImport(name));
        else
        {
            next = rtOverride(name);
            if (!next)
                next = rtWrapper(name);
            // GL names went above: "gl" here is glut's (bypassPreloaded
            // took glutSwapBuffers, glutReshapeFunc, glutSetCursor for GL
            // and left them to the bridge, the frame hooks unbound).
            if (!next || (name[0] == 'X' && name[1] >= 'A' && name[1] <= 'Z'))
                continue;
            *slots[i] = (uint32_t)(uintptr_t)next;
        }
    }
}

int rtFixImports(const RtGame *game)
{
    int missing = 0;
    size_t i;

    // KEEP_ASPECT_RATIO is for the games made for a 4:3 monitor (frameAspect)
    // and the fixed frames (Jurassic Park's: at the cabinet's shape on a
    // narrower screen, letterboxed, else stretched); a frame turned upright
    // (frameTurn, Tippin Bloks) always keeps its shape, beside it the bezel
    // or black; the others fill the window.
    frameScaleInit((void *(*)(const char *))rtRealGlProc,
                   game->frameTurn ? 1 : game->frameAspect[0] || game->fixedFrame ? getConfig()->keepAspectRatio : 0);
    // A dump's DT_NEEDED is the envelope's (stripped or the cabinet's): the
    // SDL it links is not loaded, and its imports would stay unfound.
    if (game->envelopeGot)
        for (i = 0; i < game->gameImportCount; i++)
            if (!strcmp(game->gameImports[i].name, "SDL_SetVideoMode"))
            {
                bridgeLoadNeededLibrary("libSDL-1.2.so.0");
                break;
            }
    for (const char *const *lib = game->extraLibs; lib && *lib; lib++)
        bridgeLoadNeededLibrary(*lib);
    rebindImportsWindows();

    uint32_t *envelopeGot = (uint32_t *)(uintptr_t)game->envelopeGot;
    for (i = 0; i < game->envelopeImportCount; i++)
    {
        const RtEnvelopeImport *imp = &game->envelopeImports[i];
        void *p = resolveImport(imp->name, NULL);
        if (!p)
        {
            log_warn("Raw Thrills: envelope import %s not found", imp->name);
            missing++;
            continue;
        }
        envelopeGot[imp->slot] = (uint32_t)(uintptr_t)p;
    }
    if (game->envelopeSelfSlot >= 0)
        envelopeGot[game->envelopeSelfSlot] = game->envelopeSelfTarget;

    for (i = 0; i < game->gameImportCount; i++)
    {
        const RtGameImport *imp = &game->gameImports[i];
        void *p = resolveImport(imp->name, imp->version);
        if (!p)
        {
            // Weak hooks such as __gmon_start__ are legitimately absent.
            if (strcmp(imp->name, "__gmon_start__") != 0)
            {
                log_warn("Raw Thrills: game import %s@%s not found", imp->name, imp->version);
                missing++;
            }
            continue;
        }
        *(uint32_t *)(uintptr_t)imp->slot = (uint32_t)(uintptr_t)p;
    }

    log_info("Raw Thrills: import tables rebuilt (%d missing)", missing);
    return missing;
}

// Hooks simply overwrite a function entry with a jmp to the replacement.
// Game function by name: listed in the game's descriptor (stripped games,
// or exports that are only envelope stubs), else exported.
static void *lookup(const char *name)
{
    const RtGame *game = rtCurrentGame();
    for (const RtSymbol *s = game ? game->symbols : NULL; s && s->name; s++)
        if (!strcmp(s->name, name))
            return (void *)(uintptr_t)s->address;
    return rtMainSymbol(name);
}

void *rtSymbol(const char *name)
{
    return lookup(name);
}

uint32_t rtSymbolSize(const char *name)
{
    return rtMainSymbolSize(name);
}

void rtDetourAddress(uint32_t address, void *replacement)
{
    uint8_t *target = (uint8_t *)(uintptr_t)address;

    // Games that are not dumps map their code read-only.
    uintptr_t page = address & ~(uintptr_t)0xfff;
    SIZE_T size = (address + 5 - page + 0xfff) & ~(uintptr_t)0xfff;
    DWORD old;
    if (!VirtualProtect((void *)page, size, PAGE_EXECUTE_READWRITE, &old))
        log_warn("Raw Thrills: cannot make %#x writable", address);
    target[0] = 0xe9;
    *(int32_t *)(target + 1) = (int32_t)((uint8_t *)replacement - (target + 5));
}

int rtDetour(const char *name, void *replacement)
{
    void *target = lookup(name);
    if (!target)
    {
        log_warn("Raw Thrills: hook target %s not found", name);
        return -1;
    }
    rtDetourAddress((uint32_t)(uintptr_t)target, replacement);
    return 0;
}

// Copy the first prologueLength bytes of a function (whole, position
// independent instructions) and jump back after them, so the original can
// still be called once its entry is detoured.
void *rtTrampoline(const char *name, size_t prologueLength)
{
    uint8_t *target = lookup(name);
    if (!target)
        return NULL;
    uint8_t *tramp = VirtualAlloc(NULL, 4096, MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (!tramp)
        return NULL;
    memcpy(tramp, target, prologueLength);
    tramp[prologueLength] = 0xe9;
    *(int32_t *)(tramp + prologueLength + 1) =
        (int32_t)((target + prologueLength) - (tramp + prologueLength + 5));
    return tramp;
}

// MinGW has no <elf.h>: the raw 32-bit layout of the game's own dynamic
// section (relocated, at its fixed address), read below for the .bss
// clearing and the library replacement.
typedef struct
{
    int32_t d_tag;
    union
    {
        uint32_t d_val;
        uint32_t d_ptr;
    } d_un;
} rtElf32_Dyn;
typedef struct
{
    uint32_t r_offset;
    uint32_t r_info;
} rtElf32_Rel;
typedef struct
{
    uint32_t st_name;
    uint32_t st_value;
    uint32_t st_size;
    uint8_t st_info;
    uint8_t st_other;
    uint16_t st_shndx;
} rtElf32_Sym;
#define rtDT_NULL 0
#define rtDT_HASH 4
#define rtDT_STRTAB 5
#define rtDT_SYMTAB 6
#define rtDT_REL 17
#define rtDT_RELSZ 18
#define rtDT_GNU_HASH 0x6ffffef5
#define rtR_386_COPY 5
#define rtSHN_UNDEF 0
#define rtSTT_FUNC 2
#define rtELF32_R_SYM(info) ((info) >> 8)
#define rtELF32_R_TYPE(info) ((info) & 0xff)
#define rtELF32_ST_TYPE(info) ((info) & 0xf)

// The loaded image (fixed base, no ASLR): a plausible range for the
// relocated dynamic-section pointers, to reject a wild read.
static int rtAddrInImage(uint32_t a)
{
    return a >= 0x08000000 && a < 0x0c000000;
}

// A dump taken once the game was running also holds the runtime state of
// its .bss (e.g. an initialized SDL with pointers into a heap that no longer
// exists). This runs before the game's constructors, as the kernel would
// hand it over: zero it, keeping the objects the loader copied in
// (R_386_COPY).
void rtClearBss(const RtGame *game)
{
    const rtElf32_Dyn *dyn;
    const rtElf32_Rel *rel = NULL;
    const rtElf32_Sym *symtab = NULL;
    uint32_t relSize = 0;
    struct
    {
        uint32_t address;
        uint32_t size;
        uint8_t *data;
    } saved[32];
    int nsaved = 0;

    if (!game->bssStart)
        return;
    // Preserve the copy-relocation objects the loader put in .bss, when the
    // relocation section is readable; .bss is always zeroed (the dump holds
    // stale runtime state).
    dyn = (const rtElf32_Dyn *)rtMainDynamic();
    if (dyn && rtAddrInImage((uint32_t)(uintptr_t)dyn))
    {
        for (; dyn->d_tag != rtDT_NULL; dyn++)
        {
            if (dyn->d_tag == rtDT_REL)
                rel = (const rtElf32_Rel *)(uintptr_t)dyn->d_un.d_ptr;
            else if (dyn->d_tag == rtDT_RELSZ)
                relSize = dyn->d_un.d_val;
            else if (dyn->d_tag == rtDT_SYMTAB)
                symtab = (const rtElf32_Sym *)(uintptr_t)dyn->d_un.d_ptr;
        }
        if (rel && symtab && rtAddrInImage((uint32_t)(uintptr_t)rel) &&
            rtAddrInImage((uint32_t)(uintptr_t)symtab))
        {
            for (uint32_t i = 0; i < relSize / sizeof(*rel); i++)
            {
                const rtElf32_Sym *sym = &symtab[rtELF32_R_SYM(rel[i].r_info)];
                if (rtELF32_R_TYPE(rel[i].r_info) != rtR_386_COPY ||
                    rel[i].r_offset < game->bssStart || rel[i].r_offset >= game->bssEnd)
                    continue;
                if (nsaved == (int)(sizeof(saved) / sizeof(saved[0])))
                {
                    log_warn("Raw Thrills: too many .bss copy objects to keep");
                    break;
                }
                saved[nsaved].address = rel[i].r_offset;
                saved[nsaved].size = sym->st_size;
                saved[nsaved].data = malloc(sym->st_size ? sym->st_size : 1);
                if (!saved[nsaved].data)
                    break;
                if (sym->st_size)
                    memcpy(saved[nsaved].data, (void *)(uintptr_t)rel[i].r_offset, sym->st_size);
                nsaved++;
            }
        }
    }
    memset((void *)(uintptr_t)game->bssStart, 0, game->bssEnd - game->bssStart);
    for (int i = 0; i < nsaved; i++)
        if (saved[i].size)
            memcpy((void *)(uintptr_t)saved[i].address, saved[i].data, saved[i].size);
    for (int i = 0; i < nsaved; i++)
        free(saved[i].data);
    if (nsaved)
        log_debug("Raw Thrills: .bss cleared, %d copy objects kept", nsaved);
}

// SDL 2 pins a window it was not asked to make resizable at its size, with
// equal minimum and maximum size hints: the games' windows are made
// resizable, so that the frame scales with them (see frameScale.h).
#define SDL_WINDOW_RESIZABLE 0x20
static void *(*sdlCreateWindowReal)(const char *, int, int, int, int, uint32_t);

static void *sdlCreateWindow(const char *title, int x, int y, int w, int h, uint32_t flags)
{
    return sdlCreateWindowReal(title, x, y, w, h, flags | SDL_WINDOW_RESIZABLE);
}

// And its swap gets the frame hook (window scaling, gun border).
static void (*sdlGlSwapWindowReal)(void *);

// GL_BLEND is found off after a game's start (Pac-Man Chomp Mania enables
// it once, then drew its transparent texels opaque; Galaga Assault's and
// World's Largest Pac-Man's text came out as white boxes) and the frame
// hook's present changes it: the game's own blend state, tracked from its
// GL imports, is put back after each frame.
static void restoreGameBlend(void)
{
    if (gameBlend >= 0 && glEnableReal && glDisableReal)
        (gameBlend ? glEnableReal : glDisableReal)(0x0be2);
    if (glBlendFuncReal)
        glBlendFuncReal(gameBlendSrc, gameBlendDst);
}

static void sdlGlSwapWindow(void *window)
{
    rtSdlGlSwapWindow(sdlGlSwapWindowReal, window);
    restoreGameBlend();
}

// SDL 1.2's swap (Pac-Man Chomp Mania), through the same frame hook.
static void (*sdl12GlSwapBuffersReal)(void);

static void sdl12GlSwapCall(void *unused)
{
    (void)unused;
    sdl12GlSwapBuffersReal();
}

static void sdl12GlSwapBuffers(void)
{
    rtSdlGlSwapWindow(sdl12GlSwapCall, NULL);
    restoreGameBlend();
}

// Number of dynamic symbols, from DT_HASH (nchain) or DT_GNU_HASH.
static uint32_t dynSymCount(const rtElf32_Dyn *dyn)
{
    for (; dyn->d_tag != rtDT_NULL; dyn++)
    {
        if (dyn->d_tag == rtDT_HASH)
            return ((const uint32_t *)dyn->d_un.d_ptr)[1];
        if (dyn->d_tag == rtDT_GNU_HASH)
            return ((const uint32_t *)dyn->d_un.d_ptr)[0];
    }
    return 0;
}

int rtReplaceLib(const RtGame *game)
{
    const rtElf32_Dyn *dyn, *dynStart;
    const rtElf32_Sym *symtab = NULL;
    const char *strtab = NULL;
    size_t prefixLen;
    HMODULE lib = NULL;
    char exePath[MAX_PATH], libPath[MAX_PATH + 64];
    uint32_t count;
    int replaced = 0, missing = 0;

    if (!game->replacedLib)
        return 0;
    // SDL 2 or SDL 1.2: their Windows stand-ins in ll-deps (sdl12-compat).
    const char *dll = strstr(game->replacedLib, "SDL2") ? "SDL2.dll"
                      : strstr(game->replacedLib, "SDL-1.2") ? "SDL.dll" : NULL;
    if (!dll)
    {
        log_error("Raw Thrills: %s replacement not ported, the game may not start", game->replacedLib);
        return -1;
    }
    // The descriptor carries the Linux name; the Windows stand-in in ll-deps.
    if (!GetModuleFileNameA(NULL, exePath, MAX_PATH) || !(strchr(exePath, '\\')))
    {
        log_error("Raw Thrills: cannot find the SDL stand-in");
        return -1;
    }
    *strrchr(exePath, '\\') = 0;
    snprintf(libPath, sizeof(libPath), "%s\\ll-deps\\%s", exePath, dll);
    if (!(lib = LoadLibraryA(libPath)))
    {
        log_error("Raw Thrills: cannot load %s", libPath);
        return -1;
    }
    dynStart = (const rtElf32_Dyn *)rtMainDynamic();
    if (!dynStart || !rtAddrInImage((uint32_t)(uintptr_t)dynStart))
    {
        log_error("Raw Thrills: cannot read the dynamic section");
        return -1;
    }
    dyn = dynStart;
    for (; dyn->d_tag != rtDT_NULL; dyn++)
    {
        if (dyn->d_tag == rtDT_SYMTAB)
            symtab = (const rtElf32_Sym *)(uintptr_t)dyn->d_un.d_ptr;
        else if (dyn->d_tag == rtDT_STRTAB)
            strtab = (const char *)(uintptr_t)dyn->d_un.d_ptr;
    }
    if (!symtab || !strtab || !rtAddrInImage((uint32_t)(uintptr_t)symtab) ||
        !rtAddrInImage((uint32_t)(uintptr_t)strtab))
    {
        log_error("Raw Thrills: bad symbol table");
        return -1;
    }
    prefixLen = strlen(game->replacedLibPrefix);
    count = dynSymCount(dynStart);
    for (uint32_t i = 1; i < count; i++)
    {
        const rtElf32_Sym *sym = &symtab[i];
        const char *name = strtab + sym->st_name;
        void *target;

        if (sym->st_shndx == rtSHN_UNDEF || rtELF32_ST_TYPE(sym->st_info) != rtSTT_FUNC ||
            strncmp(name, game->replacedLibPrefix, prefixLen))
            continue;
        if (!(target = (void *)GetProcAddress(lib, name)))
        {
            missing++;
            continue;
        }
        if (!strcmp(name, "SDL_CreateWindow"))
        {
            sdlCreateWindowReal = target;
            target = (void *)sdlCreateWindow;
        }
        else if (!strcmp(name, "SDL_GL_SwapWindow"))
        {
            sdlGlSwapWindowReal = target;
            target = (void *)sdlGlSwapWindow;
        }
        // SDL 1.2's: the swap gets the frame hook, and the GL entry points
        // the cdecl fronts onto the ICD (as glXGetProcAddress's).
        else if (!strcmp(name, "SDL_GL_SwapBuffers"))
        {
            sdl12GlSwapBuffersReal = target;
            target = (void *)sdl12GlSwapBuffers;
        }
        else if (!strcmp(name, "SDL_GL_GetProcAddress"))
            target = (void *)rtGlxGetProcAddress;
        rtDetourAddress(sym->st_value, target);
        // Protected exports can be wrapper cells while the game calls the
        // native implementation directly (World's Largest Pac-Man, Space
        // Invaders Frenzy): a named native target in the descriptor gets
        // the replacement too, as on Linux.
        void *native = lookup(name);
        if (native && (uint32_t)(uintptr_t)native != sym->st_value)
            rtDetourAddress((uint32_t)(uintptr_t)native, target);
        // Or the envelope's own table of the cells' targets.
        uint32_t cell = sym->st_value - game->exportCells;
        if (game->exportTargets && sym->st_value >= game->exportCells && cell % 5 == 0 &&
            cell / 5 < game->exportCount)
        {
            uint32_t to = ((const uint32_t *)(uintptr_t)game->exportTargets)[cell / 5];
            if (to != sym->st_value && rtAddrInImage(to) && (!native || to != (uint32_t)(uintptr_t)native))
                rtDetourAddress(to, target);
        }
        replaced++;
    }
    log_info("Raw Thrills: %d %s functions sent to %s (%d not found)", replaced, game->replacedLibPrefix,
             game->replacedLib, missing);
    return 0;
}

#else // __linux__

#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include "rawthrills.h"
#include "../config/config.h"
#include "../graphics/frameScale.h"
#include "../log/log.h"

#define MAX_PRELOADED 8

// Old glibc entry points (__xstat, __strtol_internal, ...) only survive as
// versioned compat symbols, which plain dlsym() does not return.
static void *lookupCompat(const char *name)
{
    static const char *const versions[] = {"GLIBC_2.0", "GLIBC_2.1", "GLIBC_2.2", "GLIBC_2.3"};
    void *p = dlsym(RTLD_DEFAULT, name);
    for (size_t i = 0; !p && i < sizeof(versions) / sizeof(versions[0]); i++)
        p = dlvsym(RTLD_DEFAULT, name, versions[i]);
    return p;
}

// Handles of the LD_PRELOAD libraries (the loader itself, ...). Their symbols
// must win over a versioned lookup, which would bind straight to glibc: that
// is what ld.so would do for a normally linked game.
static size_t getPreloaded(void **handles, size_t max)
{
    const char *env = getenv("LD_PRELOAD");
    size_t count = 0;
    char *list, *save, *tok;

    if (!env || !(list = strdup(env)))
        return 0;
    for (tok = strtok_r(list, ": ", &save); tok && count < max; tok = strtok_r(NULL, ": ", &save))
    {
        void *h = dlopen(tok, RTLD_NOW | RTLD_NOLOAD);
        if (h)
            handles[count++] = h;
    }
    free(list);
    return count;
}

// The loader's GL and X11 wrappers patch Lindbergh games (resolution,
// shaders, its own window) and need state set up by the Lindbergh init; Raw
// Thrills games get the real GL/GLU/glut/GLX and Xlib functions, apart from
// the loader's Raw Thrills shader fix.
static int bypassPreloaded(const char *name)
{
    if (!strncmp(name, "gl", 2))
        return strcmp(name, "glShaderSource") != 0;
    return name[0] == 'X' && name[1] >= 'A' && name[1] <= 'Z';
}

static int isPreloaded(const void *handle, void **preloaded, size_t npreloaded)
{
    for (size_t i = 0; i < npreloaded; i++)
        if (preloaded[i] == handle)
            return 1;
    return 0;
}

// The global definition of name is one of a preloaded library (a loader
// wrapper).
static int wrapped(const char *name, void **preloaded, size_t npreloaded)
{
    void *def = dlsym(RTLD_DEFAULT, name);
    for (size_t i = 0; def && i < npreloaded; i++)
        if (dlsym(preloaded[i], name) == def)
            return 1;
    return 0;
}

// dlsym as the loader calls it (not the games' wrapper below).
void *rtRealDlsym(void *handle, const char *name)
{
    return dlsym(handle, name);
}

// A window SDL was not asked to make resizable is pinned at its size, with
// equal minimum and maximum size hints (The Walking Dead): drop them, so the
// window can be resized and the frame scales with it (see frameScale.h).
static int setWMNormalHints(void *display, unsigned long window, long *hints)
{
    static int (*real)(void *, unsigned long, long *);
    if (!real)
        real = dlsym(RTLD_NEXT, "XSetWMNormalHints");
    if (hints)
        hints[0] &= ~((1L << 4) | (1L << 5));   // XSizeHints.flags: PMinSize, PMaxSize
    return real ? real(display, window, hints) : 0;
}

// GLX_SGI_swap_control takes intervals above 0 only. Aliens Armageddon asks
// for -1 (and 0): Mesa answers GLX_BAD_VALUE itself, NVIDIA's driver sends
// the request to the X server, whose BadValue error ends the game through
// Xlib's default handler (a Batocera report). Answered here as Mesa does, so
// every driver sees what the games were run with.
static int swapIntervalSGI(int interval)
{
    static int (*real)(int);
    if (interval <= 0)
        return 6;   // GLX_BAD_VALUE
    if (!real)
        real = dlsym(RTLD_NEXT, "glXSwapIntervalSGI");
    return real ? real(interval) : 6;
}

// Functions the games get in place of the real ones, wherever they look
// them up: the window scaling's GL entry points and the size hints above.
static void *rtOverride(const char *name)
{
    if (name && !strcmp(name, "XSetWMNormalHints"))
        return (void *)setWMNormalHints;
    if (name && !strcmp(name, "glXSwapIntervalSGI"))
        return (void *)swapIntervalSGI;
    if (name && rtFrameOverride(name))
        return rtFrameOverride(name);
    if (name && rtCurrentGame() && rtCurrentGame()->override && rtCurrentGame()->override(name))
        return rtCurrentGame()->override(name);
    return frameScaleWrapper(name);
}

// glXSwapBuffers, looked up by a linked-in SDL (with dlsym, or with the
// glXGetProcAddress it got that way), gets the frame hook (light gun border,
// window scaling), and the GL entry points the window scaling redirects get
// its wrappers (see frameScale.h).
static void *(*glxGetProcAddressReal)(const char *);

// The loader's glShaderSource interposers (graphics/shaderPatches.c), which
// apply the engine's shader source fixes: games that fetch it through
// glXGetProcAddress (Big Buck Hunter Reloaded) get them too.
void glShaderSource(unsigned int shader, int count, const char *const *string, const int *length);
void glShaderSourceARB(unsigned int shader, int count, const char *const *string, const int *length);

static void *glxGetProcAddress(const char *name)
{
    void *real;
    if (name && !strcmp(name, "glXSwapBuffers"))
        return (void *)rtGlxSwapBuffers;
    real = glxGetProcAddressReal ? glxGetProcAddressReal(name) : NULL;
    if (real && !strcmp(name, "glShaderSource"))
        return (void *)glShaderSource;
    if (real && !strcmp(name, "glShaderSourceARB"))
        return (void *)glShaderSourceARB;
    return real && rtOverride(name) ? rtOverride(name) : real;
}

static void *gameDlsym(void *handle, const char *name)
{
    if (name && !strcmp(name, "glXSwapBuffers"))
        return (void *)rtGlxSwapBuffers;
    if (name && rtOverride(name) && dlsym(handle, name))
        return rtOverride(name);
    if (name && (!strcmp(name, "glXGetProcAddressARB") || !strcmp(name, "glXGetProcAddress")))
    {
        void *real = dlsym(handle, name);
        if (!real)
            return NULL;
        glxGetProcAddressReal = real;
        return (void *)glxGetProcAddress;
    }
    return dlsym(handle, name);
}

// The executable's own glXGetProcAddress(ARB) imports, for the games asking
// for it (exeGlxGetProcAddress): games linking SDL 1.2 dynamically (Pink
// Panther Jewel Heist) get glBindFramebuffer and the like through them,
// which the window scaling must see. Not for the others: Big Buck World
// crashed in its attract mode with them wrapped.
static void *exeGlxGetProcAddress(const char *name)
{
    void *real;
    if (strcmp(name, "glXGetProcAddressARB") && strcmp(name, "glXGetProcAddress"))
        return NULL;
    if (!rtCurrentGame() || !rtCurrentGame()->exeGlxGetProcAddress)
        return NULL;
    if (!(real = dlsym(RTLD_NEXT, name)))
        return NULL;
    glxGetProcAddressReal = real;
    return (void *)glxGetProcAddress;
}

// Loader-wrapped imports the Raw Thrills games get a hook of their own for.
static void *rtWrapper(const char *name)
{
    if (!strcmp(name, "glutSwapBuffers"))
        return (void *)rtGlutSwapBuffers;
    return NULL;
}

// ld.so bound the imports of the executable and of the libraries before the
// loader ran: send those the loader wraps to the real library too. Libraries
// matter for games that link Xlib/GLX users directly (freeglut): they would
// get the Lindbergh window instead of theirs. The executable's imports are
// all rebound; a library's only when they would reach a loader wrapper.
static void rebindImports(void **preloaded, size_t npreloaded)
{
    struct link_map *exe = dlopen(NULL, RTLD_NOW);

    for (struct link_map *obj = exe; obj; obj = obj->l_next)
    {
        // PLT slots, and GOT entries of functions called without the PLT
        // (-fno-plt builds).
        const Elf32_Rel *rels[2] = {NULL, NULL};
        size_t relSizes[2] = {0, 0};
        const Elf32_Sym *symtab = NULL;
        const char *strtab = NULL;

        if (obj != exe && (!obj->l_name[0] || isPreloaded(obj, preloaded, npreloaded)))
            continue;
        for (const Elf32_Dyn *dyn = obj->l_ld; dyn->d_tag != DT_NULL; dyn++)
        {
            if (dyn->d_tag == DT_JMPREL)
                rels[0] = (const Elf32_Rel *)dyn->d_un.d_ptr;
            else if (dyn->d_tag == DT_PLTRELSZ)
                relSizes[0] = dyn->d_un.d_val;
            else if (dyn->d_tag == DT_REL)
                rels[1] = (const Elf32_Rel *)dyn->d_un.d_ptr;
            else if (dyn->d_tag == DT_RELSZ)
                relSizes[1] = dyn->d_un.d_val;
            else if (dyn->d_tag == DT_SYMTAB)
                symtab = (const Elf32_Sym *)dyn->d_un.d_ptr;
            else if (dyn->d_tag == DT_STRTAB)
                strtab = (const char *)dyn->d_un.d_ptr;
        }
        for (int t = 0; t < 2 && symtab && strtab; t++)
        {
            for (size_t i = 0; rels[t] && i < relSizes[t] / sizeof(Elf32_Rel); i++)
            {
                const Elf32_Rel *rel = &rels[t][i];
                const Elf32_Sym *sym = &symtab[ELF32_R_SYM(rel->r_info)];
                const char *name = strtab + sym->st_name;
                uintptr_t slot = obj->l_addr + rel->r_offset;
                int type = ELF32_R_TYPE(rel->r_info);
                void *next;

                if (!(type == R_386_JMP_SLOT || (type == R_386_GLOB_DAT && ELF32_ST_TYPE(sym->st_info) != STT_OBJECT)))
                    continue;
                // The executable's own overrides (rtOverride), its dlsym (a
                // linked-in SDL looks up the X and GLX functions it uses: Big
                // Buck HD Wild) and its glXGetProcAddress.
                next = NULL;
                if (obj == exe && !(next = !strcmp(name, "dlsym") ? (void *)gameDlsym : exeGlxGetProcAddress(name)))
                    next = rtOverride(name);
                if (!next &&
                    (!bypassPreloaded(name) || (obj != exe && !wrapped(name, preloaded, npreloaded)) ||
                     (!(next = rtWrapper(name)) && !(next = dlsym(RTLD_NEXT, name)))))
                    continue;
                // The GOT is read-only in libraries linked with full RELRO.
                if (obj != exe)
                    mprotect((void *)(slot & ~(uintptr_t)0xfff), 0x1000, PROT_READ | PROT_WRITE);
                *(uint32_t *)slot = (uint32_t)(uintptr_t)next;
            }
        }
    }
}

static void *resolveImport(const char *name, const char *version, void **preloaded, size_t npreloaded)
{
    if (!strcmp(name, "dlsym"))
        return (void *)gameDlsym;
    if (rtOverride(name))
        return rtOverride(name);
    void *def = dlsym(RTLD_DEFAULT, name);
    for (size_t i = 0; def && i < npreloaded; i++)
    {
        if (dlsym(preloaded[i], name) != def)
            continue;
        if (!bypassPreloaded(name))
            return def;
        void *next = rtWrapper(name);
        if (!next)
            next = dlsym(RTLD_NEXT, name);
        if (next)
            return next;
    }

    void *p = NULL;
    if (version && version[0])
        p = dlvsym(RTLD_DEFAULT, name, version);
    return p ? p : lookupCompat(name);
}

int rtFixImports(const RtGame *game)
{
    void *preloaded[MAX_PRELOADED];
    size_t npreloaded = getPreloaded(preloaded, MAX_PRELOADED);
    int missing = 0;

    // KEEP_ASPECT_RATIO is for the games made for a 4:3 monitor (frameAspect)
    // and the fixed frames (Jurassic Park's: at the cabinet's shape on a
    // narrower screen, letterboxed, else stretched); a frame turned upright
    // (frameTurn, Tippin Bloks) always keeps its shape, beside it the bezel
    // or black; the others fill the window.
    frameScaleInit((void *(*)(const char *))dlsym(RTLD_DEFAULT, "glXGetProcAddressARB"),
                   game->frameTurn ? 1 : game->frameAspect[0] || game->fixedFrame ? getConfig()->keepAspectRatio : 0);
    for (const char *const *lib = game->extraLibs; lib && *lib; lib++)
        if (!dlopen(*lib, RTLD_NOW | RTLD_GLOBAL))
            log_warn("Raw Thrills: %s: %s", *lib, dlerror());
    rebindImports(preloaded, npreloaded);

    uint32_t *envelopeGot = (uint32_t *)(uintptr_t)game->envelopeGot;
    for (size_t i = 0; i < game->envelopeImportCount; i++)
    {
        const RtEnvelopeImport *imp = &game->envelopeImports[i];
        void *p = resolveImport(imp->name, NULL, preloaded, npreloaded);
        if (!p)
        {
            log_warn("Raw Thrills: envelope import %s not found", imp->name);
            missing++;
            continue;
        }
        envelopeGot[imp->slot] = (uint32_t)(uintptr_t)p;
    }
    if (game->envelopeSelfSlot >= 0)
        envelopeGot[game->envelopeSelfSlot] = game->envelopeSelfTarget;

    for (size_t i = 0; i < game->gameImportCount; i++)
    {
        const RtGameImport *imp = &game->gameImports[i];
        void *p = resolveImport(imp->name, imp->version, preloaded, npreloaded);
        if (!p)
        {
            // Weak hooks such as __gmon_start__ are legitimately absent.
            if (strcmp(imp->name, "__gmon_start__") != 0)
            {
                log_warn("Raw Thrills: game import %s@%s not found", imp->name, imp->version);
                missing++;
            }
            continue;
        }
        *(uint32_t *)(uintptr_t)imp->slot = (uint32_t)(uintptr_t)p;
    }

    log_info("Raw Thrills: import tables rebuilt (%d missing)", missing);
    return missing;
}

// Hooks simply overwrite a function entry with a jmp to the replacement.
// Game function by name: listed in the game's descriptor (stripped games,
// or exports that are only envelope stubs), else exported.
static void *lookup(const char *name)
{
    const RtGame *game = rtCurrentGame();
    for (const RtSymbol *s = game ? game->symbols : NULL; s && s->name; s++)
        if (!strcmp(s->name, name))
            return (void *)(uintptr_t)s->address;
    return dlsym(RTLD_DEFAULT, name);
}

void *rtSymbol(const char *name)
{
    return lookup(name);
}

void rtDetourAddress(uint32_t address, void *replacement)
{
    uint8_t *target = (uint8_t *)(uintptr_t)address;

    // Games that are not dumps map their code read-only.
    uintptr_t page = address & ~(uintptr_t)0xfff;
    if (mprotect((void *)page, (address + 5 - page + 0xfff) & ~(uintptr_t)0xfff, PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
        log_warn("Raw Thrills: cannot make %#x writable", address);
    target[0] = 0xe9;
    *(int32_t *)(target + 1) = (int32_t)((uint8_t *)replacement - (target + 5));
}

int rtDetour(const char *name, void *replacement)
{
    void *target = lookup(name);
    if (!target)
    {
        log_warn("Raw Thrills: hook target %s not found", name);
        return -1;
    }
    rtDetourAddress((uint32_t)(uintptr_t)target, replacement);
    return 0;
}

// Copy the first prologueLength bytes of a function (whole, position
// independent instructions) and jump back after them, so the original can
// still be called once its entry is detoured.
void *rtTrampoline(const char *name, size_t prologueLength)
{
    uint8_t *target = lookup(name);
    if (!target)
        return NULL;
    uint8_t *tramp = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (tramp == MAP_FAILED)
        return NULL;
    memcpy(tramp, target, prologueLength);
    tramp[prologueLength] = 0xe9;
    *(int32_t *)(tramp + prologueLength + 1) =
        (int32_t)((target + prologueLength) - (tramp + prologueLength + 5));
    return tramp;
}

// A dump taken once the game was running also holds the runtime state of
// its .bss (e.g. an initialized SDL with pointers into a heap that no longer
// exists). This runs before the game's constructors, as the kernel would
// hand it over: zero it, keeping the objects ld.so copied in.
void rtClearBss(const RtGame *game)
{
    struct link_map *exe = dlopen(NULL, RTLD_NOW);
    const Elf32_Dyn *dyn;
    const Elf32_Rel *rel = NULL;
    const Elf32_Sym *symtab = NULL;
    size_t relSize = 0;
    struct
    {
        uint32_t address;
        uint32_t size;
        uint8_t data[64];
    } saved[16];
    int nsaved = 0;

    if (!game->bssStart || !exe)
        return;
    for (dyn = exe->l_ld; dyn->d_tag != DT_NULL; dyn++)
    {
        if (dyn->d_tag == DT_REL)
            rel = (const Elf32_Rel *)dyn->d_un.d_ptr;
        else if (dyn->d_tag == DT_RELSZ)
            relSize = dyn->d_un.d_val;
        else if (dyn->d_tag == DT_SYMTAB)
            symtab = (const Elf32_Sym *)dyn->d_un.d_ptr;
    }
    for (size_t i = 0; rel && symtab && i < relSize / sizeof(*rel); i++)
    {
        const Elf32_Sym *sym = &symtab[ELF32_R_SYM(rel[i].r_info)];
        if (ELF32_R_TYPE(rel[i].r_info) != R_386_COPY || rel[i].r_offset < game->bssStart ||
            rel[i].r_offset >= game->bssEnd)
            continue;
        if (nsaved == (int)(sizeof(saved) / sizeof(saved[0])) || sym->st_size > sizeof(saved[0].data))
        {
            log_error("Raw Thrills: cannot keep the copy relocation at %#x, .bss left as dumped", rel[i].r_offset);
            return;
        }
        saved[nsaved].address = rel[i].r_offset;
        saved[nsaved].size = sym->st_size;
        memcpy(saved[nsaved].data, (void *)(uintptr_t)rel[i].r_offset, sym->st_size);
        nsaved++;
    }
    memset((void *)(uintptr_t)game->bssStart, 0, game->bssEnd - game->bssStart);
    for (int i = 0; i < nsaved; i++)
        memcpy((void *)(uintptr_t)saved[i].address, saved[i].data, saved[i].size);
}

// SDL 2 pins a window it was not asked to make resizable at its size, with
// equal minimum and maximum size hints: the games' windows are made
// resizable, so that the frame scales with them (see frameScale.h).
#define SDL_WINDOW_RESIZABLE 0x20
static void *(*sdlCreateWindowReal)(const char *, int, int, int, int, uint32_t);

static void *sdlCreateWindow(const char *title, int x, int y, int w, int h, uint32_t flags)
{
    return sdlCreateWindowReal(title, x, y, w, h, flags | SDL_WINDOW_RESIZABLE);
}

// And its swap gets the frame hook (window scaling, gun border): the
// system's SDL looks glXSwapBuffers up itself.
static void (*sdlGlSwapWindowReal)(void *);

static void sdlGlSwapWindow(void *window)
{
    rtSdlGlSwapWindow(sdlGlSwapWindowReal, window);
}

// Number of dynamic symbols, from DT_HASH (nchain) or DT_GNU_HASH.
static uint32_t dynSymCount(const Elf32_Dyn *dyn)
{
    for (; dyn->d_tag != DT_NULL; dyn++)
        if (dyn->d_tag == DT_HASH)
            return ((const uint32_t *)dyn->d_un.d_ptr)[1];
    return 0;
}

uint32_t rtSymbolSize(const char *name)
{
    struct link_map *exe = dlopen(NULL, RTLD_NOW);
    const Elf32_Sym *symtab = NULL;
    const char *strtab = NULL;

    if (!exe)
        return 0;
    for (const Elf32_Dyn *dyn = exe->l_ld; dyn->d_tag != DT_NULL; dyn++)
    {
        if (dyn->d_tag == DT_SYMTAB)
            symtab = (const Elf32_Sym *)dyn->d_un.d_ptr;
        else if (dyn->d_tag == DT_STRTAB)
            strtab = (const char *)dyn->d_un.d_ptr;
    }
    for (uint32_t i = 1; symtab && strtab && i < dynSymCount(exe->l_ld); i++)
        if (symtab[i].st_shndx != SHN_UNDEF && !strcmp(strtab + symtab[i].st_name, name))
            return symtab[i].st_size;
    return 0;
}

int rtReplaceLib(const RtGame *game)
{
    struct link_map *exe = dlopen(NULL, RTLD_NOW);
    const Elf32_Sym *symtab = NULL;
    const char *strtab = NULL;
    size_t prefixLen;
    void *lib;
    int replaced = 0, missing = 0;

    if (!game->replacedLib)
        return 0;
    if (!(lib = dlopen(game->replacedLib, RTLD_NOW | RTLD_LOCAL)))
    {
        log_error("Raw Thrills: cannot load %s: %s", game->replacedLib, dlerror());
        return -1;
    }
    for (const Elf32_Dyn *dyn = exe->l_ld; dyn->d_tag != DT_NULL; dyn++)
    {
        if (dyn->d_tag == DT_SYMTAB)
            symtab = (const Elf32_Sym *)dyn->d_un.d_ptr;
        else if (dyn->d_tag == DT_STRTAB)
            strtab = (const char *)dyn->d_un.d_ptr;
    }
    prefixLen = strlen(game->replacedLibPrefix);
    for (uint32_t i = 1; symtab && strtab && i < dynSymCount(exe->l_ld); i++)
    {
        const Elf32_Sym *sym = &symtab[i];
        const char *name = strtab + sym->st_name;
        void *target;

        if (sym->st_shndx == SHN_UNDEF || ELF32_ST_TYPE(sym->st_info) != STT_FUNC ||
            strncmp(name, game->replacedLibPrefix, prefixLen))
            continue;
        if (!(target = dlsym(lib, name)))
        {
            missing++;
            continue;
        }
        if (!strcmp(name, "SDL_CreateWindow"))
        {
            sdlCreateWindowReal = target;
            target = (void *)sdlCreateWindow;
        }
        else if (!strcmp(name, "SDL_GL_SwapWindow"))
        {
            sdlGlSwapWindowReal = target;
            target = (void *)sdlGlSwapWindow;
        }
        rtDetourAddress(sym->st_value, target);
        // Protected exports can be wrapper cells while the game calls the
        // native implementation directly (Space Invaders Frenzy). A named
        // native target in the descriptor must receive the replacement too.
        void *native = lookup(name);
        if (native && (uint32_t)(uintptr_t)native != sym->st_value)
            rtDetourAddress((uint32_t)(uintptr_t)native, target);
        replaced++;
    }
    log_info("Raw Thrills: %d %s functions sent to %s (%d not found)", replaced, game->replacedLibPrefix,
             game->replacedLib, missing);
    return 0;
}

#endif
