// Superbikes 3 on Windows: what the players hold (unity.h's UnityInput, see
// unityInput.c for Linux's), sampled every UNITY_POLL_MS by a thread of its
// own:
//   - the keyboard, while the game's window has it: the game's keys
//     (UnityGame.keys) and its desktop ride (UnityGame.desktopState), their
//     X keysyms read as Windows virtual keys;
//   - a wheel (the loader's wheel map, input/wheelSetup.h: --setup-wheel or
//     controls.ini): the handlebar, throttle and brake (ANALOGUE_1..3), its
//     buttons as a pad's;
//   - else the first gamepad: the left stick (or the d-pad) leans, the right
//     trigger throttles, the left one brakes; Start, Back (coin), B (view),
//     Y (music), the shoulders the volume.
// A wheel's or a pad's analog sample takes the place of the keyboard ride
// (UnityGame.evdevState then sees it, as Linux's [EVDEV] mode).
//
// TCP input: the launcher's stick instead of them all.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>
#include <SDL3/SDL.h>
#include "../sb3.h"
#include "../../../input/wheelSetup.h"
#include "../../../input/tcpInput.h"
#include "../../../input/tcpNames.h"

int unityWinFocused(void);

static SRWLOCK lock = SRWLOCK_INIT;
static UnityInput state;

// The X keysyms the games' maps use, as virtual keys.
static int virtualKey(unsigned long keysym)
{
    if (keysym >= 'a' && keysym <= 'z')
        return (int)(keysym - 'a' + 'A');
    if ((keysym >= 'A' && keysym <= 'Z') || (keysym >= '0' && keysym <= '9'))
        return (int)keysym;
    if (keysym == ' ')
        return VK_SPACE;
    if (keysym >= 0xffbe && keysym <= 0xffc9) // F1..F12
        return VK_F1 + (int)(keysym - 0xffbe);
    switch (keysym)
    {
    case 0xff0d: return VK_RETURN;
    case 0xff1b: return VK_ESCAPE;
    case 0xff09: return VK_TAB;
    case 0xff08: return VK_BACK;
    case 0xff51: return VK_LEFT;
    case 0xff52: return VK_UP;
    case 0xff53: return VK_RIGHT;
    case 0xff54: return VK_DOWN;
    case 0xff55: return VK_PRIOR;
    case 0xff56: return VK_NEXT;
    case 0xff50: return VK_HOME;
    case 0xff57: return VK_END;
    case 0xff63: return VK_INSERT;
    case 0xffff: return VK_DELETE;
    case 0xffe1: return VK_LSHIFT;
    case 0xffe2: return VK_RSHIFT;
    case 0xffe3: return VK_LCONTROL;
    case 0xffe4: return VK_RCONTROL;
    case 0xffe9: return VK_LMENU;
    case 0xffea: return VK_RMENU;
    }
    return 0;
}

// Read live (the keys argument is X's keymap on Linux): only while the
// game's window has the keyboard.
int unityKeysymDown(const char keys[32], unsigned long keysym)
{
    int vk = virtualKey(keysym);
    (void)keys;
    return vk && unityWinFocused() && (GetAsyncKeyState(vk) & 0x8000);
}

const char *unityAnalogDevice(int a)
{
    (void)a;
    return NULL;
}

// ---------------------------------------------------------------------------
// The wheel and the pad, through SDL 3.

static SDL_Joystick *wheel;
static SDL_Gamepad *pad;

static void devicesUpdate(void)
{
    static Uint64 lastScan;
    Uint64 now = SDL_GetTicks();
    int count = 0;
    SDL_JoystickID *ids;

    SDL_UpdateJoysticks();
    SDL_UpdateGamepads();
    if (wheel && !SDL_JoystickConnected(wheel))
    {
        unityLog("input: the wheel is gone\n");
        SDL_CloseJoystick(wheel);
        wheel = NULL;
    }
    if (pad && !SDL_GamepadConnected(pad))
    {
        unityLog("input: the pad is gone\n");
        SDL_CloseGamepad(pad);
        pad = NULL;
    }
    if ((wheel && pad) || now - lastScan < 1000)
        return;
    lastScan = now;
    ids = SDL_GetJoysticks(&count);
    for (int i = 0; ids && i < count; i++)
    {
        if (!wheel && wheelIsJoystick(ids[i]) && (wheel = SDL_OpenJoystick(ids[i])))
            unityLog("input: the wheel is %s\n", SDL_GetJoystickName(wheel));
        else if (!pad && !wheelIsJoystick(ids[i]) && !wheelLightGun(ids[i]) && SDL_IsGamepad(ids[i]) && (pad = SDL_OpenGamepad(ids[i])))
            unityLog("input: the pad is %s\n", SDL_GetGamepadName(pad));
    }
    SDL_free(ids);
}

