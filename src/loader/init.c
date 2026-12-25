#include "config/config.h"

#include "hardware/lindbergh/cardReader.h"
#include "hardware/lindbergh/baseBoard.h"
#include "hardware/lindbergh/driveBoard.h"
#include "hardware/lindbergh/eeprom.h"
#include "hardware/lindbergh/forceFeedback.h"
#include "graphics/fpsLimiter.h"
#include "graphics/gpuVendor.h"
#include "hardware/lindbergh/jvs.h"
#include "patching/patch.h"
#include "patching/patchResolution.h"
#include "hardware/lindbergh/rideBoard.h"
#include "graphics/sdlCalls.h"
#include "input/sdlInput.h"
#include "hardware/lindbergh/securityBoard.h"
#include "config/config.h"
#include "../minhook/include/MinHook.h"
#include "log/log.h"
#include "version.h"
#include "roxor/roxor.h"
#include "cecropia/cecropia.h"
#include "igs/igs.h"
#include "cosmodog/cosmodog.h"
#include "paokai/paokai.h"
#include "byoyoyo/byoyoyo.h"
#include "itech/itech.h"
#include "gaelco/gaelco.h"
#include "common/desktopInput.h"
#include "rawthrills/rawthrills.h"
#if defined(__linux__) || defined(_WIN32)
#include "namco/namcoEs1.h"
#include "namco/namcoN2.h"
#endif
#include "globalvr/gvr.h"
#include "teamplay/teamplay.h"
#include "freebsd/fbsdWin.h"

#if defined(__linux__)
#include "input/evdevInput.h"
#endif
#include "input/tcpInput.h"

uint32_t gId = 0;
int gGrp = -1;

int gWidth;
int gHeight;

extern FpsLimit fpsLimit;
extern SDLControllers sdlJoysticks;
extern char *configFolder;

#ifdef __linux__
Controllers controllers = {0};
#endif

#ifdef _WIN32
// The board's and the game's short waits (a millisecond or less) at their
// length, not at Windows' 15.6 ms tick: the timer at 1 ms, the game's usleep
// on a high resolution timer (IGS; the arcade PC systems: OCC Pinball ran at
// 3 fps on real Windows without, Wine's sleeps being precise).
static void preciseSleeps(void)
{
    extern int llPreciseSleeps;
    timeBeginPeriod(1);
    llPreciseSleeps = 1;
}
#endif

