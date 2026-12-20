// Raw Thrills Unity Windows runtime shared by Nerf Arcade (64-bit Unity
// 2018.2.21f1) and Superbikes 3 (32-bit Unity 2018.4.3f1). Each uses its
// dump's Windows player, this library as the cabinet plugins, and the
// matching UnityGame module and Windows input backend.
//
// unityLauncher.c loads nerfwin.dll or sb3win.dll before UnityMain. Mono's
// plugin maps, cabinet paths, locale and commands are hooked here. Nerf
// uses Unity audio; Superbikes also remaps FMOD's Linux output selection.
// The dump's BepInEx/Doorstop plugins stay disabled.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "MinHook.h"
#include "../unity.h"
#include "../../../config/iniParser.h"
#include "../../../input/tcpInput.h"
#define UNITY_WIN_DIR_IMPL
#include "unityWinDir.h"
#ifdef UNITY_WIN_NERF
#include <glad/gl.h>
#include "../../../graphics/borderFrame.h"
#include "../../../common/sindenGuns.h"
#endif

#ifdef UNITY_WIN_NERF
extern const UnityGame nerfGame;
const UnityGame *unityGame = &nerfGame;
#define WIN_PLUGIN "nerfwin.dll"
#define WIN_LOG "nerfwin.log"
#define WIN_ENTRY nerfWinMain
#else
extern const UnityGame sb3Game;
const UnityGame *unityGame = &sb3Game;
#define WIN_PLUGIN "sb3win.dll"
#define WIN_LOG "sb3win.log"
#define WIN_ENTRY sb3WinMain
#endif
void *unityMonoHandle;
static IniConfig *ini;
// The loader's --controls (wheelSetup.c): none, controls.ini in the game's
// folder.
char *controlsPath;
static char gameDir[MAX_PATH], selfPath[MAX_PATH];

// The settings parser's log (iniParser.c), the wheel's (wheelSetup.c) and
// the force feedback's (evdevFfb.c): ours.
int logGeneric(int level, const char *file, int line, const char *message, ...)
{
    va_list ap;
    (void)level; (void)file; (void)line;
    va_start(ap, message);
    vfprintf(stderr, message, ap);
    va_end(ap);
    fputc('\n', stderr);
    return 0;
}

const char *unityIniValue(const char *section, const char *key)
{
    const char *v = ini ? iniGetValue(ini, section, key) : NULL;
    return v && *v ? v : NULL;
}

int unityIniInt(const char *section, const char *key, int def)
{
    const char *v = unityIniValue(section, key);
    if (!v)
        return def;
    if (!_stricmp(v, "true"))
        return 1;
    if (!_stricmp(v, "false"))
        return 0;
    return atoi(v);
}

// The cabinet's system files, kept in LocalData\system (as unityRt.c's).
static const struct
{
    const char *path, *local;
} cabinetFiles[] = {
    {"/etc/udev/rules.d/10-usb-automount.rules", "LocalData/system/10-usb-automount.rules"},
    {"/pm/FlushBuffers.sh", "LocalData/system/FlushBuffers.sh"},
};

const char *unityCabinetFile(const char *path)
{
    for (size_t i = 0; i < sizeof(cabinetFiles) / sizeof(cabinetFiles[0]); i++)
        if (!strcmp(path, cabinetFiles[i].path))
            return cabinetFiles[i].local;
    return NULL;
}

int unityWinFocused(void)
{
    DWORD pid = 0;
    HWND w = GetForegroundWindow();
    return w && GetWindowThreadProcessId(w, &pid) && pid == GetCurrentProcessId();
}

// ---------------------------------------------------------------------------
// Mono.

#define MONO_DLL "MonoBleedingEdge\\EmbedRuntime\\mono-2.0-bdwgc.dll"

static const char *const plugins[] = {"rio", "librio", "RIO2", "libRIO2", "UnityNatives", "libUnityNatives",
                                      "hasp_linux_23557", "libhasp_linux_23557", "hasp_linux_23714", "libhasp_linux_23714", "wheel", "libwheel",
                                      "WebCamCV", "libWebCamCV"};

