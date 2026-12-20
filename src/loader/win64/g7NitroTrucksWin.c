// Nitro Trucks on Windows (see ../rawthrills/g7/g7NitroTrucks.c for the
// switch and axis records, the alias table, the code hash and the wheel's
// calibration): the cabinet's controls from the keyboard, SDL's gamepads and
// a wheel (its axes, buttons and force direction from the user's wheel.ini,
// --setup-wheel's, as the 32-bit games'), its motor as the wheel's force.
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>
#include "ll64.h"
#include "../input/tcpInput.h"
#include "../config/iniParser.h"
#include "../rawthrills/g7/g7.h"

#define RAW_SWITCH 0x6300b0
#define RAW_AXIS 0x630690
#define RAW_FIRST 0x239
#define RAW_COUNT 0x60
#define ALIAS_COUNT 0x180e8f0
#define IO_SW_ALIAS 0x4aeda0
#define BOARD_TABLE 0x18a8dc0
#define AXIS_INPUT 0x62e5e0
#define ADJ_FIND 0x580590
#define GAME_FLOW_START 0x4179f0 // push %rbx; sub $0x70,%rsp
#define WHEEL_FORCE 0x4b1e40
#define PROC_RUNNING 0x5b1a70
#define PROC_LAUNCH 0x5b1ae0 // push %r15; push %r14; mov %rdi,%rdx
#define CODE_HASH 0x784630
#define CODE_HASH_IMPL 0xb158a0
#define CODE_START 0x414890
#define CODE_END 0x11b3639
#define WIZARD_PENDING 0x5e4630

enum
{
    IN_DIAG,
    IN_SERVICE,
    IN_VOL_UP,
    IN_VOL_DOWN,
    IN_COIN,
    IN_START,
    IN_BRAKE,
    IN_COUNT
};
static const int switchRaw[IN_COUNT] = {0x239, 0x23a, 0x23b, 0x23c, 0x23d, 0x240, 0x24c};
#define RAW_STEER 0x24a
#define RAW_THROTTLE 0x24b
#define AXIS_MAX 255.f

static uint32_t switchRecords[RAW_COUNT][20];

static float *axisRecord(int raw)
{
    int i = raw - RAW_FIRST;
    return (float *)(uintptr_t)(BOARD_TABLE + 0xaea8 + (i >> 5) * 0x2200 + (i & 31) * 0x50);
}

static SYSV uint32_t *(*rawSwitchOrig)(int);
static SYSV float *(*rawAxisOrig)(int);

static SYSV uint32_t *rawSwitch(int id)
{
    if (id < 0)
        return NULL;
    if (id >= RAW_FIRST && id < RAW_FIRST + RAW_COUNT)
        return switchRecords[id - RAW_FIRST];
    return rawSwitchOrig(id);
}

static SYSV float *rawAxis(int id)
{
    if (id < 0)
        return NULL;
    if (id >= RAW_FIRST && id < RAW_FIRST + RAW_COUNT)
        return axisRecord(id);
    return rawAxisOrig(id);
}

static int procRunning(const char *name)
{
    return ((SYSV int (*)(const char *))PROC_RUNNING)(name);
}

// ---------------------------------------------------------------------------
// The wheel's map: the user's wheel.ini (--setup-wheel), the first
// JOY0_AXIS_<n>[_INVERTED] of [Driving]'s Steer, Gas and Brake, [Config]'s
// Wheel_FFB_Inverted and Wheel_Setup, and [Buttons]' standard pad buttons.
// Without one, a Logitech PRO Racing Wheel's axes (see wheelSetup.c).

enum
{
    PB_A,
    PB_B,
    PB_X,
    PB_Y,
    PB_START,
    PB_SELECT,
    PB_L1,
    PB_R1,
    PB_L2,
    PB_R2,
    PB_L3,
    PB_R3,
    PB_UP,
    PB_DOWN,
    PB_LEFT,
    PB_RIGHT,
    PB_COUNT
};
static const char *const buttonKeys[PB_COUNT] = {"A", "B", "X", "Y", "Start", "Select", "L1", "R1", "L2", "R2",
                                                 "L3", "R3", "Up", "Down", "Left", "Right"};

static struct
{
    int steerAxis, gasAxis, brakeAxis;
    int steerInverted, gasInverted, brakeInverted, ffbInverted, setUp;
    struct
    {
        int hat, index, mask;
    } buttons[PB_COUNT];
} wheelMap = {.steerAxis = 0, .gasAxis = 3, .brakeAxis = 4};

