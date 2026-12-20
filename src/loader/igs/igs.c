// IGS games (see igs.h): their cabinet's paths, the BIOS check and the
// start-up they need.

#include <signal.h>
#include <fcntl.h>
#include <stdarg.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <glad/gl.h>
#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#include "igsWin.h"
#define glRealignWrap(fn) (fn) // (no realignment there: the loader calls GL aligned)
#include <io.h>
// (a lost file's check, past the loader's access hook: the CRT's there)
#define syscall(number, path, mode) _access((path), (mode))
#else
#include <execinfo.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <dlfcn.h>
#endif

#include "igsBinder.h"
#include "igs.h"
#include "igsOnline.h"
#include "../graphics/fpsLimiter.h"
#include "../common/hostNic.h"
#include "../common/importHook.h"
#include "../config/config.h"
#include "../graphics/frameScale.h"
#include "../graphics/glEntryRealign.h"
#include "../log/log.h"
#include "../../minhook/include/MinHook.h"
#include "../patching/flowControl.h"

extern uint32_t gId;

static char gameDir[PATH_MAX];

// IQnet stages its demos, help and loading pictures in its RAM disk
// ("cp -rfu ./system/demo09 /ramdisk", not run): /ramdisk/<name> is read
// from the folder it copies, in the game's.
#define RAMDISK_COPIES 16
static char ramdiskCopy[RAMDISK_COPIES][64];
static const IgsGame *current;

// The dump's Ogre GL renderer leaves its automatic texture transform
// uninitialised. On this host it contains heap data / NaNs, turning video
// and fixed-function UI textures into single sampled colours. Initialise
// it when Ogre selects the renderer, before any rendering. Shader-driven
// race materials do not use this fixed-function matrix.
// Root calls this inside libOgreMain, so executable-import hooks miss it:
// on Linux the loader's definition comes first; on Windows it is detoured in
// the loaded library (ogreSetRenderSystemInstall).
#ifdef _WIN32
static void (*realOgreSetRenderSystem)(void *, void *);