void initMain(char *configPath, char *controlsPath)
{
#ifdef __linux__
    configPath = getenv("LINUX_LOADER_CONFIG_PATH");
    if (configPath == NULL || configPath[0] == '\0')
        configPath = "";
    controlsPath = getenv("LINUX_LOADER_CONTROLS_PATH");
    if (controlsPath == NULL || controlsPath[0] == '\0')
        controlsPath = "";

#endif
    initConfig(configPath);


    gId = getConfig()->crc32;
    gGrp = getConfig()->gameGroup;
    gWidth = getConfig()->width;
    gHeight = getConfig()->height;

#if defined(_WIN32)
    // FreeBSD games (Temple Run, Sea Wolf) keep their own SDL window: none of
    // the Lindbergh hardware; their Coastal I/O boards are stood in for at
    // their serial bytes (src/freebsd/fbsdCoastal.c, fbsdCio.c), from the
    // desktop's keys and mouse and the gamepads.
    if (isFreebsdGame())
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n\n", fbsdWinGameName());
        desktopStartQuitWatch();
        return;
    }

    // Raw Thrills games use none of the Lindbergh hardware: the dongle, the
    // RIO I/O board and the sound device are emulated (see rawthrills.c).
    // Their window is their own SDL's or glut's.
    if (isRawThrillsGame())
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n", getGameName());
        printf("  GAME ID:     %s\n", getGameId());
        initJVS();
        tcpInputStart(0);
        desktopStartQuitWatch();
        if (rtInit() != 0)
            exit(1);
        printf("\n");
        return;
    }
    // Roxor games (Tux Racer) keep their own window too, the game's own
    // SDL's (a Windows DLL's, see roxor/roxor.c): none of the Lindbergh
    // hardware; their parallel port I/O board is the loader's (see
    // roxor/roxorIo.c), fed from the desktop.
    if (isRoxorGame())
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n", getGameName());
        printf("  GAME ID:     %s\n", getGameId());
        initJVS();
        tcpInputStart(0);
        desktopStartQuitWatch();
        // The board's functions are detoured (MinHook), as the Lindbergh
        // path's hooks below are.
        if (MH_Initialize() != MH_OK || roxorInit() != 0 || MH_EnableHook(MH_ALL_HOOKS) != MH_OK)
        {
            log_error("Roxor: cannot install the I/O board");
            exit(1);
        }
        // The boot trace, only with ROXOR_TRACE set.
        FILE *tf;
        if (getenv("ROXOR_TRACE") && (tf = fopen("roxor_trace.log", "a")))
        {
            fputc('M', tf); // hooks enabled, the game's main is next
            fclose(tf);
        }
        printf("\n");
        return;
    }

    // IGS games (the A36 board's: Hero of Robots) keep their own window and
    // none of the Lindbergh hardware, as on Linux: their board and devices
    // are the loader's (see igs/igs.c), their functions detoured (MinHook).
    if (isIgsGame())
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n", getGameName());
        printf("  GAME ID:     %s\n", getGameId());
        initJVS();
        tcpInputStart(0);
        desktopStartQuitWatch();
        preciseSleeps();
        if (MH_Initialize() != MH_OK || igsInit() != 0 || MH_EnableHook(MH_ALL_HOOKS) != MH_OK)
        {
            log_error("IGS: cannot install the cabinet's hardware");
            exit(1);
        }
        printf("\n");
        return;
    }

    // Paokai games (Go Go Strike) keep their own window (Allegro's X11 one,
    // the loader's X11 bridge's), none of the Lindbergh hardware, as on
    // Linux: their I/O card and trackball are the loader's (see
    // paokai/paokaiIo.c).
    if (isPaokaiGame())
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n", getGameName());
        printf("  GAME ID:     %s\n", getGameId());
        initJVS();
        tcpInputStart(0);
        desktopStartQuitWatch();
        preciseSleeps();
        if (MH_Initialize() != MH_OK || paokaiInit() != 0 || MH_EnableHook(MH_ALL_HOOKS) != MH_OK)
        {
            log_error("Paokai: cannot install the cabinet's hardware");
            exit(1);
        }
        printf("\n");
        return;
    }

    // Global VR games with their own window (America's Army: its SDL 1.2's,
    // the Windows DLL's), none of the Lindbergh hardware, as on Linux: their
    // I/O daemon is the loader's (see globalvr/gvrLink.c). Puck Off takes
    // the Lindbergh path below.
    if (isGvrGame() && gvrCurrentGame()->ownWindow)
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n", getGameName());
        printf("  GAME ID:     %s\n", getGameId());
        initJVS();
        tcpInputStart(0);
        desktopStartQuitWatch();
        preciseSleeps();
        if (gvrInit() != 0)
            exit(1);
        printf("\n");
        return;
    }

    // Cecropia games (The Act) keep their own window (their SDL 1.2's, the
    // Windows DLL's), none of the Lindbergh hardware, as on Linux: their
    // security board is answered, their buttons are the loader's (see
    // cecropia/cecropia.c).
    if (isCecropiaGame())
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n", getGameName());
        printf("  GAME ID:     %s\n", getGameId());
        initJVS();
        tcpInputStart(0);
        desktopStartQuitWatch();
        preciseSleeps();
        if (MH_Initialize() != MH_OK || cecropiaInit() != 0 || MH_EnableHook(MH_ALL_HOOKS) != MH_OK)
        {
            log_error("The Act: cannot install the cabinet's hardware");
            exit(1);
        }
        printf("\n");
        return;
    }

    // Byoyoyo games (Skycurser) keep their own window (GameMaker's X11 one,
    // the loader's X11 bridge's), none of the Lindbergh hardware, as on
    // Linux: the loader's input becomes their keys (see
    // byoyoyo/byoyoyoInput.c).
    if (isByoyoyoGame())
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n", getGameName());
        printf("  GAME ID:     %s\n", getGameId());
        initJVS();
        tcpInputStart(0);
        desktopStartQuitWatch();
        preciseSleeps();
        if (byoyoyoInit() != 0)
        {
            log_error("Byoyoyo: cannot install the cabinet's controls");
            exit(1);
        }
        printf("\n");
        return;
    }

    // IT games (Orange County Choppers Pinball) keep their own X window (the
    // loader's X11 bridge's), none of the Lindbergh hardware, as on Linux:
    // their I/O board and dongle are the loader's (see itech/itechIo.c),
    // their functions detoured (MinHook).
    if (isItechGame())
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n", getGameName());
        printf("  GAME ID:     %s\n", getGameId());
        initJVS();
        tcpInputStart(0);
        desktopStartQuitWatch();
        preciseSleeps();
        if (MH_Initialize() != MH_OK || itechInit() != 0 || MH_EnableHook(MH_ALL_HOOKS) != MH_OK)
        {
            log_error("IT: cannot install the cabinet's hardware");
            exit(1);
        }
        printf("\n");
        return;
    }

    // Namco ES1 and N2 games: none of the Lindbergh hardware, as on Linux.
    // Their JVS I/O board is the loader's (see namco/namcoEs1.c), fed from
    // the desktop; their window is theirs (the game's own SDL 1.2's, a
    // Windows DLL's) or the loader's (the N2's, see namco/namcoN2.c).
    if (isNamcoEs1Game())
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n", getGameName());
        printf("  GAME ID:     %s\n", getGameId());
        initJVS();
        tcpInputStart(0);
        if (namcoEs1Init() != 0)
            exit(1);
        printf("\n");
        return;
    }
    if (isNamcoN2Game())
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n", getGameName());
        printf("  GAME ID:     %s\n", getGameId());
        initJVS();
        tcpInputStart(0);
        if (namcoN2Init() != 0)
            exit(1);
        printf("\n");
        return;
    }