static void parseAxis(const IniConfig *ini, const char *action, int *axis, int *inverted)
{
    char key[32], copy[256];
    const char *value;
    snprintf(key, sizeof(key), "P1_%s", action);
    if (!(value = iniGetValue(ini, "Driving", key)) && !(value = iniGetValue(ini, "Driving", action)))
        return;
    snprintf(copy, sizeof(copy), "%s", value);
    for (char *token = strtok(copy, ","); token; token = strtok(NULL, ","))
    {
        int device, n;
        while (*token == ' ')
            token++;
        if (sscanf(token, "JOY%d_AXIS_%d", &device, &n) == 2 && device == 0 && !strchr(token, '+'))
        {
            *axis = n;
            *inverted = strstr(token, "_INVERTED") != NULL;
            return;
        }
    }
}

static void loadWheelMap(void)
{
    static const struct
    {
        const char *name;
        int mask;
    } hats[] = {{"UP", SDL_HAT_UP}, {"RIGHT", SDL_HAT_RIGHT}, {"DOWN", SDL_HAT_DOWN}, {"LEFT", SDL_HAT_LEFT}};
    const char *local = getenv("LOCALAPPDATA");
    char path[MAX_PATH];
    IniConfig *ini;
    const char *v;

    for (int i = 0; i < PB_COUNT; i++)
        wheelMap.buttons[i].index = -1;
    snprintf(path, sizeof(path), "%s\\linuxloader\\wheel.ini", local && local[0] ? local : ".");
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES || !(ini = iniLoad(path)))
    {
        lxLog("g7: nitro: no %s, a Logitech PRO Racing Wheel's axes\n", path);
        return;
    }
    parseAxis(ini, "Steer", &wheelMap.steerAxis, &wheelMap.steerInverted);
    parseAxis(ini, "Gas", &wheelMap.gasAxis, &wheelMap.gasInverted);
    parseAxis(ini, "Brake", &wheelMap.brakeAxis, &wheelMap.brakeInverted);
    wheelMap.ffbInverted = (v = iniGetValue(ini, "Config", "Wheel_FFB_Inverted")) && atoi(v);
    wheelMap.setUp = (v = iniGetValue(ini, "Config", "Wheel_Setup")) && atoi(v);
    for (int i = 0; i < PB_COUNT; i++)
    {
        int n;
        char dir[16];
        if (!(v = iniGetValue(ini, "Buttons", buttonKeys[i])))
            continue;
        if (sscanf(v, "JOY0_BUTTON_%d", &n) == 1)
            wheelMap.buttons[i].index = n;
        else if (sscanf(v, "JOY0_HAT%d_%15s", &n, dir) == 2)
            for (size_t h = 0; h < LX_COUNT(hats); h++)
                if (!strcmp(dir, hats[h].name))
                {
                    wheelMap.buttons[i].hat = 1;
                    wheelMap.buttons[i].index = n;
                    wheelMap.buttons[i].mask = hats[h].mask;
                }
    }
    iniFree(ini);
    lxLog("g7: nitro: wheel axes steer %d%s, gas %d%s, brake %d%s, force%s (%s)\n", wheelMap.steerAxis,
          wheelMap.steerInverted ? " inverted" : "", wheelMap.gasAxis, wheelMap.gasInverted ? " inverted" : "",
          wheelMap.brakeAxis, wheelMap.brakeInverted ? " inverted" : "", wheelMap.ffbInverted ? " inverted" : "", path);
}

// ---------------------------------------------------------------------------
// The input thread: SDL's wheel and gamepad, read every 8 ms whether the
// window has the focus or not; the wheel's force is sent from there too.

typedef struct
{
    float steer, gas, brake; // 0..1 (steer 0 left); -1: no such axis
    unsigned buttons;        // 1 << PB_*
    float hatY;              // the d-pad, -1 up .. 1 down
} PadState;

static SRWLOCK stateLock = SRWLOCK_INIT;
static PadState wheelState = {-1, -1, -1, 0, 0}, padState = {-1, -1, -1, 0, 0};
static volatile LONG forceLevel; // the game's force, * 32767
static volatile LONG forceSet;
static volatile LONG rumbleLevel; // a pad's strong motor, 0..65535 (padRumble)

static SDL_Joystick *wheel;
static SDL_Gamepad *gamepad;
static SDL_Haptic *haptic;

static float axis01(Sint16 v, int inverted)
{
    float t = ((float)v + 32768.f) / 65535.f;
    return inverted ? 1.f - t : t;
}