// An axis of the wheel, 0..1 from its released or left end (-1: none).
static float wheelAxis(int axis, int inverted, int centred)
{
    float v;
    if (axis < 0)
        return -1.f;
    v = (SDL_GetJoystickAxis(wheel, axis) + 32768) / 65535.f;
    if (inverted)
        v = 1.f - v;
    (void)centred;
    return v < 0.f ? 0.f : v > 1.f ? 1.f : v;
}

// The pad's buttons (a wheel's, mapped as a pad's) on the cabinet's switches.
static void padButtons(UnityInput *in, int (*held)(SDL_GamepadButton))
{
    if (held(SDL_GAMEPAD_BUTTON_START) || held(SDL_GAMEPAD_BUTTON_SOUTH))
        in->switches[RIO_START1_SW] = 1;
    if (held(SDL_GAMEPAD_BUTTON_BACK))
        in->switches[RIO_COIN1_SW] = 1;
    if (held(SDL_GAMEPAD_BUTTON_EAST))
        in->switches[RIO_VIEW1_SW] = 1;
    if (held(SDL_GAMEPAD_BUTTON_NORTH))
        in->switches[RIO_TUNES_SW] = 1;
    if (held(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER))
        in->switches[RIO_VOL_UP_SW] = 1;
    if (held(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER))
        in->switches[RIO_VOL_DN_SW] = 1;
}

static int wheelHeld(SDL_GamepadButton b)
{
    return wheelGamepadButtonHeld(wheel, b);
}

static int padHeld(SDL_GamepadButton b)
{
    return SDL_GetGamepadButton(pad, b);
}

// 1 if the wheel or the pad gave the sample its analog values.
static int deviceState(UnityInput *in)
{
    if (wheel)
    {
        const WheelMap *m = wheelMap();
        in->analog[0] = wheelAxis(m->steerAxis, m->steerInverted, 1);
        in->analog[1] = wheelAxis(m->gasAxis, m->gasInverted, 0);
        in->analog[2] = wheelAxis(m->brakeAxis, m->brakeInverted, 0);
        padButtons(in, wheelHeld);
        return in->analog[0] >= 0.f;
    }
    if (pad)
    {
        float x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX) / 32767.f;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT))
            x = -1.f;
        else if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT))
            x = 1.f;
        x = x < -1.f ? -1.f : x > 1.f ? 1.f : x;
        in->analog[0] = (x + 1.f) / 2.f;
        in->analog[1] = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) / 32767.f;
        in->analog[2] = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) / 32767.f;
        padButtons(in, padHeld);
        return 1;
    }
    return 0;
}

// ---------------------------------------------------------------------------

// The launcher's stick (TCP input).
static DWORD WINAPI tcpThread(void *arg)
{
    (void)arg;
    for (;;)
    {
        UnityInput in;
        memset(&in, 0, sizeof(in));
        unityTcpState(&in);
        AcquireSRWLockExclusive(&lock);
        state = in;
        ReleaseSRWLockExclusive(&lock);
        Sleep(UNITY_POLL_MS);
    }
    return 0;
}

static DWORD WINAPI inputThread(void *arg)
{
    int sdl;
    (void)arg;
    // The wheel and the pad are read whether the game's window has the
    // focus or not.
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!(sdl = SDL_InitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMEPAD)))
        unityLog("input: no gamepads or wheel (%s)\n", SDL_GetError());
    for (;;)
    {
        UnityInput in, last;
        memset(&in, 0, sizeof(in));
        for (int a = 0; a < 4; a++)
            in.analog[a] = -1.f;
        AcquireSRWLockShared(&lock);
        last = state;
        ReleaseSRWLockShared(&lock);

        for (const UnitySwitchKeysym *k = unityGame->keys; k && (k->keysym || k->sw); k++)
            if (unityKeysymDown(NULL, k->keysym))
                in.switches[k->sw] = 1;
        if (sdl)
            devicesUpdate();
        if (sdl && deviceState(&in))
        {
            if (unityGame->evdevState)
                unityGame->evdevState(&in);
        }
        else if (unityGame->desktopState)
            unityGame->desktopState(&in, &last, NULL);

        AcquireSRWLockExclusive(&lock);
        state = in;
        ReleaseSRWLockExclusive(&lock);
        Sleep(UNITY_POLL_MS);
    }
    return 0;
}

void unityInputInit(void)
{
    static LONG started;
    if (InterlockedExchange(&started, 1))
        return;
    for (int a = 0; a < 4; a++)
        state.analog[a] = -1.f;
    if (tcpInputEnabled())
    {
        tcpNamesStart();
        unityLog("input: the launcher's\n");
        CloseHandle(CreateThread(NULL, 0, tcpThread, NULL, 0, NULL));
        return;
    }
    wheelMap(); // while the current directory is the game's
    unityLog("input: the keyboard, a wheel or gamepad 1\n");
    CloseHandle(CreateThread(NULL, 0, inputThread, NULL, 0, NULL));
}

void unityInputSample(UnityInput *in)
{
    AcquireSRWLockShared(&lock);
    *in = state;
    ReleaseSRWLockShared(&lock);
}
