// Go Go Ball 2 DX's A27 board: no firmware of it is dumped, so the board is
// answered at the game's own mailbox (igsGame.h's ggbBoard), as We Dancing
// Online 2's (igsWedo.c), whose PC library it shares.
//
// The game writes a request (pcicard_vPciCardWrite: the port command, 0x50
// for the first, 0x20 or 0x30 after, and the length of its data) and reads
// the reply (pcicard_vPciCardRead) in place: the payload's words 0 and 1 are
// the request's type and function, 3 its data's length, 4 on its
// parameters, its data at +0x3c (the package's +0x84); the reply's error is
// word 13 (0: none). The requests:
//   0xd   the poll, each frame: the keys (word 11, bit n key n), coins
//         (bytes at words 5 and 6), the balls seen (word 4 the count, the
//         data their cells: bytes x, y, in half the sensors' spacing, 79 by
//         47; the game counts a cell held over polls as one ball)
//   0x12  the board's version (see REQ_VERSION)
//   3-7   the board's stores (settings, bookkeeping, sensor calibration):
//         read with one function, written with another (stores[])
//   7/6   the sensor test's scans: 8 bytes each (word 4: their length / 2),
//         the 40 X sensors bits 0-39, the 24 Y sensors 40-63, a bit set
//         when its light is seen
// The cabinet's balls hit the screen inside an infrared frame (the
// sensors); a light gun's shot stands in for a ball here: the cell under
// it, for a few polls.

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include "igsWin.h"
#endif
#include <time.h>

#include <SDL3/SDL_gamepad.h>

#include "igs.h"
#include "../common/desktopInput.h"
#include "../common/gunCrosshair.h"
#include "../config/config.h"
#include "../hardware/lindbergh/jvs.h"
#include "../patching/flowControl.h"

static uint32_t *payload;
static int trace;
static int area = 0; // the board's region (request 0x12): TW, the set's own (voice_tw)

#define REQ_POLL 0xd
#define REQ_FLOW 0x11
#define REQ_VERSION 0x12
#define REQ_SENSOR 7
#define SENSOR_SCANS 6

// The keys (the poll's word 11): KEY1 and KEY2 (the cabinet's two buttons,
// in the menus: KEY1 moves, KEY2 chooses), test, start.
#define KEY_1 (1u << 2)
#define KEY_2 (1u << 1)
#define KEY_TEST (1u << 6)
#define KEY_START (1u << 7)

// The board's stores, kept in var/ggb-board.bin: type, read function,
// write function, size.
static struct
{
    uint32_t type, read, write, size;
    uint8_t *data;
} stores[] = {
    {3, 0, 1, 0x984, NULL}, {3, 2, 3, 0xcc, NULL},  {4, 0, 1, 0x414, NULL},
    {5, 0, 1, 0x20, NULL},  {6, 0, 1, 0x28, NULL},  {7, 3, 4, 0x30, NULL},
};
#define STORES (sizeof(stores) / sizeof(stores[0]))
static char storePath[PATH_MAX], crosshairDir[PATH_MAX];

// The sensor calibration (store 7/3, the game's at 0x08451f60): the X and
// Y frames' centres (pixels), their sensors' spacing (tenths of a pixel),
// then what the game works out from them. The game's defaults are none:
// the cabinet's operator adjusts them. An 800x600 screen inside the frame
// stands in: 40 sensors 20 pixels apart, 24 25 pixels apart.
static const int32_t calibration[4] = {400, 300, 200, 250};

// The game's calibration as it works with it (the 7/3 store and what it
// works out from it): the first sensor's position, the spacing, the first
// sensor's index, for X then Y. The screen's adjustment (a zoom and two
// offsets) and its size.
#define GAME_X_FIRST 0x08451f70
#define GAME_X_SPACING 0x08451f68
#define GAME_X_INDEX 0x08451f80
#define GAME_Y_FIRST 0x08451f78
#define GAME_Y_SPACING 0x08451f6c
#define GAME_Y_INDEX 0x08451f88
#define GAME_ZOOM 0x0820a020
#define GAME_OFFSET_X 0x0821da00
#define GAME_OFFSET_Y 0x0821da04
#define GAME_WIDTH 0x0857f6e4
#define GAME_HEIGHT 0x08580d88

#define CELLS_X 79
#define CELLS_Y 47
// a shot's cell is seen for this many polls
#define SHOT_POLLS 3
#define GUNS 2

