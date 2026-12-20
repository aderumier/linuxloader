// TCP input (tcpInput.c): the effects go to the launcher, which plays them
// on the players' devices; none is opened here. (Weak on Linux: the 64-bit
// loader's library has no TCP input yet.)
#include "tcpInput.h"
#ifdef __linux__
int tcpInputEnabled(void) __attribute__((weak));
#define TCP_FFB (tcpInputEnabled && tcpInputEnabled())
#else
#define TCP_FFB tcpInputEnabled()
#endif

#ifdef __linux__
// Force feedback on one evdev device (see evdevFfb.h).

#include <fcntl.h>
#include <linux/input.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "evdevFfb.h"
#include "../log/log.h"

typedef struct
{
    struct ff_effect effect;
    int level; // last level sent, -1: none
} Effect;

static const char *ffbWho = "FFB";
static int ffbFd = -1;
static int ffbConstant; // else rumble
static int ffbHasSpring, ffbHasFriction, ffbHasDamper, ffbHasAutocenter, ffbHasSine;
static Effect constantEffect, springEffect, damperEffect, vibrationEffect;
static int autocenterLevel = -1;

#define test_bit(bit, array) ((array[(bit) / (8 * sizeof(long))] >> ((bit) % (8 * sizeof(long)))) & 1)

static void initEffect(Effect *e, uint16_t type)
{
    memset(e, 0, sizeof(*e));
    e->effect.type = type;
    e->effect.id = -1;
    e->level = -1;
}

static void sendEvent(uint16_t code, int32_t value)
{
    struct input_event ev = {.type = EV_FF, .code = code, .value = value};
    if (write(ffbFd, &ev, sizeof(ev)) < 0)
        log_error("%s: force feedback event %u failed", ffbWho, code);
}

static void setAutocenter(int level)
{
    if (ffbFd < 0 || !ffbHasAutocenter || level == autocenterLevel)
        return;
    sendEvent(FF_AUTOCENTER, level);
    autocenterLevel = level;
}

// Opens a device for force feedback if it has any: 1 if it does.
static int ffbOpenPath(const char *path)
{
    unsigned long features[(FF_CNT + 8 * sizeof(long) - 1) / (8 * sizeof(long))] = {0};
    int fd = open(path, O_RDWR | O_CLOEXEC);

    if (fd < 0)
        return 0;
    if (ioctl(fd, EVIOCGBIT(EV_FF, sizeof(features)), features) < 0 ||
        (!test_bit(FF_CONSTANT, features) && !test_bit(FF_RUMBLE, features)))
    {
        close(fd);
        return 0;
    }
    ffbFd = fd;
    ffbConstant = test_bit(FF_CONSTANT, features);
    ffbHasSpring = ffbConstant && test_bit(FF_SPRING, features);
    ffbHasFriction = ffbConstant && test_bit(FF_FRICTION, features);
    ffbHasDamper = ffbConstant && test_bit(FF_DAMPER, features);
    ffbHasAutocenter = ffbConstant && test_bit(FF_AUTOCENTER, features);
    ffbHasSine = ffbConstant && test_bit(FF_PERIODIC, features) && test_bit(FF_SINE, features);

    if (test_bit(FF_GAIN, features))
        sendEvent(FF_GAIN, 0xffff);
    // The game centers the wheel itself.
    setAutocenter(0);

    if (ffbConstant)
    {
        initEffect(&constantEffect, FF_CONSTANT);
        constantEffect.effect.direction = 0x4000; // positive levels pull to the left
    }
    else
        initEffect(&constantEffect, FF_RUMBLE);
    initEffect(&springEffect, FF_SPRING);
    initEffect(&damperEffect, ffbHasDamper ? FF_DAMPER : FF_FRICTION);
    if (ffbHasSine)
    {
        initEffect(&vibrationEffect, FF_PERIODIC);
        vibrationEffect.effect.direction = 0x4000;
        vibrationEffect.effect.u.periodic.waveform = FF_SINE;
        vibrationEffect.effect.u.periodic.period = 60; // ms, as the Windows arcade loader's
    }
    else
        initEffect(&vibrationEffect, FF_RUMBLE);
    printf("%s: force feedback (%s%s%s%s) on %s\n", ffbWho, ffbConstant ? "wheel" : "rumble",
           ffbHasSpring ? ", spring" : "", ffbHasDamper ? ", damper" : ffbHasFriction ? ", friction" : "",
           ffbHasSine ? ", sine" : "", path);
    return 1;
}