// A light gun, by its USB ids (Sinden: 16c0:0f01/0f02/0f38/0f39) or its
// name: never the wheel nor the pad (a Sinden's joystick interface would
// otherwise steer in place of the wheel).
static int lightGun(SDL_JoystickID id)
{
    static const char *const names[] = {"sinden", "lightgun", "light gun", "gun4ir", "aimtrak"};
    Uint16 product = SDL_GetJoystickProductForID(id);
    const char *name = SDL_GetJoystickNameForID(id);

    if (SDL_GetJoystickVendorForID(id) == 0x16c0 &&
        (product == 0x0f01 || product == 0x0f02 || product == 0x0f38 || product == 0x0f39))
        return 1;
    for (size_t i = 0; name && i < sizeof(names) / sizeof(names[0]); i++)
        if (SDL_strcasestr(name, names[i]))
            return 1;
    return 0;
}

static void devicesScan(void)
{
    int count = 0;
    SDL_JoystickID *ids;
    if (wheel && !SDL_JoystickConnected(wheel))
    {
        lxLog("g7: nitro: wheel gone\n");
        if (haptic)
            SDL_CloseHaptic(haptic);
        haptic = NULL;
        SDL_CloseJoystick(wheel);
        wheel = NULL;
    }
    if (gamepad && !SDL_GamepadConnected(gamepad))
    {
        lxLog("g7: nitro: pad gone\n");
        SDL_CloseGamepad(gamepad);
        gamepad = NULL;
    }
    if (!wheel && (ids = SDL_GetJoysticks(&count)))
    {
        for (int i = 0; i < count && !wheel; i++)
            if (!lightGun(ids[i]) &&
                (SDL_GetJoystickTypeForID(ids[i]) == SDL_JOYSTICK_TYPE_WHEEL || (wheelMap.setUp && !SDL_IsGamepad(ids[i]))))
                if ((wheel = SDL_OpenJoystick(ids[i])))
                {
                    lxLog("g7: nitro: wheel %s\n", SDL_GetJoystickName(wheel));
                    if (SDL_IsJoystickHaptic(wheel) && (haptic = SDL_OpenHapticFromJoystick(wheel)) &&
                        !(SDL_GetHapticFeatures(haptic) & SDL_HAPTIC_CONSTANT))
                    {
                        SDL_CloseHaptic(haptic);
                        haptic = NULL;
                    }
                    if (haptic)
                        lxLog("g7: nitro: force feedback on the wheel\n");
                }
        SDL_free(ids);
    }
    if (!gamepad && (ids = SDL_GetGamepads(&count)))
    {
        for (int i = 0; i < count && !gamepad; i++)
            if ((!wheel || SDL_GetJoystickID(wheel) != ids[i]) && !lightGun(ids[i]))
                if ((gamepad = SDL_OpenGamepad(ids[i])))
                    lxLog("g7: nitro: pad %s\n", SDL_GetGamepadName(gamepad));
        SDL_free(ids);
    }
}

static void readWheel(PadState *s)
{
    int axes = SDL_GetNumJoystickAxes(wheel);
    s->steer = wheelMap.steerAxis < axes ? axis01(SDL_GetJoystickAxis(wheel, wheelMap.steerAxis), wheelMap.steerInverted) : -1.f;
    s->gas = wheelMap.gasAxis < axes ? axis01(SDL_GetJoystickAxis(wheel, wheelMap.gasAxis), wheelMap.gasInverted) : -1.f;
    s->brake = wheelMap.brakeAxis < axes ? axis01(SDL_GetJoystickAxis(wheel, wheelMap.brakeAxis), wheelMap.brakeInverted) : -1.f;
    // A pedal reads 0 until it first moves (DirectInput reports on change):
    // released, not half way.
    if (s->gas >= 0.f && SDL_GetJoystickAxis(wheel, wheelMap.gasAxis) == 0)
        s->gas = 0.f;
    if (s->brake >= 0.f && SDL_GetJoystickAxis(wheel, wheelMap.brakeAxis) == 0)
        s->brake = 0.f;
    s->buttons = 0;
    s->hatY = 0.f;
    for (int i = 0; i < PB_COUNT; i++)
    {
        int held;
        if (wheelMap.buttons[i].index < 0)
            continue;
        held = wheelMap.buttons[i].hat ? (SDL_GetJoystickHat(wheel, wheelMap.buttons[i].index) & wheelMap.buttons[i].mask) != 0
                                       : SDL_GetJoystickButton(wheel, wheelMap.buttons[i].index);
        if (held)
            s->buttons |= 1u << i;
    }
}

