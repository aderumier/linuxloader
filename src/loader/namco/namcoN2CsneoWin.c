// Counter Strike NEO on Windows: what the Linux shim (libs/linux_x86/
// csneo_display.c, LD_PRELOADed there) does around the engine, in the
// loader. Its definitions are registered before engine_amd.so loads (the
// resolver keeps a name's first registration, so the engine's calls, even to
// its own exports, bind to them), or replace the loader's bridges (connect,
// gethostbyname):
//  - the store server (namcoN2CsneoServer.c): connections to <subnet>.241
//    and the names localms1/temporouter go to it, in this process;
//  - the I/O board on /dev/ttyM0 (coins, test, service);
//  - the member card reader (MurPort): a card is touched on the login
//    screen and after a coin;
//  - hosting: "connect" to this cabinet hosts the match instead;
//  - mouse look (GetMousePos/SetMousePos), the keys' Linux codes, F-keys,
//    Esc quits, the frame cap;
//  - the 3DNow! vector helpers of the AMD build, in C;
//  - free play in the operator settings.
// Environment as on Linux: CSNEO_CARD, CSNEO_CARD_AUTO, CSNEO_HOST_MODE,
// CSNEO_HOST_MAP, CSNEO_NO_HOST, CSNEO_FPS_MAX, CSNEO_MOUSE_SCALE,
// CSNEO_FREEPLAY, CSNEO_SAVE_DIR, CSNEO_TRACE.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "namcoN2.h"
#include "../config/config.h"
#include "../log/log.h"

#define CSNEO_ABI __attribute__((force_align_arg_pointer))

void loaderRegisterNativeSymbol(const char *name, void *address);
void *loaderReplaceBridge(const char *name, void *replacement);
void *bridgeDlsymHandle(void *handle, const char *symbol);
void namcoN2CsneoServerStart(void);

static int csneoActive;
static void *csneoEngine; // engine_amd.so's handle

static int traced(void)
{
    static int t = -1;
    if (t < 0)
        t = getenv("CSNEO_TRACE") != NULL;
    return t;
}

static void *engineSym(const char *name)
{
    return csneoEngine ? bridgeDlsymHandle(csneoEngine, name) : NULL;
}

// ---------------------------------------------------------------------------
// Network: the store server is <subnet>.241 (port 80: SOAP, 21584/21585:
// APDU); here on 127.0.0.1 (18080 for the SOAP side).

typedef struct
{
    uint16_t family;
    uint16_t port; // network order
    uint32_t address;
    uint8_t zero[8];
} LinuxSockaddrIn;

static int(CSNEO_ABI *realConnect)(int, const void *, int);

CSNEO_ABI static int csneoConnect(int fd, const void *address, int length)
{
    const LinuxSockaddrIn *in = address;
    if (in && in->family == 2 && length >= (int)sizeof(LinuxSockaddrIn) && (ntohl(in->address) & 0xff) == 241)
    {
        LinuxSockaddrIn to = *in;
        const char *external = getenv("CSNEO_EXTERNAL_SERVER");
        if (ntohs(in->port) == 80)
        {
            const char *p = getenv("CSNEO_HTTP_PORT");
            to.port = htons(p && *p ? atoi(p) : 18080);
        }
        if (!external || !*external)
        {
            namcoN2CsneoServerStart();
            to.address = htonl(0x7f000001);
        }
        return realConnect(fd, &to, sizeof(to));
    }
    return realConnect(fd, address, length);
}

// glibc's struct hostent (int type and length, not Windows' shorts).
typedef struct
{
    char *name;
    char **aliases;
    int type;
    int length;
    char **addresses;
} LinuxHostent;

static void *(CSNEO_ABI *realGethostbyname)(const char *);

CSNEO_ABI static void *csneoGethostbyname(const char *name)
{
    if (name && (!strcmp(name, "localms1") || !strcmp(name, "temporouter")))
    {
        static uint32_t address;
        static char *addresses[2], *aliases[1];
        static LinuxHostent host;
        const char *ip = getenv("CSNEO_SERVER_IP");
        address = inet_addr(ip && *ip ? ip : "127.0.1.241");
        addresses[0] = (char *)&address;
        host.name = (char *)name;
        host.aliases = aliases;
        host.type = 2;
        host.length = 4;
        host.addresses = addresses;
        return &host;
    }
    return realGethostbyname(name);
}