#endif

#ifdef __linux__
    // Raw Thrills games use none of the Lindbergh hardware. They also link
    // SDL 1.2, whose SDL_Init() & co. shadow SDL3's in the global scope, so
    // the SDL-based GPU detection below cannot run for them.
    if (isRawThrillsGame())
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n", getGameName());
        printf("  GAME ID:     %s\n", getGameId());
        // Evdev input fills the (emulated) JVS state; the Raw Thrills I/O
        // hooks feed it to the game's own input system.
        if (getConfig()->inputMode == 2)
        {
            initJVS();
            if (initEvdevControllers(&controllers) != 0)
                exit(1);
            for (int i = 0; i < controllers.count; i++)
                if (controllers.controller[i].inUse)
                    printf("  CONTROLLER:  %s\n", controllers.controller[i].name);
        }
        // TCP input: the launcher's sticks (the I/O hooks read them as the
        // desktop keys)
        if (tcpInputEnabled())
        {
            initJVS();
            tcpInputStart(0);
        }
        if (rtInit() != 0)
            exit(1);
        printf("\n");
        return;
    }

    // Namco ES1 games: none of the Lindbergh hardware either, and SDL 1.2
    // too. Their JVS I/O board is the loader's JVS emulation, on a serial
    // port (see namco/namcoEs1.c), fed from evdev or the desktop keys.
    if (isNamcoEs1Game())
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n", getGameName());
        printf("  GAME ID:     %s\n", getGameId());
        initJVS();
        tcpInputStart(0);
        if (getConfig()->inputMode == 2)
        {
            if (initEvdevControllers(&controllers) != 0)
                exit(1);
            for (int i = 0; i < controllers.count; i++)
                if (controllers.controller[i].inUse)
                    printf("  CONTROLLER:  %s\n", controllers.controller[i].name);
        }
        if (namcoEs1Init() != 0)
            exit(1);
        printf("\n");
        return;
    }

    // Namco N2 games: the same, with no X server on the cabinet: the window
    // is the loader's (see namco/namcoN2.c).
    if (isNamcoN2Game())
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n", getGameName());
        printf("  GAME ID:     %s\n", getGameId());
        initJVS();
        tcpInputStart(0);
        if (getConfig()->inputMode == 2)
        {
            if (initEvdevControllers(&controllers) != 0)
                exit(1);
            for (int i = 0; i < controllers.count; i++)
                if (controllers.controller[i].inUse)
                    printf("  CONTROLLER:  %s\n", controllers.controller[i].name);
        }
        if (namcoN2Init() != 0)
            exit(1);
        printf("\n");
        return;
    }

    // Global VR games keeping their own (SDL) window, America's Army: none
    // of the Lindbergh hardware; their I/O daemon is the loader's (see
    // globalvr/gvrLink.c), fed from evdev or the desktop.
    if (isGvrGame() && gvrCurrentGame()->ownWindow)
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n", getGameName());
        printf("  GAME ID:     %s\n", getGameId());
        initJVS();
        tcpInputStart(0);
        if (getConfig()->inputMode == 2)
        {
            if (initEvdevControllers(&controllers) != 0)
                exit(1);
            for (int i = 0; i < controllers.count; i++)
                if (controllers.controller[i].inUse)
                    printf("  CONTROLLER:  %s\n", controllers.controller[i].name);
        }
        desktopStartQuitWatch();
        if (gvrInit() != 0)
            exit(1);
        printf("\n");
        return;
    }

    // Roxor games (Tux Racer) keep their own SDL window too: none of the
    // Lindbergh hardware; their parallel port I/O board is the loader's (see
    // roxor/roxorIo.c), fed from evdev or the desktop.
    if (isRoxorGame())
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n", getGameName());
        printf("  GAME ID:     %s\n", getGameId());
        initJVS();
        tcpInputStart(0);
        if (getConfig()->inputMode == 2)
        {
            if (initEvdevControllers(&controllers) != 0)
                exit(1);
            for (int i = 0; i < controllers.count; i++)
                if (controllers.controller[i].inUse)
                    printf("  CONTROLLER:  %s\n", controllers.controller[i].name);
        }
        desktopStartQuitWatch();
        // The board's functions are detoured (MinHook), as the Lindbergh
        // path's hooks below are.
        if (MH_Initialize() != MH_OK || roxorInit() != 0 || MH_EnableHook(MH_ALL_HOOKS) != MH_OK)
        {
            log_error("Roxor: cannot install the I/O board");
            exit(1);
        }
        printf("\n");
        return;
    }

    // Cecropia games (The Act) keep their own SDL window too: none of the
    // Lindbergh hardware; their security board is the loader's, their knob
    // and button fed from evdev or a gamepad besides the desktop's (see
    // cecropia/cecropiaInput.c).
    if (isCecropiaGame())
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n", getGameName());
        printf("  GAME ID:     %s\n", getGameId());
        initJVS();
        tcpInputStart(0);
        if (getConfig()->inputMode == 2)
        {
            if (initEvdevControllers(&controllers) != 0)
                exit(1);
            for (int i = 0; i < controllers.count; i++)
                if (controllers.controller[i].inUse)
                    printf("  CONTROLLER:  %s\n", controllers.controller[i].name);
        }
        desktopStartQuitWatch();
        if (MH_Initialize() != MH_OK || cecropiaInit() != 0 || MH_EnableHook(MH_ALL_HOOKS) != MH_OK)
        {
            log_error("The Act: cannot install the cabinet's hardware");
            exit(1);
        }
        printf("\n");
        return;
    }

    // IGS games (Gold Captain) keep their own window too (a static SDL 1.2):
    // none of the Lindbergh hardware; their PLX card and the IGS036 behind
    // it are the loader's, fed from evdev or the desktop (see igs/igsIo.c).
    if (isIgsGame())
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n", getGameName());
        printf("  GAME ID:     %s\n", getGameId());
        initJVS();
        tcpInputStart(0);
        if (getConfig()->inputMode == 2)
        {
            if (initEvdevControllers(&controllers) != 0)
                exit(1);
            for (int i = 0; i < controllers.count; i++)
                if (controllers.controller[i].inUse)
                    printf("  CONTROLLER:  %s\n", controllers.controller[i].name);
        }
        desktopStartQuitWatch();
        if (MH_Initialize() != MH_OK || igsInit() != 0 || MH_EnableHook(MH_ALL_HOOKS) != MH_OK)
        {
            log_error("IGS: cannot install the cabinet's hardware");
            exit(1);
        }
        printf("\n");
        return;
    }

    // Paokai games (Go Go Strike) keep their own window too (Allegro's X11
    // one): none of the Lindbergh hardware; their I/O card and trackball are
    // the loader's, fed from evdev or the desktop (see paokai/paokaiIo.c).
    if (isPaokaiGame())
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n", getGameName());
        printf("  GAME ID:     %s\n", getGameId());
        initJVS();
        tcpInputStart(0);
        if (getConfig()->inputMode == 2)
        {
            if (initEvdevControllers(&controllers) != 0)
                exit(1);
            for (int i = 0; i < controllers.count; i++)
                if (controllers.controller[i].inUse)
                    printf("  CONTROLLER:  %s\n", controllers.controller[i].name);
        }
        desktopStartQuitWatch();
        if (MH_Initialize() != MH_OK || paokaiInit() != 0 || MH_EnableHook(MH_ALL_HOOKS) != MH_OK)
        {
            log_error("Paokai: cannot install the cabinet's hardware");
            exit(1);
        }
        printf("\n");
        return;
    }

    // Byoyoyo games (Skycurser) keep their own window too (GameMaker's X11
    // one): none of the Lindbergh hardware; the loader's input becomes their
    // keys, fed from evdev or the desktop's gamepads (see
    // byoyoyo/byoyoyoInput.c).
    if (isByoyoyoGame())
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n", getGameName());
        printf("  GAME ID:     %s\n", getGameId());
        initJVS();
        tcpInputStart(0);
        if (getConfig()->inputMode == 2)
        {
            if (initEvdevControllers(&controllers) != 0)
                exit(1);
            for (int i = 0; i < controllers.count; i++)
                if (controllers.controller[i].inUse)
                    printf("  CONTROLLER:  %s\n", controllers.controller[i].name);
        }
        desktopStartQuitWatch();
        if (byoyoyoInit() != 0)
        {
            log_error("Byoyoyo: cannot install the cabinet's controls");
            exit(1);
        }
        printf("\n");
        return;
    }

    // Incredible Technologies games (Orange County Choppers Pinball) keep
    // their own window too (X11 + GLX): none of the Lindbergh hardware; their
    // I/O board and dongle are the loader's, fed from evdev or the desktop
    // (see itech/itechIo.c).
    if (isItechGame())
    {
        printf("\nLinux Loader\nBy the Linux Loader Development Team 2026\n\n");
        printf("  GAME:        %s\n", getGameName());
        printf("  GAME ID:     %s\n", getGameId());
        initJVS();
        tcpInputStart(0);
        if (getConfig()->inputMode == 2)
        {
            if (initEvdevControllers(&controllers) != 0)
                exit(1);
            for (int i = 0; i < controllers.count; i++)
                if (controllers.controller[i].inUse)
                    printf("  CONTROLLER:  %s\n", controllers.controller[i].name);
        }
        desktopStartQuitWatch();
        if (MH_Initialize() != MH_OK || itechInit() != 0 || MH_EnableHook(MH_ALL_HOOKS) != MH_OK)
        {
            log_error("IT: cannot install the cabinet's hardware");
            exit(1);
        }
        printf("\n");
        return;
    }
