#if defined(_WIN32) || defined(__MINGW32__)
#include <cstdlib>

#include <filesystem>
#include <winsock2.h>
#include <windows.h>
#include <psapi.h>
#include <libgen.h>

#include "glad/gl.h"
#include "elfLoader/cppBridge.hpp"
#include "elfLoader/alsa2sdlBridge.hpp"
#include "elfLoader/segaapiBridge.hpp"
#include "elfLoader/gccBridge.hpp"
#include "elfLoader/ipcBridge.hpp"
#include "elfLoader/elfLoader.hpp"
#include "elfLoader/filesystemBridge.hpp"
#include "elfLoader/libcBridge.hpp"
#include "elfLoader/gccBridge.hpp"
#include "elfLoader/graphicsBridge.hpp"
#include "elfLoader/pthreadBridge.hpp"
#include "elfLoader/rtBridge.hpp"
#include "elfLoader/regexBridge.hpp"
#include "elfLoader/termiosBridge.hpp"
#include "elfLoader/networkBridge.hpp"
#include "elfLoader/mathBridge.hpp"
#include "elfLoader/hostLibsBridge.hpp"
#include "elfLoader/symbolResolver.hpp"
#include "elfLoader/pthread/pthreadEmu.hpp"
#include "loader/config/config.h"
extern "C"
{
#include "loader/config/gameData.h"
#include "loader/igs/igsGame.h"
}
extern "C"
{
#include "loader/config/iniParser.h"
}
#include "log/log.h"
#include "graphics/gpuVendor.h"
#include "init.h"
#include "patching/patch.h"
#include "input/sdlInput.h"
#include "mainShared.h"
#include "rawthrills/rawthrills.h"
extern "C"
{
#include "rawthrills/rtWinLaunch.h"
}
#include "freebsd/fbsdWin.h"

std::string g_absoluteElfPath;
uint32_t partialElfCrc = 0;

extern SDLControllers sdlJoysticks;

extern int gGrp;

// Deal or No Deal's parallel port panel (rawthrills/rtDond.c): 1 when the
// in/out is the panel's port (0x378..0x37a), else 0.
extern "C" int rtDondPortIo(int in, uint16_t port, uint32_t *eax);
extern "C" void llProfileStart(void); // (common/winProfile.c)
extern "C" void llFaultStack(uint32_t code, uint32_t eip, uint32_t esp);

namespace GsTls
{
    bool HandleFault(CONTEXT *ctx);
}

HMODULE hGlDLL = NULL;

