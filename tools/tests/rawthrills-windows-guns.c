// Windows raw-gun and JAMMA regression, without game binaries or physical guns.
// Cross-compile with mingw32, -Isrc -Isrc/SDL3 -Isrc/minhook/include,
// libs/win32/libSDL3.a and the same Windows libraries as the loader.
#include <windows.h>
#include <assert.h>
#include <math.h>
#include <stdarg.h>
static RAWINPUT packet;
static SHORT keys[256];
static SHORT WINAPI testKeys(int k)
{
    SHORT v = keys[k];
    keys[k] &= 0x8000;
    return v;
}
static DWORD WINAPI testTicks(void)
{
    static DWORD t = 100;
    return t += 5;
}
static UINT WINAPI testRaw(HRAWINPUT h, UINT cmd, LPVOID data, PUINT size, UINT head)
{
    *(RAWINPUT *)data = packet;
    return sizeof(packet);
}
static HWND WINAPI testWindow(void)
{
    return (HWND)1;
}
static DWORD WINAPI testPid(HWND h, LPDWORD p)
{
    *p = GetCurrentProcessId();
    return 1;
}
static BOOL WINAPI testRect(HWND h, LPRECT r)
{
    *r = (RECT){0, 0, 1920, 1080};
    return TRUE;
}
static BOOL WINAPI testClient(HWND h, LPPOINT p)
{
    return TRUE;
}
static int WINAPI testMetric(int m)
{
    return m == SM_CXSCREEN ? 1920 : 1080;
}
#define GetAsyncKeyState testKeys
#define GetTickCount testTicks
#define GetRawInputData testRaw
#define GetForegroundWindow testWindow
#define GetWindowThreadProcessId testPid
#define GetClientRect testRect
#define ScreenToClient testClient
#define GetSystemMetrics testMetric
#include "../../src/loader/common/desktopInput.c"
#include "../../src/loader/rawthrills/rtJamma.c"
#include "../../src/loader/rawthrills/rtGames.c"
static EmulatorConfig config;
EmulatorConfig *getConfig(void)
{
    return &config;
}
int logGeneric(int l, const char *f, int n, const char *m, ...)
{
    return 0;
}
int frameScaleWindowToGame(float *x, float *y)
{
    *x = (*x - .1f) / .8f;
    *y = (*y - .1f) / .8f;
    return *x >= 0 && *x <= 1 && *y >= 0 && *y <= 1;
}
int frameScaleGunToGame(float *x, float *y)
{
    return frameScaleWindowToGame(x, y);
}
int rtSwitchTaps(JVSIO *io, int p, uint32_t b, unsigned int *l)
{
    return 0;
}
static int events[16], nevents;
static GunPosition position;
static void boardSize(int *width, int *height)
{
    *width = 1280;
    *height = 720;
}
static int event(int e, const void *d)
{
    events[nevents++] = e;
    if (e == 0x45)
        position = *(const GunPosition *)d;
    return 0;
}
static void report(int player, int x, int y, USHORT flags, USHORT buttons)
{
    memset(&packet, 0, sizeof(packet));
    packet.header.dwType = RIM_TYPEMOUSE;
    packet.header.hDevice = rawMouse[player];
    packet.data.mouse.usFlags = flags;
    packet.data.mouse.lLastX = x;
    packet.data.mouse.lLastY = y;
    packet.data.mouse.usButtonFlags = buttons;
    rawGunInput((HRAWINPUT)1);
}
static void startTap(USHORT key)
{
    memset(&packet, 0, sizeof(packet));
    packet.header.dwType = RIM_TYPEKEYBOARD;
    packet.data.keyboard.VKey = key;
    rawGunInput((HRAWINPUT)1);
    packet.data.keyboard.Flags = RI_KEY_BREAK;
    rawGunInput((HRAWINPUT)1);
}
int main(void)
{
    rawGunsActive = 1;
    rawGunsByName = 1;
    rawMouseCount = 2;
    rawMouse[0] = (HANDLE)10;
    rawMouse[1] = (HANDLE)11;
    rawGunPinned[0] = 0;
    rawGunPinned[1] = 1;
    report(0, 19661, 32768, MOUSE_MOVE_ABSOLUTE, 0);
    report(1, 45875, 32768, MOUSE_MOVE_ABSOLUTE, 0);
    // A Start tap already released between polls must still reach each player.
    startTap('1');
    startTap('2');
    jammaGame = rtGetGame(TERMINATOR_SALVATION_RT);
    assert(jammaGame);
    postEvent = event;
    gunPositionSize = boardSize;
    pollDesktopPointer();
    assert(desktop.state.inputSwitch[PLAYER_1] & BUTTON_START);
    assert(desktop.state.inputSwitch[PLAYER_2] & BUTTON_START);
    float x, y;
    assert(rtJammaPosition(&desktop, ANALOGUE_3, ANALOGUE_4, &x, &y));
    assert(fabsf(x - .75f) < .002f);
    // A P2 trigger-only report must retain its independent aim and leave P1 up.
    report(1, 0, 0, 0, RI_MOUSE_LEFT_BUTTON_DOWN);
    pollDesktopPointer();
    assert(!(desktop.state.inputSwitch[PLAYER_1] & BUTTON_1));
    assert(desktop.state.inputSwitch[PLAYER_2] & BUTTON_1);
    assert(!(desktop.state.inputSwitch[PLAYER_1] & BUTTON_START));
    assert(!(desktop.state.inputSwitch[PLAYER_2] & BUTTON_START));
    updateGun(1, &desktop);
    assert(nevents == 2);
    assert(events[0] == 0x45 && events[1] == T4_GUN1_SHOT);
    assert(position.id == 1 && abs(position.x - 960) < 2 && abs(position.y - 360) < 2);
    // Moving P2 while firing must update its board aim before further shots.
    report(1, 32768, 26214, MOUSE_MOVE_ABSOLUTE, 0);
    pollDesktopPointer();
    nevents = 0;
    updateGun(1, &desktop);
    assert(nevents == 1 && events[0] == 0x45);
    assert(abs(position.x - 640) < 2 && abs(position.y - 270) < 2);
    report(1, 0, 0, 0, RI_MOUSE_LEFT_BUTTON_UP);
    pollDesktopPointer();
    nevents = 0;
    updateGun(1, &desktop);
    assert(nevents == 2 && events[1] == T4_GUN1_SHOT + 1);
    puts("PASS: independent gun aim, P1/P2 Start taps, P2 held-fire motion, position-before-shot and release");
}
const WheelMap *wheelMap(void)
{
    static WheelMap m;
    return &m;
}
int wheelIsJoystick(SDL_JoystickID id)
{
    return 0;
}
int wheelGamepadButtonHeld(SDL_Joystick *w, SDL_GamepadButton b)
{
    return 0;
}
JVSIO *getJVSIO(void)
{
    assert(0);
    return NULL;
}
int bridgeGlutGetModifiers(void)
{
    assert(0);
    return 0;
}
int rtIoSwitchState(const RtIoInput *i, JVSIO *j)
{
    assert(0);
    return 0;
}
void rtSwitchCount(uint32_t *c, int *w, int h, int t, int i)
{
    assert(0);
}
void trackballTake(int *x, int *y)
{
    assert(0);
}
void *rtTrampoline(const char *n, size_t z)
{
    assert(0);
    return NULL;
}
void *rtSymbol(const char *n)
{
    assert(0);
    return NULL;
}
int rtDetour(const char *n, void *p)
{
    assert(0);
    return 0;
}