static void (*dllmapInsert)(void *, const char *, const char *, const char *, const char *);
static void *(*realJitInitVersion)(const char *, const char *);

// Once Mono is up: the plugins' names mapped to this library.
static void *jitInitVersion(const char *domain, const char *version)
{
    void *d = realJitInitVersion(domain, version);
    for (size_t i = 0; i < sizeof(plugins) / sizeof(plugins[0]); i++)
        dllmapInsert(NULL, plugins[i], NULL, selfPath, NULL);
    // The Linux build's libc calls (Sys_Linux): its system().
    dllmapInsert(NULL, "libc", "system", selfPath, "sb3LibcSystem");
    dllmapInsert(NULL, "libc", NULL, selfPath, NULL);
    unityLog("Mono %s up: the game's plugins are %s\n", version ? version : "", WIN_PLUGIN);
    return d;
}

static int hookMono(void)
{
    char path[MAX_PATH];
    HMODULE mono;
    void *init;
    snprintf(path, sizeof(path), "%s\\%s", gameDir, MONO_DLL);
    if (!(mono = LoadLibraryA(path)))
    {
        unityLog("cannot load %s (error %lu)\n", path, GetLastError());
        return 0;
    }
    unityMonoHandle = mono;
    init = (void *)GetProcAddress(mono, "mono_jit_init_version");
    *(void **)&dllmapInsert = (void *)GetProcAddress(mono, "mono_dllmap_insert");
    if (!init || !dllmapInsert || MH_CreateHook(init, (void *)jitInitVersion, (void **)&realJitInitVersion))
    {
        unityLog("Mono's entry points not found or not hooked\n");
        return 0;
    }
    return 1;
}

// FMOD: the game's code is its Linux build's, which asks FMOD for a Linux
// output (ALSA, PulseAudio) the Windows fmod.dll has not: ERR_PLUGIN_MISSING,
// no sound, and its sound code throwing every frame. Those are FMOD's
// autodetected output (WASAPI) instead.
enum
{
    FMOD_OUTPUTTYPE_AUTODETECT = 0,
    FMOD_OUTPUTTYPE_PULSEAUDIO = 10,
    FMOD_OUTPUTTYPE_ALSA = 11,
};

static int(__stdcall *realFmodSetOutput)(void *, int);

static int __stdcall fmodSetOutput(void *system, int type)
{
    if (type == FMOD_OUTPUTTYPE_PULSEAUDIO || type == FMOD_OUTPUTTYPE_ALSA)
    {
        unityLog("FMOD: output %d is Linux's, autodetected instead\n", type);
        type = FMOD_OUTPUTTYPE_AUTODETECT;
    }
    return realFmodSetOutput(system, type);
}

static void hookFmod(void)
{
    char path[MAX_PATH];
    HMODULE fmod;
    void *fn;
    snprintf(path, sizeof(path), "%s\\fnfmega_Data\\Plugins\\x86\\fmod.dll", gameDir);
    if (!(fmod = LoadLibraryA(path)) ||
        (!(fn = (void *)GetProcAddress(fmod, "_FMOD5_System_SetOutput@8")) &&
         !(fn = (void *)GetProcAddress(fmod, "FMOD5_System_SetOutput"))) ||
        MH_CreateHook(fn, (void *)fmodSetOutput, (void **)&realFmodSetOutput))
        unityLog("FMOD's output not hooked (%s): the game may have no sound\n", path);
}

// The locale: the game parses its numbers with the current culture's
// (Single.Parse of "0.5" in RTLocalization.LoadTranslations), which Mono
// takes from the user's: a French Windows broke its start (FormatException,
// GameCtrl.Start cut short, its RIO2 left without its inputs). As on the
// cabinet, en-US.
static LCID WINAPI userLcid(void)
{
    return MAKELCID(MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), SORT_DEFAULT);
}

static LANGID WINAPI userLangId(void)
{
    return MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US);
}

static int WINAPI userLocaleName(LPWSTR name, int size)
{
    static const wchar_t enUs[] = L"en-US";
    if (!name || size < (int)(sizeof(enUs) / sizeof(enUs[0])))
        return size ? 0 : (int)(sizeof(enUs) / sizeof(enUs[0]));
    wcscpy(name, enUs);
    return (int)(sizeof(enUs) / sizeof(enUs[0]));
}