int evdevFfbOpenPath(const char *who, const char *path)
{
    if (TCP_FFB)
        return 1;
    ffbWho = who;
    return ffbFd >= 0 || ffbOpenPath(path);
}

int evdevFfbWheel(void)
{
    if (TCP_FFB)
        return 1;
    return ffbFd >= 0 && ffbConstant;
}

// Uploaded once, then updated in place; plays until replaced.
static void upload(Effect *e, int level)
{
    int first = e->effect.id < 0;

    if (ioctl(ffbFd, EVIOCSFF, &e->effect) < 0)
    {
        log_error("%s: force feedback upload failed", ffbWho);
        close(ffbFd);
        ffbFd = -1;
        return;
    }
    if (first)
        sendEvent((uint16_t)e->effect.id, 1);
    e->level = level;
}

static float clamp(float v, float lo, float hi)
{
    if (!(v >= lo)) // NaN too
        return v > hi ? hi : lo;
    return v > hi ? hi : v;
}

void evdevFfbConstant(float force)
{
    if (TCP_FFB)
    {
        // positive pulls to the left here, to the right for the launcher
        tcpInputOutput(0, TCP_FFB_CONSTANT, (int)(-force * 10000));
        return;
    }
    if (ffbFd < 0)
        return;
    int level = (int)lrintf(clamp(force, -1.0f, 1.0f) * 0x7fff);
    if (level == constantEffect.level)
        return;

    if (ffbConstant)
        constantEffect.effect.u.constant.level = (int16_t)level;
    else
    {
        // A pad: the weak (high frequency) motor, as hard as the wheel is pushed.
        constantEffect.effect.u.rumble.strong_magnitude = 0;
        constantEffect.effect.u.rumble.weak_magnitude = (uint16_t)(abs(level) * 2);
    }
    upload(&constantEffect, level);
}

// A condition (spring, damper) centered, as hard both ways.
static void condition(Effect *e, int level)
{
    for (int axis = 0; axis < 2; axis++)
    {
        struct ff_condition_effect *c = &e->effect.u.condition[axis];
        c->right_coeff = c->left_coeff = (int16_t)level;
        c->right_saturation = c->left_saturation = 0xffff;
        c->deadband = 0;
        c->center = 0;
    }
    upload(e, level);
}

void evdevFfbSpring(float strength)
{
    if (TCP_FFB)
    {
        tcpInputOutput(0, TCP_FFB_SPRING, (int)(strength * 10000));
        return;
    }
    if (ffbFd < 0 || !ffbConstant)
        return;
    int level = (int)lrintf(clamp(strength, 0.0f, 1.0f) * 0x7fff);
    if (ffbHasSpring)
    {
        if (level != springEffect.level)
            condition(&springEffect, level);
    }
    else
        setAutocenter(level * 2);
}

void evdevFfbDamper(float strength)
{
    if (TCP_FFB)
    {
        tcpInputOutput(0, TCP_FFB_DAMPER, (int)(strength * 10000));
        return;
    }
    if (ffbFd < 0 || !(ffbHasDamper || ffbHasFriction))
        return;
    int level = (int)lrintf(clamp(strength, 0.0f, 1.0f) * 0x7fff);
    if (level != damperEffect.level)
        condition(&damperEffect, level);
}