static void storesLoad(void)
{
    FILE *f = fopen(storePath, "rb");
    for (size_t i = 0; i < STORES; i++)
    {
        stores[i].data = calloc(1, stores[i].size);
        if (stores[i].type == REQ_SENSOR)
            memcpy(stores[i].data, calibration, sizeof(calibration));
    }
    if (!f)
        return;
    for (size_t i = 0; i < STORES; i++)
        if (fread(stores[i].data, stores[i].size, 1, f) != 1)
            break;
    fclose(f);
}

static void storesSave(void)
{
    FILE *f = fopen(storePath, "wb");
    if (!f)
    {
        printf("IGS GGB: cannot save the board's stores to %s: %s\n", storePath, strerror(errno));
        return;
    }
    for (size_t i = 0; i < STORES; i++)
        fwrite(stores[i].data, stores[i].size, 1, f);
    fclose(f);
}

// IGS_GGB_SEQ=seconds:what,... (debugging): from the loader's start,
// "key<n>" holds key n 200 ms, "coin" adds a coin, "shot<x>/<y>" shoots at
// that point (0..1 of the screen).
static double started;

static double now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static uint32_t sequence(int *coins, int *shot, double *shotX, double *shotY)
{
    static double lastSeen;
    double t = now() - started, last = lastSeen;
    uint32_t held = 0;

    lastSeen = t;
    for (const char *step = getenv("IGS_GGB_SEQ"); step && *step;)
    {
        double at = strtod(step, NULL);
        const char *what = strchr(step, ':');
        if (!what)
            break;
        what++;
        if (!strncmp(what, "key", 3) && t >= at && t < at + 0.2)
            held |= 1u << atoi(what + 3);
        else if (at > last && at <= t && !strncmp(what, "coin", 4))
            (*coins)++;
        else if (at > last && at <= t && !strncmp(what, "shot", 4) &&
                 sscanf(what + 4, "%lf/%lf", shotX, shotY) == 2)
            *shot = 1;
        step = strchr(step, ',');
        step = step ? step + 1 : NULL;
    }
    return held;
}

static JVSIO *inputState(void)
{
    return getConfig()->inputMode == 2 ? getJVSIO() : desktopInputState();
}

// The keys: KEY1 the right mouse button, z, the arrows up and down or the
// pad's B; KEY2 the middle button, x or the arrow right; Start (1, the
// pad's Start) start and KEY2; test.
static uint32_t keys(JVSIO *io)
{
    unsigned int player = io->state.inputSwitch[PLAYER_1];
    uint32_t word = 0;

    if (player & (BUTTON_2 | BUTTON_UP | BUTTON_DOWN) ||
        (getConfig()->inputMode != 2 && desktopGamepadButton(SDL_GAMEPAD_BUTTON_EAST)))
        word |= KEY_1;
    if (player & (BUTTON_3 | BUTTON_RIGHT))
        word |= KEY_2;
    if (player & BUTTON_START)
        word |= KEY_2 | KEY_START;
    if (io->state.inputSwitch[SYSTEM] & BUTTON_TEST)
        word |= KEY_TEST;
    // IGS_GGB_KEYS=mask (debugging): keys held
    if (getenv("IGS_GGB_KEYS"))
        word |= (uint32_t)strtoul(getenv("IGS_GGB_KEYS"), NULL, 0);
    return word;
}

// A gun's position (0..1 across the game's frame): 0 when off the screen.
static int gunPosition(JVSIO *io, int gun, double *x, double *y)
{
    int max = io->analogueMax > 0 ? io->analogueMax : 0xffff;
    int ax = io->state.analogueChannel[ANALOGUE_1 + 2 * gun], ay = io->state.analogueChannel[ANALOGUE_2 + 2 * gun];

    if (ax <= 0 || ay <= 0 || ax >= max || ay >= max)
        return 0;
    *x = (double)ax / max;
    *y = (double)ay / max;
    return 1;
}

// The crosshairs' aim: the guns' points while on the screen.
static int crosshairAim(int gun, float *x, float *y)
{
    double gx, gy;

    if (!gunPosition(inputState(), gun, &gx, &gy))
        return 0;
    *x = (float)gx;
    *y = (float)gy;
    return 1;
}

void igsGgbFrameDraw(int width, int height)
{
    if (getConfig()->enableCrosshairs && payload)
        gunCrosshairDraw(0, 0, width, height, 0, crosshairDir, crosshairAim);
}