static void hookLocale(void)
{
    HMODULE k = GetModuleHandleA("kernel32.dll");
    static const struct
    {
        const char *name;
        void *hook;
    } hooks[] = {
        {"GetUserDefaultLCID", (void *)userLcid},
        {"GetSystemDefaultLCID", (void *)userLcid},
        {"GetThreadLocale", (void *)userLcid},
        {"GetUserDefaultLangID", (void *)userLangId},
        {"GetUserDefaultUILanguage", (void *)userLangId},
        {"GetUserDefaultLocaleName", (void *)userLocaleName},
    };
    for (size_t i = 0; i < sizeof(hooks) / sizeof(hooks[0]); i++)
    {
        void *fn = (void *)GetProcAddress(k, hooks[i].name), *real;
        if (!fn || MH_CreateHook(fn, hooks[i].hook, &real))
            unityLog("%s not hooked: the game may parse numbers in the user's locale\n", hooks[i].name);
    }
}

// ---------------------------------------------------------------------------
// The cabinet's paths: Mono turns "/pm/..." into the current drive's root
// ("G:\pm\..."), long paths into "\\?\G:\pm\...": the game's own mapping
// (UnityGame.mapPath), then the cabinet's files, relative to the game's
// folder.

static const wchar_t *mapPath(const wchar_t *path, wchar_t *buf, size_t size)
{
    char unixPath[MAX_PATH], *u = unixPath;
    const wchar_t *p = path;
    const char *mapped;
    if (!p)
        return path;
    if (!wcsncmp(p, L"\\\\?\\", 4))
        p += 4;
    if (p[0] && p[1] == L':')
        p += 2;
    if (p[0] != L'\\' && p[0] != L'/')
        return path;
    for (; *p && u < unixPath + sizeof(unixPath) - 1; p++)
        *u++ = *p == L'\\' ? '/' : (char)*p;
    *u = 0;
    if (strncmp(unixPath, "/pm", 3) && strncmp(unixPath, "/etc/udev", 9))
        return path;
    mapped = unityGame->mapPath ? unityGame->mapPath(unixPath) : unixPath;
    if (mapped == unixPath || !strcmp(mapped, unixPath))
    {
        const char *file = unityCabinetFile(unixPath);
        if (!file)
            return path;
        mapped = file;
    }
    swprintf(buf, size, L"%hs\\%hs", gameDir, mapped);
    for (wchar_t *c = buf; *c; c++)
        if (*c == L'/')
            *c = L'\\';
    if (getenv("SB3_TRACE_FILES"))
        unityLog("path %ls -> %ls\n", path, buf);
    return buf;
}

#define MAPPED(p, b) mapPath(p, b, sizeof(b) / sizeof(b[0]))

static HANDLE(WINAPI *realCreateFileW)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static HANDLE WINAPI hookCreateFileW(LPCWSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t)
{
    wchar_t b[MAX_PATH * 2];
    return realCreateFileW(MAPPED(p, b), a, s, sa, c, f, t);
}

static BOOL(WINAPI *realCreateDirectoryW)(LPCWSTR, LPSECURITY_ATTRIBUTES);
static BOOL WINAPI hookCreateDirectoryW(LPCWSTR p, LPSECURITY_ATTRIBUTES sa)
{
    wchar_t b[MAX_PATH * 2];
    return realCreateDirectoryW(MAPPED(p, b), sa);
}

static BOOL(WINAPI *realRemoveDirectoryW)(LPCWSTR);
static BOOL WINAPI hookRemoveDirectoryW(LPCWSTR p)
{
    wchar_t b[MAX_PATH * 2];
    return realRemoveDirectoryW(MAPPED(p, b));
}

static BOOL(WINAPI *realDeleteFileW)(LPCWSTR);
static BOOL WINAPI hookDeleteFileW(LPCWSTR p)
{
    wchar_t b[MAX_PATH * 2];
    return realDeleteFileW(MAPPED(p, b));
}

