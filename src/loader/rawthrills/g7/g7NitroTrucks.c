// Nitro Trucks (see g7.h): the cabinet's controls.
//
// The engine is Minecraft's (g7Minecraft.c): the cabinet's I/O board (RIO)
// hands out a record per hardware input, 0x239..0x298 (board = id >> 5 of the
// offset, 32 inputs a board), from 0x18a8dc0 + board * 0x2200 + input * 0x50:
// +0xaea0 the input's kind (1, 2: a switch; 0: an axis), +0xaea8 its record.
// 0x6300b0 hands out a switch's record (NULL unless the board said it is
// one), 0x630690 an axis's.  Once a frame (0x4af7xx) the engine walks the
// input aliases (io_sw_alias 0x4aeda0: count at 0x180e8f0, {raw, logical}
// pairs from 0x180c8f0) and, for each, copies the raw axis record (0x48
// bytes) over the logical one (0x4ae110) and adds the raw switch's presses
// and releases to the logical switch (0x4af020).  The loader answers the
// cabinet's switch ids with records of its own, its axes with the board
// table's (the calibration is put there), and fills them once a frame.
//
// The cabinet's aliases (ATV_TRACE_INPUTS=1 logs them):
//   raw 0x239 diag (0x256, menu select 0x2a1)   0x23a service (0x288, 0x2a2)
//   raw 0x23b volume up (0x254, menu up 0x29f)  0x23c volume down (0x255, 0x2a0)
//   raw 0x23d/0x23e/0x23f coins 0, 1, 3         0x240 START (0x24e, 0x2a1)
//   raw 0x24a steering axis (0x2d7)             0x24b throttle axis (0x2d8)
//   raw 0x24c brake switch (0x2da)
// An axis record: floats, +4 the value through the record's calibration, +0xc
// the raw value, +0x14/+0x18 the least and most seen (the wheel calibration
// screen shows those three), +0x1c.. the calibration; 0..255 raw here, +4
// -1..1 for the steering (+1 left), 0..1 for the gas.  In a race START is
// the RAM button (a double tap of the gas pedal rams too).
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include "g7.h"
#include "../../input/evdevFfb.h"
#include "../../input/tcpInput.h"

#define RAW_SWITCH 0x6300b0
#define RAW_AXIS 0x630690
#define RAW_FIRST 0x239
#define RAW_COUNT 0x60
#define ALIAS_COUNT 0x180e8f0
#define ALIAS_PAIRS 0x180c8f0
#define IO_SW_ALIAS 0x4aeda0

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
// The axes use the game's own records (the board table, 0x18a8dc0 + board *
// 0x2200 + input * 0x50 + 0xaea8): the wheel calibration (0x416240) goes
// straight into them (0x62ee60 the steering's points, 0x62ea60 a pedal's
// range, 0x62f300 the output's), not through 0x630690.
#define BOARD_TABLE 0x18a8dc0
static float *axisRecord(int raw)
{
    int i = raw - RAW_FIRST;
    return (float *)(uintptr_t)(BOARD_TABLE + 0xaea8 + (i >> 5) * 0x2200 + (i & 31) * 0x50);
}
static uint32_t *(*rawSwitchOrig)(int);
static float *(*rawAxisOrig)(int);

static uint32_t *rawSwitch(int id)
{
    if (id < 0)
        return NULL;
    if (id >= RAW_FIRST && id < RAW_FIRST + RAW_COUNT)
        return switchRecords[id - RAW_FIRST];
    return rawSwitchOrig(id);
}

static float *rawAxis(int id)
{
    if (id < 0)
        return NULL;
    if (id >= RAW_FIRST && id < RAW_FIRST + RAW_COUNT)
        return axisRecord(id);
    return rawAxisOrig(id);
}