// A vibration: a sine on a wheel that has one, a pad's strong rumble motor.
void evdevFfbVibration(float strength)
{
    if (TCP_FFB)
    {
        tcpInputOutput(0, TCP_FFB_VIBRATION, (int)(strength * 10000));
        return;
    }
    // A wheel without a sine may not rumble either (a failed upload closes it).
    if (ffbFd < 0 || (ffbConstant && !ffbHasSine))
        return;
    int level = (int)lrintf(clamp(strength, 0.0f, 1.0f) * 0x7fff);
    if (level == vibrationEffect.level)
        return;
    if (vibrationEffect.effect.type == FF_PERIODIC)
        vibrationEffect.effect.u.periodic.magnitude = (int16_t)level;
    else
    {
        vibrationEffect.effect.u.rumble.strong_magnitude = (uint16_t)(level * 2);
        vibrationEffect.effect.u.rumble.weak_magnitude = 0;
    }
    upload(&vibrationEffect, level);
}
#endif

#ifndef __linux__
// No evdev on Windows: the constant force goes to the first wheel's SDL
// haptics (the loader's own SDL 3, which the games' SDL 1.2 does not shadow
// here), else to the first gamepad's rumble, as on Linux: its weak (high
// frequency) motor, as hard as the wheel would be pushed. The other effects
// stay no-ops, no game of this port asks for them.

#include <SDL3/SDL.h>

#include "evdevFfb.h"
#include "wheelSetup.h"
#include "../log/log.h"

// A force changing by less is not worth a USB transfer on the game's thread.
#define FFB_MIN_CHANGE 164
#define FFB_MIN_INTERVAL_MS 10
// The wheel keeps a running force after the process is gone (Esc is an
// ExitProcess, and a crash asks nothing either): it only lasts this long unless
// renewed, so that it dies with the game.
#define FFB_LENGTH_MS 500
#define FFB_RENEW_MS 100

static SDL_Haptic *haptic;
static SDL_HapticEffect effect;
static int effectId = -1;
static Uint64 lastUpdate, lastRun;

int evdevFfbOpen(const char *who)
{
    if (TCP_FFB)
        return 1;
    int count = 0;
    SDL_JoystickID *ids;

    if (haptic)
        return 1;
    if (!SDL_InitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_HAPTIC))
    {
        log_warn("%s: no SDL haptics: %s", who, SDL_GetError());
        return 0;
    }
    wheelMap(); // While the current directory is the game's.
    ids = SDL_GetJoysticks(&count);
    for (int i = 0; ids && i < count && !haptic; i++)
    {
        SDL_Joystick *joystick;

        if (SDL_IsGamepad(ids[i]) || !(joystick = SDL_OpenJoystick(ids[i])))
            continue;
        if (SDL_IsJoystickHaptic(joystick) && (haptic = SDL_OpenHapticFromJoystick(joystick)) &&
            !(SDL_GetHapticFeatures(haptic) & SDL_HAPTIC_CONSTANT))
        {
            SDL_CloseHaptic(haptic);
            haptic = NULL;
        }
        if (haptic)
            log_info("%s: force feedback on %s", who, SDL_GetJoystickName(joystick));
        else
            SDL_CloseJoystick(joystick);
    }
    SDL_free(ids);
    return haptic != NULL;
}

int evdevFfbOpenPath(const char *who, const char *path)
{
    if (TCP_FFB)
        return 1;
    (void)path;
    return evdevFfbOpen(who);
}

int evdevFfbWheel(void)
{
    if (TCP_FFB)
        return 1;
    return haptic != NULL;
}

// No wheel: the first gamepad, opened again (once a second) when there is none.
static SDL_Gamepad *rumblePad(void)
{
    static SDL_Gamepad *pad;
    static Uint64 lastTry;
    Uint64 now = SDL_GetTicks();

    if (pad && !SDL_GamepadConnected(pad))
    {
        SDL_CloseGamepad(pad);
        pad = NULL;
    }
    if (!pad && (!lastTry || now - lastTry >= 1000))
    {
        int count = 0;
        SDL_JoystickID *ids;

        lastTry = now;
        if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD))
            return NULL;
        ids = SDL_GetGamepads(&count);
        if (ids && count > 0 && (pad = SDL_OpenGamepad(ids[0])))
            log_info("Force feedback: rumble on %s", SDL_GetGamepadName(pad));
        SDL_free(ids);
    }
    return pad;
}