LONG CALLBACK myVectoredHandler(PEXCEPTION_POINTERS ExceptionInfo)
{
    DWORD exceptionCode = ExceptionInfo->ExceptionRecord->ExceptionCode;
    PCONTEXT ctx = ExceptionInfo->ContextRecord;

    if (exceptionCode == EXCEPTION_ACCESS_VIOLATION || exceptionCode == EXCEPTION_PRIV_INSTRUCTION) {
        // The main ELF's own TLS block, %gs accesses (elfLoader/gsTls.cpp).
        if (GsTls::HandleFault(ctx))
            return EXCEPTION_CONTINUE_EXECUTION;
        // (not the port accesses emulated below: expected, and many)
        if (exceptionCode == EXCEPTION_ACCESS_VIOLATION)
            llFaultStack(exceptionCode, ctx->Eip, ctx->Esp);
        // A call through a null pointer: where it came from.
        if (ctx->Eip == 0 && !IsBadReadPtr((void *)(uintptr_t)ctx->Esp, 4))
        {
            uint32_t from = *(uint32_t *)(uintptr_t)ctx->Esp;
            HMODULE module = NULL;
            char name[MAX_PATH] = "?";
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (LPCSTR)(uintptr_t)from, &module))
                GetModuleFileNameA(module, name, sizeof(name));
            fprintf(stderr, "Call to address 0 from %#lx (%s+%#lx)\n", (unsigned long)from, name,
                    (unsigned long)(from - (uint32_t)(uintptr_t)module));
            if (getenv("LL_FAULT_STACK") && !IsBadReadPtr((void *)(uintptr_t)(from - 24), 32))
            {
                fprintf(stderr, "  code before it:");
                for (int i = -24; i < 8; i++)
                    fprintf(stderr, " %02x", ((uint8_t *)(uintptr_t)from)[i]);
                fprintf(stderr, "\n  stack:");
                for (int i = 0; i < 16 && !IsBadReadPtr((void *)(uintptr_t)(ctx->Esp + 4 * i), 4); i++)
                    fprintf(stderr, " %08x", ((uint32_t *)(uintptr_t)ctx->Esp)[i]);
                fprintf(stderr, "\n");
            }
            fflush(stderr);
        }
        uint8_t* pint = (uint8_t*)ctx->Eip;
        if (pint && !IsBadReadPtr(pint, 2)) {
            if (pint[0] == 0xCD && pint[1] == 0x80) {
                if (ctx->Eax == 0xE0) {
                    ctx->Eax = (DWORD)PthreadEmu::pthreadSelf();
                    ctx->Eip += 2;
                    return EXCEPTION_CONTINUE_EXECUTION;
                }
            }
            // Deal or No Deal's parallel port panel: in %dx,%al / out %al,%dx
            // (a privileged instruction) on 0x378..0x37a. One byte.
            else if ((pint[0] == 0xEC || pint[0] == 0xEE) &&
                     rtDondPortIo(pint[0] == 0xEC, (uint16_t)(ctx->Edx & 0xFFFF), (uint32_t *)&ctx->Eax)) {
                ctx->Eip += 1;
                return EXCEPTION_CONTINUE_EXECUTION;
            }
            // Any other port, as on Linux: writes dropped, reads all ones
            // (Deal or No Deal writes 0x78 to port 0xff at boot, its
            // dond_outp arguments swapped).
            else if (exceptionCode == EXCEPTION_PRIV_INSTRUCTION) {
                switch (pint[0]) {
                case 0xEE: case 0xEF: // out %al/%eax,(%dx)
                    ctx->Eip += 1;
                    return EXCEPTION_CONTINUE_EXECUTION;
                case 0xE6: case 0xE7: // out %al/%eax,$imm
                    ctx->Eip += 2;
                    return EXCEPTION_CONTINUE_EXECUTION;
                case 0xEC: // in (%dx),%al
                    ctx->Eax |= 0xff;
                    ctx->Eip += 1;
                    return EXCEPTION_CONTINUE_EXECUTION;
                // The dword and immediate forms (Orange County Choppers
                // Pinball's fan monitor scans the PCI configuration ports,
                // 0xcf8/0xcfc, for an SMBus controller): none there.
                case 0xED: // in (%dx),%eax
                    ctx->Eax = 0xffffffff;
                    ctx->Eip += 1;
                    return EXCEPTION_CONTINUE_EXECUTION;
                case 0xE4: // in $imm,%al
                    ctx->Eax |= 0xff;
                    ctx->Eip += 2;
                    return EXCEPTION_CONTINUE_EXECUTION;
                case 0xE5: // in $imm,%eax
                    ctx->Eax = 0xffffffff;
                    ctx->Eip += 2;
                    return EXCEPTION_CONTINUE_EXECUTION;
                case 0x66: // operand-size prefix: the word forms
                    switch (pint[1]) {
                    case 0xED: // in (%dx),%ax
                        ctx->Eax |= 0xffff;
                        ctx->Eip += 2;
                        return EXCEPTION_CONTINUE_EXECUTION;
                    case 0xEF: // out %ax,(%dx)
                        ctx->Eip += 2;
                        return EXCEPTION_CONTINUE_EXECUTION;
                    case 0xE5: // in $imm,%ax
                        ctx->Eax |= 0xffff;
                        ctx->Eip += 3;
                        return EXCEPTION_CONTINUE_EXECUTION;
                    case 0xE7: // out %ax,$imm
                        ctx->Eip += 3;
                        return EXCEPTION_CONTINUE_EXECUTION;
                    }
                    break;
                }
            }
        }
    }

    // Temporary: the Roxor (Tux Racer) Windows boot trace, unbuffered:
    // only on, with ROXOR_TRACE set (it writes a line per exception).
    if (getenv("ROXOR_TRACE"))
    {
        char buf[256];
        int n = snprintf(buf, sizeof(buf), "X%08lX %08lX %08lX %08lX\n",
                         exceptionCode, ctx->Eip, ctx->Esp, ctx->Ebp);
        // The faulting module (its name and the offset into it).
        HMODULE modules[512];
        DWORD cb = 0;
        if (EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &cb))
        {
            for (DWORD m = 0; m < cb; m += sizeof(modules[0]))
            {
                MODULEINFO mi;
                if (!GetModuleInformation(GetCurrentProcess(), modules[m], &mi, sizeof(mi)))
                    continue;
                if (ctx->Eip >= (DWORD)(uintptr_t)mi.lpBaseOfDll &&
                    ctx->Eip < (DWORD)(uintptr_t)(char *)mi.lpBaseOfDll + mi.SizeOfImage)
                {
                    char name[MAX_PATH];
                    if (GetModuleBaseNameA(GetCurrentProcess(), modules[m], name, sizeof(name)))
                        n += snprintf(buf + n, sizeof(buf) - (size_t)n, "%s +%lX\n", name,
                                      ctx->Eip - (DWORD)(uintptr_t)mi.lpBaseOfDll);
                    break;
                }
            }
        }
        FILE *f = fopen("roxor_trace.log", "a");
        if (f)
        {
            fwrite(buf, 1, (size_t)n, f);
            fclose(f);
        }
        if (getenv("ROXOR_PAUSE"))
        {
            static int paused;
            if (!paused)
            {
                paused = 1;
                Sleep(30000);
            }
        }
    }

    return EXCEPTION_CONTINUE_SEARCH;
}

