// Coastal Amusements' "cio" I/O board (Sea Wolf: The Next Mission, FreeBSD
// 6), on the cabinet's serial port (/dev/cuad0), stood in for at its bytes.
// Each command is one write (its byte, its data), its answer read back at
// once: the answer of the last command, padded with '*' to what the game
// asks for.
//
//   0x80 reset          -> '*'
//   0x9e revision       -> 5 bytes
//   0x81 next event     -> event ('~' none), the switch port:
//        port (active low): bit 0 coin reset, 1 attendant, 2 menu, 5 fire
//        (left), 6 fire (right)
//        events: 0x35-0x39 the periscope's position (right to left, as
//        the game's default setting reads them), 0x41-
//        0x43 a coin in slot 1-3, 0x81-0x85 a bill
//   0x83 optos          -> 1 byte, active low (diagnostics)
//   0x94 tickets owed   -> 2 bytes (0)
//   0x95 dispenser      -> status (0)
//   0x98 NV write       -> '*' (data: 0, 4, id (16 bits), value (32 bits))
//   0x99 NV read        -> value (32 bits), '*' (data: 0, 4, id); kept in
//                          the game directory's cio.nv
//   0x9b key            -> a byte, the key once decrypted with 0x3d
//   0x9a challenge      -> byte i (data: i) of the game's
//                          coastalio_sw2_table, encrypted with that key
//   others              -> '*' (lamps, LEDs, meters, the sign, tickets)
//
// The controls: arrows (or A / D) turn the periscope, Return / Left Ctrl / 1
// fire (left), Right Ctrl / 2 fire (right), 5 a coin, F2 the menu, F3 the
// attendant; every gamepad (SDL2's game controller layout, under
// sdl12-compat): left stick or d-pad the periscope, A / X / R2 / R1 fire
// (left), B / Y / L2 / L1 fire (right), Back a coin, R3 the menu. The keys
// stop at the board: the game's own key events are its debugging ones.

#ifdef _WIN32
#include "fbsdWinCompat.h"
#else
#include <dlfcn.h>
#endif
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef _WIN32
#include <unistd.h>
#endif

#include "../loader/input/tcpClient.h"
#include "../loader/input/tcpInput.h"
#include "fbsdCio.h"
#include "fbsdLibc.h"

#define NV_IDS 0x10000
#define OUT_SIZE 64
#define EVENTS 64

static int boardFd = -1;
static uint8_t out[OUT_SIZE];
static int outLength;
static uint8_t nv[NV_IDS * 4];
static uint8_t events[EVENTS];
static int eventHead, eventCount;
static int periscope = -1; // its position as the game last heard, 0-4
static uint8_t pressed;    // the port's switches (bits as above, 1 = down)
static uint8_t key = 0x5a; // the security key (any)
static int trace;

static void event(uint8_t byte)
{
    if (trace)
        fprintf(stderr, "cio: event %02x\n", byte);
    if (eventCount < EVENTS)
        events[(eventHead + eventCount++) % EVENTS] = byte;
}

static void saveNv(void)
{
    FILE *f = fopen("cio.nv", "wb");
    if (f)
    {
        fwrite(nv, 1, sizeof(nv), f);
        fclose(f);
    }
}

// The game's coastalio_decrypt: eight rounds of a right rotation, XORed with
// the key at its set bits. A permutation of the bytes: the board's answer is
// found by trying them all.
static uint8_t decrypt(uint8_t data, uint8_t secret)
{
    uint8_t mask = 1;

    for (int i = 0; i < 8; i++, mask <<= 1)
    {
        data = (uint8_t)(data >> 1 | data << 7);
        if (mask & secret)
            data ^= secret;
    }
    return data;
}

static uint8_t encrypt(uint8_t plain, uint8_t secret)
{
    for (int b = 0; b < 256; b++)
        if (decrypt((uint8_t)b, secret) == plain)
            return (uint8_t)b;
    return 0;
}

// --- the controls ---

// SDL 1.2's keys (sdl12-compat).
enum
{
    KEY_RETURN = 13,
    KEY_1 = 49,
    KEY_2 = 50,
    KEY_5 = 53,
    KEY_A = 97,
    KEY_D = 100,
    KEY_RIGHT = 275,
    KEY_LEFT = 276,
    KEY_F2 = 283,
    KEY_F3 = 284,
    KEY_RCTRL = 305,
    KEY_LCTRL = 306,
};