static void readPad(PadState *s)
{
    static const SDL_GamepadButton map[PB_COUNT] = {
        SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH,
        SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
        SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_BUTTON_INVALID,
        SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK, SDL_GAMEPAD_BUTTON_DPAD_UP,
        SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT};
    s->steer = axis01(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTX), 0);
    s->gas = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) / 32767.f;
    s->brake = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) / 32767.f;
    s->buttons = 0;
    for (int i = 0; i < PB_COUNT; i++)
        if (map[i] != SDL_GAMEPAD_BUTTON_INVALID && SDL_GetGamepadButton(gamepad, map[i]))
            s->buttons |= 1u << i;
    s->hatY = 0.f;
}

// The wheel keeps a running force after the process is gone: it only lasts
// this long unless renewed (as evdevFfb.c's on Windows).
#define FFB_LENGTH_MS 500
#define FFB_RENEW_MS 100
#define FFB_MIN_CHANGE 164

static void forceUpdate(void)
{
    static SDL_HapticEffect effect;
    static int effectId = -1;
    static SDL_Haptic *effectOn;
    static Uint64 lastRun;
    Uint64 now = SDL_GetTicks();
    int level;
    if (!haptic || !forceSet)
    {
        effectId = haptic == effectOn ? effectId : -1;
        return;
    }
    if (haptic != effectOn)
    {
        effectOn = haptic;
        effectId = -1;
    }
    level = (int)forceLevel;
    if (wheelMap.ffbInverted)
        level = -level;
    if (effectId < 0)
    {
        memset(&effect, 0, sizeof(effect));
        effect.type = SDL_HAPTIC_CONSTANT;
        effect.constant.direction.type = SDL_HAPTIC_CARTESIAN;
        effect.constant.direction.dir[0] = 1;
        effect.constant.length = FFB_LENGTH_MS;
        effect.constant.level = (Sint16)level;
        if ((effectId = SDL_CreateHapticEffect(haptic, &effect)) < 0 || !SDL_RunHapticEffect(haptic, effectId, 1))
        {
            lxLog("g7: nitro: no constant force: %s\n", SDL_GetError());
            SDL_CloseHaptic(haptic);
            haptic = effectOn = NULL;
            effectId = -1;
            return;
        }
        lastRun = now;
        return;
    }
    if (level != effect.constant.level && (level == 0 || abs(level - effect.constant.level) >= FFB_MIN_CHANGE))
    {
        effect.constant.level = (Sint16)level;
        SDL_UpdateHapticEffect(haptic, effectId, &effect);
    }
    if (effect.constant.level != 0 && now - lastRun >= FFB_RENEW_MS)
    {
        SDL_RunHapticEffect(haptic, effectId, 1);
        lastRun = now;
    }
}

// A pad's rumble (no wheel with force feedback): the strong motor at the
// level padRumble sets, lasting this long unless renewed.
#define RUMBLE_LENGTH_MS 250
static void rumbleUpdate(void)
{
    static SDL_Gamepad *on;
    static Uint16 played;
    static Uint64 lastRun;
    Uint64 now = SDL_GetTicks();
    Uint16 level = haptic ? 0 : (Uint16)rumbleLevel;
    if (!gamepad)
    {
        on = NULL;
        return;
    }
    if (gamepad != on)
    {
        on = gamepad;
        played = 0;
    }
    if (level == played && (!level || now - lastRun < RUMBLE_LENGTH_MS / 2))
        return;
    SDL_RumbleGamepad(gamepad, level, 0, level ? RUMBLE_LENGTH_MS : 0);
    played = level;
    lastRun = now;
}

// The launcher's stick as a pad, its buttons where the launcher's gamepad
// layout has them (as g7NitroTrucks.c's padFromTcp); the force goes to the
// launcher, on its wheel or pad.
static void tcpUpdate(void)
{
    static const struct { uint32_t bit; int button; } map[] = {
        {TCP_B1, PB_X}, {TCP_B2, PB_Y}, {TCP_B3, PB_R1}, {TCP_B5, PB_A}, {TCP_B6, PB_B}, {TCP_START, PB_START},
        {TCP_COIN, PB_SELECT}, {TCP_TEST, PB_R3}, {TCP_SERVICE, PB_L3}, {TCP_UP, PB_UP}, {TCP_DOWN, PB_DOWN},
    };
    static LONG sent;
    uint32_t held = tcpInputButtons(0);
    LONG force = forceLevel;
    PadState p = {-1, -1, -1, 0, 0};

    p.steer = axis01((Sint16)tcpInputAxis(0, TCP_LX), 0);
    p.gas = tcpInputAxis(0, TCP_ACCEL) / 32767.f;
    p.brake = tcpInputAxis(0, TCP_BRAKE) / 32767.f;
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++)
        if (held & map[i].bit)
            p.buttons |= 1u << map[i].button;
    AcquireSRWLockExclusive(&stateLock);
    padState = p;
    ReleaseSRWLockExclusive(&stateLock);
    // positive pulls to the left here, to the right for the launcher
    if (force != sent)
        tcpInputOutput(0, TCP_FFB_CONSTANT, (int)(-force * 10000 / 32767));
    sent = force;
}