__attribute__((force_align_arg_pointer)) static void igsOgreSetRenderSystem(void *root, void *renderer)
{
    void (*real)(void *, void *) = realOgreSetRenderSystem;
    if (renderer && current && current->ogreAutoTextureMatrix)
    {
        // (the games' only renderer: their GL plugin)
        {
#else
void igsOgreSetRenderSystem(void *root, void *renderer)
    __asm__("_ZN4Ogre4Root15setRenderSystemEPNS_12RenderSystemE");

__attribute__((force_align_arg_pointer)) void igsOgreSetRenderSystem(void *root, void *renderer)
{
    static void (*real)(void *, void *);
    if (!real)
        *(void **)&real = dlsym(RTLD_NEXT, "_ZN4Ogre4Root15setRenderSystemEPNS_12RenderSystemE");
    if (renderer && current && current->ogreAutoTextureMatrix)
    {
        Dl_info info;
        // The offsets describe the supplied GL plugin, not other renderers.
        if (dladdr(*(void **)renderer, &info) && info.dli_fname && strstr(info.dli_fname, "RenderSystem_GL.so"))
        {
#endif
            unsigned char *state = (unsigned char *)renderer + current->ogreAutoTextureMatrix;
            float *matrix = (float *)(state + 4);
            *state = 0;
            for (int i = 0; i < 16; i++)
                matrix[i] = i % 5 == 0 ? 1.0f : 0.0f;
        }
    }
    if (real)
        real(root, renderer);
}

#ifdef _WIN32
static void ogreSetRenderSystemInstall(void)
{
    void *f = dlsym(RTLD_DEFAULT, "_ZN4Ogre4Root15setRenderSystemEPNS_12RenderSystemE");
    if (f && current->ogreAutoTextureMatrix &&
        MH_CreateHook(f, (void *)igsOgreSetRenderSystem, (void **)&realOgreSetRenderSystem) != MH_OK)
        log_error("IGS: cannot hook Ogre's setRenderSystem");
}

// The game's symbols, as the ELF loader has them (its executable's, its
// libraries'), else the loader's bridges, else the DLLs standing in for
// its libraries (SDL.dll's SDL 1.2: the Geode boards' window) (igsWin.h's
// dlsym).
void *bridgeFindNativeSymbol(const char *symbolName);
void *loaderBridgedSymbol(const char *name);
void *loaderLibrarySymbol(const char *name);

void *igsWinSymbol(const char *name)
{
    void *symbol = bridgeFindNativeSymbol(name);
    if (!symbol)
        symbol = loaderBridgedSymbol(name);
    return symbol ? symbol : loaderLibrarySymbol(name);
}

// Two loopback TCP ends, the game's descriptors (the loader's socket
// bridges: Linux's numbers and structures).
int igsWinGameSocketPair(int pair[2])
{
    int (*sock)(int, int, int) = igsWinSymbol("socket");
    int (*bindTo)(int, const struct sockaddr *, int) = igsWinSymbol("bind");
    int (*listenOn)(int, int) = igsWinSymbol("listen");
    int (*nameOf)(int, struct sockaddr *, int *) = igsWinSymbol("getsockname");
    int (*connectTo)(int, const struct sockaddr *, int) = igsWinSymbol("connect");
    int (*acceptOn)(int, struct sockaddr *, int *) = igsWinSymbol("accept");
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    int length = sizeof(address);
    int listener = sock(2, 1, 0); // AF_INET, SOCK_STREAM

    pair[0] = pair[1] = -1;
    if (listener < 0)
        return -1;
    if (bindTo(listener, (struct sockaddr *)&address, sizeof(address)) == 0 && listenOn(listener, 1) == 0 &&
        nameOf(listener, (struct sockaddr *)&address, &length) == 0 && (pair[0] = sock(2, 1, 0)) >= 0 &&
        connectTo(pair[0], (struct sockaddr *)&address, sizeof(address)) == 0)
        pair[1] = acceptOn(listener, NULL, NULL);
    igsWinGameClose(listener);
    if (pair[1] < 0)
    {
        if (pair[0] >= 0)
            igsWinGameClose(pair[0]);
        pair[0] = -1;
        return -1;
    }
    return 0;
}
#endif

// IGS's Ogre 1.8 (Speed Driver 4) keeps a material's techniques by scheme in
// a fixed array. With none for the active scheme, and none from the scheme
// listener, Material::getBestTechnique takes the default scheme's slot
// without checking it: a material whose supported techniques are all in
// other schemes (here, those whose default technique is not supported) is
// dereferenced at 0x14. When that slot is empty, the first supported
// technique is returned instead (upstream Ogre takes the first scheme), in
// the function's own padding. The bytes are checked: other builds are left
// as they are.
static void ogreBestTechniqueFallback(void)
{
    static const unsigned char original[] = {0x8b, 0xbf, 0xa0, 0x00, 0x00, 0x00, 0x89, 0x7d,
                                             0xec, 0xe9, 0x10, 0xff, 0xff, 0xff};
    unsigned char *f = dlsym(RTLD_DEFAULT, "_ZN4Ogre8Material16getBestTechniqueEtPKNS_10RenderableE");
    if (!f || memcmp(f + 0x146, original, sizeof(original)) || f[0xfb] != 0x90 || f[0x16a] != 0x8d)
        return;
    // 0x146: mov 0xa0(%edi),%eax; test %eax,%eax; jne 0x11a (stores it,
    // goes on); jmp 0x16a
    patchMemoryFromString((size_t)f + 0x146, "8b87a000000085c075caeb189090");
    // 0x16a: mov 0x6c(%edi),%eax (mSupportedTechniques); jmp 0xfb
    patchMemoryFromString((size_t)f + 0x16a, "8b476ceb8c");
    // 0xfb: mov (%eax),%edx; jmp 0x106 (returns it)
    patchMemoryFromString((size_t)f + 0xfb, "8b10eb07");
}

// IGS_OGRE_LOG=1 (debugging): Ogre's log, which the games keep to
// themselves (no Ogre.log), on the loader's output. Ogre::Log::logMessage's
// message is a gcc 4 std::string, a pointer to its characters.
static void (*realOgreLogMessage)(void *, const char *const *, int, int);

__attribute__((force_align_arg_pointer)) static void ogreLogMessage(void *log, const char *const *message, int level,
                                                                    int maskDebug)
{
    if (message && *message)
        printf("IGS Ogre: %s\n", *message);
    realOgreLogMessage(log, message, level, maskDebug);
}

// Speed Driver 4's UI (Scaleform's GL renderer, libgfxrender_gl): its
// filter shaders (blur, glow, shadow) sample with texture2DLod in fragment
// shaders, which NVIDIA's GLSL takes and Mesa's only with
// GL_ARB_shader_texture_lod enabled. One failed shader and Scaleform's
// renderer does not start: no UI at all (the menus look frozen behind it).
// Its GL functions are its Extensions' (glXGetProcAddressARB): once loaded,
// its glShaderSource is replaced by one adding the extension.
static void (*scaleformRealShaderSource)(unsigned, int, const char *const *, const int *);
static void (*scaleformGetShaderiv)(unsigned, unsigned, int *);

__attribute__((force_align_arg_pointer)) static void scaleformShaderSource(unsigned shader, int count,
                                                                           const char *const *strings, const int *lengths)
{
    static const char directive[] = "#extension GL_ARB_shader_texture_lod : enable\n";
    size_t size = 1;
    int type = 0;
    char *source, *at;

    for (int i = 0; i < count; i++)
        size += lengths && lengths[i] >= 0 ? (size_t)lengths[i] : strlen(strings[i]);
    if (scaleformGetShaderiv)
        scaleformGetShaderiv(shader, 0x8b4f, &type); // GL_SHADER_TYPE
    if (type != 0x8b30 || !(source = malloc(size + sizeof(directive)))) // GL_FRAGMENT_SHADER
    {
        scaleformRealShaderSource(shader, count, strings, lengths);
        return;
    }
    at = source;
    for (int i = 0; i < count; i++)
    {
        size_t n = lengths && lengths[i] >= 0 ? (size_t)lengths[i] : strlen(strings[i]);
        memcpy(at, strings[i], n);
        at += n;
    }
    *at = '\0';
    if (strstr(source, "texture2DLod") && !strstr(source, "GL_ARB_shader_texture_lod"))
    {
        // after the #version line, if any
        char *line = strncmp(source, "#version", 8) ? source : strchr(source, '\n');
        line = line == source ? source : line ? line + 1 : source + strlen(source);
        memmove(line + sizeof(directive) - 1, line, strlen(line) + 1);
        memcpy(line, directive, sizeof(directive) - 1);
    }
    const char *one = source;
    scaleformRealShaderSource(shader, 1, &one, NULL);
    free(source);
}

static int (*scaleformRealExtensionsInit)(void *);

__attribute__((force_align_arg_pointer)) static int scaleformExtensionsInit(void *extensions)
{
    int ok = scaleformRealExtensionsInit(extensions);
    void *gl = dlopen("libGL.so.1", RTLD_LAZY | RTLD_NOLOAD);
    void *(*gpa)(const unsigned char *) = gl ? dlsym(gl, "glXGetProcAddressARB") : NULL;
    if (!gpa)
        return ok;
    *(void **)&scaleformGetShaderiv = gpa((const unsigned char *)"glGetShaderiv");
    void *source = gpa((const unsigned char *)"glShaderSource");
    void *sourceArb = gpa((const unsigned char *)"glShaderSourceARB");
    // the loader's glXGetProcAddressARB hands out stack-realigning
    // trampolines (glEntryRealign.c): Scaleform keeps those, not libGL's
    void *names[] = {source, sourceArb, glRealignWrap(source), glRealignWrap(sourceArb)};
    void **slot = extensions;
    // its pointers, among the object's first words
    for (int i = 0; i < 512; i++)
        for (int n = 0; n < 4; n++)
            if (names[n] && slot[i] == names[n])
            {
                *(void **)&scaleformRealShaderSource = slot[i];
                slot[i] = (void *)scaleformShaderSource;
            }
    if (!scaleformRealShaderSource)
        log_error("IGS: Scaleform's glShaderSource not found, its UI's filter shaders left as they are");
    return ok;
}

static void scaleformShadersInstall(void)
{
    void *f = dlsym(RTLD_DEFAULT, "_ZN9Scaleform6Render2GL10Extensions4InitEv");
    if (f && MH_CreateHook(f, (void *)scaleformExtensionsInit, (void **)&scaleformRealExtensionsInit) != MH_OK)
        log_error("IGS: cannot hook Scaleform's GL extensions");
}

// Power Truck's resources.cfg puts the trucks' directories (../data/car/bus
// and the like) in its Kuruma group, and the car selection adds them to
// groups of its own, which ArchiveManager shares by name. Leaving the car
// selection, the game unloads its groups' archives (ArchiveManager::unload
// deletes, no reference count): Kuruma keeps the freed ones, and the next
// resource search (the race's scene) calls through them. The game's
// unloads are left out: its archives stay loaded, and a later load of the
// same name finds them.
__attribute__((force_align_arg_pointer)) static void ogreKeepArchive(void *manager, const void *name)
{
    (void)manager;
    (void)name;
}

static void ogreLogInstall(void)
{
    void *f = dlsym(RTLD_DEFAULT, "_ZN4Ogre3Log10logMessageERKSsNS_15LogMessageLevelEb");
    if (getenv("IGS_OGRE_LOG") && f && MH_CreateHook(f, (void *)ogreLogMessage, (void **)&realOgreLogMessage) != MH_OK)
        log_error("IGS: cannot hook Ogre's log");
}

const IgsGame *igsCurrentGame(void)
{
    static uint32_t cachedId;
    static const IgsGame *game;

    if (cachedId != gId)
    {
        cachedId = gId;
        game = igsGetGame(gId);
    }
    return game;
}

int isIgsGame(void)
{
    return igsCurrentGame() != NULL;
}

// The Speed Rider packages keep Ogre's plugins in libso/, while their
// plugin list (ogrePlugins) names the cabinet's directory (PluginFolder=.):
// the game reads a copy naming libso/, removed at exit.
// Where the loader's copies of Ogre's settings go: /tmp, on Windows the
// game's directory (the current one: the game's file calls read it as the
// loader wrote it, which a /tmp path would not be).
#ifdef _WIN32
#define OGRE_TEMP_DIR ""
#else
#define OGRE_TEMP_DIR "/tmp/"
#endif

static char ogrePlugins[PATH_MAX];

__attribute__((destructor)) static void removeOgrePlugins(void)
{
    if (ogrePlugins[0])
        unlink(ogrePlugins);
}

static void ogrePluginsPrepare(void)
{
    char path[PATH_MAX], line[PATH_MAX + 32];
    FILE *in, *out;
    int fd;

    snprintf(path, sizeof(path), "%s/%s", gameDir, current->ogrePlugins);
    if (!(in = fopen(path, "r")))
        return;
    strcpy(ogrePlugins, OGRE_TEMP_DIR "linuxloader-sr-plugins.XXXXXX");
    if ((fd = mkstemp(ogrePlugins)) < 0 || !(out = fdopen(fd, "w")))
    {
        if (fd >= 0)
            close(fd);
        removeOgrePlugins();
        ogrePlugins[0] = '\0';
        fclose(in);
        return;
    }
    while (fgets(line, sizeof(line), in))
        if (!strncmp(line, "PluginFolder=", 13))
            fprintf(out, "PluginFolder=%s/libso\n", gameDir);
        else
            fputs(line, out);
    fclose(in);
    if (fclose(out))
    {
        removeOgrePlugins();
        ogrePlugins[0] = '\0';
    }
}

// Ogre's settings (ogreConfig): a copy, full screen as configured, removed
// at exit.
static char ogreConfig[PATH_MAX];

__attribute__((destructor)) static void removeOgreConfig(void)
{
    if (ogreConfig[0])
        unlink(ogreConfig);
}

static void ogreConfigPrepare(void)
{
    char path[PATH_MAX], line[512];
    FILE *in, *out;
    int fd;

    snprintf(path, sizeof(path), "%s/%s", gameDir, current->ogreConfig);
    if (!(in = fopen(path, "r")))
        return;
    strcpy(ogreConfig, OGRE_TEMP_DIR "linuxloader-ogre-cfg.XXXXXX");
    if ((fd = mkstemp(ogreConfig)) < 0 || !(out = fdopen(fd, "w")))
    {
        if (fd >= 0)
            close(fd);
        removeOgreConfig();
        ogreConfig[0] = '\0';
        fclose(in);
        return;
    }
    while (fgets(line, sizeof(line), in))
        if (!strncmp(line, "Full Screen=", 12))
            fprintf(out, "Full Screen=%s\n", getConfig()->fullscreen ? "Yes" : "No");
        else
            fputs(line, out);
    fclose(in);
    if (fclose(out))
    {
        removeOgreConfig();
        ogreConfig[0] = '\0';
    }
}

static int underDir(const char *path, const char *dir)
{
    size_t n = strlen(dir);

    return !strncmp(path, dir, n) && (path[n] == '/' || path[n] == '\0');
}

const char *igsRedirectPath(const char *path, char *buf, size_t size)
{
    const IgsGame *g = igsCurrentGame();

    if (!g || !path || !gameDir[0])
        return path;
    if (g->ogrePlugins && ogrePlugins[0] && !strcmp(path, g->ogrePlugins))
        return ogrePlugins;
    if (g->ogreConfig && ogreConfig[0] && !strcmp(path, g->ogreConfig))
        return ogreConfig;
    if (g->sd2Rom)
        while (path[0] == '/' && path[1] == '/')
            path++;
    // Lost files (a recovered dump's): the stand-in, only while the dump
    // has none of its own
    if (g->lostStandIn)
    {
        const char *rel = path;
        while (rel[0] == '.' && rel[1] == '/')
            rel += 2;
        for (const char *const *lost = g->lostFiles; *lost; lost++)
            if (!strncmp(rel, *lost, strlen(*lost)) && syscall(SYS_access, path, F_OK)) // (not our access hook)
            {
                snprintf(buf, size, "%s/%s", gameDir, g->lostStandIn);
                return buf;
            }
    }
    // The BIOS reader and the security device: there, never read (the BIOS
    // check is the loader's, the device only opened). The OSS mixer is
    // common/ossDsp.c's.
    if (!strcmp(path, "/dev/roio") || !strcmp(path, "/dev/pccard0"))
        return "/dev/null";
    // The cabinet's RS232 devices (Speed Rider 2's card dealer and lights)
    // are none of the host's serial ports: run as root (Batocera) the game
    // opened the PC's and waited on them for good. Not there, as for a user
    // outside the dialout group.
    // (Scratch's lamp board, written only: there, its writes taken and its
    // status read 0)
    if (!strncmp(path, "/dev/ttyS", 9) && g->ttyZero)
        return "/dev/zero";
    if (!strncmp(path, "/dev/ttyS", 9))
        return "/dev/null/ttyS";
    // Speed Driver looks for its motherboard's name in the BIOS, through
    // /dev/mem, to pick its sound card's mixer settings: none found, the
    // default ones.
    if (g->a27Rom && !strcmp(path, "/dev/mem"))
        return "/dev/zero";
    // We Dancing Online 2 stages its sounds, fonts and loading picture in
    // /tmp (igsWedo.c's system: its tmp/ directory)
    if (g->wedoBoard[0] && !strcmp(path, "/proc/meminfo"))
    {
        snprintf(buf, size, "%s/tmp/.meminfo", gameDir);
        return buf;
    }
    if (g->wedoBoard[0] && !strncmp(path, "/tmp/", 5) && path[5] != '.')
    {
        snprintf(buf, size, "%s/tmp/%s", gameDir, path + 5);
        return buf;
    }
    if (!strncmp(path, "/ramdisk/", 9))
        for (int i = 0; i < RAMDISK_COPIES && ramdiskCopy[i][0]; i++)
        {
            const char *base = strrchr(ramdiskCopy[i], '/');
            size_t n = strlen(base ? base + 1 : ramdiskCopy[i]);
            if (!strncmp(path + 9, base ? base + 1 : ramdiskCopy[i], n) && (path[9 + n] == '/' || !path[9 + n]))
            {
                snprintf(buf, size, "%s/%s%s", gameDir, ramdiskCopy[i], path + 9 + n);
                return buf;
            }
        }
    if (g->rootPath && underDir(path, g->rootPath))
    {
        snprintf(buf, size, "%s%s", gameDir, path + strlen(g->rootPath));
        return buf;
    }
    for (const char *const *dir = g->dataDirs; *dir; dir++)
        if (underDir(path, *dir))
        {
            snprintf(buf, size, "%s%s", gameDir, path);
            return buf;
        }
    for (const char *const *dir = g->besideDirs; *dir; dir++)
        if (underDir(path, *dir))
        {
            snprintf(buf, size, "%s/..%s", gameDir, path);
            return buf;
        }
    return path;
}

// The BIOS check reads the motherboard's BIOS through /dev/roio and finds it
// in its table of the cabinets' boards: it is the one the descriptor names.
// Asked for a board (IQ Paradise 2008's 6), 0: it is that one.
__attribute__((force_align_arg_pointer)) static int biosCheck(void *table, int board)
{
    (void)table;
    return board ? 0 : current->biosBoard;
}

// The game asks for full screen at its size (frameWidth x frameHeight, its
// cabinet's monitor): SDL 1.2 would switch the X server to it, which today's
// drivers refuse. It gets a window of that size, or, with [Display]
// FULLSCREEN or a larger configured size, full screen at the screen's
// ([Display] WIDTH x HEIGHT when larger than the game's, else the X
// screen's), the game's frame scaled to it at each swap
// (graphics/frameScale.h).
#define SDL12_FULLSCREEN 0x80000000u

static void *(*realSetVideoMode)(int, int, int, unsigned int);
static int screenWidth, screenHeight; // scaled to: 0, none
// A turned picture's frame (a36FrameTurn), the size the game asked for: 0,
// none (drawTurned).
static int turnedWidth, turnedHeight;
static int windowWidth, windowHeight; // the game's window (SDL linked): 0, unknown

__attribute__((force_align_arg_pointer)) static void *setVideoMode(int width, int height, int bpp, unsigned int flags)
{
    EmulatorConfig *config = getConfig();
    int larger = config->width > width || config->height > height;
    int w = config->width, h = config->height;

    if (!config->fullscreen && !larger)
        return realSetVideoMode(width, height, bpp, flags & ~SDL12_FULLSCREEN);
    if (!larger && !igsScreenSize(&w, &h))
    {
        w = width;
        h = height;
    }
    if (w != width || h != height)
    {
        if (!turnedWidth)
            frameScaleSetFrame(current->frameWidth, current->frameHeight, NULL);
        screenWidth = w;
        screenHeight = h;
    }
    printf("IGS: %dx%d asked, full screen at %dx%d\n", width, height, w, h);
    return realSetVideoMode(w, h, bpp, flags | SDL12_FULLSCREEN);
}

// A game linking SDL 1.2 (Speed Driver): its video mode set through the
// import, then GL loaded for the loader's wrappers (the context is current).
static void loadGl(void);

// Speed Driver draws both seats' screens side by side: by default ([Display]
// SEATS 1) the window shows seat 1's, the left half of the frame (SEATS 2:
// both).
__attribute__((force_align_arg_pointer)) static void *importedSetVideoMode(int width, int height, int bpp, unsigned int flags)
{
    void *surface;

    if (getConfig()->seats != 2 && width == current->frameWidth && width >= 2 * height)
    {
        frameScaleSetFrame(width, height, NULL);
        frameScaleSetCrop(0, 0, width / 2, height);
        surface = setVideoMode(width / 2, height, bpp, flags);
        if (surface && !screenWidth)
        {
            // windowed: the window is half the frame
            screenWidth = width / 2;
            screenHeight = height;
        }
        if (surface)
        {
            loadGl();
            windowWidth = screenWidth;
            windowHeight = screenHeight;
        }
        return surface;
    }
    if (current->a36FrameTurn && !getConfig()->rotateVertical)
    {
        turnedWidth = width;
        turnedHeight = height;
    }
    if (current->a36AsksScreen && current->frameWidth)
    {
        // (Demon Hunter asks for the screen's size, and draws its frame)
        width = current->frameWidth;
        height = current->frameHeight;
    }
    surface = setVideoMode(width, height, bpp, flags);

    if (surface)
    {
        loadGl();
        windowWidth = width;
        windowHeight = height;
    }
    return surface;
}

// The game's SDL is static: it loads libGL itself and takes glXMakeCurrent
// from it with dlsym, past the loader's. The loader's GL wrappers call
// through glad's entry points, loaded once the context is current.
static void *(*realDlsym)(void *, const char *);
static int (*realMakeCurrent)(void *, unsigned long, void *);

__attribute__((force_align_arg_pointer)) static int makeCurrent(void *dpy, unsigned long drawable, void *ctx)
{
    int result = realMakeCurrent(dpy, drawable, ctx);

    if (result && ctx)
        loadGl();
    return result;
}

static void loadGl(void)
{
    static int glLoaded;
    GLADloadfunc getProcAddress;

    if (glLoaded)
        return;
    glLoaded = 1;
#ifdef _WIN32
    // The driver's entry points (the loader's loader, as Namco ES1's): its
    // glXGetProcAddressARB hands out the loader's wrappers, which call
    // through these glad pointers (loaded from it, each would call itself).
    extern GLADapiproc gladGlLoader(const char *);
    getProcAddress = (GLADloadfunc)gladGlLoader;
#else
    getProcAddress = (GLADloadfunc)dlsym(RTLD_DEFAULT, "glXGetProcAddressARB");
#endif
    if (!getProcAddress || !gladLoadGL(getProcAddress))
        log_error("IGS: cannot load the GL entry points");
}

// The game's SDL carries its own copies of Xlib extensions (VidMode, DGA,
// Xinerama), built without Xlib's thread locks: they call _XReply with the
// display unlocked. Today's libX11 always locks (XInitThreads is implicit),
// and _XReply's unlock and relock around its wait leaves the display locked
// for good: the next Xlib call (SDL's XCreateColormap) waits forever. The game
// draws from its main thread only: its display goes unlocked, as in its day.
// The games reading their keyboard from X themselves (Percussion Master:
// its keyboard grabbed, which hides it from the loader's quit watch): Esc
// and the window's close button quit from its own event stream.
static int (*realXNextEvent)(void *, long *);
static int (*realXCheckTypedEvent)(void *, int, long *);

static void quitOnEvent(void *display, const long *event)
{
    static unsigned char escape;
    static unsigned long deleteAtom;
    if (!escape)
    {
        unsigned char (*keycode)(void *, unsigned long) = dlsym(RTLD_DEFAULT, "XKeysymToKeycode");
        unsigned long (*atom)(void *, const char *, int) = dlsym(RTLD_DEFAULT, "XInternAtom");
        escape = keycode ? keycode(display, 0xff1b) : 9;
        deleteAtom = atom ? atom(display, "WM_DELETE_WINDOW", 0) : 0;
    }
    // XEvent (32-bit): type; XKeyEvent's keycode at long 13; XClientMessageEvent's
    // format at long 6, its first datum at long 7
    int type = (int)event[0];
    if ((type == 2 /* KeyPress */ && (unsigned)event[13] == escape) ||
        (type == 33 /* ClientMessage */ && deleteAtom && (unsigned long)event[7] == deleteAtom))
    {
        static const char message[] = "IGS: quit (Esc or the window closed)\n";
        if (write(2, message, sizeof(message) - 1) < 0)
            _exit(0);
        _exit(0);
    }
}

// (its keyboard grab not made: the desktop's Esc held from the loader's quit
// watch then, its keys the loader's own anyway)
__attribute__((force_align_arg_pointer)) static int gameXGrabKeyboard(void *display, unsigned long window, int owner,
                                                                      int pointerMode, int keyboardMode,
                                                                      unsigned long time)
{
    (void)display, (void)window, (void)owner, (void)pointerMode, (void)keyboardMode, (void)time;
    return 0; // GrabSuccess
}

__attribute__((force_align_arg_pointer)) static int gameXNextEvent(void *display, long *event)
{
    int r = realXNextEvent(display, event);
    quitOnEvent(display, event);
    return r;
}

__attribute__((force_align_arg_pointer)) static int gameXCheckTypedEvent(void *display, int type, long *event)
{
    int r = realXCheckTypedEvent(display, type, event);
    if (r)
        quitOnEvent(display, event);
    return r;
}

static void *(*realXOpenDisplay)(const char *);

__attribute__((force_align_arg_pointer)) static void *gameXOpenDisplay(const char *name)
{
    void *dpy = realXOpenDisplay(name);

    if (dpy)
        igsUnlockDisplay(dpy);
    return dpy;
}

// IGS_SHOT=<directory> (debugging): a frame every 4 s (IGS_SHOT_PERIOD, in
// seconds, fractions too) from the first one on (IGS_SHOT_FROM seconds later)
// saved there as a PPM,
// read back before the swap, scaled (a capture of the window comes out black under
// gamescope; Xvfb's GLX refuses the game's SDL).
static void (*realSwapBuffers)(void *, unsigned long);
static unsigned int frames;

unsigned int igsFrames(void)
{
    return frames;
}

// A picture drawn for a monitor on its side (MuziBox): before each swap,
// the game's frame (the bottom left turnedWidth x turnedHeight of the back
// buffer) is copied to a texture and drawn back a quarter turn
// (a36FrameTurn 1: counterclockwise, -1: clockwise), fitted in the window
// (w x h), black bars aside. The game renders to framebuffers of its own
// through entry points the loader does not see: its framebuffer 0 stays
// the window's. The game's state put back after.
static void drawTurned(int w, int h)
{
    static GLuint texture;
    GLint draw = 0, read = 0, program = 0, activeTexture = GL_TEXTURE0, bound = 0;
    int pw, ph, ccw = current->a36FrameTurn > 0;
    // the turned picture, turnedHeight x turnedWidth, fitted in w x h
    if ((long)w * turnedWidth > (long)h * turnedHeight)
    {
        ph = h;
        pw = (int)((long)h * turnedHeight / turnedWidth);
    }
    else
    {
        pw = w;
        ph = (int)((long)w * turnedWidth / turnedHeight);
    }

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
    if (GLAD_GL_ARB_vertex_program)
        glad_glDisable(GL_VERTEX_PROGRAM_ARB);
    if (GLAD_GL_ARB_fragment_program)
        glad_glDisable(GL_FRAGMENT_PROGRAM_ARB);
    glad_glDisable(GL_TEXTURE_CUBE_MAP);
    glad_glDisable(GL_TEXTURE_3D);
    glad_glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
    if (!texture)
    {
        glad_glGenTextures(1, &texture);
        glad_glBindTexture(GL_TEXTURE_2D, texture);
        glad_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, turnedWidth, turnedHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glad_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glad_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glad_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glad_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    else
        glad_glBindTexture(GL_TEXTURE_2D, texture);
    glad_glDrawBuffer(GL_BACK);
    glad_glReadBuffer(GL_BACK);
    glad_glDisable(GL_SCISSOR_TEST);
    glad_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glad_glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, turnedWidth, turnedHeight);
    glad_glViewport(0, 0, w, h);
    glad_glClearColor(0.f, 0.f, 0.f, 1.f);
    glad_glClear(GL_COLOR_BUFFER_BIT);
    glad_glMatrixMode(GL_TEXTURE);
    glad_glPushMatrix();
    glad_glLoadIdentity();
    glad_glMatrixMode(GL_PROJECTION);
    glad_glPushMatrix();
    glad_glLoadIdentity();
    glad_glMatrixMode(GL_MODELVIEW);
    glad_glPushMatrix();
    glad_glLoadIdentity();
    glad_glViewport((w - pw) / 2, (h - ph) / 2, pw, ph);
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
    // the window's corners, from its bottom left counterclockwise, and the
    // frame's point each shows
    static const float corners[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    static const float ccwFrame[4][2] = {{1, 0}, {1, 1}, {0, 1}, {0, 0}};
    static const float cwFrame[4][2] = {{0, 1}, {0, 0}, {1, 0}, {1, 1}};
    glad_glBegin(GL_QUADS);
    for (int i = 0; i < 4; i++)
    {
        const float *t = ccw ? ccwFrame[i] : cwFrame[i];
        glad_glTexCoord2f(t[0], t[1]);
        glad_glVertex2f(corners[i][0], corners[i][1]);
    }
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

// Hero of Robots' loading screen draws a frame after each step: with the
// swaps synced to the display, the loading takes minutes. Unsynced until the
// game starts its first scene (each scene's Init sends the board command 2
// through Game::iIgs036_AddSendCmd: igsGame.h's loadingEnds).
static int (*realAddSendCmd)(void *, int, void *, unsigned);
static volatile int loadingDone;
__attribute__((force_align_arg_pointer)) static int gameAddSendCmd(void *game, int command, void *data, unsigned size)
{
    if (command == 2 && !loadingDone)
    {
        loadingDone = 1;
        fprintf(stderr, "IGS: loading done, the swaps synced again\n");
    }
    return realAddSendCmd(game, command, data, size);
}

static void swapInterval(int interval)
{
#ifdef _WIN32
    // (the loader's GLX has no swap interval extension: SDL's)
    extern bool SDL_GL_SetSwapInterval(int);
    SDL_GL_SetSwapInterval(interval);
    return;
#endif
    typedef void *(*GetProc)(const char *);
    GetProc getProc = (GetProc)dlsym(RTLD_DEFAULT, "glXGetProcAddressARB");
    int (*mesa)(unsigned) = getProc ? (int (*)(unsigned))getProc("glXSwapIntervalMESA") : NULL;
    void (*ext)(void *, unsigned long, int) = getProc ? (void (*)(void *, unsigned long, int))getProc("glXSwapIntervalEXT") : NULL;
    void *(*display)(void) = (void *(*)(void))dlsym(RTLD_DEFAULT, "glXGetCurrentDisplay");
    unsigned long (*drawable)(void) = (unsigned long (*)(void))dlsym(RTLD_DEFAULT, "glXGetCurrentDrawable");
    // (NVIDIA's GLX has EXT only, but glvnd hands out a do-nothing MESA
    // entry point all the same: EXT first, MESA too for Mesa without it)
    if (ext && display && drawable && display() && drawable())
        ext(display(), drawable(), interval);
    if (mesa)
        mesa((unsigned)interval);
}

static void loadingSwaps(void)
{
    static int state; // 0, 1 unsynced, 2 synced again
    if (state == 0 && !loadingDone)
    {
        swapInterval(0);
        state = 1;
    }
    else if (state == 1 && loadingDone)
    {
        swapInterval(1);
        state = 2;
    }
}

// IGS_THROW (debugging): the game's C++ exceptions shown where thrown (its
// type's name, the callers), then thrown.
static void (*realCxaThrow)(void *, void *, void (*)(void *));

__attribute__((force_align_arg_pointer, noreturn)) static void gameCxaThrow(void *object, void *type,
                                                                          void (*destructor)(void *))
{
    void *frames[24];
    int n = backtrace(frames, 24);
    const char *name = type ? ((const char *const *)type)[1] : "?";

    fprintf(stderr, "IGS: C++ exception %s thrown, callers:", name);
    for (int i = 1; i < n; i++)
        fprintf(stderr, " %p", frames[i]);
    fprintf(stderr, "\n");
    realCxaThrow(object, type, destructor);
    __builtin_unreachable();
}

// and std::string's representation asked an impossible size (libstdc++
// then throws length_error from within): its caller shown
static void *(*realStringCreate)(size_t, size_t, const void *);

__attribute__((force_align_arg_pointer)) static void *gameStringCreate(size_t capacity, size_t old,
                                                                        const void *allocator)
{
    if (capacity > 0x3ffffffc)
    {
        void *frames[24];
        int n = backtrace(frames, 24);
        fprintf(stderr, "IGS: std::string of %zu bytes asked, callers:", capacity);
        for (int i = 1; i < n; i++)
            fprintf(stderr, " %p", frames[i]);
        fprintf(stderr, "\n");
    }
    return realStringCreate(capacity, old, allocator);
}

// and the abort that follows an uncaught one: where from
static void abortShown(int sig)
{
    void *frames[40];
    int n = backtrace(frames, 40);

    (void)sig;
    fprintf(stderr, "IGS: abort, callers:");
    for (int i = 1; i < n; i++)
        fprintf(stderr, " %p", frames[i]);
    fprintf(stderr, "\n");
    signal(SIGABRT, SIG_DFL);
}

// Ocean Party's and SangoMario's seats' displays (on the cabinet, each seat's
// own LEDs; the screen shows none of it): a panel by each seat that has
// credits or bets, its credits and this round's bets, from the board's
// bookkeeping (its external SRAM: credits + 4 seat, bets + 0xa0 seat; Ocean
// Party's at 0x500000c8 and 0x50003ef4, SangoMario's at 0x5000009c and
// 0x500039b4).
static const uint8_t opFont[][7] = {
    // 5x7, rows top down, bit 4 the left column
    ['0' - '0'] = {14, 17, 19, 21, 25, 17, 14}, {4, 12, 4, 4, 4, 4, 14},   {14, 17, 1, 2, 4, 8, 31},
    {31, 2, 4, 2, 1, 17, 14},  {2, 6, 10, 18, 31, 2, 2},   {31, 16, 30, 1, 1, 17, 14},
    {6, 8, 16, 30, 17, 17, 14}, {31, 1, 2, 4, 8, 8, 8},    {14, 17, 17, 14, 17, 17, 14},
    {14, 17, 17, 15, 1, 2, 12},
};
static const uint8_t opLetters[][8] = {
    {'P', 30, 17, 17, 30, 16, 16, 16}, {'C', 14, 17, 16, 16, 16, 17, 14}, {'R', 30, 17, 17, 30, 20, 18, 17},
    {'E', 31, 16, 16, 30, 16, 16, 31}, {'D', 28, 18, 17, 17, 17, 18, 28}, {'I', 14, 4, 4, 4, 4, 4, 14},
    {'T', 31, 4, 4, 4, 4, 4, 4},       {'B', 30, 17, 17, 30, 17, 17, 30},
};

static void opText(float x, float y, float pixel, const char *text)
{
    for (; *text; text++, x += 6 * pixel)
    {
        const uint8_t *rows = NULL;
        if (*text >= '0' && *text <= '9')
            rows = opFont[*text - '0'];
        for (size_t i = 0; !rows && i < sizeof(opLetters) / sizeof(opLetters[0]); i++)
            if (opLetters[i][0] == *text)
                rows = opLetters[i] + 1;
        if (!rows)
            continue;
        for (int r = 0; r < 7; r++)
            for (int c = 0; c < 5; c++)
                if (rows[r] >> (4 - c) & 1)
                    glad_glRectf(x + c * pixel, y + r * pixel, x + (c + 1) * pixel, y + (r + 1) * pixel);
    }
}

static void opOverlay(uint32_t creditsAt, uint32_t betsAt)
{
    // where each seat's panel goes (fractions of the frame: its top left)
    static const float at[6][2] = {{0.10f, 0.80f}, {0.70f, 0.80f}, {0.80f, 0.45f},
                                   {0.70f, 0.13f}, {0.10f, 0.13f}, {0.02f, 0.45f}};
    GLint viewport[4];

    loadGl();
    if (!glad_glRectf || !glad_glPushAttrib)
        return;
    glad_glGetIntegerv(GL_VIEWPORT, viewport);
    float w = (float)viewport[2], h = (float)viewport[3], pixel = h / 270.0f;
    glad_glPushAttrib(GL_ALL_ATTRIB_BITS);
    glad_glMatrixMode(GL_PROJECTION);
    glad_glPushMatrix();
    glad_glLoadIdentity();
    glad_glOrtho(0, w, h, 0, -1, 1);
    glad_glMatrixMode(GL_MODELVIEW);
    glad_glPushMatrix();
    glad_glLoadIdentity();
    glad_glMatrixMode(GL_TEXTURE);
    glad_glPushMatrix();
    glad_glLoadIdentity();
    glad_glDisable(GL_TEXTURE_2D);
    glad_glDisable(GL_DEPTH_TEST);
    glad_glDisable(GL_LIGHTING);
    glad_glDisable(GL_CULL_FACE);
    glad_glDisable(GL_SCISSOR_TEST);
    glad_glDisable(GL_STENCIL_TEST);
    glad_glDisable(GL_ALPHA_TEST);
    glad_glDisable(GL_FOG);
    glad_glEnable(GL_BLEND);
    glad_glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    if (glad_glUseProgram)
        glad_glUseProgram(0);
    for (int seat = 0; seat < 6; seat++)
    {
        uint32_t credits = igsA36ExtSram(creditsAt + 4 * seat), bets = igsA36ExtSram(betsAt + 0xa0 * seat);
        char line[2][32];
        if (!credits && !bets)
            continue;
        snprintf(line[0], sizeof(line[0]), "%dP CREDIT %u", seat + 1, credits);
        snprintf(line[1], sizeof(line[1]), "BET %u", bets);
        float x = at[seat][0] * w, y = at[seat][1] * h;
        glad_glColor4f(0, 0, 0, 0.6f);
        glad_glRectf(x - 2 * pixel, y - 2 * pixel, x + (6 * 16 + 2) * pixel, y + 18 * pixel);
        glad_glColor4f(1, 0.9f, 0.3f, 1);
        opText(x, y, pixel, line[0]);
        glad_glColor4f(1, 1, 1, 1);
        opText(x, y + 9 * pixel, pixel, line[1]);
    }
    glad_glMatrixMode(GL_TEXTURE);
    glad_glPopMatrix();
    glad_glMatrixMode(GL_PROJECTION);
    glad_glPopMatrix();
    glad_glMatrixMode(GL_MODELVIEW);
    glad_glPopMatrix();
    glad_glPopAttrib();
}

// Set by the game's own swap hooks (swapBuffers, sdlSwapBuffers), which
// finish the frame before the loader's glXSwapBuffers: igsBeforeSwap, in
// that swap on Windows, does not again (the frame presented twice, the
// second time from the scaled frame's emptied framebuffer: black).
static int frameFinished;

// The frame's end, before its swap: scaled, saved (IGS_SHOT).
static void frameDone(void)
{
    static double next = -1;
    static int count;
    const char *dir = getenv("IGS_SHOT");
    struct timespec ts;
    double now;
    GLint viewport[4];

    clock_gettime(CLOCK_MONOTONIC, &ts);
    now = ts.tv_sec + ts.tv_nsec / 1e9;
    if (next < 0)
        next = now + (getenv("IGS_SHOT_FROM") ? atof(getenv("IGS_SHOT_FROM")) : 0);
    // (into the game's frame: scaled with it)
    if (current && current->ggbBoard[0] && glad_glBegin)
        igsGgbFrameDraw(current->frameWidth, current->frameHeight);
    if (turnedWidth && glad_glCopyTexSubImage2D)
        drawTurned(screenWidth ? screenWidth : turnedWidth, screenWidth ? screenHeight : turnedHeight);
    else if (screenWidth)
        frameScalePresent(0, 0, screenWidth, screenHeight, getConfig()->borderEnabled,
                          getConfig()->whiteBorderPercentage, getConfig()->blackBorderPercentage);
    if (dir && now >= next && glad_glReadPixels)
    {
        char path[PATH_MAX];
        unsigned char *pixels;
        FILE *f;

        next = now + (getenv("IGS_SHOT_PERIOD") ? atof(getenv("IGS_SHOT_PERIOD")) : 4);
        glad_glGetIntegerv(GL_VIEWPORT, viewport);
        if (turnedWidth && !screenWidth)
        {
            viewport[0] = viewport[1] = 0;
            viewport[2] = turnedWidth;
            viewport[3] = turnedHeight;
        }
        else if (screenWidth)
        {
            viewport[0] = viewport[1] = 0;
            viewport[2] = screenWidth;
            viewport[3] = screenHeight;
        }
        else if (windowWidth)
        {
            // Speed Driver draws its two seats' views side by side
            viewport[0] = viewport[1] = 0;
            viewport[2] = windowWidth;
            viewport[3] = windowHeight;
        }
        printf("IGS: shot %d\n", count);
        snprintf(path, sizeof(path), "%s/igs_%04d.ppm", dir, count++);
        pixels = malloc((size_t)viewport[2] * viewport[3] * 3);
        if (pixels && (f = fopen(path, "wb")))
        {
            GLint read = 0;

            // The window's own (the scaling keeps the game's frame bound).
            glad_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
            glad_glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
            glad_glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glad_glReadBuffer(GL_BACK);
            glad_glReadPixels(viewport[0], viewport[1], viewport[2], viewport[3], GL_RGB, GL_UNSIGNED_BYTE, pixels);
            glad_glBindFramebuffer(GL_READ_FRAMEBUFFER, read);
            fprintf(f, "P6\n%d %d\n255\n", viewport[2], viewport[3]);
            for (int y = viewport[3]; y-- > 0;)
                fwrite(pixels + (size_t)y * viewport[2] * 3, 1, (size_t)viewport[2] * 3, f);
            fclose(f);
        }
        free(pixels);
    }
    frames++;
}

__attribute__((force_align_arg_pointer)) static void swapBuffers(void *dpy, unsigned long drawable)
{
    frameDone();
    frameFinished = 1;
    realSwapBuffers(dpy, drawable);
}

// The Ogre games' frame, drawn at the cabinet's size in the bottom left of a
// larger window (igsX11.c), stretched to all of it (kept to its shape with
// [Display] KEEP_ASPECT_RATIO): copied out to a texture, drawn back as a quad
// with the fixed pipeline (the window is multisampled: no scaled blit into
// it), the game's state put back after.
static void stretchFrame(void)
{
    static GLuint texture, framebuffer;
    int width, height, x = 0, y = 0, w, h;
    GLint draw, read, readBuffer, drawBuffer, program = 0, activeTexture = GL_TEXTURE0, bound = 0;

    if (!igsWindowSize(&width, &height))
        return;
    loadGl();
    if (!glad_glBlitFramebuffer || !glad_glGenFramebuffers)
        return;
    w = width;
    h = height;
    if (getConfig()->keepAspectRatio)
    {
        if ((long)width * current->frameHeight > (long)height * current->frameWidth)
            w = (int)((long)height * current->frameWidth / current->frameHeight);
        else
            h = (int)((long)width * current->frameHeight / current->frameWidth);
        x = (width - w) / 2;
        y = (height - h) / 2;
    }

    glad_glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
    glad_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    glad_glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
    if (!texture)
    {
        glad_glGenTextures(1, &texture);
        glad_glBindTexture(GL_TEXTURE_2D, texture);
        glad_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, current->frameWidth, current->frameHeight, 0, GL_RGBA,
                          GL_UNSIGNED_BYTE, NULL);
        glad_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glad_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glad_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glad_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glad_glBindTexture(GL_TEXTURE_2D, (GLuint)bound);
        glad_glGenFramebuffers(1, &framebuffer);
        glad_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffer);
        glad_glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    }
    glad_glPushAttrib(GL_ALL_ATTRIB_BITS);
    glad_glDisable(GL_SCISSOR_TEST);
    glad_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

    glad_glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glad_glGetIntegerv(GL_READ_BUFFER, &readBuffer);
    glad_glReadBuffer(GL_BACK);
    glad_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffer);
    glad_glBlitFramebuffer(0, 0, current->frameWidth, current->frameHeight, 0, 0, current->frameWidth,
                           current->frameHeight, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glad_glReadBuffer((GLenum)readBuffer);
    glad_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glad_glGetIntegerv(GL_DRAW_BUFFER, &drawBuffer);
    glad_glDrawBuffer(GL_BACK);
    glad_glClearColor(0.f, 0.f, 0.f, 1.f);
    glad_glClear(GL_COLOR_BUFFER_BIT);

    if (glad_glUseProgram)
    {
        glad_glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glad_glUseProgram(0);
    }
    if (glad_glActiveTexture)
    {
        glad_glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
        for (int unit = 7; unit >= 0; unit--)
        {
            glad_glActiveTexture(GL_TEXTURE0 + unit);
            glad_glDisable(GL_TEXTURE_2D);
        }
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
    glad_glEnable(GL_TEXTURE_2D);
    glad_glBindTexture(GL_TEXTURE_2D, texture);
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

    glad_glDrawBuffer((GLenum)drawBuffer);
    glad_glPopAttrib();
    glad_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)draw);
    glad_glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)read);
}