// ---------------------------------------------------------------------------
// The keyboard, through X (as Centipede's): arrows steer, accelerate and
// brake (also A/D, W/S and Space), 1 / Enter START, 5 a coin, F2 the test
// button (diag), 9 service, - / + the volume.

static struct
{
    void *display;
    void *(*openDisplay)(const char *);
    int (*queryKeymap)(void *, char[32]);
    unsigned char (*keysymToKeycode)(void *, unsigned long);
} x;

static const struct
{
    unsigned long keysym;
    int input; // IN_*, or one of the axes below
} keys[] = {
#define K_LEFT 100
#define K_RIGHT 101
#define K_GAS 102
#define K_RAM 103
    {0xff51, K_LEFT}, {0x61, K_LEFT}, {0xff53, K_RIGHT}, {0x64, K_RIGHT},
    {0xff52, K_GAS}, {0x77, K_GAS}, {0x72, K_RAM}, {0xff54, IN_BRAKE}, {0x73, IN_BRAKE}, {0x20, IN_BRAKE},
    {0x31, IN_START}, {0xff0d, IN_START}, {0x35, IN_COIN}, {0xffbf, IN_DIAG}, {0x39, IN_SERVICE},
    {0x2d, IN_VOL_DOWN}, {0x3d, IN_VOL_UP}, {0xffad, IN_VOL_DOWN}, {0xffab, IN_VOL_UP},
};
#define KEYS (sizeof(keys) / sizeof(keys[0]))
static unsigned char keycodes[KEYS];

static int openX(void)
{
    static int tried;
    void *lib;
    if (x.display || tried)
        return x.display != NULL;
    tried = 1;
    if (!(lib = dlopen("libX11.so.6", RTLD_NOW)))
        return 0;
    *(void **)&x.openDisplay = dlsym(lib, "XOpenDisplay");
    *(void **)&x.queryKeymap = dlsym(lib, "XQueryKeymap");
    *(void **)&x.keysymToKeycode = dlsym(lib, "XKeysymToKeycode");
    if (!x.openDisplay || !x.queryKeymap || !x.keysymToKeycode || !(x.display = x.openDisplay(NULL)))
        return 0;
    for (size_t i = 0; i < KEYS; i++)
        keycodes[i] = x.keysymToKeycode(x.display, keys[i].keysym);
    return 1;
}

// ---------------------------------------------------------------------------
// Gamepads and wheels, from the kernel's input devices: the first with
// gamepad or joystick buttons that is not a light gun (a Sinden's joystick
// interface would otherwise steer in place of the wheel).  Left stick or wheel (ABS_X) steers, R2
// (ABS_GAS, else ABS_RZ) accelerates, L2 (ABS_BRAKE, else ABS_Z) or B brakes,
// A / START is START, SELECT a coin, R3 / L3 the test and service buttons.

static struct
{
    int fd, number;
    struct timespec retry;
    char path[300];
    struct input_absinfo abs[ABS_CNT];
    int has[ABS_CNT];
    unsigned long keys[KEY_CNT / (8 * sizeof(long)) + 1];
} pad = {.fd = -1};

#define BIT(a, b) (((a)[(b) / (8 * sizeof(long))] >> ((b) % (8 * sizeof(long)))) & 1)

// A light gun, by its USB ids (Sinden: 16c0:0f01/0f02/0f38/0f39) or its name.
static int lightGun(int fd, const char *name)
{
    static const char *const names[] = {"sinden", "lightgun", "light gun", "gun4ir", "aimtrak"};
    struct input_id id = {0};
    char lower[128];
    size_t i;

    if (ioctl(fd, EVIOCGID, &id) == 0 && id.vendor == 0x16c0 &&
        (id.product == 0x0f01 || id.product == 0x0f02 || id.product == 0x0f38 || id.product == 0x0f39))
        return 1;
    for (i = 0; name[i] && i < sizeof(lower) - 1; i++)
        lower[i] = (char)tolower((unsigned char)name[i]);
    lower[i] = 0;
    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (strstr(lower, names[i]))
            return 1;
    return 0;
}