static DWORD WINAPI inputThread(void *arg)
{
    ULONGLONG lastScan = 0;
    (void)arg;
    while (tcpInputEnabled())
    {
        tcpUpdate();
        Sleep(8);
    }
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_JOYSTICK | SDL_INIT_GAMEPAD | SDL_INIT_HAPTIC))
    {
        lxLog("g7: nitro: no SDL input (%s)\n", SDL_GetError());
        return 0;
    }
    for (;;)
    {
        PadState w = {-1, -1, -1, 0, 0}, p = {-1, -1, -1, 0, 0};
        ULONGLONG now = GetTickCount64();
        SDL_UpdateJoysticks();
        if (now - lastScan >= 1000 || (wheel && !SDL_JoystickConnected(wheel)) ||
            (gamepad && !SDL_GamepadConnected(gamepad)))
        {
            lastScan = now;
            devicesScan();
        }
        if (wheel)
            readWheel(&w);
        if (gamepad)
            readPad(&p);
        AcquireSRWLockExclusive(&stateLock);
        wheelState = w;
        padState = p;
        ReleaseSRWLockExclusive(&stateLock);
        forceUpdate();
        rumbleUpdate();
        Sleep(8);
    }
    return 0;
}

// The wheel's motor (see g7NitroTrucks.c): force -1..1, positive pulls to
// the left; to the wheel's force feedback, a pad rumbles with its knocks
// (padRumble).
static SYSV int wheelForce(int motor, float force)
{
    (void)motor;
    force = force < -1.f ? -1.f : force > 1.f ? 1.f : force;
    if (!(force == force))
        force = 0.f;
    InterlockedExchange(&forceLevel, (LONG)(force * 32767.f));
    forceSet = 1;
    return 0;
}

// ---------------------------------------------------------------------------
// The game's flow start: the wheel calibration for the loader's 0..255 axes
// (see g7NitroTrucks.c).
static SYSV void (*gameFlowStartOrig)(void);
static SYSV void gameFlowStart(void)
{
    float *cal = ((SYSV float *(*)(const char *))ADJ_FIND)("WheelCalibration");
    if (cal)
    {
        cal[0] = 0.f;
        cal[1] = AXIS_MAX;
        cal[2] = AXIS_MAX / 2.f;
        cal[3] = 0.f;
        cal[4] = AXIS_MAX;
        cal[5] = 0.f;
        cal[6] = AXIS_MAX;
        ((int32_t *)cal)[7] = 0;
        lxLog("g7: nitro: wheel calibration set\n");
    }
    gameFlowStartOrig();
}

static SYSV void *(*procLaunchOrig)(const char *, void *);
static SYSV void *procLaunch(const char *name, void *arg)
{
    lxLog("g7: nitro: proc %s\n", name);
    return procLaunchOrig(name, arg);
}

#define EVENT_SET 0x4ad330 // push %r12; push %rbp; push %rbx; sub $0x10,%rsp
static SYSV int (*eventSetOrig)(int, const char *);
static SYSV int eventSet(int ctx, const char *name)
{
    int r = eventSetOrig(ctx, name);
    lxLog("g7: nitro: event %d %s -> %d\n", ctx, name ? name : "(null)", r);
    return r;
}

static void setSwitch(int raw, int held, unsigned char *was, uint32_t *heldFor, uint32_t dt)
{
    uint32_t *r = switchRecords[raw - RAW_FIRST];
    *heldFor = held ? *heldFor + dt + 1 : 0;
    r[1] = held && !*was;
    r[2] = !held && *was;
    r[3] = *heldFor;
    *was = (unsigned char)held;
}

