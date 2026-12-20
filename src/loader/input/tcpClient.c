// TCP input's connection to the launcher (tcpClient.h).
//
// The launcher's protocol (little endian), both ways on one TCP connection:
// [u8 kind][u8 0][u16 payload length][payload]. Kinds: 1 hello (u16 version,
// name), 2 input (4 players x u32 buttons + 6 x i16 axes), 3 output (u8
// player, u16 id, i32 value), 5 touch (u16 x, u16 y per finger, 0..65535),
// 6 named output (i32 value, name). The launcher sends the input on each
// change and at least every 100 ms.

#include "tcpClient.h"
#include "tcpInput.h"
#include "tcpOutputs.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL3/SDL_gamepad.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET Sock;
#define BAD_SOCK INVALID_SOCKET
#define closeSock closesocket
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int Sock;
#define BAD_SOCK (-1)
#define closeSock close
#endif

#define KIND_HELLO 1
#define KIND_INPUT 2
#define KIND_OUTPUT 3
#define KIND_TOUCH 5
#define KIND_NAMED 6
#define PROTOCOL_VERSION 1
#define INPUT_SIZE (TCP_PLAYERS * (4 + 2 * TCP_AXES))

const char *const tcpInputNames[TCP_INPUTS] = {
    "up",  "down", "left", "right", "b1",   "b2",   "b3",  "b4",    "b5",  "b6",    "b7", "b8", "start", "coin",
    "service", "test", "card", "kp0", "kp1", "kp2", "kp3", "kp4", "kp5", "kp6", "kp7", "kp8", "kp9",
    "lx",  "ly",   "rx",   "ry",    "accel", "brake",
};

int tcpSameName(const char *a, const char *b, int n)
{
    int i = 0;
    for (; (n < 0 || i < n) && b[i]; i++)
        if (!a[i] || ((a[i] | 0x20) != (b[i] | 0x20)))
            return 0;
    return a[i] == '\0';
}

int tcpInputIndex(const char *name, int n)
{
    for (int i = 0; i < TCP_INPUTS; i++)
        if (tcpSameName(tcpInputNames[i], name, n))
            return i;
    return -1;
}

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t sendLock = PTHREAD_MUTEX_INITIALIZER;
static Sock sock = BAD_SOCK;
static int started, haveFrame;
static uint32_t buttons[TCP_PLAYERS];
static int16_t axes[TCP_PLAYERS][TCP_AXES];
static int touchCount;
static float touchX, touchY;
static TcpFrameHook frameHook;
static TcpTouchHook touchHook;

// --- TCP_MAP's X keys ---

#define MAX_KEYS 64
static struct
{
    int input, player;
    char name[32];
} keys[MAX_KEYS];
static int keyCount;

// `Key_<keysym>[/Key_<keysym>...]`: the input's keys, one per player.
static void loadKeys(void)
{
    const char *map = getenv("TCP_MAP");
    for (const char *pair = map; pair && *pair;)
    {
        const char *end = strchr(pair, ','), *eq = strchr(pair, '=');
        if (!end)
            end = pair + strlen(pair);
        int input = eq && eq < end ? tcpInputIndex(pair, (int)(eq - pair)) : -1;
        // its targets, `+` between them, `/` between the players' keys
        for (const char *t = input >= 0 ? eq + 1 : end; t < end;)
        {
            const char *stop = t;
            while (stop < end && *stop != '+')
                stop++;
            int player = 0;
            for (const char *k = t; k < stop && player < TCP_PLAYERS;)
            {
                const char *slash = memchr(k, '/', stop - k);
                int n = (int)((slash ? slash : stop) - k);
                if (n > 4 && !strncmp(k, "Key_", 4) && keyCount < MAX_KEYS)
                {
                    keys[keyCount].input = input;
                    keys[keyCount].player = player;
                    snprintf(keys[keyCount].name, sizeof(keys[keyCount].name), "%.*s", n - 4, k + 4);
                    keyCount++;
                }
                player++;
                k += n + 1;
            }
            t = stop + 1;
        }
        pair = *end ? end + 1 : end;
    }
}