static void padOpen(const struct timespec *now)
{
    DIR *d;
    struct dirent *e;
    if (now->tv_sec < pad.retry.tv_sec || !(d = opendir("/dev/input")))
        return;
    pad.retry.tv_sec = now->tv_sec + 3;
    while ((e = readdir(d)))
    {
        char path[300], name[128] = "";
        unsigned long keybits[KEY_CNT / (8 * sizeof(long)) + 1] = {0}, absbits[ABS_CNT / (8 * sizeof(long)) + 1] = {0};
        int fd;
        if (strncmp(e->d_name, "event", 5))
            continue;
        snprintf(path, sizeof(path), "/dev/input/%s", e->d_name);
        if ((fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC)) < 0)
            continue;
        ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits);
        ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absbits)), absbits);
        ioctl(fd, EVIOCGNAME(sizeof(name)), name);
        if (!(BIT(keybits, BTN_GAMEPAD) || BIT(keybits, BTN_JOYSTICK) || BIT(keybits, BTN_TRIGGER)) || !BIT(absbits, ABS_X) ||
            lightGun(fd, name))
        {
            close(fd);
            continue;
        }
        memset(&pad, 0, sizeof(pad));
        pad.fd = fd;
        for (int a = 0; a < ABS_CNT; a++)
            if (BIT(absbits, a) && ioctl(fd, EVIOCGABS(a), &pad.abs[a]) == 0 && pad.abs[a].maximum > pad.abs[a].minimum)
                pad.has[a] = 1;
        ioctl(fd, EVIOCGKEY(sizeof(pad.keys)), pad.keys);
        snprintf(pad.path, sizeof(pad.path), "%s", path);
        g7Log("nitro: pad %s (%s)\n", name, path);
        break;
    }
    closedir(d);
}

// TCP input: the launcher's stick as that pad, its buttons where the
// launcher's gamepad layout has them (b1 b2 b3 = X Y R1, b5 b6 = A B), the
// stick and the pedals the axes.
static int tcpPad;
static void padFromTcp(void)
{
    static const struct
    {
        uint32_t bit;
        int code;
    } map[] = {
        {TCP_B1, BTN_WEST},    {TCP_B2, BTN_NORTH},    {TCP_B3, BTN_TR},      {TCP_B5, BTN_SOUTH},
        {TCP_B6, BTN_EAST},    {TCP_START, BTN_START}, {TCP_COIN, BTN_SELECT}, {TCP_TEST, BTN_THUMBR},
        {TCP_SERVICE, BTN_THUMBL}, {TCP_UP, BTN_DPAD_UP}, {TCP_DOWN, BTN_DPAD_DOWN},
    };
    static const int axes[][2] = {{TCP_LX, ABS_X}, {TCP_ACCEL, ABS_GAS}, {TCP_BRAKE, ABS_BRAKE}};
    uint32_t held = tcpInputButtons(0);

    tcpPad = 1;
    memset(pad.keys, 0, sizeof(pad.keys));
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++)
        if (held & map[i].bit)
            pad.keys[map[i].code / (8 * sizeof(long))] |= 1ul << (map[i].code % (8 * sizeof(long)));
    for (size_t i = 0; i < sizeof(axes) / sizeof(axes[0]); i++)
    {
        struct input_absinfo *a = &pad.abs[axes[i][1]];
        a->minimum = axes[i][0] == TCP_LX ? -32768 : 0;
        a->maximum = 32767;
        a->value = tcpInputAxis(0, axes[i][0]);
        pad.has[axes[i][1]] = 1;
    }
}