static void setAxis(int raw, float t)
{
    float *r = axisRecord(raw);
    t = t < 0.f ? 0.f : t > 1.f ? 1.f : t;
    r[5] = 0.f;
    r[6] = AXIS_MAX;
    ((SYSV void (*)(float *, float))AXIS_INPUT)(r, t * AXIS_MAX);
}

// ---------------------------------------------------------------------------
// Once a frame, on the GL thread: the keyboard (as on Linux: arrows or
// A/D steer, Up/W accelerate, Down/S/Space brake, R rams, 1 / Enter START,
// 5 a coin, F2 test, 9 service, - / + the volume), the pad (left stick, R2
// gas, L2 / B brake, A / START, SELECT a coin, X / R1 RAM, Y full gas, R3 /
// L3 test and service) and the wheel (its pedals, its buttons as a pad's).

static int keyHeld(int focused, int vk)
{
    return focused && (GetAsyncKeyState(vk) & 0x8000);
}

// Once a frame, a pad's rumble from the force (see g7NitroTrucks.c): its
// distance from its own average (about 150 ms) times 2.5 is the strong
// motor's level, falling back over about 100 ms: walls, landings, rams and
// rough ground, not the centering, which would buzz at every turn.
static void padRumble(void)
{
    static float average, rumble;
    float force = (float)forceLevel / 32767.f, knock = force - average;
    average += (force - average) * 0.12f;
    knock = (knock < 0 ? -knock : knock) * 2.5f;
    rumble = knock > rumble ? (knock > 1.f ? 1.f : knock) : rumble * 0.85f;
    if (rumble < 0.04f)
        rumble = 0.f;
    InterlockedExchange(&rumbleLevel, (LONG)(rumble * 65535.f));
}