// ---------------------------------------------------------------------------
// The I/O board on /dev/ttyM0: the game writes 12-byte packets (lamps, coin
// lockouts) and reads 8-byte ones every 100 ms: byte 1 bit 2 = TEST, bit 3
// = SERVICE (active low), bytes 3-4 / 5-6 = coin 1 / 2 counters (7 bits a
// byte), byte 7 = the sum of bytes 0-6 & 0x7f. Keys: F5/F6 coins, F2 test,
// F3 service (the SDL event hooks below).
static volatile int pcbCoin[2], pcbTest, pcbService;
static int pcbFd = -1;
static DWORD pcbLast;

int csneoPcbIsPath(const char *path)
{
    return csneoActive && path && !strcmp(path, "/dev/ttyM0");
}

int csneoPcbIsFd(int fd)
{
    return fd >= 0 && fd == pcbFd;
}

int csneoPcbOpen(int (*realOpen)(const char *, int, ...))
{
    if (pcbFd < 0)
        pcbFd = realOpen("nul", 2 /* O_RDWR */);
    log_info("CSNeo: /dev/ttyM0 is the loader's I/O board (F5/F6 coins, F2 test, F3 service)");
    return pcbFd;
}

void csneoPcbClose(void)
{
    pcbFd = -1;
}

// The board answers every 30 ms, on a raw port (Linux: a pty, VMIN 0): a
// read between two answers finds nothing (0 bytes). PCB::recv() reads until
// then, on the boot's main thread too (PCB::PCB()): an answer on every read
// kept the boot there after its first frame. Not -1: a failed read is
// "PCB: CONNECT_ERROR" to it.
int csneoPcbRead(void *buffer, size_t count)
{
    unsigned char out[8] = {0};
    DWORD now = GetTickCount(), sum = 0;

    if (now - pcbLast < 30)
        return 0;
    pcbLast = now;
    out[1] = (pcbTest ? 0 : 0x04) | (pcbService ? 0 : 0x08);
    out[3] = pcbCoin[0] & 0x7f;
    out[4] = (pcbCoin[0] >> 7) & 0x7f;
    out[5] = pcbCoin[1] & 0x7f;
    out[6] = (pcbCoin[1] >> 7) & 0x7f;
    for (int i = 0; i < 7; i++)
        sum += out[i];
    out[7] = sum & 0x7f;
    if (count > sizeof(out))
        count = sizeof(out);
    memcpy(buffer, out, count);
    return (int)count;
}

int csneoPcbWrite(const void *buffer, size_t count)
{
    (void)buffer;
    return (int)count;
}

// ---------------------------------------------------------------------------
// The member card reader (MurPort): M_ReadData polled every 0.5 s, status 0
// and the card's 16 ID bytes. The card is on the reader on the login screen
// (scene START_LOGIN, unless CSNEO_CARD_AUTO=0) and for 4 s after a coin or
// F4; CSNEO_CARD = its ID in hex, "off" = none.
static unsigned char csneoCard[16];
static int csneoCardOn = -1;
static volatile time_t csneoCardUntil;

static void cardTouch(void)
{
    csneoCardUntil = time(NULL) + 4;
}

static void cardInit(void)
{
    const char *s = getenv("CSNEO_CARD");
    if (csneoCardOn >= 0)
        return;
    if (s && !strcmp(s, "off"))
    {
        csneoCardOn = 0;
        return;
    }
    if (!s || !*s)
        s = "4E454F0000000001";
    memset(csneoCard, 0, sizeof(csneoCard));
    for (int i = 0; i < 16 && s[2 * i] && s[2 * i + 1]; i++)
    {
        unsigned v;
        if (sscanf(s + 2 * i, "%2x", &v) != 1)
            break;
        csneoCard[i] = (unsigned char)v;
    }
    csneoCardOn = 1;
}

CSNEO_ABI static short murOpen(const char *port, int *handle)
{
    (void)port;
    if (handle)
        *handle = 1;
    return 0;
}

CSNEO_ABI static short murClose(void)
{
    return 0;
}

CSNEO_ABI static short murReadData(unsigned char *buffer)
{
    static const char *scene;
    const char *automatic = getenv("CSNEO_CARD_AUTO");
    int onLogin;

    cardInit();
    if (!buffer)
        return 0xff;
    memset(buffer, 0, 16);
    if (!scene)
        scene = engineSym("cNowScene");
    onLogin = scene && !strcmp(scene, "START_LOGIN") && !(automatic && !strcmp(automatic, "0"));
    if (csneoCardOn && (onLogin || time(NULL) < csneoCardUntil))
        memcpy(buffer, csneoCard, 16);
    return 0;
}