enum
{
    PORT_COIN_RESET = 1,
    PORT_ATTENDANT = 2,
    PORT_MENU = 4,
    PORT_FIRE_LEFT = 0x20,
    PORT_FIRE_RIGHT = 0x40,
};

// SDL2's game controller buttons and axes.
enum
{
    PAD_A = 0,
    PAD_B = 1,
    PAD_X = 2,
    PAD_Y = 3,
    PAD_BACK = 4,
    PAD_RIGHTSTICK = 8,
    PAD_L1 = 9,
    PAD_R1 = 10,
    PAD_LEFT = 13,
    PAD_RIGHT = 14,
    AXIS_L2 = 4,
    AXIS_R2 = 5,
    PAD_MAX = 8,
};

static struct
{
    int (*numJoysticks)(void);
    int (*isGameController)(int);
    void *(*open)(int);
    void (*close)(void *);
    int (*attached)(void *);
    void (*update)(void);
    uint8_t (*button)(void *, int);
    int16_t (*axis)(void *, int);
    void *pads[PAD_MAX];
    int count, joysticks, loaded;
    time_t nextLook;
} sdl2;

static void openPads(void)
{
    for (int i = 0; i < sdl2.count; i++)
        sdl2.close(sdl2.pads[i]);
    sdl2.count = 0;
    sdl2.joysticks = sdl2.numJoysticks();
    for (int i = 0; i < sdl2.joysticks && sdl2.count < PAD_MAX; i++)
        if (sdl2.isGameController(i) && (sdl2.pads[sdl2.count] = sdl2.open(i)))
            sdl2.count++;
    fprintf(stderr, "cio: %d gamepad(s) of %d joystick(s)\n", sdl2.count, sdl2.joysticks);
}

// TCP input: the launcher's stick, as a pad: X, A, R1, R2 (b1, b5, b3, b7)
// and start fire left, Y, B, L1, L2 (b2, b6, b4, b8) fire right.
static uint8_t launcherStick(int *stick, int *dpad, int *coin)
{
    uint32_t b = tcpInputButtons(0);

    *stick = tcpInputAxis(0, TCP_LX);
    *dpad = b & TCP_LEFT ? -1 : b & TCP_RIGHT ? 1 : 0;
    *coin = (b & TCP_COIN) != 0;
    return (b & (TCP_B1 | TCP_B5 | TCP_B3 | TCP_B7 | TCP_START) ? PORT_FIRE_LEFT : 0) |
           (b & (TCP_B2 | TCP_B6 | TCP_B4 | TCP_B8) ? PORT_FIRE_RIGHT : 0) | (b & TCP_TEST ? PORT_MENU : 0) |
           (b & TCP_SERVICE ? PORT_ATTENDANT : 0);
}

// The gamepads, all of them OR'ed: their switches (PORT_* bits) and the
// stick pushed furthest (-32768..32767).
static uint8_t gamepads(int *stick, int *dpad, int *coin)
{
    uint8_t state = 0;
    int lost = 0;

    if (tcpInputEnabled())
        return launcherStick(stick, dpad, coin);
    *stick = 0;
    *dpad = 0;
    *coin = 0;
    if (!sdl2.loaded)
    {
        void *lib = dlopen("libSDL2-2.0.so.0", RTLD_NOW | RTLD_NOLOAD);
        int (*initSubSystem)(uint32_t) = NULL;

        if (!lib)
            lib = dlopen("libSDL2-2.0.so.0", RTLD_NOW);
        sdl2.loaded = -1;
        if (lib)
        {
            *(void **)&initSubSystem = dlsym(lib, "SDL_InitSubSystem");
            *(void **)&sdl2.numJoysticks = dlsym(lib, "SDL_NumJoysticks");
            *(void **)&sdl2.isGameController = dlsym(lib, "SDL_IsGameController");
            *(void **)&sdl2.open = dlsym(lib, "SDL_GameControllerOpen");
            *(void **)&sdl2.close = dlsym(lib, "SDL_GameControllerClose");
            *(void **)&sdl2.attached = dlsym(lib, "SDL_GameControllerGetAttached");
            *(void **)&sdl2.update = dlsym(lib, "SDL_GameControllerUpdate");
            *(void **)&sdl2.button = dlsym(lib, "SDL_GameControllerGetButton");
            *(void **)&sdl2.axis = dlsym(lib, "SDL_GameControllerGetAxis");
            if (initSubSystem && sdl2.numJoysticks && sdl2.isGameController && sdl2.open && sdl2.close &&
                sdl2.attached && sdl2.update && sdl2.button && sdl2.axis &&
                initSubSystem(0x2000 /* SDL_INIT_GAMECONTROLLER */) == 0)
                sdl2.loaded = 1;
        }
        if (sdl2.loaded < 0)
            fprintf(stderr, "cio: no SDL2 under sdl12-compat, no gamepad\n");
    }
    if (sdl2.loaded < 0)
        return 0;
    sdl2.update();
    for (int i = 0; i < sdl2.count; i++)
    {
        void *pad = sdl2.pads[i];
        if (!sdl2.attached(pad))
        {
            lost = 1;
            continue;
        }
        int x = sdl2.axis(pad, 0);
        if (sdl2.button(pad, PAD_LEFT))
            *dpad = -1;
        if (sdl2.button(pad, PAD_RIGHT))
            *dpad = 1;
        if (abs(x) > abs(*stick))
            *stick = x;
        if (sdl2.button(pad, PAD_A) || sdl2.button(pad, PAD_X) || sdl2.button(pad, PAD_R1) ||
            sdl2.axis(pad, AXIS_R2) > 16000)
            state |= PORT_FIRE_LEFT;
        if (sdl2.button(pad, PAD_B) || sdl2.button(pad, PAD_Y) || sdl2.button(pad, PAD_L1) ||
            sdl2.axis(pad, AXIS_L2) > 16000)
            state |= PORT_FIRE_RIGHT;
        if (sdl2.button(pad, PAD_RIGHTSTICK))
            state |= PORT_MENU;
        if (sdl2.button(pad, PAD_BACK))
            *coin = 1;
    }
    // (looked for again once a second: plugged in or out)
    if (time(NULL) >= sdl2.nextLook)
    {
        sdl2.nextLook = time(NULL) + 1;
        if (lost || sdl2.numJoysticks() != sdl2.joysticks)
            openPads();
    }
    return state;
}