int igsLoading(void)
{
    return current && current->loadingEnds && !loadingDone;
}

void igsBeforeSwap(void)
{
#ifdef _WIN32
    extern volatile long llProfileSwaps; // (the profiler's frame rate)
    llProfileSwaps++;
    if (frameFinished)
    {
        frameFinished = 0;
        return;
    }
#endif
    if (current && current->loadingEnds)
        loadingSwaps();
    if (current && current->casCard)
    {
        loadGl();
        igsBinderDraw(); // the card binder, in the game's frame (before its stretching)
    }
    if (current && current->a36Rom && current->frameWidth)
        stretchFrame();
    if (current && (current->a36Rom || current->sr1Rom))
        frameDone();
}

static void (*realSdlSwapBuffers)(void);

__attribute__((force_align_arg_pointer)) static void sdlSwapBuffers(void)
{
    if (current && current->a36FishBoard == 4)
        opOverlay(0x500000c8, 0x50003ef4);
    if (current && current->a36FishBoard == 11)
        opOverlay(0x5000009c, 0x500039b4);
    frameDone();
    frameFinished = 1;
    realSdlSwapBuffers();
    // (We Dancing Online 2 counts its frames, unsynced: the limiter's pace)
    if (current && current->wedoBoard[0] && getConfig()->fpsLimiter)
        frameTiming();
}