// ---------------------------------------------------------------------------
// The AMD build's 3DNow! vector helpers (no 3DNow! on today's CPUs: an
// illegal instruction in the first firefight).
CSNEO_ABI static void applyVectorMatrix(float *out, float *m, float *in)
{
    float v[4] = {in[0], in[1], in[2], in[3]};
    for (int k = 0; k < 4; k++)
        out[k] = v[0] * m[k] + v[1] * m[4 + k] + v[2] * m[8 + k] + v[3] * m[12 + k];
}

CSNEO_ABI static void normalizeVector(float *out, float *in)
{
    float w = in[3], length = sqrtf(in[0] * in[0] + in[1] * in[1] + in[2] * in[2]);
    float r = length > 0 ? 1.0f / length : 0;
    out[0] = in[0] * r;
    out[1] = in[1] * r;
    out[2] = in[2] * r;
    out[3] = w;
}

// ---------------------------------------------------------------------------
// Hosting: the store points a lone cabinet at itself ("connect 127.x");
// host the match instead, as the engine's own MP path does.
static volatile time_t csneoPlayStart;

CSNEO_ABI static int takaJoinGame(char *address)
{
    static int (*real)(char *);
    static int (*runCheck)(int, int, int);
    if (!real)
    {
        real = (int (*)(char *))engineSym("Taka_JoinGame");
        runCheck = (int (*)(int, int, int))engineSym("_Z14serverRunCheckiii");
    }
    if (address && !strncmp(address, "127.", 4) && runCheck && !getenv("CSNEO_NO_HOST"))
    {
        const char *m = getenv("CSNEO_HOST_MODE"), *p = getenv("CSNEO_HOST_MAP");
        int mode = m && *m ? atoi(m) : 20, map = p && *p ? atoi(p) : 0;
        log_info("CSNeo: join %s = this cabinet: host (serverRunCheck %d, 1, %d)", address, mode, map);
        runCheck(mode, 1, map);
        csneoPlayStart = time(NULL);
        return 1;
    }
    return real ? real(address) : 0;
}

// ---------------------------------------------------------------------------
// Mouse look: the client takes cursor - window centre as its delta and
// never recenters; the motion since the last read, from the SDL events.
static volatile int mouseX, mouseY;

CSNEO_ABI static void getMousePos(int *point)
{
    static int *centreX, *centreY;
    if (!centreX)
    {
        centreX = engineSym("window_center_x");
        centreY = engineSym("window_center_y");
    }
    if (point)
    {
        point[0] = (centreX ? *centreX : 0) + mouseX;
        point[1] = (centreY ? *centreY : 0) + mouseY;
    }
    mouseX = mouseY = 0;
}

CSNEO_ABI static void setMousePos(int x, int y)
{
    (void)x;
    (void)y;
    mouseX = mouseY = 0;
}

// ---------------------------------------------------------------------------
// Keys. The cabinet's SDL gave Linux evdev codes as the scancode (the
// engine's key table is evdev's): rebuilt from the keysym (SDL 1.2 values).
// Printable keys: the physical key (PC scancode set 1 = evdev for those).
#define SDL12_KEYDOWN 2
#define SDL12_KEYUP 3
#define SDL12_MOUSEMOTION 4

static int symToEvdev(int sym)
{
    if (sym > ' ' && sym < 0x7f)
    {
        SHORT vk = VkKeyScanA((char)sym);
        UINT scan = vk != -1 ? MapVirtualKeyA(vk & 0xff, 0 /* MAPVK_VK_TO_VSC */) : 0;
        if (scan)
            return (int)scan;
    }
    if (sym >= 282 && sym <= 291) // F1-F10
        return 59 + sym - 282;
    switch (sym)
    {
    case '0': return 11;
    case 27: return 1;      // Escape
    case '-': return 12;
    case '=': return 13;
    case 8: return 14;      // Backspace
    case 9: return 15;      // Tab
    case '[': return 26;
    case ']': return 27;
    case 13: return 28;     // Return
    case 306: return 29;    // left Ctrl
    case ';': return 39;
    case '\'': return 40;
    case '`': return 41;
    case 304: return 42;    // left Shift
    case '\\': return 43;
    case ',': return 51;
    case '.': return 52;
    case '/': return 53;
    case 303: return 54;    // right Shift
    case 308: return 56;    // left Alt
    case ' ': return 57;
    case 301: return 58;    // Caps Lock
    case 292: return 87;    // F11
    case 293: return 88;    // F12
    case 305: return 97;    // right Ctrl
    case 307: return 100;   // right Alt
    case 278: return 102;   // Home
    case 273: return 103;   // Up
    case 280: return 104;   // Page Up
    case 276: return 105;   // Left
    case 275: return 106;   // Right
    case 279: return 107;   // End
    case 274: return 108;   // Down
    case 281: return 109;   // Page Down
    case 277: return 110;   // Insert
    case 127: return 111;   // Delete
    }
    return 0;
}