static DWORD(WINAPI *realGetFileAttributesW)(LPCWSTR);
static DWORD WINAPI hookGetFileAttributesW(LPCWSTR p)
{
    wchar_t b[MAX_PATH * 2];
    return realGetFileAttributesW(MAPPED(p, b));
}

static BOOL(WINAPI *realGetFileAttributesExW)(LPCWSTR, GET_FILEEX_INFO_LEVELS, LPVOID);
static BOOL WINAPI hookGetFileAttributesExW(LPCWSTR p, GET_FILEEX_INFO_LEVELS l, LPVOID i)
{
    wchar_t b[MAX_PATH * 2];
    return realGetFileAttributesExW(MAPPED(p, b), l, i);
}

static HANDLE(WINAPI *realFindFirstFileExW)(LPCWSTR, FINDEX_INFO_LEVELS, LPVOID, FINDEX_SEARCH_OPS, LPVOID, DWORD);
static HANDLE WINAPI hookFindFirstFileExW(LPCWSTR p, FINDEX_INFO_LEVELS l, LPVOID d, FINDEX_SEARCH_OPS o, LPVOID f, DWORD x)
{
    wchar_t b[MAX_PATH * 2];
    return realFindFirstFileExW(MAPPED(p, b), l, d, o, f, x);
}

static BOOL(WINAPI *realMoveFileExW)(LPCWSTR, LPCWSTR, DWORD);
static BOOL WINAPI hookMoveFileExW(LPCWSTR a, LPCWSTR z, DWORD f)
{
    wchar_t b1[MAX_PATH * 2], b2[MAX_PATH * 2];
    return realMoveFileExW(MAPPED(a, b1), MAPPED(z, b2), f);
}

static void hookPaths(void)
{
    HMODULE k = GetModuleHandleA("kernel32.dll");
    static const struct
    {
        const char *name;
        void *hook, **real;
    } hooks[] = {
        {"CreateFileW", (void *)hookCreateFileW, (void **)&realCreateFileW},
        {"CreateDirectoryW", (void *)hookCreateDirectoryW, (void **)&realCreateDirectoryW},
        {"RemoveDirectoryW", (void *)hookRemoveDirectoryW, (void **)&realRemoveDirectoryW},
        {"DeleteFileW", (void *)hookDeleteFileW, (void **)&realDeleteFileW},
        {"GetFileAttributesW", (void *)hookGetFileAttributesW, (void **)&realGetFileAttributesW},
        {"GetFileAttributesExW", (void *)hookGetFileAttributesExW, (void **)&realGetFileAttributesExW},
        {"FindFirstFileExW", (void *)hookFindFirstFileExW, (void **)&realFindFirstFileExW},
        {"MoveFileExW", (void *)hookMoveFileExW, (void **)&realMoveFileExW},
    };
    for (size_t i = 0; i < sizeof(hooks) / sizeof(hooks[0]); i++)
    {
        void *fn = (void *)GetProcAddress(k, hooks[i].name);
        if (!fn || MH_CreateHook(fn, hooks[i].hook, hooks[i].real))
            unityLog("%s not hooked: the cabinet's paths are not mapped there\n", hooks[i].name);
    }
}

// ---------------------------------------------------------------------------
// The cabinet's commands (Process.Start): one Windows cannot find, named
// without an extension, runs as a command that does nothing and succeeds;
// reboot, shutdown and poweroff end the game.

static BOOL(WINAPI *realCreateProcessW)(LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD,
                                       LPVOID, LPCWSTR, LPSTARTUPINFOW, LPPROCESS_INFORMATION);

static void programName(LPCWSTR app, LPCWSTR cmd, wchar_t *out, size_t size)
{
    const wchar_t *p = app ? app : cmd, *end, *base;
    *out = 0;
    if (!p)
        return;
    while (*p == L' ')
        p++;
    if (!app && *p == L'"')
        for (end = ++p; *end && *end != L'"'; end++)
            ;
    else
        for (end = p; *end && (app || *end != L' '); end++)
            ;
    for (base = end; base > p && base[-1] != L'\\' && base[-1] != L'/'; base--)
        ;
    swprintf(out, size, L"%.*ls", (int)(end - base), base);
}