static void padPoll(const struct timespec *now)
{
    struct input_event ev[64];
    ssize_t got;
    if (tcpInputEnabled())
    {
        padFromTcp();
        return;
    }
    if (pad.fd < 0)
        padOpen(now);
    if (pad.fd < 0)
        return;
    while ((got = read(pad.fd, ev, sizeof(ev))) > 0)
        for (size_t i = 0; i < (size_t)got / sizeof(ev[0]); i++)
            if (ev[i].type == EV_KEY && ev[i].code < KEY_CNT)
            {
                unsigned long bit = 1ul << (ev[i].code % (8 * sizeof(long)));
                if (ev[i].value)
                    pad.keys[ev[i].code / (8 * sizeof(long))] |= bit;
                else
                    pad.keys[ev[i].code / (8 * sizeof(long))] &= ~bit;
            }
            else if (ev[i].type == EV_ABS && ev[i].code < ABS_CNT)
                pad.abs[ev[i].code].value = ev[i].value;
    if (got < 0 && errno != EAGAIN && errno != EINTR)
    {
        g7Log("nitro: pad lost\n");
        close(pad.fd);
        pad.fd = -1;
    }
}

// An axis as 0..1 of its range, -1 if the pad has none.
static float padAxis(int code)
{
    const struct input_absinfo *a = &pad.abs[code];
    if ((pad.fd < 0 && !tcpPad) || !pad.has[code])
        return -1.f;
    return (float)(a->value - a->minimum) / (float)(a->maximum - a->minimum);
}

static int padKey(int code)
{
    return (pad.fd >= 0 || tcpPad) && BIT(pad.keys, code);
}

// A trigger 0..1: the first of the axes the pad has.
static float padTrigger(int a, int b)
{
    float t = padAxis(a);
    return t >= 0.f ? t : padAxis(b) >= 0.f ? padAxis(b) : 0.f;
}

// ---------------------------------------------------------------------------

static void setSwitch(int raw, int held, unsigned char *was, uint32_t *heldFor, uint32_t dt)
{
    uint32_t *r = switchRecords[raw - RAW_FIRST];
    *heldFor = held ? *heldFor + dt + 1 : 0;
    r[1] = held && !*was;
    r[2] = !held && *was;
    r[3] = *heldFor;
    *was = (unsigned char)held;
}

// A new reading goes in through the game's own axis input (0x62e5e0, as its
// board driver does): it keeps the raw value (+0xc) and its change, and puts
// the value through the calibration the game set on the record (+4, the one
// the RAM's throttle check reads, and its change +8).
#define AXIS_INPUT 0x62e5e0
static void setAxis(int raw, float t)
{
    float *r = axisRecord(raw);
    t = t < 0.f ? 0.f : t > 1.f ? 1.f : t;
    r[5] = 0.f;
    r[6] = AXIS_MAX;
    ((void (*)(float *, float))AXIS_INPUT)(r, t * AXIS_MAX);
}

// The wheel calibration (adjustment "WheelCalibration", 0x580590 finds it):
// floats, the steering's left, right and middle (+0, +4, +8), the throttle's
// and the brake's least and most (+0xc/+0x10, +0x14/+0x18), and +0x1c set
// while it is still to be done, which runs the calibration screen at every
// start (the game flow's start, 0x4179f0, looks at it).  The loader's axes
// are 0..255: that calibration is put in as the game flow starts.
#define ADJ_FIND 0x580590
#define GAME_FLOW_START 0x4179f0 // push %rbx; sub $0x70,%rsp
static void (*gameFlowStartOrig)(void);
static void gameFlowStart(void)
{
    float *cal = ((float *(*)(const char *))ADJ_FIND)("WheelCalibration");
    if (!cal)
    {
        gameFlowStartOrig();
        return;
    }
    cal[0] = 0.f;
    cal[1] = AXIS_MAX;
    cal[2] = AXIS_MAX / 2.f;
    cal[3] = 0.f;
    cal[4] = AXIS_MAX;
    cal[5] = 0.f;
    cal[6] = AXIS_MAX;
    ((int32_t *)cal)[7] = 0;
    g7Log("nitro: wheel calibration set\n");
    gameFlowStartOrig();
}

