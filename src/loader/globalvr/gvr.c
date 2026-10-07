// Global VR games (see gvr.h): their cabinet's paths and the start-up they
// need.

#include <errno.h>
#include <limits.h>
#ifdef _WIN32
#include <direct.h>
#ifndef PATH_MAX
#define PATH_MAX 260
#endif
#define mkdir(path, mode) _mkdir(path)
#define setenv(name, value, overwrite) _putenv_s(name, value)
#include "../common/importHook.h"
#include <winsock2.h> // (before windows.h)
#include <windows.h>
#include <glad/gl.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "gvr.h"
#include "../common/desktopInput.h"
#include "../config/config.h"
#include "../namco/namcoEs1.h"
#include "../patching/flowControl.h"

extern uint32_t gId;

static char gameDir[PATH_MAX];

const GvrGame *gvrCurrentGame(void)
{
    static uint32_t cachedId;
    static const GvrGame *game;

    if (cachedId != gId)
    {
        cachedId = gId;
        game = gvrGetGame(gId);
    }
    return game;
}

int isGvrGame(void)
{
    return gvrCurrentGame() != NULL;
}

const char *gvrRedirectPath(const char *path, char *buf, size_t size)
{
    const GvrGame *g = gvrCurrentGame();
    size_t n;

    if (!g || !path || !gameDir[0])
        return path;
    n = strlen(g->rootPath);
    if (strncmp(path, g->rootPath, n) || (path[n] != '/' && path[n] != '\0'))
        return path;
    snprintf(buf, size, "%s%s", gameDir, path + n);
    return buf;
}

// One ini setting: section's key set to value, in lines (a file read whole,
// rewritten in place). The key is added at the section's end if missing.
static char *iniSet(char *text, const char *section, const char *key, const char *value)
{
    char header[128], *out;
    size_t keyLength = strlen(key), size = strlen(text) + strlen(section) + keyLength + strlen(value) + 16;
    int inSection = 0, done = 0;

    snprintf(header, sizeof(header), "[%s]", section);
    if (!(out = malloc(size)))
        return text;
    out[0] = '\0';
    for (char *line = text, *next; line && *line; line = next)
    {
        char *end = strchr(line, '\n');
        next = end ? end + 1 : NULL;
        size_t length = end ? (size_t)(next - line) : strlen(line);
        if (line[0] == '[')
        {
            if (inSection && !done)
            {
                sprintf(out + strlen(out), "%s=%s\n", key, value);
                done = 1;
            }
            inSection = !strncmp(line, header, strlen(header));
        }
        else if (inSection && !done && !strncmp(line, key, keyLength) && line[keyLength] == '=')
        {
            sprintf(out + strlen(out), "%s=%s%s\n", key, value, end && end > line && end[-1] == '\r' ? "\r" : "");
            done = 1;
            continue;
        }
        strncat(out, line, length);
    }
    if (!done)
        sprintf(out + strlen(out), "%s%s=%s\n", inSection ? "" : header, key, value);
    free(text);
    return out;
}

static char *readText(const char *path)
{
    FILE *f = fopen(path, "rb");
    char *text = NULL;
    long size;

    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) == 0 && (size = ftell(f)) >= 0 && fseek(f, 0, SEEK_SET) == 0 &&
        (text = malloc(size + 1)))
    {
        size = fread(text, 1, size, f);
        text[size] = '\0';
    }
    fclose(f);
    return text;
}

static void writeText(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    if (!f)
    {
        fprintf(stderr, "Global VR: cannot write %s: %s\n", path, strerror(errno));
        return;
    }
    fputs(text, f);
    fclose(f);
}