static BOOL WINAPI hookCreateProcessW(LPCWSTR app, LPWSTR cmd, LPSECURITY_ATTRIBUTES pa, LPSECURITY_ATTRIBUTES ta,
                                      BOOL inherit, DWORD flags, LPVOID env, LPCWSTR dir, LPSTARTUPINFOW si,
                                      LPPROCESS_INFORMATION pi)
{
    wchar_t name[MAX_PATH], nothing[MAX_PATH + 32];
    DWORD e;
    BOOL ok;
    programName(app, cmd, name, sizeof(name) / sizeof(name[0]));
    if (!_wcsicmp(name, L"reboot") || !_wcsicmp(name, L"shutdown") || !_wcsicmp(name, L"poweroff"))
    {
        unityLog("%ls: the game ends\n", name);
        fflush(stderr);
        TerminateProcess(GetCurrentProcess(), 0);
    }
    if ((ok = realCreateProcessW(app, cmd, pa, ta, inherit, flags, env, dir, si, pi)))
        return ok;
    e = GetLastError();
    if ((e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND) || !*name || wcschr(name, L'.'))
    {
        SetLastError(e);
        return ok;
    }
    unityLog("not run: %ls (a cabinet command)\n", name);
    GetSystemDirectoryW(nothing, MAX_PATH);
    wcscat(nothing, L"\\cmd.exe");
    {
        wchar_t line[] = L"cmd.exe /c exit 0";
        return realCreateProcessW(nothing, line, pa, ta, FALSE, flags | CREATE_NO_WINDOW, NULL, NULL, si, pi);
    }
}

static void hookProcesses(void)
{
    void *fn = (void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "CreateProcessW");
    if (!fn || MH_CreateHook(fn, (void *)hookCreateProcessW, (void **)&realCreateProcessW))
        unityLog("CreateProcessW not hooked: the cabinet's commands fail\n");
}

// ---------------------------------------------------------------------------
// The dongle and the rest of libUnityNatives (as unityRt.c's): Superbikes 3
// reads a version up to 2, cabinet type 1 (the standard cabinet) and a
// color; what it writes is kept in LocalData\system\dongle.

#define EXPORT __declspec(dllexport)
#define DONGLE_FILE "LocalData/system/dongle"

static struct
{
    int32_t lifetimeCoins;
    int32_t serial;
    uint8_t country, cabType, cabTemplate;
    uint8_t cabColor;
    int32_t version;
} dongle = {0, 12345, 0, 0, 1, 1, 0};

static void dongleLoad(void)
{
    FILE *f = fopen(DONGLE_FILE, "rb");
    const char *t = getenv("NERF_CAB_TEMPLATE");
    dongle.cabType = unityGame->dongleCabType;
    if (f)
    {
        if (fread(&dongle, 1, sizeof(dongle), f) < offsetof(__typeof__(dongle), cabColor))
            unityLog("%s: short read\n", DONGLE_FILE);
        fclose(f);
    }
    if (t && *t)
        dongle.cabTemplate = (uint8_t)atoi(t);
}

static int dongleSave(void)
{
    FILE *f = fopen(DONGLE_FILE, "wb");
    if (f)
    {
        fwrite(&dongle, sizeof(dongle), 1, f);
        fclose(f);
    }
    return 0;
}