__attribute__((force_align_arg_pointer)) static void *gameDlsym(void *handle, const char *name)
{
    void *symbol = realDlsym(handle, name);

    if (symbol && name && !strcmp(name, "glXMakeCurrent"))
    {
        *(void **)&realMakeCurrent = symbol;
        return (void *)makeCurrent;
    }
    if (symbol && name && !strcmp(name, "glXSwapBuffers"))
    {
        *(void **)&realSwapBuffers = symbol;
        return (void *)swapBuffers;
    }
    return symbol;
}

// The frame scaling's GL entry points in place of the game's imports; they
// change nothing until setVideoMode asks for scaling.
static void *glProcAddress(const char *name)
{
    static void *(*get)(const char *);

#ifdef _WIN32
    // (the driver's, see loadGl: frameScale loads glad from it)
    extern GLADapiproc gladGlLoader(const char *);
    (void)get;
    return (void *)gladGlLoader(name);
#else
    if (!get)
        *(void **)&get = dlsym(RTLD_DEFAULT, "glXGetProcAddressARB");
    return get ? get(name) : NULL;
#endif
}

static void frameScaleInstall(void)
{
    static const char *const wrapped[] = {"glViewport", "glDrawBuffer", "glReadBuffer", "glGetIntegerv"};

    frameScaleInit(glProcAddress, getConfig()->keepAspectRatio);
    for (size_t i = 0; i < sizeof(wrapped) / sizeof(wrapped[0]); i++)
    {
        void *wrapper = frameScaleWrapper(wrapped[i]);
        if (wrapper)
            hookExecutableImport(wrapped[i], wrapper);
    }
}