static int inputHeld(int player, int input)
{
    if (input >= TCP_BUTTON_INPUTS)
    {
        int axis = input - TCP_BUTTON_INPUTS;
        // a pedal past half its travel, a stick pushed past three quarters
        return axis >= TCP_ACCEL ? axes[player][axis] > 16383 : axes[player][axis] > 24575;
    }
    return (buttons[player] >> input) & 1;
}

int tcpClientKeys(const char **names, int max)
{
    int n = 0;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < keyCount && n < max; i++)
        if (inputHeld(keys[i].player, keys[i].input))
            names[n++] = keys[i].name;
    pthread_mutex_unlock(&lock);
    return n;
}

// --- The connection ---

static int readAll(Sock s, void *buffer, int size)
{
    char *p = buffer;
    while (size > 0)
    {
        int n = recv(s, p, size, 0);
        if (n <= 0)
            return 0;
        p += n;
        size -= n;
    }
    return 1;
}

static int sendMessage(int kind, const void *payload, int size)
{
    unsigned char header[4] = {kind, 0, size & 0xff, (size >> 8) & 0xff};
    int ok;

    pthread_mutex_lock(&sendLock);
    ok = sock != BAD_SOCK && send(sock, (const char *)header, 4, 0) == 4 &&
         (size == 0 || send(sock, payload, size, 0) == size);
    pthread_mutex_unlock(&sendLock);
    return ok;
}

static Sock connectLauncher(int port)
{
    struct sockaddr_in addr;
    Sock s = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;

    if (s == BAD_SOCK)
        return BAD_SOCK;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&addr, sizeof(addr)) != 0)
    {
        closeSock(s);
        return BAD_SOCK;
    }
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof(one));
    return s;
}

static void sleepMs(int ms)
{
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec t = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&t, NULL);
#endif
}

static void frameChanged(void)
{
    if (frameHook)
        frameHook(buttons, (const int16_t(*)[TCP_AXES])axes);
}

static void touchChanged(void)
{
    if (touchHook)
        touchHook(touchCount, touchX, touchY);
}

static void *connection(void *arg)
{
    int port = atoi(getenv("TCP_PORT"));
    (void)arg;

    for (;;)
    {
        Sock s = connectLauncher(port);
        if (s == BAD_SOCK)
        {
            sleepMs(500);
            continue;
        }
        pthread_mutex_lock(&sendLock);
        sock = s;
        pthread_mutex_unlock(&sendLock);
        unsigned char hello[2 + 11] = {PROTOCOL_VERSION & 0xff, PROTOCOL_VERSION >> 8};
        memcpy(hello + 2, "linuxloader", 11);
        sendMessage(KIND_HELLO, hello, sizeof(hello));
        // the outputs set before this connection (only changes are sent)
        tcpOutputResend();

        static unsigned char payload[65536];
        unsigned char header[4];
        while (readAll(s, header, 4))
        {
            int size = header[2] | header[3] << 8;
            if (size && !readAll(s, payload, size))
                break;
            if (header[0] == KIND_INPUT && size >= INPUT_SIZE)
            {
                pthread_mutex_lock(&lock);
                for (int p = 0; p < TCP_PLAYERS; p++)
                {
                    const unsigned char *d = payload + p * (4 + 2 * TCP_AXES);
                    buttons[p] = d[0] | d[1] << 8 | d[2] << 16 | (uint32_t)d[3] << 24;
                    for (int a = 0; a < TCP_AXES; a++)
                        axes[p][a] = (int16_t)(d[4 + 2 * a] | d[5 + 2 * a] << 8);
                }
                haveFrame = 1;
                frameChanged();
                pthread_mutex_unlock(&lock);
            }
            else if (header[0] == KIND_TOUCH)
            {
                pthread_mutex_lock(&lock);
                touchCount = size / 4;
                touchX = touchCount ? (payload[0] | payload[1] << 8) / 65535.0f : 0;
                touchY = touchCount ? (payload[2] | payload[3] << 8) / 65535.0f : 0;
                touchChanged();
                pthread_mutex_unlock(&lock);
            }
        }
        pthread_mutex_lock(&sendLock);
        sock = BAD_SOCK;
        pthread_mutex_unlock(&sendLock);
        closeSock(s);
        // released, until the launcher is back
        pthread_mutex_lock(&lock);
        memset(buttons, 0, sizeof(buttons));
        memset(axes, 0, sizeof(axes));
        frameChanged();
        touchCount = 0;
        touchChanged();
        pthread_mutex_unlock(&lock);
        sleepMs(200);
    }
    return NULL;
}