typedef void *Delegate;
EXPORT void SetHaspLoginDelegate(Delegate d) { (void)d; }
EXPORT void SetHaspLogoutDelegate(Delegate d) { (void)d; }
EXPORT void SetHaspReadDelegate(Delegate d) { (void)d; }
EXPORT void SetHaspWriteDelegate(Delegate d) { (void)d; }
EXPORT int HaspLogin(int feature, int *handle) { (void)feature; *handle = 1; return 0; }
EXPORT int HaspLogout(int handle) { (void)handle; return 0; }
EXPORT int HaspReadDongleVersion(int h, int *v) { (void)h; *v = dongle.version; return 0; }
EXPORT int HaspReadLifetimeCoinCount(int h, int *v) { (void)h; *v = dongle.lifetimeCoins; return 0; }
EXPORT int HaspReadCountryCode(int h, uint8_t *v) { (void)h; *v = dongle.country; return 0; }
EXPORT int HaspReadCabType(int h, uint8_t *v) { (void)h; *v = dongle.cabType; return 0; }
EXPORT int HaspReadCabTemplate(int h, uint8_t *v) { (void)h; *v = dongle.cabTemplate; return 0; }
EXPORT int HaspReadCabSerialNum(int h, int *v) { (void)h; *v = dongle.serial; return 0; }
EXPORT int HaspReadCabColor(int h, uint8_t *v) { (void)h; *v = dongle.cabColor; return 0; }
EXPORT int HaspWriteLifetimeCoinCount(int h, int *v) { (void)h; dongle.lifetimeCoins = *v; return dongleSave(); }
EXPORT int HaspWriteCountryCode(int h, uint8_t *v) { (void)h; dongle.country = *v; return dongleSave(); }
EXPORT int HaspWriteCabType(int h, uint8_t *v) { (void)h; dongle.cabType = *v; return dongleSave(); }
EXPORT int HaspWriteCabTemplate(int h, uint8_t *v) { (void)h; dongle.cabTemplate = *v; return dongleSave(); }
EXPORT int HaspWriteCabSerialNum(int h, int *v) { (void)h; dongle.serial = *v; return dongleSave(); }
EXPORT int HaspWriteCabColor(int h, uint8_t *v) { (void)h; dongle.cabColor = *v; return dongleSave(); }
EXPORT int HaspWriteDongleVersion(int h, int *v) { (void)h; dongle.version = *v; return dongleSave(); }

// The HASP library itself: only called with dummy arguments, to marshal the
// delegates' entry points.
EXPORT int hasp_login_scope(int feature, const char *scope, const char *vendor, int *handle)
{
    (void)feature; (void)scope; (void)vendor;
    if (handle)
        *handle = 1;
    return 0;
}
EXPORT int hasp_login(int feature, const char *vendor, int *handle) { return hasp_login_scope(feature, NULL, vendor, handle); }
EXPORT int hasp_logout(int handle) { (void)handle; return 0; }
EXPORT int hasp_read(int h, unsigned file, int off, int len, void *buf) { (void)h; (void)file; (void)off; (void)len; (void)buf; return 0; }
EXPORT int hasp_write(int h, unsigned file, int off, int len, void *buf) { (void)h; (void)file; (void)off; (void)len; (void)buf; return 0; }

EXPORT void ReadTicketsOwed(int *p1, int *p2) { *p1 = 0; *p2 = 0; }
EXPORT void WriteTicketsOwed(int p1, int p2) { (void)p1; (void)p2; }
EXPORT int ReadCoinAuditsFromFile(void *audits) { (void)audits; return 0; }
EXPORT void WriteCoinAuditsToFile(void *audits) { (void)audits; }
EXPORT void GetRIOKeys(void *pub, void *priv) { (void)pub; (void)priv; }
EXPORT void GetPeriodicRebootInfo(float *rebootTime, float *rebootDelay)
{
    *rebootTime = 1e12f;
    *rebootDelay = 4.f;
}

// The Linux build's system() (Sys_Linux.SystemCall_Blocking: sync after
// the audits, the cabinet's scripts): nothing to run on Windows, success.
EXPORT int sb3LibcSystem(const char *command)
{
    unityLog("not run: %s\n", command ? command : "(null)");
    return 0;
}

// ---------------------------------------------------------------------------
#ifdef UNITY_WIN_NERF
// The light gun border ([Display] BORDER_ENABLED, WHITE_BORDER_PERCENTAGE,
// BLACK_BORDER_PERCENTAGE, as linuxloader.exe's): drawn around each frame
// on Unity's GL thread just before it is presented (gdi32's SwapBuffers),
// with the loader's border code, as on Linux (unityVideo.c).

static struct
{
    int enabled;
    float white, black;
} border;
static BOOL(WINAPI *realSwapBuffers)(HDC);

static void *glProc(const char *name)
{
    static HMODULE gl;
    void *p = (void *)wglGetProcAddress(name);
    if ((uintptr_t)p <= 3 || p == (void *)-1)
    {
        if (!gl)
            gl = LoadLibraryA("opengl32.dll");
        p = (void *)GetProcAddress(gl, name);
    }
    return p;
}