static void command(const char *text)
{
    static void (*addText)(const char *);
    if (!addText)
        addText = (void (*)(const char *))engineSym("Cbuf_AddText");
    if (addText)
        addText(text);
}

static DWORD WINAPI quitThread(LPVOID arg)
{
    (void)arg;
    Sleep(3000);
    log_info("CSNeo: Esc: exit");
    ExitProcess(0);
    return 0;
}

static void keyEvent(unsigned char *e)
{
    if (e[0] == SDL12_MOUSEMOTION)
    {
        // Seen once (the filter and the queue get the same event).
        if (e[1] != 0x5a)
        {
            static int scale;
            if (!scale)
            {
                const char *m = getenv("CSNEO_MOUSE_SCALE");
                scale = m && atoi(m) > 0 ? atoi(m) : 3;
            }
            mouseX += *(short *)(e + 8) * scale;
            mouseY += *(short *)(e + 10) * scale;
            e[1] = 0x5a;
        }
        return;
    }
    if ((e[0] != SDL12_KEYDOWN && e[0] != SDL12_KEYUP) || e[1] == 0x5a)
        return;
    e[1] = 0x5a;
    int down = e[0] == SDL12_KEYDOWN, sym = *(int *)(e + 8);
    e[4] = (unsigned char)symToEvdev(sym);
    if (traced())
        log_info("CSNeo key: %s sym %d -> %d", down ? "down" : "up", sym, e[4]);
    switch (sym)
    {
    case 286: // F5, F6: coins (and the card on the reader)
    case 287:
        if (down)
        {
            pcbCoin[sym - 286]++;
            cardTouch();
        }
        break;
    case 285: // F4: the card
        if (down)
            cardTouch();
        break;
    case 27: // Escape: quit (the engine's, then a hard exit)
        if (down && !getenv("CSNEO_NO_ESC_QUIT"))
        {
            command("quit\n");
            CloseHandle(CreateThread(NULL, 0, quitThread, NULL, 0, NULL));
        }
        break;
    case 283: // F2: test (held)
        pcbTest = down;
        break;
    case 284: // F3: service (held)
        pcbService = down;
        break;
    case 288: // F7: console
        if (down)
            command("toggleconsole\n");
        break;
    }
}

typedef int (*EventFilter)(const void *event);
static EventFilter gameFilter;
static void(CSNEO_ABI *realSetEventFilter)(EventFilter);
static int(CSNEO_ABI *realPollEvent)(void *);

CSNEO_ABI static int csneoFilter(const void *event)
{
    keyEvent((unsigned char *)event);
    return gameFilter ? gameFilter(event) : 1;
}

CSNEO_ABI static void csneoSetEventFilter(EventFilter filter)
{
    gameFilter = filter;
    realSetEventFilter(csneoFilter);
}

CSNEO_ABI static int csneoPollEvent(void *event)
{
    // Frame cap: config.cfg says fps_max 1000; frames of ~1 ms break the
    // player's movement. CSNEO_FPS_MAX (100), checked once a second.
    static time_t checked;
    if (time(NULL) != checked)
    {
        static float (*getValue)(const char *);
        static void (*setValue)(const char *, float);
        const char *f = getenv("CSNEO_FPS_MAX");
        float cap = f && *f ? (float)atof(f) : 100;
        checked = time(NULL);
        if (!getValue)
        {
            getValue = (float (*)(const char *))engineSym("Cvar_VariableValue");
            setValue = (void (*)(const char *, float))engineSym("Cvar_SetValue");
        }
        if (getValue && setValue && cap > 0 && getValue("fps_max") > cap)
            setValue("fps_max", cap);
    }
    int r = realPollEvent(event);
    if (r && event)
        keyEvent(event);
    return r;
}

