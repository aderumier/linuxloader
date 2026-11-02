// Angry Birds Arcade (Raw Thrills, g6): the touch frame the light gun stands
// in for.
//
// The cabinet's slingshot fires a real ball at the screen, and an infrared
// touch frame in front of it (a Baanto, USB 2453:0100) reports where the
// ball hits: that hit is the shot. Here the shot is P1's gun (the desktop
// pointer): each pull of its trigger (BUTTON_1) is a hit where it aims.
//
// The frame's thread (0x8788bfb) opens a supported frame (0x8788d79: a table
// of five, the Baanto the last one, model 4), then reads its reports in a
// loop (0x87874d7, negative when the frame is gone): a touch down stores its
// position (0x8d49f60/64) and adds it to a ring of ten hits (0x8d49f80, x
// and y each, -1 for none; 0x8ed2ca4 counts them), which the game empties
// once a frame (0x8787cb9). Positions are the frame's, 0..0xfff, and the
// frame lies across the portrait screen: the game (0x8079f20, and the
// diagnostics' touch test 0x805e9a0) takes y/0xfff as the hit's fraction
// from the picture's left and 1 - x/0xfff as its fraction from the bottom,
// world points by camera 1 (0x8068260), which the shot (0x8057780) tests
// against the pigs and blocks. The open and the read are answered here:
// the frame is always there, and its reads add the gun's shots.
//
// The slingshot's position (RIO analog channels, the game's inputs 0x187
// and 0x188) follows the gun too. The game scales its raw values by the
// slingshot calibration's bounds (x max, x min, y max, y min at 0x8a184e0,
// floats, in raw units; 0x8072470, 0x80724c0) to 0..1, x from the left and
// y from the bottom, and pans the view by them (0x8061037). An operator
// sets them by moving the slingshot to its limits: they are the gun's
// whole range instead, set each frame (saved bounds of a real slingshot,
// or none at all, would leave it still). The game's y input comes in
// reversed (see rtGames.c): its bounds go the other way round.
//
// The aim spot, where the game shows the shot will land, comes from the
// slingshot through the shooter calibration (0x8a18340: the slingshot's
// readings at the four targets and their screen points, then an offset
// learnt from the last hundred hits when autoCalibrate is on): 0x8071740
// in play, 0x80718b0 in the calibration's test. A calibration made with
// a real slingshot, or none, puts it anywhere; both are answered here
// with the gun's own point, by camera 2 (0x80681d0) as the calibration's
// screen points are.
//
// The tray's sensor (RIO switch 0x154) sees the ball the chain brings back
// after each shot; taking it out is what starts a game, and a ball out of
// the tray reaches the frame a moment later (no ball back for 19 s: "check
// chain & motor"; out but no hit: "check shooter"). So the tray holds a
// ball at rest; a shot, or START, takes it out, the hit follows 100 ms
// later and the chain brings the ball back after 1.5 s.

#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#ifndef _WIN32
#include <unistd.h>
#endif

#include "rawthrills.h"
#include "rtGame.h"
#include "../hardware/lindbergh/jvs.h"

#define TOUCH_MODEL ((volatile int32_t *)0x08a135ec)
#define TOUCH_CONNECTED ((volatile int32_t *)0x08d49b44)
#define TOUCH_PENDING ((volatile int32_t *)0x08d49b50) // set until the frame is first read
#define TOUCH_LAST ((volatile int32_t *)0x08d49f60)
#define TOUCH_RING ((volatile int32_t *)0x08d49f80)
#define TOUCH_COUNT ((volatile int32_t *)0x08ed2ca4)
#define TOUCH_RING_SIZE 10
#define SLING_BOUNDS ((volatile float *)0x08a184e0) // x max, x min, y max, y min
#define SPOT ((volatile float *)0x08a18390) // the aim spot, world x and y
#define BAANTO_MODEL 4
#define TOUCH_MAX 0xfff
#define TRAY_SWITCH 0x154
#define HIT_DELAY_MS 100     // from the ball out of the tray to its hit
#define BALL_BACK_MS 1500    // from the ball out of the tray to the next one in

typedef void (*ScreenToWorld)(float x, float fromBottom, float *world);
#define CAMERA2_TO_WORLD ((ScreenToWorld)0x080681d0)

// Shots taken in the I/O loop (the main thread), handed to the frame's
// thread: positions in the frame's units.
#define QUEUE_SIZE 16
static int32_t queueX[QUEUE_SIZE], queueY[QUEUE_SIZE];
static int64_t queueAt[QUEUE_SIZE]; // when the hit is due (ms)
static atomic_uint queueHead, queueTail;

// Until when the tray has no ball (ms; written by the I/O loop only).
static int64_t trayEmptyUntil;