#endif


    initFpsLimiter();

    getConfig()->GPUVendor = getGPUVendorID();

    if (getConfig()->GPUVendor == ERROR_GPU)
    {
        log_error("Failed to detect GPU\nUsing default values\n");
        getConfig()->GPUVendor = UNKNOWN_GPU;
    }


    if (MH_Initialize() != MH_OK)
    {
        log_error("Failed to initialize MinHook");
        exit(1);
    }

    if (initEeprom() != 0)
        exit(1);
    log_info("EEPROM initialized");

    if (initPatch() != 0)
        exit(1);
    log_info("Patches initialized");

    if (initResolutionPatches() != 0)
        exit(1);
    log_info("Resolution patches initialized");

    // Teamplay games run as the Lindbergh glut games do; their cabinet's
    // checks are hooked here, before the hooks are enabled (see
    // teamplay/teamplay.c).
    if (isTeamplayGame() && teamplayInit() != 0)
        exit(1);
    // Global VR games too (see globalvr/gvr.c).
    if (isGvrGame() && gvrInit() != 0)
        exit(1);
    // Cosmodog games too (see cosmodog/cosmodog.c).
    if (isCosmodogGame() && cosmodogInit() != 0)
        exit(1);
    // Gaelco games too (see gaelco/gaelco.c).
    if (isGaelcoGame() && gaelcoInit() != 0)
        exit(1);

    if (MH_EnableHook(MH_ALL_HOOKS) != MH_OK)
    {
        log_error("Failed to enable hooks");
        exit(1);
    }

    if (initSDL() != 0)
        exit(1);
    log_info("SDL initialized");

    if (initBaseboard() != 0)
        exit(1);
    log_info("Baseboard initialized");

    if (initJVS() != 0)
        exit(1);
    if (gGrp == GROUP_ABC)
        setJVSGpoHandler(sdlFfbAbcOutput);
    log_info("JVS initialized");

    if (initSecurityBoard() != 0)
        exit(1);
    log_info("Security board initialized");

    if (getConfig()->emulateDriveboard)
    {
        if (initDriveboard() != 0)
            exit(1);
    }
    log_info("Driveboard initialized");

    if (getConfig()->emulateRideboard)
    {
        if (initRideboard() != 0)
            exit(1);
    }
    log_info("Rideboard initialized");

    if (getConfig()->emulateHW210CardReader)
    {
        if (initCardReader() != 0)
            exit(1);
    }
    log_info("Card reader initialized");

    // TCP input: the launcher's sticks on the JVS board, no device opened
    if (tcpInputEnabled() ? tcpInputStart(1) != 0 : initSdlInput(controlsPath) != 0)
        exit(1);
    log_info("%s input initialized", tcpInputEnabled() ? "TCP" : "SDL");