// The host's controls, as the board's port and events.
static void pollInputs(void)
{
    static int coinWas;
    static void (*pumpEvents)(void);
    static uint8_t *(*getKeyState)(int *);
    static int stepWas, stickWas, position = 2;
    int count = 0, stick, dpad, padCoin, coin, step;
    uint8_t *keys;

    if (!getKeyState)
    {
        *(void **)&pumpEvents = dlsym(RTLD_DEFAULT, "SDL_PumpEvents");
        *(void **)&getKeyState = dlsym(RTLD_DEFAULT, "SDL_GetKeyState");
        if (!pumpEvents || !getKeyState)
            return;
    }
    pumpEvents();
    keys = getKeyState(&count);
    if (!keys || count <= KEY_LCTRL)
        return;
    // (the launcher's input: the keys come through its stick)
    static uint8_t none[KEY_LCTRL + 1];
    if (tcpInputEnabled())
        keys = none;
    pressed = gamepads(&stick, &dpad, &padCoin);
    if (keys[KEY_RETURN] || keys[KEY_LCTRL] || keys[KEY_1])
        pressed |= PORT_FIRE_LEFT;
    if (keys[KEY_RCTRL] || keys[KEY_2])
        pressed |= PORT_FIRE_RIGHT;
    if (keys[KEY_F2])
        pressed |= PORT_MENU;
    if (keys[KEY_F3])
        pressed |= PORT_ATTENDANT;
    // the periscope: five positions (its optos, the torpedo lanes), kept
    // where it was left like the cabinet's handle. The arrows and the
    // d-pad step one lane a press; the stick, pushed, picks the lane of its
    // fifth of the way across.
    step = dpad;
    if (keys[KEY_LEFT] || keys[KEY_A])
        step = -1;
    if (keys[KEY_RIGHT] || keys[KEY_D])
        step = 1;
    if (step && step != stepWas)
        position += step;
    stepWas = step;
    // (not while it springs back to the middle through the other lanes)
    if (abs(stick) > 8000 && abs(stick) >= stickWas - 1500)
        position = (stick + 32768) * 5 / 65536;
    stickWas = abs(stick);
    position = position < 0 ? 0 : position > 4 ? 4 : position;
    if (position != periscope)
        event((uint8_t)(0x39 - position));
    periscope = position;
    coin = keys[KEY_5] || padCoin;
    if (coin && !coinWas)
        event(0x41);
    coinWas = coin;
}