static BOOL WINAPI swapBuffers(HDC dc)
{
    static int glLoaded;
    HWND w = WindowFromDC(dc);
    RECT r;
    int bordered = 0;
    if (!glLoaded)
    {
        glLoaded = wglGetCurrentContext() && gladLoadGL((GLADloadfunc)glProc) ? 1 : -1;
        if (glLoaded < 0)
            unityLog("cannot load the GL entry points: no gun border\n");
    }
    if (glLoaded > 0 && w && GetClientRect(w, &r) && r.right > 0 && r.bottom > 0)
    {
        static LONG loggedW, loggedH;
        if (r.right != loggedW || r.bottom != loggedH)
        {
            loggedW = r.right;
            loggedH = r.bottom;
            unityLog("gun border around the %ldx%ld window\n", r.right, r.bottom);
        }
        borderFrameBegin((int)r.right, (int)r.bottom, 1, border.white, border.black);
        bordered = 1;
    }
    BOOL ok = realSwapBuffers(dc);
    if (bordered)
        borderFrameEnd();
    return ok;
}

static void hookBorder(void)
{
    const char *v;
    HMODULE gdi;
    void *swap;
    // AUTO, or not set: only when a Sinden gun is plugged.
    v = unityIniValue("Display", "BORDER_ENABLED");
    if (!v || !_stricmp(v, "auto"))
    {
        int guns = sindenGunsPlugged();
        border.enabled = guns > 0;
        unityLog("BORDER_ENABLED = AUTO: %d Sinden gun mouse(s) plugged\n", guns);
    }
    else
        border.enabled = unityIniInt("Display", "BORDER_ENABLED", 0);
    border.white = ((v = unityIniValue("Display", "WHITE_BORDER_PERCENTAGE")) ? strtof(v, NULL) : 2.f) / 100.f;
    border.black = ((v = unityIniValue("Display", "BLACK_BORDER_PERCENTAGE")) ? strtof(v, NULL) : 0.f) / 100.f;
    if (!border.enabled)
        return;
    gdi = LoadLibraryA("gdi32.dll");
    swap = gdi ? (void *)GetProcAddress(gdi, "SwapBuffers") : NULL;
    if (!swap || MH_CreateHook(swap, (void *)swapBuffers, (void **)&realSwapBuffers))
        unityLog("SwapBuffers not hooked: no gun border\n");
    else
        unityLog("gun border: white %.1f%%, black %.1f%%\n", border.white * 100.f, border.black * 100.f);
}
#endif

// Esc or Alt+F4 quits, while the game's window has the keyboard.
static DWORD WINAPI quitWatch(void *arg)
{
    (void)arg;
    for (;;)
    {
        Sleep(50);
        if (unityWinFocused() && ((GetAsyncKeyState(VK_ESCAPE) & 0x8000) ||
                                ((GetAsyncKeyState(VK_F4) & 0x8000) && (GetAsyncKeyState(VK_MENU) & 0x8000))))
        {
            unityLog("quit from the keyboard\n");
            fflush(stderr);
            TerminateProcess(GetCurrentProcess(), 0);
        }
    }
    return 0;
}

typedef int(WINAPI *UnityMainFn)(HINSTANCE, HINSTANCE, LPWSTR, int);