// The cabinet's commands (Speed Driver: its sound card's mixer set with
// umix, the clock written to the RTC with hwclock): none on the host.
// The online services (IGS's servers, gone): MuziBox's connections out of
// the machine refused at once, not left to time out (seconds each, in its
// loading and attract); We Dancing Online 2's and Percussion Master 3's sent
// to the loader's servers (igsOnline.h; IGS_ONLINE=0: refused too). The
// local ones go through.
#ifdef _WIN32
typedef int socklen_t;
#ifndef ECONNREFUSED
#define ECONNREFUSED 111
#endif
#endif
static int (*realConnect)(int, const struct sockaddr *, socklen_t);

__attribute__((force_align_arg_pointer)) static int gameConnect(int fd, const struct sockaddr *address, socklen_t length)
{
    if (address && address->sa_family == AF_INET &&
        (ntohl(((const struct sockaddr_in *)address)->sin_addr.s_addr) >> 24) != 127)
    {
        if (igsOnlineActive())
        {
            // its servers: the loader's (igsOnline.h), the same port
            struct sockaddr_in local = *(const struct sockaddr_in *)address;
            local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            return realConnect(fd, (const struct sockaddr *)&local, sizeof(local));
        }
        errno = ECONNREFUSED;
        return -1;
    }
    return realConnect(fd, address, length);
}