// CIO_EVENTS=seconds:byte[,...] (debugging, hexadecimal): the board's event
// then (from the board's start); CIO_PORT=seconds:bits,... the port's
// switches held from then (bits as above).
static void debugEvents(void)
{
    static struct timespec start;
    static int done;
    static uint8_t held;
    struct timespec now;
    double t;
    int i = 0;

    clock_gettime(CLOCK_MONOTONIC, &now);
    if (!start.tv_sec)
        start = now;
    t = (now.tv_sec - start.tv_sec) + (now.tv_nsec - start.tv_nsec) / 1e9;
    for (const char *list = getenv("CIO_EVENTS"); list && *list; i++)
    {
        double at;
        unsigned int byte;
        if (sscanf(list, "%lf:%x", &at, &byte) == 2 && t >= at && i >= done)
        {
            event((uint8_t)byte);
            done = i + 1;
        }
        list = strchr(list, ',');
        list = list ? list + 1 : NULL;
    }
    for (const char *list = getenv("CIO_PORT"); list && *list;)
    {
        double at;
        unsigned int bits;
        if (sscanf(list, "%lf:%x", &at, &bits) == 2 && t >= at)
            held = (uint8_t)bits;
        list = strchr(list, ',');
        list = list ? list + 1 : NULL;
    }
    pressed |= held;
}

static void command(const uint8_t *bytes, int length)
{
    const uint8_t *data = bytes + 1;
    uint8_t cmd = bytes[0];

    outLength = 0; // (an answer not read is lost)
    memset(out, '*', sizeof(out));
    switch (cmd)
    {
    case 0x81:
        pollInputs();
        debugEvents();
        if (eventCount)
        {
            out[0] = events[eventHead];
            eventHead = (eventHead + 1) % EVENTS;
            eventCount--;
        }
        else
            out[0] = '~';
        out[1] = (uint8_t)~pressed;
        outLength = 2;
        break;
    case 0x9e:
        memcpy(out, "1.00", 5);
        outLength = 5;
        break;
    case 0x83:
        out[0] = (uint8_t)~(1 << (periscope < 0 ? 2 : 4 - periscope));
        outLength = 1;
        break;
    case 0x94:
        out[0] = out[1] = 0;
        outLength = 2;
        break;
    case 0x95:
        out[0] = 0;
        outLength = 1;
        break;
    case 0x98:
        if (length >= 9)
        {
            int id = data[2] << 8 | data[3];
            memcpy(nv + id * 4, data + 4, 4);
            saveNv();
        }
        outLength = 1;
        break;
    case 0x99:
        if (length >= 5)
        {
            int id = data[2] << 8 | data[3];
            memcpy(out, nv + id * 4, 4);
        }
        outLength = 5;
        break;
    case 0x9b:
        out[0] = encrypt(key, 0x3d);
        outLength = 1;
        break;
    case 0x9a:
    {
        static uint32_t table;
        if (!table)
            table = fbsdGameSymbol("coastalio_sw2_table");
        if (table && length >= 2)
            out[0] = encrypt(((const uint8_t *)(uintptr_t)table)[data[0] & 0x7f], key);
        outLength = 1;
        break;
    }
    default:
        outLength = 1;
        break;
    }
    if (trace && cmd != 0x81)
        fprintf(stderr, "cio: command %02x (%d bytes)\n", cmd, length);
}

int fbsdCioOpen(const char *path)
{
    FILE *f;

    if (!path || strcmp(path, "/dev/cuad0") != 0)
        return -2;
    if (boardFd < 0)
        boardFd = open("/dev/null", O_RDWR);
    f = fopen("cio.nv", "rb");
    if (f)
    {
        if (fread(nv, 1, sizeof(nv), f) != sizeof(nv))
            fprintf(stderr, "cio: cio.nv short\n");
        fclose(f);
    }
    trace = getenv("CIO_TRACE") != NULL;
    tcpClientStart(NULL, NULL);
    return boardFd;
}

int fbsdCioIsOpen(void)
{
    return boardFd >= 0;
}

int fbsdCioIsFd(int fd)
{
    return fd >= 0 && fd == boardFd;
}

ssize_t fbsdCioWrite(const void *buf, size_t count)
{
    if (count)
        command(buf, (int)count);
    return (ssize_t)count;
}

// What the game asks for after a command: its answer, then '*'; nothing
// else (the game empties the port, reading until nothing comes).
ssize_t fbsdCioRead(void *buf, size_t count)
{
    if (!outLength)
        return 0;
    memset(buf, '*', count);
    memcpy(buf, out, (size_t)outLength < count ? (size_t)outLength : count);
    outLength = 0;
    memset(out, '*', sizeof(out));
    return (ssize_t)count;
}

void fbsdCioClose(void)
{
    boardFd = -1;
}