// The launcher's entry: args are its command line after the program's name
// ("-c <settings.ini>" first, the rest handed to Unity).
EXPORT int WIN_ENTRY(HINSTANCE instance, const wchar_t *args, int show)
{
    wchar_t unityArgs[4096], extra[512];
    char iniPath[MAX_PATH] = "", logPath[MAX_PATH];
    const wchar_t *rest = args ? args : L"";
    HMODULE player;
    UnityMainFn unityMain;
    int w, h, fs;

    unityWinGameDir(gameDir, sizeof(gameDir));
    GetModuleFileNameA(GetModuleHandleA(WIN_PLUGIN), selfPath, sizeof(selfPath));
    SetCurrentDirectoryA(gameDir);

    while (*rest == L' ')
        rest++;
    if (!wcsncmp(rest, L"-c ", 3))
    {
        const wchar_t *p = rest + 3, *end;
        wchar_t quote = 0;
        while (*p == L' ')
            p++;
        if (*p == L'"')
            quote = *p++;
        for (end = p; *end && (quote ? *end != quote : *end != L' '); end++)
            ;
        WideCharToMultiByte(CP_UTF8, 0, p, (int)(end - p), iniPath, sizeof(iniPath) - 1, NULL, NULL);
        iniPath[end - p < (int)sizeof(iniPath) ? end - p : (int)sizeof(iniPath) - 1] = 0;
        rest = *end ? end + 1 : end;
        if (quote && *rest)
            rest++;
    }
    if (!iniPath[0])
        snprintf(iniPath, sizeof(iniPath), "%s\\linuxloader.ini", gameDir);
    ini = iniLoad(iniPath);

    snprintf(logPath, sizeof(logPath), "%s\\%s", gameDir, WIN_LOG);
    freopen(logPath, "w", stderr);
    setvbuf(stderr, NULL, _IONBF, 0);
    unityLog("%s on Windows, settings %s%s\n", unityGame->name, iniPath, ini ? "" : " (none)");

    CreateDirectoryA("LocalData", NULL);
    CreateDirectoryA("LocalData\\system", NULL);
    for (size_t i = 0; i < sizeof(cabinetFiles) / sizeof(cabinetFiles[0]); i++)
    {
        FILE *f = fopen(cabinetFiles[i].local, "ab");
        if (f)
            fclose(f);
    }
    if (unityGame->init)
        unityGame->init();
    dongleLoad();

    // BepInEx's doorstop (winhttp.dll beside the game) stays out: it would
    // load the dump's JConfig plugin in place of these.
    SetEnvironmentVariableW(L"DOORSTOP_DISABLE", L"TRUE");
    if (MH_Initialize() || !hookMono())
    {
        MessageBoxA(NULL, "Unity's Windows Mono (MonoBleedingEdge) is missing beside the launcher.", unityGame->name,
                    MB_ICONERROR);
        return 1;
    }
#ifndef UNITY_WIN_NERF
    hookFmod();
#endif
    unityWinHookModuleName();
    hookLocale();
    hookPaths();
    hookProcesses();
#ifdef UNITY_WIN_NERF
    hookBorder();
#endif
    MH_EnableHook(MH_ALL_HOOKS);
    if (!tcpInputEnabled()) // the launcher quits
        CloseHandle(CreateThread(NULL, 0, quitWatch, NULL, 0, NULL));

    // Unity's command line: OpenGL Core at [Display]'s size.
    w = unityIniInt("Display", "WIDTH", 0);
    h = unityIniInt("Display", "HEIGHT", 0);
#ifdef UNITY_WIN_NERF
    // Nerf's reticle and shot ray assume the cabinet's 1920x1080 canvas.
    w = 1920;
    h = 1080;
#endif
    fs = unityIniInt("Display", "FULLSCREEN", 0) != 0;
    if (w <= 0 || h <= 0)
    {
        w = fs ? GetSystemMetrics(SM_CXSCREEN) : 1280;
        h = fs ? GetSystemMetrics(SM_CYSCREEN) : 720;
    }
    swprintf(extra, sizeof(extra) / sizeof(extra[0]),
             L"--doorstop-enabled false -force-glcore -screen-width %d -screen-height %d -screen-fullscreen %d "
             L"-logFile \"%hs\\unity.log\"",
             w, h, fs, gameDir);
    swprintf(unityArgs, sizeof(unityArgs) / sizeof(unityArgs[0]), L"%ls %ls", extra, rest);

    if (!(player = unityWinLoadPlayer()) ||
        !(unityMain = (UnityMainFn)(void *)GetProcAddress(player, "UnityMain")))
    {
        unityLog("cannot load UnityPlayer.dll (error %lu)\n", GetLastError());
        MessageBoxA(NULL, "UnityPlayer.dll is missing beside the launcher.", unityGame->name, MB_ICONERROR);
        return 1;
    }
    unityLog("Unity: %ls\n", unityArgs);
    return unityMain(instance, NULL, unityArgs, show);
}
