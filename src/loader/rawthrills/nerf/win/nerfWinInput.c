// Nerf's RIO1 on Windows: mouse for P1, plus the first two SDL gamepads.
// Sample on the game's RIO thread so Mono's calibration stays on its thread.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <SDL3/SDL.h>
#include <string.h>
#include "../../unity/unity.h"

int unityWinFocused(void);
static SDL_Gamepad *pads[2];
static float aim[2][2] = {{.5f, .5f}, {.5f, .5f}};
static DWORD lastMs, lastScan;
static int sdlReady;

int unityKeysymDown(const char keys[32], unsigned long key)
{
    int vk = 0;
    (void)keys;
    if (key >= 'a' && key <= 'z') vk = (int)(key - 'a' + 'A');
    else if (key >= '0' && key <= '9') vk = (int)key;
    else if (key >= 0xffbe && key <= 0xffc9) vk = VK_F1 + (int)(key - 0xffbe);
    else if (key == 0xff55) vk = VK_PRIOR;
    else if (key == 0xff56) vk = VK_NEXT;
    return vk && unityWinFocused() && (GetAsyncKeyState(vk) & 0x8000);
}

const char *unityAnalogDevice(int a) { (void)a; return NULL; }

void unityInputInit(void)
{
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    sdlReady = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    unityLog("input: mouse P1, keyboard, two gamepads%s\n", sdlReady ? "" : " (SDL unavailable)");
}

void unityInputSample(UnityInput *in)
{
    DWORD now = GetTickCount();
    float dt = lastMs ? (now - lastMs) / 1000.f : 0.f;
    if (dt > .1f) dt = .1f;
    lastMs = now;
    memset(in, 0, sizeof(*in));
    for (int a = 0; a < 4; a++) in->analog[a] = -1.f;
    for (const UnitySwitchKeysym *k = unityGame->keys; k && (k->keysym || k->sw); k++)
        in->switches[k->sw] = unityKeysymDown(NULL, k->keysym) != 0;
    if (sdlReady)
    {
        SDL_UpdateGamepads();
        for (int p = 0; p < 2; p++)
            if (pads[p] && !SDL_GamepadConnected(pads[p]))
            { SDL_CloseGamepad(pads[p]); pads[p] = NULL; }
        if (now - lastScan > 1000)
        {
            int n = 0;
            SDL_JoystickID *ids = SDL_GetGamepads(&n);
            lastScan = now;
            for (int p = 0; ids && p < 2 && p < n; p++)
                if (!pads[p]) pads[p] = SDL_OpenGamepad(ids[p]);
            SDL_free(ids);
        }
    }
    if (!unityWinFocused()) return;
    POINT pt;
    RECT rc;
    HWND window = GetForegroundWindow();
    if (GetCursorPos(&pt) && ScreenToClient(window, &pt) && GetClientRect(window, &rc) && rc.right > 0 && rc.bottom > 0)
    {
        static POINT previous = {-1, -1};
        if (pt.x != previous.x || pt.y != previous.y)
        {
            aim[0][0] = (float)pt.x / rc.right;
            aim[0][1] = (float)pt.y / rc.bottom;
            previous = pt;
        }
    }
    in->switches[RIO_GEAR3_SW] |= (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    in->switches[RIO_GEAR1_SW] |= (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
    for (int p = 0; p < 2; p++)
    {
        SDL_Gamepad *pad = pads[p];
        if (pad)
        {
            for (int a = 0; a < 2; a++)
            {
                float d = SDL_GetGamepadAxis(pad, a ? SDL_GAMEPAD_AXIS_LEFTY : SDL_GAMEPAD_AXIS_LEFTX) / 32768.f;
                if (d < -.2f || d > .2f) aim[p][a] += d * dt * .8f;
            }
            in->switches[p ? RIO_START2_SW : RIO_START1_SW] |= SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_START);
            in->switches[p ? RIO_COIN2_SW : RIO_COIN1_SW] |= SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_BACK);
            in->switches[p ? RIO_DASH_SW : RIO_GEAR3_SW] |= SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_SOUTH) ||
                SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 16000;
            in->switches[p ? RIO_GEAR4_SW : RIO_GEAR1_SW] |= SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_EAST);
        }
        for (int a = 0; a < 2; a++)
        {
            if (aim[p][a] < 0.f) aim[p][a] = 0.f;
            if (aim[p][a] > 1.f) aim[p][a] = 1.f;
            in->analog[p * 2 + a] = aim[p][a];
        }
    }
}