// America's Army keeps its settings in $HOME/.armyops260/System: home/ in
// the game's directory (the System directory's parent). ArmyOps.ini is made
// from Default.ini (the Windows one: its viewport WinDrv) if missing, and is
// set to SDL's at 640x480, the mouse not captured (the desktop's pointer is
// player 1's gun, gvrLink.c). Fullscreen (scaled to the screen by
// sdl12-compat) as the loader's config says, or when it asks for a picture
// larger than the game's (Batocera's: the screen's size, not fullscreen).
// User.ini (from DefUser.ini) loses the cabinet's keys (F1, F2 start, C coin,
// O, T test): the I/O link has them, the loader's keys (1, 2, 5, F2) too.
// OpenAL's backend is OSS: the loader's /dev/dsp.
static void gvrSetUpHome(void)
{
    char home[PATH_MAX], path[PATH_MAX + 64], source[PATH_MAX + 64];
    char *text;

    snprintf(home, sizeof(home), "%s", gameDir);
#ifdef _WIN32
    for (char *c = home; *c; c++)
        if (*c == '\\')
            *c = '/';
#endif
    char *slash = strrchr(home, '/');
    if (slash && slash != home)
        *slash = '\0';
    strncat(home, "/home", sizeof(home) - strlen(home) - 1);
    setenv("HOME", home, 1);
    mkdir(home, 0755);
    snprintf(path, sizeof(path), "%s/.armyops260", home);
    mkdir(path, 0755);
    snprintf(path, sizeof(path), "%s/.armyops260/System", home);
    mkdir(path, 0755);

    snprintf(path, sizeof(path), "%s/.armyops260/System/ArmyOps.ini", home);
    snprintf(source, sizeof(source), "%s/Default.ini", gameDir);
    if ((text = readText(path)) || (text = readText(source)))
    {
        text = iniSet(text, "Engine.Engine", "ViewportManager", "SDLDrv.SDLClient");
        text = iniSet(text, "SDLDrv.SDLClient", "WindowedViewportX", "640");
        text = iniSet(text, "SDLDrv.SDLClient", "WindowedViewportY", "480");
        text = iniSet(text, "SDLDrv.SDLClient", "FullscreenViewportX", "640");
        text = iniSet(text, "SDLDrv.SDLClient", "FullscreenViewportY", "480");
        text = iniSet(text, "SDLDrv.SDLClient", "MenuViewportX", "640");
        text = iniSet(text, "SDLDrv.SDLClient", "MenuViewportY", "480");
        int fullscreen = getConfig()->fullscreen || getConfig()->width > 640 || getConfig()->height > 480;
        text = iniSet(text, "SDLDrv.SDLClient", "StartupFullscreen", fullscreen ? "True" : "False");
        text = iniSet(text, "SDLDrv.SDLClient", "CaptureMouse", "False");
        writeText(path, text);
        free(text);
    }

    snprintf(path, sizeof(path), "%s/.armyops260/System/User.ini", home);
    snprintf(source, sizeof(source), "%s/DefUser.ini", gameDir);
    if ((text = readText(path)) || (text = readText(source)))
    {
        static const char *const cabinetKeys[] = {"F1", "F2", "C", "O", "T"};
        for (size_t i = 0; i < sizeof(cabinetKeys) / sizeof(cabinetKeys[0]); i++)
            text = iniSet(text, "Engine.Input", cabinetKeys[i], "");
        writeText(path, text);
        free(text);
    }

    snprintf(path, sizeof(path), "%s/.openalrc", home);
    writeText(path, "(define devices '(oss))\n");
}

#ifdef _WIN32
// The loader's glXGetProcAddressARB (graphics/glxBridge.c): GL entry points
// a Linux caller can call.
extern void *loaderBridgedSymbol(const char *name);
static void *(*glxGetProcAddress)(const char *);

__attribute__((force_align_arg_pointer)) static void *gameGetProcAddress(const char *name)
{
    return glxGetProcAddress ? glxGetProcAddress(name) : NULL;
}

static void *glxGetProcAddressBridge(void)
{
    *(void **)&glxGetProcAddress = loaderBridgedSymbol("glXGetProcAddressARB");
    return (void *)gameGetProcAddress;
}

// Puck Off's shell commands (its var/ directories, settings backups and
// leftovers): Windows' cmd has no such commands, and stalls on some. mkdir,
// cp and the removal of plain files (wildcards too) are done here; the rest
// (rsync uploads, chmod, directory trees) are not run.
static int gameCommandArgs(const char *command, char args[4][MAX_PATH])
{
    int n = 0;
    const char *p = command;
    while (*p && n < 4)
    {
        while (*p == ' ')
            p++;
        if (!*p || *p == '<' || *p == '>' || (*p == '2' && p[1] == '>'))
            break;
        size_t len = strcspn(p, " ");
        if (len >= MAX_PATH)
            len = MAX_PATH - 1;
        memcpy(args[n], p, len);
        args[n][len] = '\0';
        for (char *c = args[n]; *c; c++)
            if (*c == '/')
                *c = '\\';
        n++;
        p += len;
    }
    return n;
}

static void removeFiles(const char *pattern)
{
    WIN32_FIND_DATAA found;
    char dir[MAX_PATH], path[MAX_PATH];
    HANDLE h = FindFirstFileA(pattern, &found);
    const char *slash = strrchr(pattern, '\\');
    snprintf(dir, sizeof(dir), "%.*s", slash ? (int)(slash - pattern + 1) : 0, pattern);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        {
            snprintf(path, sizeof(path), "%s%s", dir, found.cFileName);
            DeleteFileA(path);
        }
    while (FindNextFileA(h, &found));
    FindClose(h);
}

__attribute__((force_align_arg_pointer)) static int gameSystem(const char *command)
{
    char args[4][MAX_PATH];
    int n;

    if (!command)
        return 1; // (a shell is there)
    n = gameCommandArgs(command, args);
    if (n == 2 && !strcmp(args[0], "mkdir"))
        return _mkdir(args[1]) == 0 || errno == EEXIST ? 0 : 1;
    if (n == 4 && !strcmp(args[0], "cp") && (!strcmp(args[1], "-f") || !strcmp(args[1], "--preserve")))
        return CopyFileA(args[2], args[3], FALSE) ? 0 : 1;
    if (n == 3 && !strcmp(args[0], "rm") && !strcmp(args[1], "-f"))
    {
        removeFiles(args[2]);
        return 0;
    }
    if (n == 2 && !strcmp(args[0], "rm"))
    {
        removeFiles(args[1]);
        return 0;
    }
    printf("Global VR: not run: %s\n", command);
    return 0;
}

