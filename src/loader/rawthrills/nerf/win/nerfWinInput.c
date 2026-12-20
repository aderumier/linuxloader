// Nerf's RIO1 on Windows: mouse for P1, plus the first two SDL gamepads,
// or two light guns through Raw Input ([Input] ENABLE_RAW_GUNS); TCP input:
// the launcher's guns instead of them all.
// Sample on the game's RIO thread so Mono's calibration stays on its thread.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <SDL3/SDL.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include "../../unity/unity.h"
#include "../../../input/tcpInput.h"
#include "../../../input/tcpNames.h"

int unityWinFocused(void);
static SDL_Gamepad *pads[2];
static float aim[2][2] = {{.5f, .5f}, {.5f, .5f}};
static DWORD lastMs, lastScan;
static int sdlReady;

// ---------------------------------------------------------------------------
// Two light guns, each its own HID mouse in absolute mode (Sinden, GUN4IR),
// as linuxloader.exe reads them (desktopInput.c): Raw Input on a hidden
// message-only window (RIDEV_INPUTSINK), by device, whatever window has
// the focus. Player n's gun is the mouse whose device name contains [Input]
// PLAYER_n_GUN, else the first two mice reporting absolute positions,
// sorted by device name. The guns' Start buttons (keyboard 1 and 2) are
// read there too, so a tap shorter than a poll still starts.
#define RAW_MICE 32
static int rawGuns;
static HANDLE rawMouse[RAW_MICE];
static char rawName[RAW_MICE][256];
static int rawCount, rawOrder[RAW_MICE];
static volatile LONG rawX[RAW_MICE], rawY[RAW_MICE], rawAbs[RAW_MICE], rawButtons[RAW_MICE];
static volatile LONG rawStartHeld[2], rawStartPressed[2];
static char rawWant[2][128];

static int nameMatches(const char *name, const char *want)
{
    size_t n = strlen(want);
    for (const char *p = name; *p; p++)
        if (!_strnicmp(p, want, n))
            return 1;
    return 0;
}

static int rawGunMouse(int player)
{
    int found = 0;
    if (rawWant[player][0])
    {
        for (int m = 0; m < rawCount; m++)
            if (nameMatches(rawName[m], rawWant[player]))
                return m;
        return -1;
    }
    for (int i = 0; i < rawCount; i++)
        if (rawAbs[rawOrder[i]] && found++ == player)
            return rawOrder[i];
    return -1;
}

static void rawInput(HRAWINPUT handle)
{
    RAWINPUT ri;
    UINT size = sizeof(ri);
    int m;
    if (GetRawInputData(handle, RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) == (UINT)-1)
        return;
    if (ri.header.dwType == RIM_TYPEKEYBOARD)
    {
        int p = ri.data.keyboard.VKey == '1' ? 0 : ri.data.keyboard.VKey == '2' ? 1 : -1;
        if (p >= 0)
        {
            int held = !(ri.data.keyboard.Flags & RI_KEY_BREAK) && unityWinFocused();
            if (held && !rawStartHeld[p])
                InterlockedExchange(&rawStartPressed[p], 1);
            rawStartHeld[p] = held;
        }
        return;
    }
    if (ri.header.dwType != RIM_TYPEMOUSE)
        return;
    for (m = 0; m < rawCount && rawMouse[m] != ri.header.hDevice; m++)
        ;
    if (m == rawCount)
        return;
    if (ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)
    {
        if (!rawAbs[m])
            unityLog("gun: mouse %d reports absolute positions (%s)\n", m + 1, rawName[m]);
        rawX[m] = ri.data.mouse.lLastX;
        rawY[m] = ri.data.mouse.lLastY;
        rawAbs[m] = 1;
    }
    LONG held = rawButtons[m];
    USHORT f = ri.data.mouse.usButtonFlags;
    if (f & RI_MOUSE_LEFT_BUTTON_DOWN) held |= 1;
    if (f & RI_MOUSE_LEFT_BUTTON_UP) held &= ~1;
    if (f & RI_MOUSE_RIGHT_BUTTON_DOWN) held |= 2;
    if (f & RI_MOUSE_RIGHT_BUTTON_UP) held &= ~2;
    rawButtons[m] = held;
}

static int rawRegister(HWND hwnd)
{
    RAWINPUTDEVICE rid[2] = {{0x01, 0x02, RIDEV_INPUTSINK, hwnd}, {0x01, 0x06, RIDEV_INPUTSINK, hwnd}};
    return RegisterRawInputDevices(rid, 2, sizeof(rid[0]));
}