// The loader's threads take none of the game's signals: a process-wide
// SIGALRM went to the connection thread, the only one not blocking it, and
// killed WMMT3 (its timer thread waits for it with the signal blocked).
static int startThread(pthread_t *thread, void *(*run)(void *), void *arg)
{
#ifdef _WIN32
    return pthread_create(thread, NULL, run, arg);
#else
    sigset_t all, old;
    sigfillset(&all);
    pthread_sigmask(SIG_SETMASK, &all, &old);
    int r = pthread_create(thread, NULL, run, arg);
    pthread_sigmask(SIG_SETMASK, &old, NULL);
    return r;
#endif
}

int tcpClientStart(TcpFrameHook frame, TcpTouchHook touch)
{
    pthread_t thread;

    if (!tcpInputEnabled() || started)
        return 0;
    started = 1;
    frameHook = frame;
    touchHook = touch;
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    loadKeys();
    if (startThread(&thread, connection, NULL) != 0)
    {
        fprintf(stderr, "TCP input: no connection thread\n");
        return 1;
    }
    pthread_detach(thread);
    return 0;
}

// --- The frame for the readers of their own ---

uint32_t tcpInputButtons(int player)
{
    uint32_t b;
    if (player < 0 || player >= TCP_PLAYERS)
        return 0;
    pthread_mutex_lock(&lock);
    b = buttons[player];
    pthread_mutex_unlock(&lock);
    return b;
}

int tcpInputAxis(int player, int axis)
{
    int v;
    if (player < 0 || player >= TCP_PLAYERS || axis < 0 || axis >= TCP_AXES)
        return 0;
    pthread_mutex_lock(&lock);
    v = axes[player][axis];
    pthread_mutex_unlock(&lock);
    return v;
}

int tcpInputPointer(float *x, float *y, unsigned int *pressed)
{
    int have;
    pthread_mutex_lock(&lock);
    have = haveFrame;
    *x = (axes[0][TCP_LX] + 32768) / 65535.0f;
    *y = (axes[0][TCP_LY] + 32768) / 65535.0f;
    *pressed = (buttons[0] & TCP_B1 ? 1u : 0u) | (buttons[0] & TCP_B2 ? 2u : 0u) | (buttons[0] & TCP_B3 ? 4u : 0u);
    pthread_mutex_unlock(&lock);
    return have;
}

int tcpInputTouch(float *x, float *y)
{
    int count;
    pthread_mutex_lock(&lock);
    count = touchCount;
    *x = touchX;
    *y = touchY;
    pthread_mutex_unlock(&lock);
    return count > 0;
}

// --- The stick as a gamepad (desktopGamepad*, the games reading pads) ---

int tcpInputGamepadAxis(int player, int axis)
{
    uint32_t b = tcpInputButtons(player);
    int v;
    switch (axis)
    {
    case SDL_GAMEPAD_AXIS_LEFTX:
        return tcpInputAxis(player, TCP_LX);
    case SDL_GAMEPAD_AXIS_LEFTY:
        return tcpInputAxis(player, TCP_LY);
    case SDL_GAMEPAD_AXIS_RIGHTX:
        return tcpInputAxis(player, TCP_RX);
    case SDL_GAMEPAD_AXIS_RIGHTY:
        return tcpInputAxis(player, TCP_RY);
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:
        v = tcpInputAxis(player, TCP_BRAKE);
        return b & TCP_B8 ? 32767 : v;
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
        v = tcpInputAxis(player, TCP_ACCEL);
        return b & TCP_B7 ? 32767 : v;
    }
    return 0;
}

