// Ice Age: Icebreaker (ICE, PlayMechanix g3 engine, v01.90.00).
//
// Two players on opposite sides of a table, its screen between them, each
// with a padded edge to hit in front of one of the five columns of blocks.
//
// The pads are a USB board each (0c70:0781, "io_hitpad", 3-axis
// accelerometers reporting where and how hard they were hit). The game takes
// the hits through hitpad_get(player, &position, &force): the position along
// the edge, 0 to 0x200, brought to the middle of its column, and a force it
// compares with the operator menu's threshold (0 to 255).
//
// The frame is two monitors side by side: the table's, on its side (player 1
// at its left end, player 2 at its right one), and the marquee's above the
// cabinet. The window shows the table upright for player 1 and the marquee
// beside it, or above it on a portrait screen.
//
// The tickets: the RIO board counts them down as its dispensers (outputs
// 0x21, 0x22) feed them, and reports what is left to the game.

#ifndef _WIN32
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#endif
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#ifdef _WIN32
#include <direct.h>
#ifndef PATH_MAX
#define PATH_MAX 260
#endif
#else
#include <sys/stat.h>
#endif

#include <SDL3/SDL_gamepad.h>

#include "rawthrills.h"
#include "rtGame.h"
#include "../common/desktopInput.h"
#include "../config/config.h"
#include "../graphics/frameScale.h"
#include "../hardware/lindbergh/jvs.h"
#include "../input/tcpInput.h"
#include "../log/log.h"

#define PLAYERS 2
#define LANES 5
#define HIT_FORCE 255
#define TICKET_MS 150

static struct
{
    int pending, position;
} hits[PLAYERS];

static int (*rioSampleInputOrig)(void);
static int (*ticketEvent)(int dispenser, int type, int left, uint32_t time);

static int hitpadGet(int player, int *position, int *force)
{
    if (player < 0 || player >= PLAYERS || !hits[player].pending)
        return 0;
    if (position)
        *position = hits[player].position;
    if (force)
        *force = HIT_FORCE;
    hits[player].pending = 0;
    return 1;
}

#define FRAME_WIDTH 1664.f
#define FRAME_HEIGHT 768.f
#define TABLE_WIDTH 1024.f

#define TABLE_PART 0.f, 0.f, TABLE_WIDTH / FRAME_WIDTH, 1.f, -1
#define MARQUEE_PART TABLE_WIDTH / FRAME_WIDTH, 1.f - 480.f / FRAME_HEIGHT, 640.f / FRAME_WIDTH, 480.f / FRAME_HEIGHT, 0

const FrameLayout *rtIceFrameLayout(int windowWidth, int windowHeight)
{
    static const FrameLayout landscape = {
        1820, 1024, 2, {{TABLE_PART, 0, 0, 768, 1024}, {MARQUEE_PART, 784, 123, 1036, 777}}};
    static const FrameLayout portrait = {
        768, 1600, 2, {{TABLE_PART, 0, 0, 768, 1024}, {MARQUEE_PART, 0, 1024, 768, 576}}};
    return windowHeight > windowWidth ? &portrait : &landscape;
}

// A click on the table: a hit there, for the player of that half.
static void updateMouse(void)
{
    static int last;
    JVSIO *io = desktopInputState();
    int held = (desktopPointerButtons() & DESKTOP_POINTER_LEFT) != 0, pressed = held && !last;
    float x, y;

    last = held;
    if (!pressed || io->analogueMax <= 0 || io->state.analogueChannel[ANALOGUE_1] <= 0)
        return;
    x = (float)io->state.analogueChannel[ANALOGUE_1] / io->analogueMax * FRAME_WIDTH;
    y = (float)io->state.analogueChannel[ANALOGUE_2] / io->analogueMax;
    if (x >= TABLE_WIDTH)
        return;
    int player = x >= TABLE_WIDTH / 2;
    hits[player].position = (int)((player ? y : 1.f - y) * 0x1ff);
    hits[player].pending = 1;
}