#define EVENT_SET 0x4ad330 // push %r12; push %rbp; push %rbx; sub $0x10,%rsp
static int (*eventSetOrig)(int, const char *);
static int eventSet(int ctx, const char *name)
{
    int r = eventSetOrig(ctx, name);
    g7Log("nitro: event %d %s -> %d\n", ctx, name ? name : "(null)", r);
    return r;
}

// The wheel's motor: 0x4b1e40(motor, force), force -1..1, which the game
// turns into a direction and a 0..255 strength for the I/O board's motor
// output (0x6443b0).  The force goes to a wheel's force feedback instead
// (the device steering, else the first with force feedback; positive pulls
// to the left, as evdevFfbConstant's).
// A pad rumbles with what changes fast in it: most of the force is the
// centering against the steering (about 0.2 straight, 1 at full lock), which
// as the weak motor's level (Dirty Drivin' in the Windows loader) would buzz
// at every turn.  Its distance from its own average (about 150 ms) is the
// knocks (walls, landings, rams, rough ground): the strong motor, falling
// back over about 100 ms.
#define WHEEL_FORCE 0x4b1e40
static float ffbLast;
static int ffbTrace = -1;
static int wheelForce(int motor, float force)
{
    static int opened;
    (void)motor;
    force = force < -1.f ? -1.f : force > 1.f ? 1.f : force;
    if (ffbTrace < 0)
        ffbTrace = getenv("ATV_TRACE_INPUTS") != NULL;
    if (ffbTrace && (force - ffbLast > 0.05f || ffbLast - force > 0.05f))
        g7Log("nitro: force %.3f (steer %.3f)\n", force, axisRecord(RAW_STEER)[1]);
    ffbLast = force;
    if (!opened && pad.fd >= 0)
    {
        opened = 1;
        if (!evdevFfbOpenPath("Nitro Trucks", pad.path))
            for (int i = 0; i < 64; i++)
            {
                char scan[32];
                snprintf(scan, sizeof(scan), "/dev/input/event%d", i);
                if (evdevFfbOpenPath("Nitro Trucks", scan))
                    break;
            }
    }
    if (evdevFfbWheel())
        evdevFfbConstant(force);
    return 0;
}
// Once a frame (the force is set only now and then): a pad's rumble.
static void padRumble(void)
{
    static float average, rumble, played = -1.f;
    float knock;
    if (pad.fd < 0 || evdevFfbWheel())
        return;
    knock = ffbLast - average;
    average += (ffbLast - average) * 0.12f;
    knock = (knock < 0 ? -knock : knock) * 2.5f;
    rumble = knock > rumble ? (knock > 1.f ? 1.f : knock) : rumble * 0.85f;
    if (rumble < 0.04f)
        rumble = 0.f;
    if (rumble != played)
        evdevFfbVibration(played = rumble);
}