int tcpInputGamepadButton(int player, int button)
{
    static const struct
    {
        int button;
        uint32_t bit;
    } map[] = {
        {SDL_GAMEPAD_BUTTON_SOUTH, TCP_B1},          {SDL_GAMEPAD_BUTTON_EAST, TCP_B2},
        {SDL_GAMEPAD_BUTTON_WEST, TCP_B3},           {SDL_GAMEPAD_BUTTON_NORTH, TCP_B4},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, TCP_B5},  {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, TCP_B6},
        {SDL_GAMEPAD_BUTTON_BACK, TCP_COIN},         {SDL_GAMEPAD_BUTTON_START, TCP_START},
        {SDL_GAMEPAD_BUTTON_LEFT_STICK, TCP_SERVICE}, {SDL_GAMEPAD_BUTTON_RIGHT_STICK, TCP_TEST},
        {SDL_GAMEPAD_BUTTON_DPAD_UP, TCP_UP},        {SDL_GAMEPAD_BUTTON_DPAD_DOWN, TCP_DOWN},
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, TCP_LEFT},    {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, TCP_RIGHT},
    };
    uint32_t b = tcpInputButtons(player);
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++)
        if (map[i].button == button)
            return (b & map[i].bit) != 0;
    return 0;
}

int tcpInputWheel(int *steer, int *gas, int *brake)
{
    *steer = tcpInputAxis(0, TCP_LX);
    *gas = tcpInputAxis(0, TCP_ACCEL) * 2 - 32768;
    *brake = tcpInputAxis(0, TCP_BRAKE) * 2 - 32768;
    return 1;
}

// --- Outputs ---

void tcpInputOutput(int player, int id, int value)
{
    unsigned char p[7] = {(unsigned char)player, id & 0xff, (id >> 8) & 0xff, value & 0xff, (value >> 8) & 0xff,
                          (value >> 16) & 0xff, ((unsigned)value >> 24) & 0xff};
    sendMessage(KIND_OUTPUT, p, sizeof(p));
}

// A rumble of its own length (the Lindbergh drive board's): stopped after
// it, unless another took its place.
static unsigned int rumbleId;

static void *rumbleStop(void *arg)
{
    unsigned int id = (unsigned int)(uintptr_t)arg >> 16, ms = (unsigned int)(uintptr_t)arg & 0xffff;
    sleepMs(ms);
    if (__atomic_load_n(&rumbleId, __ATOMIC_RELAXED) == id)
        tcpInputOutput(0, TCP_FFB_VIBRATION, 0);
    return NULL;
}

void tcpInputRumble(float strength, int ms)
{
    pthread_t thread;
    unsigned int id = __atomic_add_fetch(&rumbleId, 1, __ATOMIC_RELAXED) & 0xffff;

    tcpInputOutput(0, TCP_FFB_VIBRATION, (int)(strength * 10000));
    if (ms <= 0)
        return;
    if (ms > 0xffff)
        ms = 0xffff;
    __atomic_store_n(&rumbleId, id, __ATOMIC_RELAXED);
    if (startThread(&thread, rumbleStop, (void *)(uintptr_t)(id << 16 | ms)) == 0)
        pthread_detach(thread);
}

void tcpInputNamedOutput(const char *name, int value)
{
    unsigned char p[4 + 128];
    int n = (int)strlen(name);
    if (n > 128)
        n = 128;
    p[0] = value & 0xff;
    p[1] = (value >> 8) & 0xff;
    p[2] = (value >> 16) & 0xff;
    p[3] = ((unsigned)value >> 24) & 0xff;
    memcpy(p + 4, name, n);
    sendMessage(KIND_NAMED, p, 4 + n);
}