// The weak motor as hard as the force; renewed as the wheel's effect is, so
// that it stops with the game.
static void rumble(float force)
{
    static int rumbleLevel = -1;
    static Uint64 lastRumble;
    SDL_Gamepad *pad = rumblePad();
    Uint64 now = SDL_GetTicks();
    int level = (int)(SDL_fabsf(force) * 65535);

    if (!pad)
        return;
    if (level == rumbleLevel && (level == 0 || now - lastRumble < FFB_RENEW_MS))
        return;
    if (level != rumbleLevel && level != 0 && now - lastRumble < FFB_MIN_INTERVAL_MS &&
        SDL_abs(level - rumbleLevel) < 2 * FFB_MIN_CHANGE)
        return;
    SDL_RumbleGamepad(pad, 0, (Uint16)level, level ? FFB_LENGTH_MS : 0);
    rumbleLevel = level;
    lastRumble = now;
}

void evdevFfbConstant(float force)
{
    if (TCP_FFB)
    {
        // positive pulls to the left here, to the right for the launcher
        tcpInputOutput(0, TCP_FFB_CONSTANT, (int)(-force * 10000));
        return;
    }
    Uint64 now;
    int level;

    if (!(force >= -1.f)) // NaN too
        force = force > 1.f ? 1.f : -1.f;
    force = force > 1.f ? 1.f : force;
    if (!haptic)
    {
        rumble(force);
        return;
    }
    // A positive level pulls the wheel to the left (measured on a Logitech
    // PRO Racing Wheel), as this function's force; --setup-wheel measures others.
    level = (int)(force * 32767);
    if (wheelMap()->ffbInverted)
        level = -level;
    now = SDL_GetTicks();
    if (effectId < 0)
    {
        effect.type = SDL_HAPTIC_CONSTANT;
        effect.constant.direction.type = SDL_HAPTIC_CARTESIAN;
        effect.constant.direction.dir[0] = 1;
        effect.constant.length = FFB_LENGTH_MS;
        effect.constant.level = (Sint16)level;
        effectId = SDL_CreateHapticEffect(haptic, &effect);
        if (effectId < 0 || !SDL_RunHapticEffect(haptic, effectId, 1))
        {
            log_warn("Force feedback: no constant force: %s", SDL_GetError());
            SDL_CloseHaptic(haptic);
            haptic = NULL;
        }
        lastUpdate = lastRun = now;
        return;
    }
    if (level != effect.constant.level && now - lastUpdate >= FFB_MIN_INTERVAL_MS &&
        (level == 0 || SDL_abs(level - effect.constant.level) >= FFB_MIN_CHANGE))
    {
        effect.constant.level = (Sint16)level;
        SDL_UpdateHapticEffect(haptic, effectId, &effect);
        lastUpdate = now;
    }
    if (effect.constant.level != 0 && now - lastRun >= FFB_RENEW_MS)
    {
        SDL_RunHapticEffect(haptic, effectId, 1);
        lastRun = now;
    }
}

void evdevFfbSpring(float strength)
{
    if (TCP_FFB)
    {
        tcpInputOutput(0, TCP_FFB_SPRING, (int)(strength * 10000));
        return;
    }
    (void)strength;
}

void evdevFfbDamper(float strength)
{
    if (TCP_FFB)
    {
        tcpInputOutput(0, TCP_FFB_DAMPER, (int)(strength * 10000));
        return;
    }
    (void)strength;
}

// A vibration (Namco N2's road joints): the pad's strong motor, until the
// caller's 0; a wheel has no sine here.
void evdevFfbVibration(float strength)
{
    if (TCP_FFB)
    {
        tcpInputOutput(0, TCP_FFB_VIBRATION, (int)(strength * 10000));
        return;
    }
    SDL_Gamepad *pad;
    int level;

    if (haptic || !(pad = rumblePad()))
        return;
    strength = strength > 1.f ? 1.f : strength > 0.f ? strength : 0.f;
    level = (int)(strength * 65535);
    SDL_RumbleGamepad(pad, (Uint16)level, 0, level ? 1000 : 0);
}
#endif