static LRESULT CALLBACK rawWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_INPUT)
        rawInput((HRAWINPUT)lp);
    else if (msg == WM_TIMER)
    {
        // Another registration in the process (Unity's) takes the mice
        // from this window: take them back.
        RAWINPUTDEVICE devs[16];
        UINT n = 16;
        int ours = 0;
        if (GetRegisteredRawInputDevices(devs, &n, sizeof(devs[0])) != (UINT)-1)
            for (UINT i = 0; i < n; i++)
                ours |= devs[i].usUsage == 0x02 && devs[i].hwndTarget == hwnd;
        if (!ours)
        {
            unityLog("gun: the mice's raw input was taken, registered again\n");
            rawRegister(hwnd);
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int compareNames(const void *a, const void *b)
{
    return _stricmp(rawName[*(const int *)a], rawName[*(const int *)b]);
}

static DWORD WINAPI rawThread(LPVOID arg)
{
    RAWINPUTDEVICELIST list[RAW_MICE * 2];
    UINT n = RAW_MICE * 2;
    WNDCLASSW wc = {0};
    HWND hwnd;
    MSG msg;
    (void)arg;
    if (GetRawInputDeviceList(list, &n, sizeof(list[0])) == (UINT)-1)
        n = 0;
    for (UINT i = 0; i < n && rawCount < RAW_MICE; i++)
    {
        UINT size = sizeof(rawName[0]);
        if (list[i].dwType != RIM_TYPEMOUSE)
            continue;
        rawMouse[rawCount] = list[i].hDevice;
        if (GetRawInputDeviceInfoA(list[i].hDevice, RIDI_DEVICENAME, rawName[rawCount], &size) == (UINT)-1)
            rawName[rawCount][0] = 0;
        unityLog("gun: mouse %d %s\n", rawCount + 1, rawName[rawCount]);
        rawOrder[rawCount] = rawCount;
        rawCount++;
    }
    qsort(rawOrder, rawCount, sizeof(rawOrder[0]), compareNames);
    wc.lpfnWndProc = rawWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"NerfRawGuns";
    RegisterClassW(&wc);
    hwnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, wc.hInstance, NULL);
    if (!hwnd || !rawRegister(hwnd))
    {
        unityLog("gun: raw input not registered (error %lu): the mouse is player 1's gun\n", GetLastError());
        rawGuns = 0;
        return 0;
    }
    SetTimer(hwnd, 1, 1000, NULL);
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

static void rawGunsStart(void)
{
    const char *v;
    if (!unityIniInt("Input", "ENABLE_RAW_GUNS", 1))
        return;
    for (int p = 0; p < 2; p++)
        if ((v = unityIniValue("Input", p ? "PLAYER_2_GUN" : "PLAYER_1_GUN")))
            snprintf(rawWant[p], sizeof(rawWant[p]), "%s", v);
    rawGuns = 1;
    CloseHandle(CreateThread(NULL, 0, rawThread, NULL, 0, NULL));
}

// Both guns' aims (0..1 of the window) and buttons, once both are known.
static int rawGunsSample(UnityInput *in, HWND window, const RECT *rc)
{
    static int logged;
    int mouse[2];
    if (!rawGuns)
        return 0;
    for (int p = 0; p < 2; p++)
        if (InterlockedExchange(&rawStartPressed[p], 0) || rawStartHeld[p])
            in->switches[p ? RIO_START2_SW : RIO_START1_SW] = 1;
    for (int p = 0; p < 2; p++)
        if ((mouse[p] = rawGunMouse(p)) < 0)
            return 0;
    if (!logged)
    {
        logged = 1;
        unityLog("gun: player 1 mouse %d, player 2 mouse %d\n", mouse[0] + 1, mouse[1] + 1);
    }
    for (int p = 0; p < 2; p++)
    {
        int m = mouse[p];
        LONG held = rawButtons[m];
        POINT pt = {(LONG)((double)rawX[m] * GetSystemMetrics(SM_CXSCREEN) / 65536.0),
                    (LONG)((double)rawY[m] * GetSystemMetrics(SM_CYSCREEN) / 65536.0)};
        if (rawAbs[m] && ScreenToClient(window, &pt))
        {
            aim[p][0] = (float)pt.x / rc->right;
            aim[p][1] = (float)pt.y / rc->bottom;
        }
        in->switches[p ? RIO_DASH_SW : RIO_GEAR3_SW] |= (held & 1) != 0;
        in->switches[p ? RIO_GEAR4_SW : RIO_GEAR1_SW] |= (held & 2) != 0;
    }
    return 1;
}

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
    if (tcpInputEnabled())
    {
        tcpNamesStart();
        unityLog("input: the launcher's\n");
        return;
    }
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    sdlReady = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    rawGunsStart();
    unityLog("input: %s, keyboard, two gamepads%s\n", rawGuns ? "two raw input guns" : "mouse P1",
             sdlReady ? "" : " (SDL unavailable)");
}

// Each player's fire is their Start too: a player starts or joins with
// the gun (or the mouse, or the pad) alone.
static void fireStarts(UnityInput *in)
{
    in->switches[RIO_START1_SW] |= in->switches[RIO_GEAR3_SW];
    in->switches[RIO_START2_SW] |= in->switches[RIO_DASH_SW];
}

void unityInputSample(UnityInput *in)
{
    if (tcpInputEnabled())
    {
        memset(in, 0, sizeof(*in));
        unityTcpState(in);
        fireStarts(in);
        return;
    }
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
    int guns = GetClientRect(window, &rc) && rc.right > 0 && rc.bottom > 0 && rawGunsSample(in, window, &rc);
    // One gun or the mouse: the Windows cursor, player 1's.
    if (!guns && GetCursorPos(&pt) && ScreenToClient(window, &pt) && rc.right > 0 && rc.bottom > 0)
    {
        static POINT previous = {-1, -1};
        if (pt.x != previous.x || pt.y != previous.y)
        {
            aim[0][0] = (float)pt.x / rc.right;
            aim[0][1] = (float)pt.y / rc.bottom;
            previous = pt;
        }
    }
    if (!guns)
    {
        in->switches[RIO_GEAR3_SW] |= (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        in->switches[RIO_GEAR1_SW] |= (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
    }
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
    fireStarts(in);
}