namespace EpollBridge
{
void initBridges();
}

namespace MqBridge
{
void initBridges();
}

void initBridges()
{
    FileSystemBridge::initBridges();
    GraphicsBridge::initBridges();
    LibcBridge::initBridges();
    PthreadBridge::initBridges();
    TermiosBridge::initBridges();
    GccBridge::initBridges();
    NetworkBridge::initBridges();
    IpcBridge::initBridges();
    SegaApiBridge::initBridges();
    Alsa2SdlBridge::initBridges();
    RegexBridge::initBridges();
    MathBridge::initBridges();
    HostLibsBridge::initBridges();
    CppBridge::initLibstdcxxBridges();
    EpollBridge::initBridges();
    MqBridge::initBridges();
    // Last, so its popen/system win over the libc bridge's (see rtBridge.cpp).
    RtBridge::initBridges();
}

// [System] DEBUG_MSGS of the configuration (initConfig's file), read before
// initConfig, which only runs once the game is loaded.
static bool debugMessagesEnabled(const char *path)
{
    IniConfig *ini = iniLoad(path && path[0] ? path : "linuxloader.ini");
    const char *value = ini ? iniGetValue(ini, "System", "DEBUG_MSGS") : NULL;
    bool enabled = value && (_strnicmp(value, "true", 4) == 0 || atoi(value) > 0);
    if (ini)
        iniFree(ini);
    return enabled;
}

// The screen in its own pixels, as the 64-bit loader (win64/main64.c): the
// full screen size is the display mode's (config.c), and SDL 1.2 / SDL 2 games
// (SDL 3 does it itself) got a window of that size in a screen Windows'
// display scaling made smaller, its top left corner filling the screen
// (Aliens Armageddon on a 4K screen at 250%).
static void dpiAware()
{
    typedef BOOL(WINAPI * SetContext)(HANDLE);
    HMODULE user = GetModuleHandleA("user32.dll");
    SetContext set = user ? (SetContext)(void *)GetProcAddress(user, "SetProcessDpiAwarenessContext") : NULL;
    if (!set || !set((HANDLE)-4)) // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
        SetProcessDPIAware();
}

// A 64-bit game (Halo, Centipede, Nitro Trucks, Minecraft) is
// linuxloader64.exe's, beside this one: run with the same arguments, its
// exit code ours.
static bool is64BitElf(const char *path)
{
    unsigned char ident[5] = {0};
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    size_t n = fread(ident, 1, sizeof(ident), f);
    fclose(f);
    return n == sizeof(ident) && !memcmp(ident, "\177ELF\2", 5);
}

static void handOff64(int argc, char *argv[])
{
    const char *gameDir = ".", *name = NULL;
    char exe[MAX_PATH], path[MAX_PATH * 2], *slash;

    for (int i = 1; i < argc; i++)
        if ((!strcmp(argv[i], "-g") || !strcmp(argv[i], "--gamepath")) && i + 1 < argc)
            gameDir = argv[++i];
        else if ((!strcmp(argv[i], "-c") || !strcmp(argv[i], "--config")) && i + 1 < argc)
            i++;
        else if (argv[i][0] != '-' && !name)
            name = argv[i];
    // Marvel Contest of Champions: named by its Linux player, but run by
    // Unity's Windows one (rtWinLaunch.c).
    if (rtWinHasLauncher(gameDir))
        return;
    snprintf(path, sizeof(path), "%s\\%s", gameDir, name ? name : "game");
    if (!is64BitElf(path))
        return;
    if (!GetModuleFileNameA(NULL, exe, sizeof(exe)) || !(slash = strrchr(exe, '\\')))
        return;
    snprintf(slash + 1, sizeof(exe) - (size_t)(slash + 1 - exe), "linuxloader64.exe");

    // the command line as it came, after our own name
    const char *rest = GetCommandLineA();
    if (*rest == '"')
    {
        rest = strchr(rest + 1, '"');
        rest = rest ? rest + 1 : "";
    }
    else
        rest += strcspn(rest, " \t");
    std::string line = std::string("\"") + exe + "\"" + rest;
    STARTUPINFOA start = {};
    PROCESS_INFORMATION process = {};
    start.cb = sizeof(start);
    if (!CreateProcessA(exe, &line[0], NULL, NULL, TRUE, 0, NULL, NULL, &start, &process))
    {
        fprintf(stderr, "Could not start %s, a 64-bit game needs it.\n", exe);
        ExitProcess(EXIT_FAILURE);
    }
    DWORD code = EXIT_FAILURE;
    WaitForSingleObject(process.hProcess, INFINITE);
    GetExitCodeProcess(process.hProcess, &code);
    ExitProcess(code);
}