// The cell a point of the game's screen (pixels) is seen at: the game's
// own sums (FUN_08065340) worked back, with its calibration.
static int screenToCell(double sx, double sy, int *cx, int *cy)
{
    double zoom = *(float *)(uintptr_t)GAME_ZOOM;
    int width = *(int *)(uintptr_t)GAME_WIDTH, height = *(int *)(uintptr_t)GAME_HEIGHT;
    int xSpacing = *(int *)(uintptr_t)GAME_X_SPACING, ySpacing = *(int *)(uintptr_t)GAME_Y_SPACING;

    if (!(zoom > 0.1 && zoom < 10))
        zoom = 1;
    if (xSpacing <= 0 || ySpacing <= 0)
        return 0;
    // the game: screen = (frame - size * (1 - zoom) / 2 -+ offset) / zoom
    double fx = sx * zoom + width * (1 - zoom) * 0.5 + *(int *)(uintptr_t)GAME_OFFSET_X;
    double fy = sy * zoom + height * (1 - zoom) * 0.5 - *(int *)(uintptr_t)GAME_OFFSET_Y;
    // frame = (cell - first index) * spacing / 20 + first position
    *cx = (int)lround((fx - *(int *)(uintptr_t)GAME_X_FIRST) * 20.0 / xSpacing) + *(int *)(uintptr_t)GAME_X_INDEX;
    *cy = (int)lround((fy - *(int *)(uintptr_t)GAME_Y_FIRST) * 20.0 / ySpacing) + *(int *)(uintptr_t)GAME_Y_INDEX;
    if (*cx < 0)
        *cx = 0;
    if (*cx >= CELLS_X)
        *cx = CELLS_X - 1;
    if (*cy < 0)
        *cy = 0;
    if (*cy >= CELLS_Y)
        *cy = CELLS_Y - 1;
    if (trace)
    {
        // the game's own sums back: where it will see the ball
        double bx = ((*cx - *(int *)(uintptr_t)GAME_X_INDEX) * xSpacing * 0.05 + *(int *)(uintptr_t)GAME_X_FIRST -
                     width * (1 - zoom) * 0.5 - *(int *)(uintptr_t)GAME_OFFSET_X) / zoom;
        double by = ((*cy - *(int *)(uintptr_t)GAME_Y_INDEX) * ySpacing * 0.05 + *(int *)(uintptr_t)GAME_Y_FIRST -
                     height * (1 - zoom) * 0.5 + *(int *)(uintptr_t)GAME_OFFSET_Y) / zoom;
        printf("IGS GGB: point %.0f,%.0f: cell %d,%d, seen at %.0f,%.0f\n", sx, sy, *cx, *cy, bx, by);
    }
    return 1;
}

// The balls seen this poll: each gun's shot (its trigger pressed: the left
// mouse button, the pad's A), at its cell for SHOT_POLLS polls.
static int balls(JVSIO *io, uint8_t *cells, int debugShot, double debugX, double debugY)
{
    static int held[GUNS], polls[GUNS], cellX[GUNS], cellY[GUNS];
    static const int players[GUNS] = {PLAYER_1, PLAYER_2};
    int count = 0;

    for (int g = 0; g < GUNS; g++)
    {
        int trigger = !!(io->state.inputSwitch[players[g]] & BUTTON_1);
        double x, y;
        if (g == 0 && getConfig()->inputMode != 2 && desktopGamepadButton(SDL_GAMEPAD_BUTTON_SOUTH))
            trigger = 1;
        if (trigger && !held[g] && gunPosition(io, g, &x, &y) &&
            screenToCell(x * *(int *)(uintptr_t)GAME_WIDTH, y * *(int *)(uintptr_t)GAME_HEIGHT, &cellX[g], &cellY[g]))
        {
            polls[g] = SHOT_POLLS;
            if (trace)
                printf("IGS GGB: gun %d at %.3f,%.3f: cell %d,%d\n", g + 1, x, y, cellX[g], cellY[g]);
        }
        held[g] = trigger;
        if (g == 0 && debugShot &&
            screenToCell(debugX * *(int *)(uintptr_t)GAME_WIDTH, debugY * *(int *)(uintptr_t)GAME_HEIGHT, &cellX[g], &cellY[g]))
        {
            polls[g] = SHOT_POLLS;
            if (trace)
                printf("IGS GGB: shot at %.3f,%.3f: cell %d,%d\n", debugX, debugY, cellX[g], cellY[g]);
        }
        if (polls[g] > 0)
        {
            polls[g]--;
            cells[2 * count] = (uint8_t)cellX[g];
            cells[2 * count + 1] = (uint8_t)cellY[g];
            count++;
        }
    }
    return count;
}