static void ntFrame(void *display, unsigned long drawable, int width, int height)
{
    static struct timespec last;
    static unsigned char was[IN_COUNT];
    static uint32_t heldFor[IN_COUNT];
    static float keySteer; // -1..1, the keyboard's, eased
    static int frames, traced = -1;
    struct timespec now;
    char keymap[32] = {0};
    int held[IN_COUNT] = {0}, left = 0, right = 0, gas = 0, ram = 0, up = 0, down = 0;
    uint32_t dt;

    (void)display, (void)drawable, (void)width, (void)height;
    clock_gettime(CLOCK_MONOTONIC, &now);
    dt = last.tv_sec ? (uint32_t)((now.tv_sec - last.tv_sec) * 1000 + (now.tv_nsec - last.tv_nsec) / 1000000) : 16;
    last = now;

    if (!tcpInputEnabled() && openX())
        x.queryKeymap(x.display, keymap);
    for (size_t i = 0; i < KEYS; i++)
    {
        unsigned char c = keycodes[i];
        if (!c || !(keymap[c / 8] & (1 << (c % 8))))
            continue;
        up |= keys[i].keysym == 0xff52 || keys[i].keysym == 0x77;
        down |= keys[i].keysym == 0xff54 || keys[i].keysym == 0x73;
        if (keys[i].input == K_LEFT)
            left = 1;
        else if (keys[i].input == K_RIGHT)
            right = 1;
        else if (keys[i].input == K_GAS)
            gas = 1;
        else if (keys[i].input == K_RAM)
            ram = 1;
        else
            held[keys[i].input] = 1;
    }
    padPoll(&now);
    padRumble();
    held[IN_START] |= padKey(BTN_SOUTH) || padKey(BTN_START) || padKey(BTN_TRIGGER);
    held[IN_COIN] |= padKey(BTN_SELECT);
    held[IN_DIAG] |= padKey(BTN_THUMBR);
    held[IN_SERVICE] |= padKey(BTN_THUMBL);
    held[IN_BRAKE] |= padKey(BTN_EAST) || padTrigger(ABS_BRAKE, ABS_Z) > 0.3f;


    // The keyboard steers to full lock in about a third of a second, and
    // back to the middle when let go.
    float step = (float)dt / 300.f, target = (float)(right - left);
    keySteer += keySteer < target ? (target - keySteer < step ? target - keySteer : step)
                                  : -(keySteer - target < step ? keySteer - target : step);
    float steer = 0.5f + keySteer / 2.f, stick = padAxis(ABS_X);
    if (!left && !right && stick >= 0.f)
        steer = stick;
    float throttle = gas ? 1.f : padTrigger(ABS_GAS, ABS_RZ);
    if (padKey(BTN_NORTH) && throttle < 1.f)
        throttle = 1.f;
    ram |= padKey(BTN_WEST) || padKey(BTN_TR);

    // ATV_PRESS=<input>@<seconds>[:<held>],...: inputs (IN_* numbers; 7 the
    // throttle, 8/9 full lock left/right, 10 the RAM, 11/12 the up/down arrows) pressed at those times after the
    // first frame, a quarter of a second unless held is given (tests).
    static double t0;
    double sec = now.tv_sec + now.tv_nsec / 1e9;
    const char *script = getenv("ATV_PRESS");
    if (!t0)
        t0 = sec;
    while (script && *script)
    {
        char *end;
        int in = (int)strtol(script, &end, 0);
        double at = *end == '@' ? strtod(end + 1, &end) : -1, hold = *end == ':' ? strtod(end + 1, &end) : 0.25;
        if (in >= 0 && sec - t0 >= at && sec - t0 < at + hold)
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
        script = *end ? end + 1 : end;
    }

    // The test menu scrolls with the volume buttons (- / +): there the
    // up / down arrows, W / S and the pad's d-pad scroll too.
    if (((int (*)(const char *))0x5b1a70)("DiagProc"))
    {
        up |= padKey(BTN_DPAD_UP) || (pad.fd >= 0 && pad.has[ABS_HAT0Y] && pad.abs[ABS_HAT0Y].value < 0);
        down |= padKey(BTN_DPAD_DOWN) || (pad.fd >= 0 && pad.has[ABS_HAT0Y] && pad.abs[ABS_HAT0Y].value > 0);
        held[IN_VOL_UP] |= up;
        held[IN_VOL_DOWN] |= down;
    }

    // In a race START is the RAM button (the HUD's "RAM READY!" points at
    // it); the RAM keys press it too.  (A double tap of the gas pedal also
    // rams: the game's states at 0x44aaeb.)
    held[IN_START] |= ram;

    for (int i = 0; i < IN_COUNT; i++)
        setSwitch(switchRaw[i], held[i], &was[i], &heldFor[i], dt);
    setAxis(RAW_STEER, steer);
    setAxis(RAW_THROTTLE, throttle);

    // The test button also as cabinet 0's own (0x287), which the setup
    // screens wait for and the cabinet's I/O map leaves out: aliased once
    // the game has made its own aliases.
    static int aliased;
    if (!aliased && *(volatile int *)ALIAS_COUNT > 0)
    {
        aliased = 1;
        ((int (*)(int, int))IO_SW_ALIAS)(0x239, 0x287);
    }

    if (traced < 0)
        traced = getenv("ATV_TRACE_INPUTS") != NULL;
    static double traceAt;
    if (traced && sec - traceAt >= 2)
    {
        static const char *const procs[] = {"AtProc", "AtInputProc", "GameFlowProc", "GameStartupProc", "GameNetworkProc", "SetupWizardProc", "WheelCalProc", "WebcamCalProc", "CabNumProc",
                                            "ConnectionWizardProc", "OperatorRegistrationProc",
                                            "CabinetRegistrationProc", "OnlineSyncProc", "ScreenTestProc"};
        char line[512] = "";
        for (size_t i = 0; i < sizeof(procs) / sizeof(procs[0]); i++)
            if (((int (*)(const char *))0x5b1a70)(procs[i]))
                strcat(line, procs[i]), strcat(line, " ");
        traceAt = sec;
        g7Log("nitro: %.1f s, frame %d, step %d, procs %s\n", sec - t0, frames, *(int *)0x1874cec, line);
        const float *st = (const float *)0x180c1a0, *th = (const float *)0x180c1e8;
        g7Log("nitro: steer %.3f (raw %.1f, flags %x) throttle %.3f (raw %.1f, flags %x) force %.3f\n", st[1], st[3],
              *(const int *)st, th[1], th[3], *(const int *)th, ffbLast);
    }
    if (traced && ++frames == 300)
    {
        int count = *(volatile int *)ALIAS_COUNT;
        const int *pairs = (const int *)ALIAS_PAIRS;
        for (int k = 0; k < count && k < 0x400; k++)
            g7Log("nitro: alias raw %#x -> %#x\n", pairs[k * 2], pairs[k * 2 + 1]);
    }
    if (traced)
        for (int i = 0; i < IN_COUNT; i++)
            if (switchRecords[switchRaw[i] - RAW_FIRST][3])
            {
                uint32_t *l = ((uint32_t * (*)(int))0x4af020)(0x256);
                g7Log("nitro: raw %#x held %u, diag logical %p: %u %u %u %u\n", switchRaw[i],
                      switchRecords[switchRaw[i] - RAW_FIRST][3], (void *)l, l ? l[0] : 0, l ? l[1] : 0, l ? l[2] : 0, l ? l[3] : 0);
            }
}