static int64_t nowMs(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

// The gun's last point on the screen, for the aim spot (written by the I/O
// loop, read by the game's thread: a torn pair only lasts a frame).
static volatile float aimX = 0.5f, aimY = 0.5f;

static int touchOpen(void)
{
    *TOUCH_MODEL = BAANTO_MODEL;
    *TOUCH_CONNECTED = 1;
    return 0;
}

// A read of the frame: the shots due since the last one, as touch downs.
static int touchRead(void)
{
    rtSleepMs(2);
    while (atomic_load(&queueTail) != atomic_load(&queueHead))
    {
        unsigned int i = atomic_load(&queueTail) % QUEUE_SIZE;
        int32_t n = *TOUCH_COUNT % TOUCH_RING_SIZE;

        if (nowMs() < queueAt[i])
            break;
        TOUCH_LAST[0] = queueX[i];
        TOUCH_LAST[1] = queueY[i];
        TOUCH_RING[2 * n] = queueX[i];
        TOUCH_RING[2 * n + 1] = queueY[i];
        (*TOUCH_COUNT)++;
        atomic_fetch_add(&queueTail, 1);
        printf("Angry Birds: hit at %d, %d\n", queueX[i], queueY[i]);
    }
    *TOUCH_PENDING = 0;
    return 0;
}

static int32_t touchUnits(float v)
{
    int32_t t = (int32_t)(v * TOUCH_MAX + 0.5f);
    return t < 1 ? 1 : t > TOUCH_MAX - 1 ? TOUCH_MAX - 1 : t;
}

// The aim spot's state callbacks (the game's arguments: the state, its
// object, whose +8 is the spot's marker).
static int aimSpot(void *state, void *object)
{
    float world[2];
    char *marker;

    (void)state;
    if (!object)
        return -1;
    CAMERA2_TO_WORLD(aimX, 1.f - aimY, world);
    SPOT[0] = world[0];
    SPOT[1] = world[1];
    marker = *(char **)((char *)object + 8);
    if (marker)
    {
        *(float *)(marker + 0xa0) = world[0];
        *(float *)(marker + 0xa4) = world[1];
    }
    return 2;
}

// The tray's sensor: a ball there unless one was just taken (START, held,
// takes it too).
int rtAbIoSwitch(uint16_t io, int held)
{
    if (io != TRAY_SWITCH)
        return held;
    if (held)
        trayEmptyUntil = nowMs() + BALL_BACK_MS;
    return nowMs() >= trayEmptyUntil;
}

// Each frame: a pull of P1's trigger is a shot where the gun aims (none off
// the screen). With evdev input, pulls quicker than a frame are counted too.
void rtAbIoFrame(JVSIO *io)
{
    static int wasHeld;
    static unsigned int lastPresses;
    int held = (io->state.inputSwitch[PLAYER_1] & BUTTON_1) != 0;
    int shots = held && !wasHeld;
    float x, y;

    if (io == getJVSIO())
    {
        int taps = rtSwitchTaps(io, PLAYER_1, BUTTON_1, &lastPresses);
        if (taps > shots)
            shots = taps;
    }
    wasHeld = held;
    SLING_BOUNDS[0] = (float)io->analogueMax;
    SLING_BOUNDS[1] = 0.f;
    SLING_BOUNDS[2] = 0.f;
    SLING_BOUNDS[3] = (float)io->analogueMax;
    if (rtGunOnScreen(0, &x, &y))
    {
        aimX = x;
        aimY = y;
    }
    else if (shots > 0)
    {
        printf("Angry Birds: shot off the screen\n");
        return;
    }
    if (shots <= 0)
        return;
    trayEmptyUntil = nowMs() + BALL_BACK_MS;
    for (; shots > 0; shots--)
    {
        unsigned int head = atomic_load(&queueHead);
        if (head - atomic_load(&queueTail) >= QUEUE_SIZE)
            break;
        queueX[head % QUEUE_SIZE] = touchUnits(y);
        queueY[head % QUEUE_SIZE] = touchUnits(x);
        queueAt[head % QUEUE_SIZE] = nowMs() + HIT_DELAY_MS;
        atomic_store(&queueHead, head + 1);
        printf("Angry Birds: shot at %.3f, %.3f\n", x, y);
    }
}

static int (*checkFileOrig)(const char *path, void *buffer, int length);

// The startup FileTest's file check (0: the file matches the encrypted
// efilemaps). Two of the dump's files fail it, as on any copy of this dump:
// /pm/game, the memory dump, not the cabinet's file (game.original, the
// manifest's size), and /pm/utils/rtinit, a patched copy (the manifest's
// size, another SHA-1) the loader never runs. Their whole-file checks pass;
// every other file, and any check with a buffer, is the game's.
static int checkFile(const char *path, void *buffer, int length)
{
    if (path && !buffer && (!strcmp(path, "/pm/game") || !strcmp(path, "/pm/utils/rtinit")))
        return 0;
    return checkFileOrig(path, buffer, length);
}

void rtAbInstall(const RtGame *game)
{
    (void)game;
    // push %ebp; push %edi; push %esi; push %ebx; sub $0x1bc,%esp
    checkFileOrig = rtTrampoline("CheckFileIntegrity", 10);
    if (!checkFileOrig || rtDetour("CheckFileIntegrity", checkFile) != 0)
        printf("Angry Birds: FileTest check not hooked\n");
    rtDetourAddress(0x08788d79, (void *)touchOpen);
    rtDetourAddress(0x087874d7, (void *)touchRead);
    rtDetourAddress(0x08071740, (void *)aimSpot);
    rtDetourAddress(0x080718b0, (void *)aimSpot);
}