static void hookConnect(void)
{
    if (!realConnect)
        *(void **)&realConnect = hookExecutableImport("connect", (void *)gameConnect);
}

// The online games' server names (Percussion Master 3's pm3.igs-game.com):
// the loader's server, 127.0.0.1. (The game's hostent, i386 Linux's.)
typedef struct
{
    char *name;
    char **aliases;
    int addressType, length;
    char **addresses;
} GameHostent;

// (getaddrinfo, We Dancing Online 2's libcurl: the game's own with the
// loopback address, its result the game's library's to free)
static int (*realGetaddrinfo)(const char *, const char *, const void *, void **);

__attribute__((force_align_arg_pointer)) static int gameGetaddrinfo(const char *node, const char *service,
                                                                    const void *hints, void **result)
{
    return realGetaddrinfo(node ? "127.0.0.1" : NULL, service, hints, result);
}

__attribute__((force_align_arg_pointer)) static GameHostent *gameGethostbyname(const char *name)
{
    static char localName[64];
    static uint32_t loopback;
    static char *addresses[2], *aliases[1];
    static GameHostent host;
    snprintf(localName, sizeof(localName), "%s", name ? name : "");
    loopback = htonl(INADDR_LOOPBACK);
    addresses[0] = (char *)&loopback;
    host.name = localName;
    host.aliases = aliases;
    host.addressType = AF_INET;
    host.length = 4;
    host.addresses = addresses;
    return &host;
}

// Rock Fever 5 opens some of its files as ../linux/main/... (its cabinet's
// directory, /linux): here its own directory, the working one.
static const char *gamePath(const char *path)
{
    return path && !strncmp(path, "../linux/", 9) ? path + 9 : path;
}

__attribute__((force_align_arg_pointer)) static FILE *gameFopen(const char *path, const char *mode)
{
    // Percussion Master 2 reopens a song preview the dump lacks by its name,
    // never set: the cabinet's C library failed it (EFAULT), the loader's
    // file layer would dereference it.
    if (!path)
    {
        errno = EFAULT;
        return NULL;
    }
    // EZ Touch looks for a USB keyboard there (its evdev device then):
    // none
#ifdef _WIN32
    // (the game's calls, Linux flags and paths: the loader's libc, which
    // has /dev/dsp, the redirections, the Linux open flags)
    static FILE *(*bridged)(const char *, const char *);
    if (!bridged)
        *(void **)&bridged = igsWinSymbol("fopen");
    if (!strcmp(path, "/proc/bus/usb/devices"))
        return bridged("/dev/null", mode);
    return bridged(gamePath(path), mode);
#else
    if (!strcmp(path, "/proc/bus/usb/devices"))
        return fopen("/dev/null", mode);
    return fopen(gamePath(path), mode);
#endif
}

#ifdef _WIN32
#define IGS_LINUX_O_CREAT 0100
#endif

__attribute__((force_align_arg_pointer)) static int gameOpen(const char *path, int flags, ...)
{
    va_list args;
    va_start(args, flags);
#ifdef _WIN32
    int mode = (flags & IGS_LINUX_O_CREAT) ? va_arg(args, int) : 0; // (mode_t promoted)
    va_end(args);
    static int (*bridged)(const char *, int, ...);
    if (!bridged)
        *(void **)&bridged = igsWinSymbol("open");
    return bridged(gamePath(path), flags, mode);
#else
    int mode = (flags & O_CREAT) ? va_arg(args, int) : 0; // (mode_t promoted)
    va_end(args);
    return open(gamePath(path), flags, mode);
#endif
}

__attribute__((force_align_arg_pointer)) static int gameAccess(const char *path, int mode)
{
#ifdef _WIN32
    static int (*bridged)(const char *, int);
    if (!bridged)
        *(void **)&bridged = igsWinSymbol("access");
    return bridged(gamePath(path), mode);
#else
    return access(gamePath(path), mode);
#endif
}

// Rock Fever 4 makes its rankings' directories 0600: the cabinet's root went
// in all the same, a user cannot. Their owner gets in.
__attribute__((force_align_arg_pointer)) static int gameMkdir(const char *path, mode_t mode)
{
#ifdef _WIN32
    static int (*bridged)(const char *, unsigned int);
    if (!bridged)
        *(void **)&bridged = igsWinSymbol("mkdir");
    return bridged(path, mode | 0700);
#else
    return mkdir(path, mode | 0700);
#endif
}

// A function of the game's made to return 0 (returnZero).
__attribute__((force_align_arg_pointer)) static int returnZero(void)
{
    return 0;
}

__attribute__((force_align_arg_pointer)) static int gameSystem(const char *command)
{
    // (igsGame.h's systemMkdir: its "mkdir -p <directory>", a relative one,
    // done here)
    if (command && current && current->systemMkdir && !strncmp(command, "mkdir -p ", 9))
    {
        char path[PATH_MAX];
        const char *dir = command + 9;
        size_t n = strcspn(dir, " \t\n;&|`$<>\"'");
        if (n && n < sizeof(path) && dir[0] != '/' && !strstr(dir, "..") && !dir[n + strspn(dir + n, " \t\n")])
        {
            memcpy(path, dir, n);
            path[n] = 0;
            for (char *p = path + 1; *p; p++)
                if (*p == '/')
                {
                    *p = 0;
                    mkdir(path, 0755);
                    *p = '/';
                }
            mkdir(path, 0755);
            return 0;
        }
    }
    // (IQnet's RAM disk: the folder copied there kept, read in place)
    char source[64];
    if (command && sscanf(command, "cp -rfu ./%63s /ramdisk", source) == 1 && strstr(command, " /ramdisk") &&
        !strstr(source, "..") &&
        !source[strcspn(source, ";&|`$<>\"'")])
    {
        for (int i = 0; i < RAMDISK_COPIES; i++)
            if (!ramdiskCopy[i][0] || !strcmp(ramdiskCopy[i], source))
            {
                strcpy(ramdiskCopy[i], source);
                break;
            }
        return 0;
    }
    if (command)
        printf("IGS: not run: %s", command);
    return 0;
}

// The cabinet's clock (the operator's date setting, the server's time): the
// host's is left alone (on Batocera the game runs as root).
__attribute__((force_align_arg_pointer)) static int gameSetTime(const void *tv, const void *tz)
{
    (void)tv;
    (void)tz;
    return 0;
}

__attribute__((force_align_arg_pointer)) static int gameStime(const void *t)
{
    (void)t;
    return 0;
}

// "ifconfig eth0"'s answer (see cabinetPopen).
static const char *eth0Report(void)
{
    static char text[320];
    unsigned char a[4] = {192, 168, 0, 100}, m[4] = {255, 255, 255, 0}, mac[6] = {2, 0, 0, 0, 0, 1};

    if (text[0])
        return text;
    hostNicAddress(a, m, mac);
    snprintf(text, sizeof(text),
             "eth0      Link encap:Ethernet  HWaddr %02X:%02X:%02X:%02X:%02X:%02X  \n"
             "          inet addr:%u.%u.%u.%u  Bcast:%u.%u.%u.%u  Mask:%u.%u.%u.%u\n"
             "          UP BROADCAST RUNNING MULTICAST  MTU:1500  Metric:1\n",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], a[0], a[1], a[2], a[3], a[0] | (unsigned char)~m[0],
             a[1] | (unsigned char)~m[1], a[2] | (unsigned char)~m[2], a[3] | (unsigned char)~m[3], m[0], m[1], m[2], m[3]);
    return text;
}