static void ntFrame(int width, int height)
{
    static ULONGLONG last, t0;
    static unsigned char was[IN_COUNT];
    static uint32_t heldFor[IN_COUNT];
    static float keySteer;
    static int aliased, traced = -1;
    static double traceAt;
    ULONGLONG now = GetTickCount64();
    uint32_t dt = last ? (uint32_t)(now - last) : 16;
    int focused = !tcpInputEnabled() && lxGameFocused(), held[IN_COUNT] = {0};
    PadState w, p;
    (void)width, (void)height;
    last = now;
    if (!t0)
        t0 = now;
    padRumble();

    AcquireSRWLockShared(&stateLock);
    w = wheelState;
    p = padState;
    ReleaseSRWLockShared(&stateLock);
    unsigned b = w.buttons | p.buttons;
#define PB(n) ((b >> PB_##n) & 1)

    int left = keyHeld(focused, VK_LEFT) || keyHeld(focused, 'A');
    int right = keyHeld(focused, VK_RIGHT) || keyHeld(focused, 'D');
    int up = keyHeld(focused, VK_UP) || keyHeld(focused, 'W');
    int down = keyHeld(focused, VK_DOWN) || keyHeld(focused, 'S');
    int gas = up, ram = keyHeld(focused, 'R');
    held[IN_BRAKE] = down || keyHeld(focused, VK_SPACE);
    held[IN_START] = keyHeld(focused, '1') || keyHeld(focused, VK_RETURN);
    held[IN_COIN] = keyHeld(focused, '5');
    held[IN_DIAG] = keyHeld(focused, VK_F2);
    held[IN_SERVICE] = keyHeld(focused, '9');
    held[IN_VOL_DOWN] = keyHeld(focused, VK_OEM_MINUS) || keyHeld(focused, VK_SUBTRACT);
    held[IN_VOL_UP] = keyHeld(focused, VK_OEM_PLUS) || keyHeld(focused, VK_ADD);

    held[IN_START] |= PB(A) || PB(START);
    held[IN_COIN] |= PB(SELECT);
    held[IN_DIAG] |= PB(R3);
    held[IN_SERVICE] |= PB(L3);
    held[IN_BRAKE] |= PB(B) || PB(L2) || (p.brake > 0.3f) || (w.brake > 0.3f);
    ram |= PB(X) || PB(R1);

    // The keyboard steers to full lock in about a third of a second.
    float step = (float)dt / 300.f, target = (float)(right - left);
    keySteer += keySteer < target ? (target - keySteer < step ? target - keySteer : step)
                                  : -(keySteer - target < step ? keySteer - target : step);
    float steer = 0.5f + keySteer / 2.f;
    if (!left && !right)
    {
        // The wheel, else the pad's stick when it is off the middle.
        if (w.steer >= 0.f)
            steer = w.steer;
        if (p.steer >= 0.f && (w.steer < 0.f || p.steer < 0.4f || p.steer > 0.6f))
            steer = p.steer;
    }
    float throttle = gas ? 1.f : 0.f;
    if (w.gas > throttle)
        throttle = w.gas;
    if (p.gas > throttle)
        throttle = p.gas;
    if (PB(Y) || PB(R2))
        throttle = 1.f;

    // ATV_PRESS=<input>@<seconds>[:<held>],... (as on Linux, tests).
    static char script[512];
    static int scriptRead;
    double sec = (double)(now - t0) / 1000.;
    if (!scriptRead++)
    {
        const char *s = getenv("ATV_PRESS");
        snprintf(script, sizeof(script), "%s", s ? s : "");
    }
    for (const char *s = script; *s;)
    {
        char *end;
        int in = (int)strtol(s, &end, 0);
        double at = *end == '@' ? strtod(end + 1, &end) : -1, hold = *end == ':' ? strtod(end + 1, &end) : 0.25;
        if (in >= 0 && sec >= at && sec < at + hold)
        {
            if (in < IN_COUNT)
                held[in] = 1;
            else if (in == IN_COUNT)
                throttle = 1.f;
            else if (in == IN_COUNT + 1 || in == IN_COUNT + 2)
                steer = in == IN_COUNT + 1 ? 0.f : 1.f;
            else if (in == IN_COUNT + 3)
                ram = 1;
            else if (in == IN_COUNT + 4 || in == IN_COUNT + 5)
                *(in == IN_COUNT + 4 ? &up : &down) = 1;
        }
        s = *end ? end + 1 : end;
    }

    // The test menu scrolls with the volume buttons: the arrows, W / S and
    // the d-pad too while it runs.
    if (procRunning("DiagProc"))
    {
        held[IN_VOL_UP] |= up || PB(UP);
        held[IN_VOL_DOWN] |= down || PB(DOWN);
    }
    // In a race START is the RAM button.
    held[IN_START] |= ram;
#undef PB

    for (int i = 0; i < IN_COUNT; i++)
        setSwitch(switchRaw[i], held[i], &was[i], &heldFor[i], dt);
    setAxis(RAW_STEER, steer);
    setAxis(RAW_THROTTLE, throttle);

    // The test button also as cabinet 0's own (0x287), which the setup
    // screens wait for.
    if (!aliased && *(volatile int *)ALIAS_COUNT > 0)
    {
        aliased = 1;
        ((SYSV int (*)(int, int))IO_SW_ALIAS)(0x239, 0x287);
    }

    if (traced < 0)
        traced = g7GameEnv("TRACE_INPUTS", 0) != 0;
    if (traced && sec - traceAt >= 2)
    {
        const float *st = axisRecord(RAW_STEER), *th = axisRecord(RAW_THROTTLE);
        traceAt = sec;
        const int8_t *ps = (const int8_t *)0x17e8440;
        lxLog("g7: nitro: %.1f s, steer %.3f throttle %.3f, held %d%d%d%d%d%d%d, force %ld rumble %ld, cab %d mode %d net %d,"
              " states %d %d %d\n", sec, st[1], th[1], held[0], held[1], held[2], held[3], held[4], held[5], held[6],
              (long)forceLevel, (long)rumbleLevel, *(const uint8_t *)0x1cb5db0, *(const uint8_t *)0x1cb6ae4, *(const int *)0x1cb5da0, ps[-1],
              ps[0], ps[1]);
    }
}

// ---------------------------------------------------------------------------
// The code hash over game2's own bytes (see g7NitroTrucks.c).
static uint8_t *pristineCode;

static SYSV long codeHash(void *out, int n)
{
    SYSV long (*hash)(const void *, long, void *, int) = (void *)CODE_HASH_IMPL;
    return hash(pristineCode, CODE_END - CODE_START, out, n);
}

static void installCodeHash(void)
{
    char path[MAX_PATH];
    FILE *f;
    int ok;
    snprintf(path, sizeof path, "%s\\game2", g7GameDir);
    if (!(pristineCode = malloc(CODE_END - CODE_START)) || !(f = fopen(path, "rb")))
    {
        lxLog("g7: nitro: cannot read %s, the code hash sees the hooks\n", path);
        free(pristineCode);
        pristineCode = NULL;
        return;
    }
    ok = fseek(f, CODE_START - 0x400000, SEEK_SET) == 0 &&
         fread(pristineCode, 1, CODE_END - CODE_START, f) == CODE_END - CODE_START;
    fclose(f);
    if (!ok)
    {
        free(pristineCode);
        pristineCode = NULL;
        return;
    }
    g7Detour(CODE_HASH, (void *)codeHash);
}