// The lanes held by a player, one bit each, from the player's left.
static uint32_t lanesHeld(int player)
{
    static const int padButtons[LANES] = {
        SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_WEST,           SDL_GAMEPAD_BUTTON_SOUTH,
        SDL_GAMEPAD_BUTTON_EAST,          SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
    };
    static const int switches[LANES] = {BUTTON_1, BUTTON_2, BUTTON_3, BUTTON_4, BUTTON_5};
    uint32_t held = desktopKeyboardExtra() >> (player * LANES) & ((1 << LANES) - 1);

    if (rtIoFromDesktop() || tcpInputEnabled())
    {
        for (int i = 0; i < LANES; i++)
            if (desktopPlayerGamepadButton(player, padButtons[i]))
                held |= 1 << i;
    }
    else
    {
        uint32_t state = getJVSIO()->state.inputSwitch[PLAYER_1 + player];
        for (int i = 0; i < LANES; i++)
            if (state & switches[i])
                held |= 1 << i;
    }
    return held;
}

static void updateHits(void)
{
    static uint32_t last[PLAYERS];

    for (int p = 0; p < PLAYERS; p++)
    {
        uint32_t held = lanesHeld(p), pressed = held & ~last[p];
        last[p] = held;
        for (int i = 0; i < LANES; i++)
            if (pressed & 1 << i)
            {
                // from the player's right
                hits[p].position = 0x200 - (2 * i + 1) * 0x200 / (2 * LANES);
                hits[p].pending = 1;
            }
    }
}

// The dispensers: a ticket out of each at a time.
static void updateTickets(void)
{
    volatile int *left = (volatile int *)0x08737fe8;
    static uint32_t last[PLAYERS];
    uint32_t now = rtNowMs();

    for (int i = 0; i < PLAYERS; i++)
    {
        if (left[i] <= 0)
            last[i] = now;
        else if (now - last[i] >= TICKET_MS)
        {
            last[i] = now;
            ticketEvent(0x21 + i, 1, left[i] - 1, now);
        }
    }
}

// [Emulation] FREEPLAY over the operator menu's own free play adjustment
// (its value, off by default). Not set: the operator menu's.
static void updateFreeplay(void)
{
    if (getConfig()->freeplay != -1)
        *(volatile int *)0x08743118 = getConfig()->freeplay != 0;
}

// Run each frame, on the game's main thread.
static int sampleInput(void)
{
    updateFreeplay();
    updateHits();
    updateMouse();
    updateTickets();
    return rioSampleInputOrig();
}

// The cabinet's own partition, not in the game's folder: the game does not
// make its folders, and keeps no settings or audits without them.
static void makeSaveFolders(void)
{
    static const char *const folders[] = {"",          "/adj",        "/aud",      "/log",
                                          "/downloads", "/querycache", "/messages", "/coinaud"};
    char path[PATH_MAX];

#ifndef _WIN32
    // libc's own: the loader's mkdir pretends to make any /home path.
    int (*realMkdir)(const char *, mode_t) = (int (*)(const char *, mode_t))dlsym(RTLD_NEXT, "mkdir");
    if (!realMkdir)
        return;
#endif
    for (size_t i = 0; i < sizeof(folders) / sizeof(folders[0]); i++)
    {
        snprintf(path, sizeof(path), "%s/iceageuser%s", rtGameDir(), folders[i]);
#ifdef _WIN32
        _mkdir(path);
#else
        realMkdir(path, 0755);
#endif
    }
}

void rtIceInstall(const RtGame *game)
{
    // D F G H J and X C V B N: in a row on QWERTY and AZERTY.
    static const unsigned long keys[PLAYERS * LANES] = {'d', 'f', 'g', 'h', 'j', 'x', 'c', 'v', 'b', 'n'};

    (void)game;
    makeSaveFolders();
    rtDongleRecordInstall();
    desktopKeyboardExtraKeys(keys, PLAYERS * LANES);
    desktopGamepadEnableTwoPlayers();
    *(void **)&ticketEvent = rtSymbol("ice_ticket_event");
    *(void **)&rioSampleInputOrig = rtTrampoline("RIO_SampleInput", 6);
    if (!ticketEvent || !rioSampleInputOrig || rtDetour("hitpad_get", hitpadGet) != 0 ||
        rtDetour("RIO_SampleInput", sampleInput) != 0)
        log_error("Raw Thrills: Ice Age: Icebreaker's pads not installed");
}