// ATV_TRACE_INPUTS also logs the procs the game launches (0x5b1ae0) and the
// events it raises (0x4ad330).
#define PROC_LAUNCH 0x5b1ae0 // push %r15; push %r14; mov %rdi,%rdx
static void *(*procLaunchOrig)(const char *, void *);
static void *procLaunch(const char *name, void *arg)
{
    g7Log("nitro: proc %s\n", name);
    return procLaunchOrig(name, arg);
}

// The game hashes its own code (0x784630: 0x414890..0x11b3639 through
// 0xb158a0), and that hash is the key its scene data is decrypted with: the
// loader's hooks (the HASP API's, this file's) are in that range, and with
// them in the hash the scenes' animations never run (the attract's
// transition never says TRANSITION_OUT_DONE, START is never let through).
// As for Minecraft, the hash is made over the code as game2 has it.
#define CODE_HASH 0x784630
#define CODE_HASH_IMPL 0xb158a0
#define CODE_START 0x414890
#define CODE_END 0x11b3639
static uint8_t *pristineCode;

static long codeHash(void *out, int n)
{
    long (*hash)(const void *, long, void *, int) = (void *)CODE_HASH_IMPL;
    return hash(pristineCode, CODE_END - CODE_START, out, n);
}

static void installCodeHash(void)
{
    char path[PATH_MAX];
    FILE *f;
    int ok;
    snprintf(path, sizeof path, "%s/game2", g7GameDir);
    if (!(pristineCode = malloc(CODE_END - CODE_START)) || !(f = fopen(path, "rb")))
    {
        g7Log("nitro: cannot read %s, the code hash sees the hooks\n", path);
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

// The setup wizard (calibration, webcam, cabinet number, connectivity,
// operator and cabinet registration online) a new cabinet runs before its
// first game: armed at every start (SetupWizard_Init(1), 0x5e4480), until
// its last step is done; 0x5e4630 says whether it is still to run.  Its
// registration steps need Raw Thrills' servers: it is left out.
static int wizardPending(void)
{
    return 0;
}

// Linked cabinets (LAN play): each finds the others by UDP broadcast on its
// "online/gameLanPort" (28001) and plays with them at their own addresses,
// so the host's network serves as it is (g7_rt.c keeps the game from changing
// it).  Each linked cabinet needs its own number ("online/LANCabNumber", 1 by
// default, set in the test menu): two with the same one never link (the
// network state stays 3, the attract keeps raising NETWORKING_ERROR).
// [Network] CABINET_NUMBER (or ATV_CABINET_NUMBER), 1..8, sets it over the
// saved value, which a read-only install could not keep: the game's
// adjustments are read through 0x54ed90(section, name).
#define ADJ_GET_INT 0x54ed90 // mov %rsi,%rdx; mov %rdi,%rsi
//
// The webcam (player photos): "hardware/webcamFlip", on unless set, turns
// the picture upside down (y scale -1, 0x414a1f, 0x425a30), for the
// cabinet's camera mounted that way.  A desktop's webcam is upright: off,
// unless ATV_WEBCAM_FLIP=1.
static int cabinetNumber, webcamFlip;
static int (*adjGetIntOrig)(const char *, const char *);
static int adjGetInt(const char *section, const char *name)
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
        g7Log("nitro: LAN cabinet number %d\n", cabinetNumber);
}

// The race's 3D scene is drawn into the game's first render target,
// "MainRT" (0x1786940, one of an array of 0xf8-byte ones), whose size is
// data in the binary: 1280x720 (+0x24 width, +0x26 height, shorts), the
// cabinet's own.  The HUD and the other targets (bloom at half size) follow
// the video mode, so at any other size the scene sat at 1280x720 in the
// bottom left corner.  It is given the video mode's size.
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
    installAdjustments();
    *(void **)&gameFlowStartOrig = g7HookNear(GAME_FLOW_START, 5, gameFlowStart);
    if (g7GameEnv("TRACE_INPUTS", 0))
    {
        *(void **)&procLaunchOrig = g7HookNear(PROC_LAUNCH, 7, procLaunch);
        *(void **)&eventSetOrig = g7HookNear(EVENT_SET, 8, eventSet);
    }
    if (!g7GameEnv("SETUP_WIZARD", 0))
        g7Detour(0x5e4630, wizardPending);
    for (int i = 0; i < RAW_COUNT; i++)
        axisRecord(RAW_FIRST + i)[6] = AXIS_MAX;
    setAxis(RAW_STEER, 0.5f);
    g7HookNear(RAW_SWITCH, 8, rawSwitch);
    rawSwitchOrig = (uint32_t * (*)(int))(RAW_SWITCH + 8);
    g7HookNear(RAW_AXIS, 8, rawAxis);
    rawAxisOrig = (float *(*)(int))(RAW_AXIS + 8);
    g7Detour(WHEEL_FORCE, wheelForce);
    g7OverlayDraw = ntFrame;
    g7Log("nitro: cabinet inputs hooked\n");
}