static void poll(uint8_t *data)
{
    static int seen[2] = {-1, -1};
    JVSIO *io = inputState();
    int seqCoins = 0, shot = 0;
    double shotX = 0, shotY = 0;

    payload[11] = keys(io) | sequence(&seqCoins, &shot, &shotX, &shotY);
    for (int c = 0; c < 2; c++)
    {
        int count = io->state.coinCount[c], added = seen[c] >= 0 && count > seen[c] ? count - seen[c] : 0;
        seen[c] = count;
        if (c == 0)
            added += seqCoins;
        payload[5 + c] = (uint32_t)(added > 255 ? 255 : added);
    }
    payload[4] = (uint32_t)balls(io, data, shot, shotX, shotY);
    payload[3] = payload[4] * 2;
}

// The game's flow is the board's (request 0x11): the game names its
// attract scene (function 0) or game stage (2) as it starts it, then asks
// what follows on an event (1, 3: the event in word 4, the answer in word
// 11). The attract: 0 IGS's logo, 1 the title, 2 and 4 the how-to-play
// shows, 3 the coin screen (the first time on to 4, the second to 5), 5 a
// stage played by itself, then event 1 back to the logo. The game: 0 its start, 1 the stage's choice,
// 2 the stage, 3 its result (event 0: the next stage, 1: all cleared, 2:
// failed), 4 the ending, 5 the score (event 0: 6, 1: 7), 6, 7 the game's
// end (event 0: continued, 1: over).
static int attractScene, attractSecond, gameStage;

static uint32_t flowNext(int game, int event)
{
    static const int8_t stages[8][3] = {
        {1, -1, -1}, {2, -1, -1}, {3, -1, -1}, {1, 4, 5}, {5, -1, -1}, {6, 7, -1}, {7, -1, -1}, {0, 8, -1},
    };
    int next = -1;

    if (game)
    {
        if (gameStage >= 0 && gameStage < 8 && event >= 0 && event < 3)
            next = stages[gameStage][event];
        if (next < 0)
            next = event == 1 ? 8 : gameStage + 1;
        gameStage = next;
    }
    else
    {
        static const int8_t scenes[6] = {1, 2, 3, -1, 3, 0};
        if (event == 1)
            next = 0;
        else if (attractScene == 3)
            next = attractSecond ? 5 : 4;
        else if (attractScene >= 0 && attractScene < 6)
            next = scenes[attractScene];
        else
            next = 0;
        if (next == 4)
            attractSecond = 1;
        if (next == 5 || next == 0)
            attractSecond = 0;
        attractScene = next;
    }
    if (trace)
        printf("IGS GGB: %s event %d: %d\n", game ? "stage" : "scene", event, next);
    return (uint32_t)next;
}

// The board keeps the game's tables of slots (command 0x20): type 1 the
// action files' (128), type 3 the object groups' (160). Function 0 frees
// them all, 1 takes a free one (word 11), 2 frees one (type 1) or takes the
// one asked for (type 3: word 11 0 when it was free), 3 tells whether one
// is taken, 4 frees one, 5 frees all (type 3).
static uint8_t actionSlots[128], groupSlots[160];

static void slots(uint32_t type, uint32_t function)
{
    uint8_t *slot = type == 1 ? actionSlots : groupSlots;
    uint32_t count = type == 1 ? sizeof(actionSlots) : sizeof(groupSlots), id = payload[4];

    switch (function)
    {
    case 0:
        memset(slot, 0, count);
        break;
    case 1:
        for (uint32_t i = 0; i < count; i++)
            if (!slot[i])
            {
                slot[i] = 1;
                payload[11] = i;
                return;
            }
        printf("IGS GGB: no free slot of type %u\n", type);
        payload[11] = count - 1;
        break;
    case 2:
        if (id < count)
        {
            if (type == 1)
                slot[id] = 0;
            else
            {
                payload[11] = slot[id];
                slot[id] = 1;
            }
        }
        break;
    case 3:
        payload[11] = id < count ? slot[id] : 1;
        break;
    case 4:
        if (id < count)
            slot[id] = 0;
        break;
    case 5:
        memset(slot, 0, count);
        break;
    }
}