// ---------------------------------------------------------------------------
// Free play: FREEPLAY=1 in the operator settings each time the game reads
// them (CSNEO_FREEPLAY=0 keeps the coin setting).
void csneoFreeplay(const char *path)
{
    const char *setting = getenv("CSNEO_FREEPLAY");
    char buffer[8192], out[sizeof(buffer) + 64];
    size_t length, outLength;
    FILE *f;

    if (!csneoActive || (setting && !strcmp(setting, "0")))
        return;
    if (!(f = fopen(path, "rb")))
    {
        if ((f = fopen(path, "wb")))
        {
            fputs("[COINSETTING]\nFREEPLAY=1\n", f);
            fclose(f);
        }
        return;
    }
    length = fread(buffer, 1, sizeof(buffer) - 1, f);
    fclose(f);
    buffer[length] = 0;
    char *v = strstr(buffer, "FREEPLAY=");
    if (v && v[9] == '1')
        return;
    if (v)
    {
        v[9] = '1';
        memcpy(out, buffer, outLength = length);
    }
    else
    {
        char *section = strstr(buffer, "[COINSETTING]");
        char *eol = section ? strchr(section, '\n') : NULL;
        size_t at = eol ? (size_t)(eol + 1 - buffer) : section ? length : 0;
        outLength = (size_t)snprintf(out, sizeof(out), "%.*s%s%sFREEPLAY=1\r\n%s", (int)at, buffer,
                                     section && !eol ? "\r\n" : "", section ? "" : "[COINSETTING]\r\n", buffer + at);
    }
    if ((f = fopen(path, "wb")))
    {
        fwrite(out, 1, outLength, f);
        fclose(f);
        log_info("CSNeo: free play on (%s)", path);
    }
}

// SDL 1.2's swap, with the loader's frame capture (LL_SHOT).
void llShotFrame(void);
static void(__cdecl *realSwapBuffers)(void);

static void CSNEO_ABI csneoSwapBuffers(void)
{
    llShotFrame();
    realSwapBuffers();
}

// ---------------------------------------------------------------------------
// Before the engine loads: its names, then the loader's bridges.
void namcoN2CsneoWinInstall(void)
{
    static const struct
    {
        const char *name;
        void *function;
    } names[] = {
        {"MUR_Open", (void *)murOpen},
        {"MUR_Close", (void *)murClose},
        {"M_ReadData", (void *)murReadData},
        {"_Z17ApplyVectorMatrixPfS_S_", (void *)applyVectorMatrix},
        {"_Z15NormalizeVectorPfS_", (void *)normalizeVector},
        {"Taka_JoinGame", (void *)takaJoinGame},
        {"GetMousePos", (void *)getMousePos},
        {"SetMousePos", (void *)setMousePos},
    };
    HMODULE sdl = GetModuleHandleA("SDL.dll");

    csneoActive = 1;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        loaderRegisterNativeSymbol(names[i].name, names[i].function);
    if (!sdl)
        sdl = LoadLibraryA("SDL.dll");
    if (sdl && (*(FARPROC *)&realSetEventFilter = GetProcAddress(sdl, "SDL_SetEventFilter")) &&
        (*(FARPROC *)&realPollEvent = GetProcAddress(sdl, "SDL_PollEvent")))
    {
        loaderRegisterNativeSymbol("SDL_SetEventFilter", (void *)csneoSetEventFilter);
        loaderRegisterNativeSymbol("SDL_PollEvent", (void *)csneoPollEvent);
    }
    else
        log_error("CSNeo: SDL.dll's events not found: no keys, coins or mouse look");
    if (sdl && (*(FARPROC *)&realSwapBuffers = GetProcAddress(sdl, "SDL_GL_SwapBuffers")))
        loaderRegisterNativeSymbol("SDL_GL_SwapBuffers", (void *)csneoSwapBuffers);
    *(void **)&realConnect = loaderReplaceBridge("connect", (void *)csneoConnect);
    *(void **)&realGethostbyname = loaderReplaceBridge("gethostbyname", (void *)csneoGethostbyname);
    if (!realConnect || !realGethostbyname)
        log_error("CSNeo: the loader's connect/gethostbyname bridges not found: no store server");
}

// The engine, loaded.
void namcoN2CsneoWinEngine(void *handle)
{
    csneoEngine = handle;
}
#endif