#if defined(__linux__)
    if (initEvdevControllers(&controllers) != 0)
        exit(1);
    log_info("Evdev controllers initialized");
#endif

    // EVDEV mode: initSdlInput() skips sdlFfbInit(), so init FFB here
    if (getConfig()->inputMode == 2)
        sdlFfbInit();

    securityBoardSetDipResolution(getConfig()->width, getConfig()->height);
    log_info("Security board dip resolution set");

    printf("\nLinux Loader Development Version %d.%d.%d\nBy the Linux Loader Development Team 2026\n\n", MAJOR_VERSION, MINOR_VERSION, UPDATE_VERSION);
    printf("  GAME:        %s\n", getGameName());
    printf("  GAME ID:     %s\n", getGameId());
    printf("  DVP:         %s\n", getDvpName());
    printf("  GPU VENDOR:  %s\n", getConfig()->GPUVendorString);

#if defined(__linux__)
    for (int i = 0; i < controllers.count; i++)
    {
        if (controllers.controller[i].inUse)
        {
            printf("  CONTROLLER: %s\n", controllers.controller[i].name);
        }
    }
    printf("\n");
#endif

    for (int i = 0; i < MAX_JOYSTICKS; i++)
    {
        SDL_Joystick *joy = NULL;
        if (sdlJoysticks.controllers[i])
            joy = SDL_GetGamepadJoystick(sdlJoysticks.controllers[i]);
        else if (sdlJoysticks.joysticks[i])
            joy = sdlJoysticks.joysticks[i];

        if (joy != NULL)
            printf("  SDL CONTROLLER %d: %s\n", i, SDL_GetJoystickName(joy));
    }
    printf("\n");
}