int main(int argc, char *argv[], char *envp[])
{
    handOff64(argc, argv);
    // Before any window or screen query.
    dpiAware();
    // No log unless [System] DEBUG_MSGS is set.
    logSetMinLevel(LOG_OFF);
    // A redirected stdout is block-buffered on Windows: LL_UNBUFFERED keeps
    // the log's tail when the game crashes or is killed.
    if (getenv("LL_UNBUFFERED"))
    {
        setvbuf(stdout, NULL, _IONBF, 0);
        setvbuf(stderr, NULL, _IONBF, 0);
    }
    // A full screen SDL 2 window stays up when another takes the focus
    // (Galaga Assault started from a task: minimized, never seen again).
    if (!getenv("SDL_VIDEO_MINIMIZE_ON_FOCUS_LOSS"))
    {
        _putenv("SDL_VIDEO_MINIMIZE_ON_FOCUS_LOSS=0");
        SetEnvironmentVariableA("SDL_VIDEO_MINIMIZE_ON_FOCUS_LOSS", "0");
    }

    char command[MAX_PATH_LENGTH] = {0};
    char originalDir[MAX_PATH_LENGTH] = {0};
    char gameELF[MAX_PATH_LENGTH] = {0};
    char libraryPath[MAX_PATH_LENGTH] = {0};
    char gamePath[MAX_PATH_LENGTH] = {0};

    log_info("Parsing arguments...\n");
    if (parseArgs(argc, argv, command, originalDir, gameELF, libraryPath) != PARSE_ARGS_SUCCESS)
        return EXIT_SUCCESS;
    if (debugMessagesEnabled(configPath))
        logSetMinLevel(LOG_DEBUG);
    // LL_TRACE: every bridged call the log traces (debugging).
    if (getenv("LL_TRACE"))
        logSetMinLevel(LOG_TRACE);

    char elfPath[MAX_PATH_LENGTH];
    char elfArgs[MAX_PATH_LENGTH] = "";

    char *spacePos = strchr(gameELF, ' ');
    if (spacePos != NULL)
    {
        size_t elfPathLen = spacePos - gameELF;
        strncpy(elfPath, gameELF, elfPathLen);
        elfPath[elfPathLen] = '\0';
        strcpy(elfArgs, spacePos + 1);
    }
    else
    {
        strcpy(elfPath, gameELF);
    }

    // Raw Thrills dumps that the loader cannot run as is (MotoGP's rebuilt
    // ELF: see rawthrills/rtLaunch.c) load from a patched copy, in the
    // loader's cache directory; their libraries stay in the original game
    // directory, which the search paths below must keep pointing to.
    char originalElfPath[MAX_PATH_LENGTH];
    strncpy(originalElfPath, elfPath, sizeof(originalElfPath) - 1);
    originalElfPath[sizeof(originalElfPath) - 1] = '\0';
    char patchedElfPath[MAX_PATH_LENGTH] = "";
    if (rtPrepareElfCopy(elfPath, patchedElfPath, sizeof(patchedElfPath), elfCrc) == 0)
        strncpy(elfPath, patchedElfPath, sizeof(elfPath) - 1);

    ElfLoader::PreReserveAddressSpace(elfPath);

    log_info("Initializing library search paths...\n");
    // The game's directory, as the path of its executable (the search
    // paths are the directory's, and its lib\ subdirectory's; the game
    // runs from its directory, so its executable's absolute path is the
    // current directory's).
    GetFullPathNameA(originalElfPath, MAX_PATH_LENGTH, gamePath, NULL);
    // readlink("/proc/self/exe"): the executable as a Linux path, from the
    // root of its drive (the current one: the game runs from its directory),
    // its separators '/' (Crazy Shoot's Unity player puts the current
    // directory before a path not starting with '/', and names its data
    // folder after the part past the last '/').
    g_absoluteElfPath = gamePath[0] && gamePath[1] == ':' ? gamePath + 2 : gamePath;
    for (char &c : g_absoluteElfPath)
        if (c == '\\')
            c = '/';
    SymbolResolver::GetInstance().InitSearchPaths(libraryPath, gamePath);

    // Install Exception Handler (BEFORE any C++ code runs)
    if (!AddVectoredExceptionHandler(1, myVectoredHandler))
        log_error("Failed to register MyVectoredHandler");

    log_info("Initializing bridges...\n");
    initBridges();

    if (!std::filesystem::exists("tmp"))
        std::filesystem::create_directory("tmp");
    if (!std::filesystem::exists("tmp\\segaboot"))
        std::filesystem::create_directory("tmp\\segaboot");

    // A FreeBSD game (Temple Run, Sea Wolf): its libraries' names first
    // (see freebsd/fbsdWin.h).
    if (fbsdWinIsFreebsdElf(elfPath))
        fbsdWinRegisterLibraries();

    log_info("Loading ELF file: %s\n", elfPath);
    ElfLoader loader;
    g_ElfMain = &loader;

    if (!loader.Load(elfPath))
    {
        log_fatal("Failed to load ELF file: %s", elfPath);
        return 1;
    }

    // ... and its imports that FreeBSD's ABI makes different, bound to the
    // shims.
    if (isFreebsdGame())
        fbsdWinBind(elfPath);

    uint8_t *baseAddr = (uint8_t *)loader.GetBaseAddress();
    if (baseAddr)
        partialElfCrc = getCrc32Mem(baseAddr + 10, 0x4000);
    // An IGS game the range does not name (Percussion Master 2008, Rock
    // Fever 5): its table knows the file's checksum too.
    if (!getGameData(partialElfCrc))
    {
        const IgsGame *igs = igsGetGameByFileCrc(elfCrc);
        if (igs)
            partialElfCrc = igs->crc32;
    }

    initConfig(configPath);

    if (false) // Removed for PH as the game is fixed now.
    {
        SymbolResolver::GetInstance().AddDllSearchSubPath("zink");
        SetEnvironmentVariableA("GALLIUM_DRIVER", "zink");
        std::string zinkGlPath = SymbolResolver::GetInstance().GetDllSearchBase() + "\\zink\\opengl32.dll";
        hGlDLL = LoadLibraryA(zinkGlPath.c_str());
    }
    else
    {
        hGlDLL = LoadLibraryA("opengl32.dll");
    }

    if (!hGlDLL)
    {
        printf("Failed to load OpenGL!\n");
        return -1;
    }

    log_debug("Initializing main...");
    initMain(configPath, controlsPath);

    // The Raw Thrills games taking their video mode on the command line
    // (sizeArgument, as rtPrepareCommand gives it on Linux): the window's.
    char sizeArgument[64];
    if (rtSizeArgument(elfCrc, getConfig()->width, getConfig()->height, sizeArgument, sizeof(sizeArgument)) &&
        strlen(elfArgs) + strlen(sizeArgument) + 2 < sizeof(elfArgs))
    {
        if (elfArgs[0])
            strcat(elfArgs, " ");
        strcat(elfArgs, sizeArgument);
    }

    // Raw Thrills main threads want the room the Linux launcher gives them
    // (64 MB, see rawthrills/rtLaunch.c): the 8 MB default is not enough
    // for all of them.
    if (rtCurrentGame())
        ElfLoader::SetMainStackSize(64u << 20);

    int final_argc = 0;
    char *final_argv_arr[10];

    final_argv_arr[final_argc++] = elfPath;

    if (strlen(elfArgs) > 0)
    {
        char *token = strtok(elfArgs, " ");
        while (token != NULL && final_argc < 9)
        {
            final_argv_arr[final_argc++] = token;
            token = strtok(NULL, " ");
        }
    }
    final_argv_arr[final_argc] = NULL;
    for (int i = 1; i < final_argc; i++)
        log_info("Game argument %d: %s", i, final_argv_arr[i]);

    llProfileStart(); // LL_PROFILE=<seconds> (common/winProfile.c)
    if (!loader.Execute(final_argc, final_argv_arr, envp))
    {
        log_error("Failed to execute ELF file.");
        return 1;
    }

    log_info("ELF Execution Finished");
    return 0;
}

// The game's GL library (opengl32.dll, or its stand-in), for the code that
// resolves the GL entry points as the games get them (rawthrills/rtFrame.c).
extern "C" HMODULE rtGlDll(void)
{
    return hGlDLL;
}

#endif