#ifdef _WIN32
// Windows: no fmemopen, the text in a temporary file (removed once closed).
static FILE *textStream(const char *text)
{
    char dir[MAX_PATH], path[MAX_PATH];
    FILE *f;

    if (!GetTempPathA(sizeof(dir), dir) || !GetTempFileNameA(dir, "igs", 0, path) || !(f = fopen(path, "w+bD")))
        return NULL;
    fputs(text, f);
    rewind(f);
    return f;
}
#endif

static FILE *(*realPopen)(const char *, const char *);
static int (*realPclose)(FILE *);
static FILE *cabinetPipes[8];

// SD3's mac2uuid reads the first line of the old net-tools output, even
// offline. A stable locally administered cabinet identity avoids depending
// on the host's interface names or net-tools version. Curl checks have no
// reply: keep the dump's news and filter files.
__attribute__((force_align_arg_pointer)) static FILE *cabinetPopen(const char *command, const char *mode)
{
    const char *output = NULL;
    if (command && mode && !strcmp(mode, "r"))
    {
        if (!strcmp(command, "ifconfig eth1"))
            output = "eth1      Link encap:Ethernet  HWaddr 02:00:00:00:00:01\n";
        else if (current->sd2Rom && !strcmp(command, "ifconfig eth0"))
            output = ""; // SD2's two legacy parsers accept an offline interface.
        // eth0 is always the simulated cabinet's (the host may have no eth0,
        // Windows no ifconfig): IQnet polls until it is up with an address
        // (dhclient's, on the cabinet), Power Truck's db.lua reads it.
        // net-tools' format: [Network] NIC_NAME's address and MAC (the
        // link's), else a private address, never routed.
        else if (!strncmp(command, "ifconfig eth0", 13))
            output = eth0Report();
        else if (!strncmp(command, "./curl ", 7))
            output = "";
    }
    if (output)
        for (size_t i = 0; i < sizeof(cabinetPipes) / sizeof(cabinetPipes[0]); i++)
            if (!cabinetPipes[i])
            {
#ifdef _WIN32
                cabinetPipes[i] = textStream(output);
#else
                cabinetPipes[i] = fmemopen((void *)output, strlen(output), "r");
#endif
                return cabinetPipes[i];
            }
    return realPopen(command, mode);
}

// IQnet pings its servers (busybox's ping, a raw ICMP socket: the cabinet
// runs as root): refused here, a socket that sends nowhere and is never
// answered (one end of a local pair), so the servers are just offline.
static int (*realSocket)(int, int, int);

__attribute__((force_align_arg_pointer)) static int cabinetSocket(int domain, int type, int protocol)
{
    int fd = realSocket(domain, type, protocol);
    if (fd < 0 && domain == AF_INET && (type & 0xf) == SOCK_RAW)
    {
#ifndef _WIN32
        int pair[2];
        if (socketpair(AF_UNIX, SOCK_DGRAM, 0, pair) == 0)
        {
            close(pair[1]);
            return pair[0];
        }
#endif
    }
    return fd;
}

__attribute__((force_align_arg_pointer)) static int cabinetPclose(FILE *stream)
{
    for (size_t i = 0; i < sizeof(cabinetPipes) / sizeof(cabinetPipes[0]); i++)
        if (stream && cabinetPipes[i] == stream)
        {
            cabinetPipes[i] = NULL;
            return fclose(stream);
        }
    return realPclose(stream);
}

// The game's keyboard reads: no key pressed.
__attribute__((force_align_arg_pointer)) static int noKey(int key)
{
    (void)key;
    return 0;
}

// OIS 1.0's evdev buffers predate modern kernels. Cabinet input comes
// through the emulated board, so return an empty C++ vector of joysticks.
typedef struct
{
    void *begin, *end, *capacity;
} IgsEmptyVector;

__attribute__((force_align_arg_pointer)) static IgsEmptyVector noSr1Joysticks(void)
{
    return (IgsEmptyVector){NULL, NULL, NULL};
}

#ifdef _WIN32
// The game's SDL_RWFromFile import (We Dancing's sounds, staged in /tmp):
// its SDL is a Windows DLL, which the loader's file layer does not reach,
// so the game's paths are the loader's here (/tmp/ the game's tmp/).
const char *gameRedirectPath(const char *path, char *buf, size_t size);
static void *(*realRWFromFile)(const char *, const char *);

__attribute__((force_align_arg_pointer)) static void *gameRWFromFile(const char *file, const char *mode)
{
    char buffer[PATH_MAX];

    if (file)
    {
        file = gameRedirectPath(gamePath(file), buffer, sizeof(buffer));
        if (!strncmp(file, "/tmp/", 5) || !strncmp(file, "/var/tmp/", 9))
            file = strstr(file + 1, "tmp/");
    }
    return realRWFromFile(file, mode);
}
#endif

