// Superbikes 3's other cabinet plugins, which linuxloader64.so stands in
// for under their names (see rawthrills/unity/unity.h):
//
// - libwheel.so: the handlebar's force feedback motor, driven through the
//   PC's parallel port (SetIOPerm, then a byte on the data lines latched by
//   a strobe of the control lines). The ports are taken (the game then sends
//   its force) and the force goes to the steering wheel: sb3FfbUpdate().
// - libWebCamCV.so: the cabinet's camera (the photo screen, off by
//   default): none is ever open.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "sb3.h"
#include "../../input/evdevFfb.h"

// WheelIO: SetData(force), then SetControl 0, 8, 0 latches it as the force
// (bit 7 the direction, bits 0..6 its strength); SetControl 0, 2, 0 latches
// a command (0xc0 motor off, 0xc2 on, 0xe0..0xe3 its watchdog).
static uint8_t data, control;
static float force;
static int motorOn;

int SetIOPerm(void) { return 0; }

void SetData(uint8_t value) { data = value; }

void SetControl(uint8_t value)
{
    if (value == 8 && control != 8)
        force = (data & 0x7f) / 127.f * (data & 0x80 ? -1.f : 1.f);
    else if (value == 2 && control != 2 && (data == 0xc0 || data == 0xc2))
        motorOn = data == 0xc2;
    control = value;
}

// The force the game asks of the handlebar, -1..1 (0 with the motor off):
// a centering spring it computes from where the handlebar is (positive to
// the left, as evdevFfbConstant's), on from the first game's start. Sent to
// the device steering (ANALOGUE_1), else the first with force feedback, if
// it is a wheel: a pad's rumble would buzz at every lean (a pad gets the
// seat's rumble instead: sb3PadRumble).
static void sb3PadRumble(void);
void sb3FfbUpdate(void)
{
    static int opened;
    if (!opened)
    {
        const char *path = unityAnalogDevice(0);
        char scan[32];
        opened = 1;
        if (path && !evdevFfbOpenPath("sb3", path))
            unityLog("%s steers but has no force feedback\n", path);
        for (int i = 0; !path && i < 64; i++)
        {
            snprintf(scan, sizeof(scan), "/dev/input/event%d", i);
            if (evdevFfbOpenPath("sb3", scan))
                break;
        }
    }
    if (evdevFfbWheel())
        evdevFfbConstant(motorOn ? force : 0.f);
    else
        sb3PadRumble();
}

// A pad (its strong motor) rumbles as the cabinet's seat does, from what
// the game plays on it (sb3RumbleState): a light purr by the engine's revs,
// and a knock at each hit (walls, landings, crashes, other riders), fading
// over about 250 ms. Read every few RIO samples (Mono calls).
#define RUMBLE_READ_EVERY 4  // RIO samples: 32 ms
#define RUMBLE_IDLE 0.06f    // the purr at 1000 rpm..
#define RUMBLE_REDLINE 0.22f // ..and at 7700
#define RUMBLE_HIT 1.f       // a wall, a landing, a crash
#define RUMBLE_CAR_HIT 0.7f  // another rider
#define RUMBLE_FADE 0.93f    // the knock's, per sample (8 ms)

static void sb3PadRumble(void)
{
    static unsigned samples;
    static float purr, knock, played = -1.f;
    static int trace = -1;
    float strength;

    if (trace < 0)
        trace = getenv("SB3_TRACE_RUMBLE") != NULL;
    knock *= RUMBLE_FADE;
    if (samples++ % RUMBLE_READ_EVERY == 0)
    {
        float rpm;
        int hit;
        purr = 0.f;
        if (sb3RumbleState(&rpm, &hit) && rpm > 0.f)
        {
            float t = (rpm - 1000.f) / 6700.f;
            t = t < 0.f ? 0.f : t > 1.f ? 1.f : t;
            purr = RUMBLE_IDLE + (RUMBLE_REDLINE - RUMBLE_IDLE) * t;
        }
        if (hit & 1)
            knock = RUMBLE_HIT;
        else if (hit & 2 && knock < RUMBLE_CAR_HIT)
            knock = RUMBLE_CAR_HIT;
        if (trace && hit)
            unityLog("pad rumble: hit %d (rpm %.0f)\n", hit, rpm);
    }
    strength = knock > purr ? knock : purr;
    if (strength < 0.02f)
        strength = 0.f;
    // Steps of 1/50 are enough: fewer rumble updates.
    strength = (float)(int)(strength * 50.f + 0.5f) / 50.f;
    if (strength != played)
    {
        if (trace && (strength == 0.f || played <= 0.f))
            unityLog("pad rumble: %.2f\n", strength);
        evdevFfbVibration(played = strength);
    }
}

typedef void (*WebCamCVLog)(const char *);
int WebCamCV_SetLog(WebCamCVLog cb) { (void)cb; return 0; }
void WebCamCV_PushLogMessagesToUnity(void) {}
void WebCamCV_Create(void) {}
void WebCamCV_Destroy(void) {}
void WebCamCV_Start(void) {}
void WebCamCV_Stop(void) {}
int WebCamCV_IsOpen(int placement) { (void)placement; return 0; }
int WebCamCV_GetWidth(int placement) { (void)placement; return 0; }
int WebCamCV_GetHeight(int placement) { (void)placement; return 0; }
int WebCamCV_GetBuf(int placement, uint8_t *buf, int len) { (void)placement; (void)buf; (void)len; return 0; }
float WebCamCV_GetBrightness(int p) { (void)p; return 0.f; }
void WebCamCV_SetBrightness(int p, float v) { (void)p; (void)v; }
float WebCamCV_GetContrast(int p) { (void)p; return 0.f; }
void WebCamCV_SetContrast(int p, float v) { (void)p; (void)v; }
float WebCamCV_GetSaturation(int p) { (void)p; return 0.f; }
void WebCamCV_SetSaturation(int p, float v) { (void)p; (void)v; }
float WebCamCV_GetHue(int p) { (void)p; return 0.f; }
void WebCamCV_SetHue(int p, float v) { (void)p; (void)v; }
void WebCamCV_SetSwap(int v) { (void)v; }