// The setup wizard needs Raw Thrills' servers: left out.
static SYSV int wizardPending(void)
{
    return 0;
}

// The LAN cabinet number ("online/LANCabNumber"), [Network] CABINET_NUMBER
// or ATV_CABINET_NUMBER, 1..8, over the saved value, and "hardware/
// webcamFlip" off (a desktop webcam is upright) unless ATV_WEBCAM_FLIP=1
// (see g7NitroTrucks.c). Linked play itself needs real sockets, which
// linuxloader64 has not.
#define ADJ_GET_INT 0x54ed90 // mov %rsi,%rdx; mov %rdi,%rsi
static int cabinetNumber, webcamFlip;
static SYSV int (*adjGetIntOrig)(const char *, const char *);
static SYSV int adjGetInt(const char *section, const char *name)
{
    if (name && section && cabinetNumber && !strcmp(name, "LANCabNumber") && !strcmp(section, "online"))
        return cabinetNumber;
    if (name && section && !strcmp(name, "webcamFlip") && !strcmp(section, "hardware"))
        return webcamFlip;
    return adjGetIntOrig(section, name);
}
static void installAdjustments(void)
{
    const char *v = g7IniValue("Network", "CABINET_NUMBER");
    cabinetNumber = (int)g7GameEnv("CABINET_NUMBER", v ? atoi(v) : 0);
    if (cabinetNumber < 1 || cabinetNumber > 8)
        cabinetNumber = 0;
    webcamFlip = g7GameEnv("WEBCAM_FLIP", 0) != 0;
    *(void **)&adjGetIntOrig = g7HookNear(ADJ_GET_INT, 6, adjGetInt);
    if (cabinetNumber)
        lxLog("g7: nitro: LAN cabinet number %d\n", cabinetNumber);
}

// FMOD's output: the game sets PulseAudio (System::setOutput(10) at
// 0x5c9902, "mov $0xa,%esi"), which Windows has not; ALSA (11) instead,
// played on waveOut (alsa64.c), as Minecraft's.
static void installSoundOutput(void)
{
    if (*(uint8_t *)0x5c9902 == 0xbe && *(uint32_t *)0x5c9903 == 10)
        *(uint32_t *)0x5c9903 = 11;
    else
        lxLog("g7: nitro: FMOD output call not found, no sound\n");
}

// The race's 3D scene's render target, "MainRT" (0x1786940), is 1280x720 in
// the binary: given the video mode's size (see g7NitroTrucks.c).
#define MAIN_RT 0x1786940
static void installMainRtSize(void)
{
    if (g7Config.width <= 0 || g7Config.height <= 0 || g7Config.width > 0x7fff || g7Config.height > 0x7fff)
        return;
    *(int16_t *)(MAIN_RT + 0x24) = (int16_t)g7Config.width;
    *(int16_t *)(MAIN_RT + 0x26) = (int16_t)g7Config.height;
}

void g7NitroTrucksInstall(const G7Game *game)
{
    (void)game;
    installCodeHash();
    installMainRtSize();
    installSoundOutput();
    installAdjustments();
    *(void **)&gameFlowStartOrig = g7HookNear(GAME_FLOW_START, 5, gameFlowStart);
    if (g7GameEnv("TRACE_INPUTS", 0))
    {
            *(void **)&procLaunchOrig = g7HookNear(PROC_LAUNCH, 7, procLaunch);
        *(void **)&eventSetOrig = g7HookNear(EVENT_SET, 8, eventSet);
    }
    if (!g7GameEnv("SETUP_WIZARD", 0))
        g7Detour(WIZARD_PENDING, wizardPending);
    for (int i = 0; i < RAW_COUNT; i++)
        axisRecord(RAW_FIRST + i)[6] = AXIS_MAX;
    setAxis(RAW_STEER, 0.5f);
    g7HookNear(RAW_SWITCH, 8, rawSwitch);
    rawSwitchOrig = (SYSV uint32_t * (*)(int))(RAW_SWITCH + 8);
    g7HookNear(RAW_AXIS, 8, rawAxis);
    rawAxisOrig = (SYSV float *(*)(int))(RAW_AXIS + 8);
    g7Detour(WHEEL_FORCE, (void *)wheelForce);
    loadWheelMap();
    CloseHandle(CreateThread(NULL, 0, inputThread, NULL, 0, NULL));
    lxSwapHook = ntFrame;
    lxLog("g7: nitro: cabinet inputs hooked\n");
}