int igsInit(void)
{
    char path[PATH_MAX];

    current = igsCurrentGame();
#ifdef _WIN32
    if (executableImports("SDL_RWFromFile"))
        *(void **)&realRWFromFile = hookExecutableImport("SDL_RWFromFile", (void *)gameRWFromFile);
#endif
    // Started in the game's directory, which the cabinet runs it from too.
    if (!getcwd(gameDir, sizeof(gameDir)))
        gameDir[0] = '\0';
    for (const char *const *dir = current->dataDirs; *dir; dir++)
    {
        snprintf(path, sizeof(path), "%s%s", gameDir, *dir);
        mkdir(path, 0755);
    }
    for (const char *const *dir = current->besideDirs; *dir; dir++)
    {
        snprintf(path, sizeof(path), "%s/..%s", gameDir, *dir);
        mkdir(path, 0755);
    }
    // its online service, answered in the loader (igsOnline.h)
    igsOnlineInstall(current, gameDir);
    if (igsOnlineActive())
    {
        hookConnect();
#ifdef _WIN32
        if (executableImports("gethostbyname"))
#endif
            hookExecutableImport("gethostbyname", (void *)gameGethostbyname);
#ifdef _WIN32
        if (executableImports("getaddrinfo"))
#endif
            *(void **)&realGetaddrinfo = hookExecutableImport("getaddrinfo", (void *)gameGetaddrinfo);
    }
    if (current->ogreConfig)
        ogreConfigPrepare();
#ifdef _WIN32
    // The dumps' libcasmcard (Power Truck S's stand-in, Percussion Master
    // 2's and 2008's) makes raw Linux system calls (int $0x80, its
    // read_card_file): the loader's reader instead, there, no card in it.
    // (Hero of Robots': its own, below.)
    if (!current->casCard && executableImports("CasConnect"))
        igsCardInstall(current);
#endif

    if (current->sr1Rom)
    {
        hookExecutableImport("system", (void *)gameSystem);
        if (current->ogrePlugins)
            ogrePluginsPrepare();
        void *scan = dlsym(RTLD_DEFAULT, "_ZN3OIS13LinuxJoyStick9_scanJoysEv");
        if (scan)
            detourFunction((uintptr_t)scan, noSr1Joysticks);
        igsSr1Install(current, gameDir);
        // The bike and rider materials are vp40/fp40 Cg programs.
        igsNvProgramInstall();
        ogreLogInstall();
        return 0;
    }

    if (current->a36Rom && current->a36PlxOpen && !current->a36Sdl)
    {
        // The 2008 cabinets (Percussion Master 2008, Rock Fever 5): the
        // IGS036 board behind a PLX9030, SDL 1.2 linked in (its video mode
        // at setVideoMode, 0: as the game asks), GL imported. (Vibraphone's
        // SDL imported: below.)
        hookExecutableImport("system", (void *)gameSystem);
        hookExecutableImport("fopen", (void *)gameFopen);
        hookExecutableImport("fopen64", (void *)gameFopen);
        hookExecutableImport("open", (void *)gameOpen);
        hookExecutableImport("open64", (void *)gameOpen);
        hookExecutableImport("access", (void *)gameAccess);
        // (its SDL's glX calls through dlsym: the swap the loader's)
        *(void **)&realDlsym = hookExecutableImport("dlsym", (void *)gameDlsym);
        // (and its own Xlib extensions: Gold Captain's lock, below)
        *(void **)&realXOpenDisplay = hookExecutableImport("XOpenDisplay", (void *)gameXOpenDisplay);
        if (current->setVideoMode &&
            MH_CreateHook((void *)(uintptr_t)current->setVideoMode, (void *)setVideoMode, (void **)&realSetVideoMode) != MH_OK)
            log_error("IGS: cannot hook the video mode");
        // (the game's code bytes, igsGame.h's a27CodePatches)
        for (int i = 0; i + 1 < 12 && current->a27CodePatches[i]; i += 2)
        {
            char byte[3];
            snprintf(byte, sizeof(byte), "%02x", current->a27CodePatches[i + 1] & 0xff);
            patchMemoryFromString(current->a27CodePatches[i], byte);
        }
        frameScaleInstall();
        igsA36Install(current, gameDir);
        return 0;
    }

    if (current->a36Rom && current->a36Sdl)
    {
        // The A36 board's SDL games (Fish Hunter SKL 2, MuziBox): SDL 1.2
        // imported (see the A27's below), Fish Hunter's HASP dongle.
        setenv("SDL12COMPAT_OPENGL_SCALING", "0", 1);
        *(void **)&realSetVideoMode = hookExecutableImport("SDL_SetVideoMode", (void *)importedSetVideoMode);
        *(void **)&realSdlSwapBuffers = hookExecutableImport("SDL_GL_SwapBuffers", (void *)sdlSwapBuffers);
        if (!realSetVideoMode || !realSdlSwapBuffers)
            log_error("IGS: no SDL_SetVideoMode or SDL_GL_SwapBuffers import");
        hookExecutableImport("system", (void *)gameSystem);
        hookExecutableImport("settimeofday", (void *)gameSetTime);
        hookExecutableImport("stime", (void *)gameStime);
        // (Panda Family's directories made with a mode its owner cannot enter)
        if (current->a36PlxImports)
            hookExecutableImport("mkdir", (void *)gameMkdir);
        frameScaleInstall();
        if (current->a36Offline)
            hookConnect();
        if (current->haspApi[IGS_HASP_LOGIN] || current->soundLoad || current->haspFile)
            igsHaspInstall(current); // (the dongle's API, the sound loader's fix)
        if (current->returnZero)
            detourFunction(current->returnZero, (void *)returnZero);
        // (Vibraphone's own keys, its debug's: the board's controls only)
        for (int i = 0; i < 3; i++)
            if (current->keyboardReads[i])
                detourFunction(current->keyboardReads[i], noKey);
        for (int i = 0; i < 2 && current->glesPrecision[i]; i++)
        {
            const char *statement = (const char *)(uintptr_t)current->glesPrecision[i];
            const char *end = strchr(statement, ';');
            char spaces[129] = "";
            size_t length = end ? (size_t)(end - statement) + 1 : 0;
            if (strncmp(statement, "precision", 9) || length * 2 >= sizeof(spaces))
            {
                log_error("IGS: no GL ES precision statement at %08x", current->glesPrecision[i]);
                continue;
            }
            for (size_t k = 0; k < length; k++)
                memcpy(spaces + 2 * k, "20", 3);
            patchMemoryFromString(current->glesPrecision[i], spaces);
        }
        igsA36Install(current, gameDir);
        return 0;
    }

    if (current->a36Rom)
    {
        if (current->ogrePlugins)
            ogrePluginsPrepare();
        hookExecutableImport("system", (void *)gameSystem);
        *(void **)&realPopen = hookExecutableImport("popen", (void *)cabinetPopen);
        *(void **)&realPclose = hookExecutableImport("pclose", (void *)cabinetPclose);
        if (current->haspFile)
            igsHaspInstall(current); // (Crazy Shoot's dongle, in its plugin: igsA36.c's a36Library)
        if (current->loadingEnds && MH_CreateHook((void *)(uintptr_t)current->loadingEnds, (void *)gameAddSendCmd,
                                                  (void **)&realAddSendCmd) != MH_OK)
            log_error("IGS: cannot hook the game's board commands");
        igsCameraInstall(current);
        igsA36Install(current, gameDir);
        if (current->casCard)
        {
            igsCardInstall(current);
            igsBinderInstall();
        }
        if (getenv("IGS_THROW"))
        {
            *(void **)&realCxaThrow = hookExecutableImport("__cxa_throw", (void *)gameCxaThrow);
            *(void **)&realStringCreate = hookExecutableImport("_ZNSs4_Rep9_S_createEjjRKSaIcE",
                                                              (void *)gameStringCreate);
            signal(SIGABRT, abortShown);
        }
        igsSd3InputInstall(current);
        igsNvProgramInstall();
#ifdef _WIN32
        ogreSetRenderSystemInstall();
#endif
        ogreBestTechniqueFallback();
        ogreLogInstall();
        scaleformShadersInstall();
        if (current->ogreKeepArchives && !hookExecutableImport("_ZN4Ogre14ArchiveManager6unloadERKSs", (void *)ogreKeepArchive))
            log_error("IGS: no ArchiveManager::unload import");
        if (current->frameWidth)
            igsWindowAttributesInstall(current->frameWidth, current->frameHeight);
        return 0;
    }

    if (current->wedoBoard[0])
    {
        // We Dancing Online 2: SDL 1.2 imported (sdl12-compat on the
        // host), its IGS036 board answered at the game's mailbox.
        setenv("SDL12COMPAT_OPENGL_SCALING", "0", 1);
        *(void **)&realSetVideoMode = hookExecutableImport("SDL_SetVideoMode", (void *)importedSetVideoMode);
        *(void **)&realSdlSwapBuffers = hookExecutableImport("SDL_GL_SwapBuffers", (void *)sdlSwapBuffers);
        if (!realSetVideoMode || !realSdlSwapBuffers)
            log_error("IGS: no SDL_SetVideoMode or SDL_GL_SwapBuffers import");
        hookExecutableImport("mkdir", (void *)gameMkdir);
        hookExecutableImport("system", (void *)gameSystem);
        // (its online service: refused at once, not timed out in loading,
        // or the loader's: igsOnline.h)
        hookConnect();
        frameScaleInstall();
        igsWedoInstall(current, gameDir);
        return 0;
    }

    if (current->a27Rom || current->sd2Rom)
    {
        // SDL 1.2 linked: its video mode and swap through the imports. The
        // host's is sdl12-compat, whose own OpenGL framebuffer (its scaling)
        // would cover the loader's scaled frame at each swap.
        setenv("SDL12COMPAT_OPENGL_SCALING", "0", 1);
#ifdef _WIN32
        // (no import of it, SDL linked in: not the bridge's, there)
        if (executableImports("SDL_SetVideoMode"))
#endif
            *(void **)&realSetVideoMode = hookExecutableImport("SDL_SetVideoMode", (void *)importedSetVideoMode);
        if (realSetVideoMode)
        {
            *(void **)&realSdlSwapBuffers = hookExecutableImport("SDL_GL_SwapBuffers", (void *)sdlSwapBuffers);
            if (!realSdlSwapBuffers)
                log_error("IGS: no SDL_GL_SwapBuffers import");
        }
        else
        {
            // SDL 1.2 linked in (Rock Fever 4, Percussion Master 2): as the
            // 2008 cabinets' below, its glX calls through dlsym, its own
            // Xlib extensions (Gold Captain's lock) and its video mode at
            // setVideoMode (0: as the game asks).
            *(void **)&realDlsym = hookExecutableImport("dlsym", (void *)gameDlsym);
            *(void **)&realXOpenDisplay = hookExecutableImport("XOpenDisplay", (void *)gameXOpenDisplay);
            if (current->setVideoMode &&
                MH_CreateHook((void *)(uintptr_t)current->setVideoMode, (void *)setVideoMode,
                              (void **)&realSetVideoMode) != MH_OK)
                log_error("IGS: cannot hook the video mode");
        }
        hookExecutableImport("mkdir", (void *)gameMkdir);
        *(void **)&realXNextEvent = hookExecutableImport("XNextEvent", (void *)gameXNextEvent);
        *(void **)&realXCheckTypedEvent = hookExecutableImport("XCheckTypedEvent", (void *)gameXCheckTypedEvent);
        hookExecutableImport("XGrabKeyboard", (void *)gameXGrabKeyboard);
        if (current->geode[IGS_GEODE_GX2INIT])
            igsGeodeInstall(current);
        if (current->cimarron[IGS_CIM_INIT])
            igsCimarronInstall(current);
        if (current->biosCheck)
            detourFunction(current->biosCheck, biosCheck);
        if (current->a36PlxOpen || current->a27Rom)
        {
            // The PLX9030 cabinets (Percussion Master, 2, Plus) and
            // Percussion Master Kids open their
            // data from ../linux/ (the cabinet's /linux, the game's
            // directory here).
            // (fopen: open is the loader's own, its devices' among them)
            hookExecutableImport("fopen", (void *)gameFopen);
            hookExecutableImport("fopen64", (void *)gameFopen);
            hookExecutableImport("access", (void *)gameAccess);
        }
        hookExecutableImport("system", (void *)gameSystem);
        if (current->sd2Rom || current->a27ComPort[0])
        {
            *(void **)&realPopen = hookExecutableImport("popen", (void *)cabinetPopen);
            *(void **)&realPclose = hookExecutableImport("pclose", (void *)cabinetPclose);
            if (current->a27ComPort[0])
            {
                *(void **)&realSocket = hookExecutableImport("socket", (void *)cabinetSocket);
#ifndef _WIN32
                if (!realSocket)
                    realSocket = socket;
#endif
            }
        }
        frameScaleInstall();
        if (current->sd2Rom)
            igsSd2Install(current, gameDir);
        else
            igsA27Install(current, gameDir);
        return 0;
    }

    *(void **)&realDlsym = hookExecutableImport("dlsym", (void *)gameDlsym);
    if (!realDlsym)
        log_warn("IGS: no dlsym import, GL is not loaded");
    if (current->ggbBoard[0])
    {
        // Go Go Ball 2 DX: Gold Captain's video and BIOS check, its A27
        // board answered at the game's mailbox. Full screen by default
        // (IGS_WINDOWED=1: its window).
        if (!getenv("IGS_WINDOWED"))
            getConfig()->fullscreen = 1;
        *(void **)&realXOpenDisplay = hookExecutableImport("XOpenDisplay", (void *)gameXOpenDisplay);
        detourFunction(current->biosCheck, biosCheck);
        if (MH_CreateHook((void *)(uintptr_t)current->setVideoMode, (void *)setVideoMode, (void **)&realSetVideoMode) != MH_OK)
            log_error("IGS: cannot hook the video mode");
        hookExecutableImport("system", (void *)gameSystem);
        frameScaleInstall();
        igsPaletteInstall();
        igsGgbInstall(current, gameDir);
        return 0;
    }
    *(void **)&realXOpenDisplay = hookExecutableImport("XOpenDisplay", (void *)gameXOpenDisplay);
    if (!realXOpenDisplay)
        log_warn("IGS: no XOpenDisplay import");
    detourFunction(current->biosCheck, biosCheck);
    for (int i = 0; i < 3; i++)
        if (current->keyboardReads[i])
            detourFunction(current->keyboardReads[i], noKey);
    if (MH_CreateHook((void *)(uintptr_t)current->setVideoMode, (void *)setVideoMode, (void **)&realSetVideoMode) != MH_OK)
        log_error("IGS: cannot hook the video mode");
    frameScaleInstall();
    igsPaletteInstall();
    igsIoInstall(current);
    return 0;
}