static int store(uint32_t type, uint32_t function, uint8_t *data)
{
    for (size_t i = 0; i < STORES; i++)
    {
        if (stores[i].type != type)
            continue;
        if (function == stores[i].read)
        {
            memcpy(data, stores[i].data, stores[i].size);
            payload[3] = stores[i].size;
            return 1;
        }
        if (function == stores[i].write)
        {
            memcpy(stores[i].data, data, stores[i].size);
            storesSave();
            return 1;
        }
    }
    return 0;
}

__attribute__((force_align_arg_pointer)) static int ggbCardOpen(unsigned char index)
{
    (void)index;
    return 1;
}

__attribute__((force_align_arg_pointer)) static void ggbCardWrite(unsigned long command, unsigned long length)
{
    uint32_t type = payload[0], function = payload[1];
    uint8_t *data = (uint8_t *)payload + 0x3c; // the package's +0x84

    if (trace && type != REQ_POLL)
        printf("IGS GGB: request %#lx (%lu bytes): type %#x function %#x len %#x  %08x %08x %08x %08x\n", command,
               length, type, function, payload[3], payload[4], payload[5], payload[6], payload[7]);
    if (command != 0x50)
        payload[11] = 0;
    if (command == 0x50)
    {
        // the first: the board ready (word 11), no error (word 12)
        payload[11] = 1;
        payload[12] = 0;
    }
    else if (command == 0x20 && (type == 1 || type == 3))
        slots(type, function);
    else if (type == REQ_POLL)
        poll(data);
    else if (type == REQ_VERSION)
    {
        // the board's version (0x38 bytes, in halves of 0x1c): its name,
        // the region (+8, a 16-bit word: 0 TW, 1 CN, 2 HK, 3 FA, 4 US, 5 KR,
        // 6 TL; FA, US, KR and TL play in English, CN in simplified
        // Chinese, the others in traditional), the internal ROM's version
        // (+0x14); the external ROM's (second half +0x14), shown in the
        // test menu; its own version (word 11)
        static const char *const regions[] = {"TW", "CN", "HK", "FA", "US", "KR", "TL"};
        memset(data, 0, 0x38);
        memcpy(data, "IGS027A", 7);
        data[8] = (uint8_t)area;
        snprintf((char *)data + 0x14, 8, "V100%s", regions[area]);
        memcpy(data + 0x1c, "GGB2", 4);
        snprintf((char *)data + 0x1c + 0x14, 8, "S100%s", regions[area]);
        payload[3] = 0x38;
        payload[11] = 100;
    }
    else if (type == REQ_FLOW)
    {
        if (function == 0)
            attractScene = (int)payload[4], attractSecond = attractScene == 0 ? 0 : attractSecond;
        else if (function == 2)
            gameStage = (int)payload[4];
        else if (function == 1 || function == 3)
            payload[11] = flowNext(function == 3, (int)payload[4]);
    }
    else if (type == REQ_SENSOR && function == SENSOR_SCANS)
    {
        // one scan, every sensor's light seen
        memset(data, 0xff, 8);
        payload[4] = 4;
    }
    else if (command == 0x30 && store(type, function, data))
        ;
    payload[13] = 0;
}

__attribute__((force_align_arg_pointer)) static void ggbCardRead(void)
{
    payload[13] = 0;
}

void igsGgbInstall(const IgsGame *game, const char *gameDir)
{
    trace = getenv("IGS_TRACE") ? atoi(getenv("IGS_TRACE")) : 0;
    started = now();
    if (trace)
        setvbuf(stdout, NULL, _IOLBF, 0); // the game ends with _exit: keep the trace
    if (getenv("IGS_GGB_AREA"))
    {
        area = atoi(getenv("IGS_GGB_AREA"));
        if (area < 0 || area > 6)
            area = 0;
    }
    // (relative: the loader's mkdir leaves /home/... alone; the game runs
    // from its directory, its /rf_data there too)
    mkdir("var", 0755);
    mkdir("rf_data", 0755);
    snprintf(storePath, sizeof(storePath), "%s/var/ggb-board.bin", gameDir);
    snprintf(crosshairDir, sizeof(crosshairDir), "%s", gameDir);
    storesLoad();
    if (getConfig()->inputMode != 2)
        desktopGamepadEnable();
    payload = (uint32_t *)(uintptr_t)game->ggbBoard[3];
    detourFunction(game->ggbBoard[0], (void *)ggbCardOpen);
    detourFunction(game->ggbBoard[1], (void *)ggbCardWrite);
    detourFunction(game->ggbBoard[2], (void *)ggbCardRead);
}