// Its window and GL context are its SDL DLL's: the loader's GL wrappers it
// is handed call glad's table, loaded from the driver once that context is
// made (its first SDL_SetVideoMode).
static void *(*realSetVideoMode)(int, int, int, unsigned int);

// The driver's entry points: opengl32's exports, else WGL's (the context
// current).
static GLADapiproc driverProc(const char *name)
{
    static HMODULE opengl32;
    static PROC(WINAPI * wglProc)(LPCSTR);
    if (!opengl32 && (opengl32 = LoadLibraryA("opengl32.dll")))
        *(FARPROC *)&wglProc = GetProcAddress(opengl32, "wglGetProcAddress");
    GLADapiproc proc = opengl32 ? (GLADapiproc)GetProcAddress(opengl32, name) : NULL;
    if (!proc && wglProc)
    {
        proc = (GLADapiproc)wglProc(name);
        if ((uintptr_t)proc <= 3 || (intptr_t)proc == -1)
            proc = NULL;
    }
    return proc;
}

__attribute__((force_align_arg_pointer)) static void *gameSetVideoMode(int width, int height, int bpp, unsigned int flags)
{
    static int glLoaded;
    void *surface = realSetVideoMode(width, height, bpp, flags);
    // (SDL_OPENGL 0x2: its GL window, the context current)
    if (surface && !glLoaded && (flags & 0x2))
    {
        glLoaded = gladLoadGL((GLADloadfunc)driverProc) != 0;
        if (!glLoaded)
            fprintf(stderr, "Global VR: cannot load the GL entry points\n");
    }
    return surface;
}

// The game's connect() (the bridge's): its I/O daemon's goes to the loader's
// (gvrLink.c).
static int (*realConnect)(int, const struct sockaddr *, socklen_t);

// Its engine asks its SDL for "libGL.so.1": the Windows SDL.dll would look
// for that file (Wine finds the host's, Windows nothing): the driver's.
static int (*realGlLoadLibrary)(const char *path);
__attribute__((force_align_arg_pointer)) static int gameGlLoadLibrary(const char *path)
{
    if (path && strstr(path, "libGL"))
        path = "opengl32.dll";
    return realGlLoadLibrary(path);
}

__attribute__((force_align_arg_pointer)) static int gameConnect(int fd, const struct sockaddr *addr, socklen_t length)
{
    return gvrLinkConnect(fd, addr, length, realConnect);
}
#endif

int gvrInit(void)
{
    const GvrGame *g = gvrCurrentGame();

    if (!getcwd(gameDir, sizeof(gameDir)))
        gameDir[0] = '\0';

    if (g->ownWindow)
    {
#ifdef _WIN32
        if (g->linkPort)
            *(void **)&realConnect = hookExecutableImport("connect", (void *)gameConnect);
        // Its OpenAL calls are its own imports, bound on Linux to the
        // openal.so it loads: OpenAL Soft's here, loaded first (the
        // relocations done again with it).
        extern void bridgeLoadNeededLibrary(const char *filename);
        bridgeLoadNeededLibrary("openal.so");
        // Its GL entry points come from its SDL (the Windows DLL here, whose
        // are the driver's stdcall ones): the loader's GLX bridge's, cdecl.
        hookExecutableImport("SDL_GL_GetProcAddress", glxGetProcAddressBridge());
        *(void **)&realGlLoadLibrary = hookExecutableImport("SDL_GL_LoadLibrary", (void *)gameGlLoadLibrary);
        *(void **)&realSetVideoMode = hookExecutableImport("SDL_SetVideoMode", (void *)gameSetVideoMode);
#endif
        gvrSetUpHome();
        gvrCrosshairInstall();
        return 0;
    }

    // Esc (Batocera's hotkey exit sends it) and Alt+F4 quit in every input
    // mode: the Lindbergh path's own Esc is an SDL input binding, and
    // evdev input (INPUT_MODE 2) has none.
    desktopStartQuitWatch();

    // SELECT starts a game only on the cabinet's own disk (see gvrGame.h).
    if (g->diskSerialCheck)
        detourFunction(g->diskSerialCheck, stubRetOne);

    // Built for a 4-byte-aligned stack: the host's libraries fault on it
    // (libX11's SSE moves in XOpenDisplay). Its imports go through stubs
    // aligning it, as Dead Heat's (see namco/namcoEs1Align.c).
    if (g->frameWidth && g->frameHeight)
        gvrFrameInstall(g);
#ifdef _WIN32
    hookExecutableImport("system", (void *)gameSystem);
#endif
#ifdef _WIN32
    // Its static constructors ask GL for its strings before main (on Linux
    // the loader's context is current by then): the loader's window opened
    // and its context made current on this thread now.
    extern void startSDL(void);
    extern int makeSDLCurrent(void *window, void *context);
    extern void *getSDLWindow(void);
    extern void *getSDLContext(void);
    if (!getSDLWindow())
        startSDL();
    if (getSDLWindow())
        makeSDLCurrent(getSDLWindow(), getSDLContext());
#endif
    namcoEs1AlignImports();
    return 0;
}
