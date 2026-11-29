// The A27 protection board of IGS's early PC games (Speed Driver, 2003) and
// the game's link to it, /dev/pccard0 (see igsGame.h's a27Rom).
//
// The board is an IGS027A, an ARM7TDMI with an internal ROM, running its
// external ROM (the game's a27Rom); much of the game runs there, the cars
// among it, so the board is emulated as it is: the CPU (igsArm7.c) and the
// IGS027A's peripherals as MAME has them (src/mame/igs/igs027a.cpp), plus
// the board's own side of the PCI link, found in the firmware:
//
//   0x00000000  the internal ROM (16 KiB): not dumped; it sets the stacks up
//               and starts the external ROM's main (the third word of the
//               table the ROM's first instruction loads), and its IRQ vector
//               goes to the external ROM's handler (0x0800002c)
//   0x08000000  the external ROM
//   0x10000000  internal RAM
//   0x18000000  external RAM
//   0x28200000, 0x28300000, 0x28400000  output latches (the board's lamps, its link's
//               handshake lines): kept
//   0x38000000  the PC's command byte (read), the board's answer (write:
//               0xf1, the reply is ready)
//   0x40000018  the IGS027A's output port; 0x4000000c its input port
//   0x48000000  the RAM shared with the PC (128 KiB): the PC's request at 0
//               (0x230 bytes), the reply at 8 + word 0 * 1024 + word 1
//               (0x23c bytes, its place random: words 0 and 1)
//   0x58000000  read: the PC's interrupt acknowledged
//   0x70000100  the IGS027A's timer rates (timer 0, 1)
//   0x70000200  its interrupts: read, pending (a 0 bit each: timers 0, 1,
//               bit 3 the PC's command), and cleared; written, their mask
//
// The game's side (the IGS driver's /dev/pccard0): lseek sets the command
// byte of the next write, which hands the request over (copied to the shared RAM, the command
// raising the board's interrupt), read waits for the board's answer and
// returns the reply (whatever length it is asked); both return the time
// waited, which the game checks against its timeouts.
//
// The board runs on its own clock (MAME's 22 MHz, an instruction a cycle):
// at each request it catches up with the wall clock (up to a frame's worth),
// then runs on until it answers, ahead of the clock if need be.
//
// Percussion Master 2 and Plus link their A27 through a PLX9030 instead
// (igsGame.h's a36PlxOpen, their PLX SDK detoured): 0x68000000 is then the
// command register both ways (BAR3 + 0: the PC writes 1, the board answers
// 2 and 3; the PC writes 4, the board answers 5 and 6), 0x58000000 the PC's
// window (BAR2, 128 KiB: the request at 0, its payload at 0x24, the reply's
// at 0x84), the doorbell external interrupt 3, 0x48000000 the board's
// NVRAM, 0x38000000 a mirror of the external ROM (PM2's stage charts, in
// the ROM's plain upper half), the switches a matrix (its row strobed on
// 0x28200000, read on 0x28000000) and the timers 65/22 faster. The board
// runs on its own thread at the wall clock's pace.

#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include "igsWin.h"
#else
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

#include "igs.h"
#include "igsArm7.h"
#include "igsStm32.h"
#include <SDL3/SDL_gamepad.h>
#include "../common/desktopInput.h"
#include "../common/ossDsp.h"
#include "../common/importHook.h"
#include "../config/config.h"
#include "../hardware/lindbergh/jvs.h"
#include "../input/evdevFfb.h"
#include "../log/log.h"
#include "../patching/flowControl.h"
#include "../../minhook/include/MinHook.h"

#define A27_CLOCK 22000000
#define A27_TIMER_DIVISOR 4263
#define A27_CATCH_UP (A27_CLOCK / 20)
#define A27_BOOT (A27_CLOCK / 2)
#define A27_STEP (A27_CLOCK / 500)
#define A27_ANSWER_LIMIT ((uint64_t)A27_CLOCK * 2)

#define ROM_SIZE 0x400000
// (the part an encrypted ROM has encrypted: what the board maps at 0x08000000)
#define CRYPT_SIZE 0x80000
#define INTERNAL_RAM_SIZE 0x10000
#define EXTERNAL_RAM_SIZE 0x100000
#define SHARED_RAM_SIZE 0x20000

#define REQUEST_SIZE 0x230
#define REPLY_SIZE 0x23c
#define RAW_REPLY_SIZE 0x4084 // (igsGame.h's a27RawWindow: Rock Fever 4's read buffer)
#define ANSWER_READY 0xf1

#define IRQ_EXTERNAL 3

typedef struct
{
    Arm7 cpu;
    uint8_t *rom;
    uint8_t internalRom[0x4000];
    uint8_t xorTable[0x100]; // (uploaded by the internal ROM)
    uint8_t internalRam[INTERNAL_RAM_SIZE];
    uint8_t externalRam[EXTERNAL_RAM_SIZE];
    uint8_t sharedRam[SHARED_RAM_SIZE];

    uint8_t command; // the PC's command byte
    int answered;    // the board wrote its answer
    uint8_t answer;  // its last answer but the ready one (0xf1)
    int externalLine;
    uint8_t irqEnable, irqPending;
    uint64_t timerPeriod[2], timerNext[2];
    uint8_t latch[3], outPort;

    // The cabinet's controls, as the board reads them: per seat, 16
    // switches (a bit each, 1: pressed) and 3 potentiometers (10 bits).
    uint16_t switches[2];
    uint16_t analog[2][3];

    uint64_t wallStart; // the wall clock at the board's start (ns)

    // The PLX9030 link (Percussion Master 2, Plus: igsGame.h's a36PlxOpen):
    // the board runs on a thread of its own, the game's command byte and
    // the board's answer one register (BAR3), the shared RAM BAR2.
    int plx;
    uint8_t bar3[0x100];
    uint8_t plxRam[0x20000]; // 0x58000000: the PC's window (BAR2) there, an acknowledge on the pccard boards
    pthread_mutex_t lock;

    // the 93C66 serial EEPROM (igsGame.h's a27Eeprom): 256 16-bit words,
    // its Microwire instruction (a start bit, 2 opcode bits, 8 address
    // bits, then the data) shifted in on the clock's rising edges
    int eeprom;
    uint16_t eepromWords[256];
    uint32_t eepromShift;
    int eepromBits, eepromState, eepromOut, eepromWritable, eepromAddress;
} A27;

static A27 *board;
static int plxLink; // igsGame.h's a36PlxOpen: the PLX9030 link
// igsGame.h's a27PlxBoard: the PLX board behind the pccard driver
// (Percussion Master): the request and reply in its window (0x58000000),
// its register (0x68000000) the handshake: 1 a request there (the board's
// 2, then 3 once taken), 4 a reply asked (its 5, the reply in the window
// if one is ready, then 6)
static int plxPccard;
#define PLX_REPLY_SIZE 0x4084
#define PLX_REPLY_KEYS 0x13704 // the board's ROM: the reply rotation's table

// Percussion Master's board scrambles its replies (but mode 15's), which its
// card's driver unscrambles: the data (at 0x84, its length in word 0) in
// chunks of up to 0x1ffc bytes, each after 4 key bytes, rotated by the key's
// table words xored, modulo the chunk's length; word 0 the length with the
// keys, in the header's checksum.
static void plxUnscramble(const A27 *b, uint8_t *reply, size_t size)
{
    uint32_t length, mode;
    memcpy(&length, reply, 4);
    memcpy(&mode, reply + 4, 4);
    if (mode == 15 || length == 0 || length + 0x84 > size)
        return;
    static uint8_t plain[0x4000];
    uint8_t *data = reply + 0x84;
    size_t in = 0, out = 0;
    while (in < length)
    {
        size_t chunk = length - in > 0x2000 ? 0x2000 : length - in;
        if (chunk <= 4 || out + chunk - 4 > sizeof(plain))
            return;
        size_t n = chunk - 4;
        uint32_t hash = 0;
        for (int i = 0; i < 4; i++)
        {
            uint32_t t;
            memcpy(&t, b->rom + PLX_REPLY_KEYS + 4 * data[in + i], 4);
            hash ^= t;
        }
        size_t rot = hash % (chunk == 0x2000 ? 0x1ffc : n);
        // (scrambled: the data's first n - rot bytes after rot others)
        memcpy(plain + out, data + in + 4 + rot, n - rot);
        memcpy(plain + out + n - rot, data + in + 4, rot);
        in += chunk;
        out += n;
    }
    memcpy(data, plain, out);
    length = (uint32_t)out;
    memcpy(reply, &length, 4);
    // (and the reply's checksum again, in 0x42 and 0x43: bytes 0, 4, 8, 9,
    // 0xa, 0x3c, 0x3e and 0x40 added)
    reply[0x42] = reply[0x43] = (uint8_t)(reply[0] + reply[4] + reply[8] + reply[9] + reply[0xa] + reply[0x3c] +
                                          reply[0x3e] + reply[0x40]);
}
static int rawWindow; // igsGame.h's a27RawWindow
// (IQ Paradise 2008: its requests' plain header word 1, its reply RC4 state)
static const uint32_t *comPortHeader, *comPortReplyRc4;
static uint8_t comPortReply[0x8000];
static int matrixKind; // igsGame.h's a27Matrix
static volatile int warningActive; // igsGame.h's a27Warning: it runs
static void (*realWarning)(void);

__attribute__((force_align_arg_pointer)) static void gameWarning(void)
{
    warningActive = 1;
    realWarning();
    warningActive = 0;
}
static char internalRomPath[PATH_MAX];
static const uint8_t (*romCrypt)[4];
static uint32_t xorUpload;
static const char *debugAnalog;
static int trace;

static uint64_t nowNs(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

static void updateIrq(A27 *b)
{
    b->cpu.irq = b->irqPending != 0xff;
}

static void raiseIrq(A27 *b, int line)
{
    if (!(b->irqEnable & (1u << line)))
    {
        b->irqPending &= (uint8_t) ~(1u << line);
        updateIrq(b);
    }
}

static void unknownAccess(uint32_t address, const char *what, uint32_t value)
{
    if (trace > 1)
        printf("IGS A27: %s %08x (%08x)\n", what, address, value);
    static uint32_t seen[64];
    static int count;

    for (int i = 0; i < count; i++)
        if (seen[i] == address)
            return;
    if (count < 64)
        seen[count++] = address;
    log_warn("IGS A27: %s %08x (%08x) unknown", what, address, value);
}

// The controls' bus: 0x28200000 selects a seat's switches ('v', 0x76) or
// its potentiometers' converter ('s', 0x73), the seat's nibbles swapped for
// the second (0x67, 0x37); 0x28300000's bits 3-4 pick the potentiometer.
// 0x28000000 and 0x28100000 read the selected 16 bits, high and low byte,
// inverted. A potentiometer reads as the PC decodes it: its low 8 bits
// first, then its top 2.
// Percussion Master Kids' switches (matrix kind 3): coins 17 (0 and 2
// too), test 1, service 3 (assumed), its drums 18-21 (18 starts a game);
// from Percussion Master's sampler: the left arrow 18, up 19, down 20,
// right 21
static uint32_t kidsSwitches(A27 *b)
{
    uint32_t m[2] = {0, 0}, sw = 0;
    igsPm2008ArrowMenus = 1;
    igsPm2008Sample(m);
    static const struct
    {
        int from, to;
    } map[] = {{5, 18}, {0, 19}, {1, 20}, {6, 21}, {29, 17}, {30, 3}, {31, 1}};
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++)
        if (m[0] & (1u << map[i].from))
            sw |= 1u << map[i].to;
    // IGS_A27_SEQ=seconds:bit,... (debugging): each bit tapped 100 ms
    double t = (nowNs() - b->wallStart) / 1e9;
    for (const char *seq = getenv("IGS_A27_SEQ"); seq && *seq;)
    {
        double at;
        int bit;
        if (sscanf(seq, "%lf:%d", &at, &bit) == 2 && t >= at && t < at + 0.1 && bit >= 0 && bit < 32)
            sw |= 1u << bit;
        seq = strchr(seq, ',');
        seq = seq ? seq + 1 : NULL;
    }
    return sw;
}

// EZ Touch's switches (a27Matrix 4): one byte at 0x28000000, active low;
// bit 0 the coin (here 0.1 s per coin), 1 the test (its set-up menu), 2 the
// service (a credit), 3 the touch screen's calibration
static uint8_t ezSwitches(A27 *b)
{
    static int lastCoins = -1;
    static uint64_t coinUntil;
    JVSIO *io = getConfig()->inputMode == 2 ? getJVSIO() : desktopKeyboardState();
    int coins = io->state.coinCount[0] + io->state.coinCount[1];
    uint8_t sw = 0;

    if (lastCoins >= 0 && coins != lastCoins)
        coinUntil = nowNs() + 100000000;
    lastCoins = coins;
    if (nowNs() < coinUntil)
        sw |= 1;
    if (io->state.inputSwitch[SYSTEM] & BUTTON_TEST)
        sw |= 2;
    if (io->state.inputSwitch[PLAYER_1] & BUTTON_SERVICE)
        sw |= 4;
    double t = (nowNs() - b->wallStart) / 1e9;
    for (const char *seq = getenv("IGS_A27_SEQ"); seq && *seq;)
    {
        double at;
        int bit;
        if (sscanf(seq, "%lf:%d", &at, &bit) == 2 && t >= at && t < at + 0.1 && bit >= 0 && bit < 8)
            sw |= (uint8_t)(1u << bit);
        seq = strchr(seq, ',');
        seq = seq ? seq + 1 : NULL;
    }
    return sw;
}

// IQ Paradise 2008's switches (its board's service 0x26, igsIq2008.c): its
// 9, the keys of its keyboard table (S, V, T, W, X, A, D, N, M) as bits 0,
// 1, 2, 8 to 13: service, V, test, up, down, left, right, buttons 1 and 2
// (V button 3); the coins put in since the last call.
void igsA27Iq2008Inputs(uint32_t *mask, int *coins)
{
    static int lastCoins = -1;
    JVSIO *io = getConfig()->inputMode == 2 ? getJVSIO() : desktopKeyboardState();
    int now = io->state.coinCount[0] + io->state.coinCount[1];
    uint32_t p1 = io->state.inputSwitch[PLAYER_1], sw = 0;

    *coins = lastCoins >= 0 && now > lastCoins ? now - lastCoins : 0;
    lastCoins = now;
    if (p1 & BUTTON_SERVICE)
        sw |= 0x1;
    if (p1 & BUTTON_3)
        sw |= 0x2;
    if (io->state.inputSwitch[SYSTEM] & BUTTON_TEST)
        sw |= 0x4;
    if (p1 & BUTTON_UP)
        sw |= 0x100;
    if (p1 & BUTTON_DOWN)
        sw |= 0x200;
    if (p1 & BUTTON_LEFT)
        sw |= 0x400;
    if (p1 & BUTTON_RIGHT)
        sw |= 0x800;
    if (p1 & (BUTTON_1 | BUTTON_START))
        sw |= 0x1000;
    if (p1 & BUTTON_2)
        sw |= 0x2000;
    // IGS_A27_SEQ (debugging): "seconds:bit,..." pressed 0.1 s (bit 16 a coin)
    static double start;
    static int coinsDone[64];
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    double t = ts.tv_sec + ts.tv_nsec / 1e9;
    if (!start)
        start = t;
    t -= start;
    int i = 0;
    for (const char *seq = getenv("IGS_A27_SEQ"); seq && *seq && i < 64; i++)
    {
        double at;
        int bit;
        if (sscanf(seq, "%lf:%d", &at, &bit) == 2 && t >= at && t < at + 0.1 && bit >= 0 && bit < 16)
            sw |= 1u << bit;
        if (sscanf(seq, "%lf:%d", &at, &bit) == 2 && bit == 16 && t >= at && !coinsDone[i])
        {
            coinsDone[i] = 1;
            (*coins)++;
        }
        seq = strchr(seq, ',');
        seq = seq ? seq + 1 : NULL;
    }
    *mask = sw;
}

static uint8_t inputRead(A27 *b, int low)
{
    uint8_t select = b->latch[2] & 0x77;
    int seat;
    uint16_t value;

    // The PLX boards' (Percussion Master 2, Plus): a switch matrix, its row
    // strobed low on 0x28200000 (0xfe, 0xfd, 0xfb, 0xf7), its 8 switches
    // read low: Percussion Master 2008's drums, coin, service and test.
    if (b->plx || matrixKind)
    {
        static uint32_t matrix[2];
        int row = b->latch[2] == 0xfe ? 0 : b->latch[2] == 0xfd ? 1 : b->latch[2] == 0xfb ? 2
                  : b->latch[2] == 0xf7 ? 3 : -1;
        if (row < 0 || low)
            return 0xff;
        if (row == 0)
        {
            if (matrixKind == 2)
                igsRf5Sample(matrix);
            else
                igsPm2008Sample(matrix);
            // IGS_A27_SEQ=seconds:bit,... (debugging): each matrix bit
            // tapped 50 ms at its time (longer, a coin is a jam)
            double t = (nowNs() - b->wallStart) / 1e9;
            for (const char *seq = getenv("IGS_A27_SEQ"); seq && *seq;)
            {
                double at;
                int bit;
                if (sscanf(seq, "%lf:%d", &at, &bit) == 2 && t >= at && t < at + 0.05 && bit >= 0 && bit < 32)
                    matrix[0] |= 1u << bit;
                seq = strchr(seq, ',');
                seq = seq ? seq + 1 : NULL;
            }
        }
        // (no coin while the warning screen runs: igsGame.h's a27Warning)
        if (warningActive)
            matrix[0] &= ~(1u << 29);
        // (Rock Fever 4's pedals, row 0 bits 3 and 4: normally closed)
        if (matrixKind == 2 && row == 0)
            return (uint8_t)(~matrix[0] ^ 0x18);
        return (uint8_t) ~(matrix[0] >> (8 * row));
    }

    switch (select)
    {
    case 0x76:
    case 0x73:
        seat = 0;
        break;
    case 0x67:
    case 0x37:
        seat = 1;
        break;
    default:
        return 0xff;
    }
    if (select == 0x76 || select == 0x67)
        value = b->switches[seat];
    else
    {
        int channel = (b->latch[0] >> 3) & 3;
        uint16_t v = channel < 3 ? b->analog[seat][channel] & 0x3ff : 0;
        value = (uint16_t)((v & 0xff) << 8 | v >> 8);
    }
    return (uint8_t)~(low ? value : value >> 8);
}

// IGS_A27_WATCH=offset,length (debugging, hexadecimal): the PC window
// (0x58000000) left unmapped, its accesses by the handlers, the board's
// writes in that range logged with their PC.
static unsigned long watchOffset, watchLength;
// IGS_A27_RAMWATCH=address,length: the same for the external RAM
static unsigned long ramWatchAddress, ramWatchLength;

static uint32_t ramAccess(A27 *b, uint32_t address, int size, int write, uint32_t value)
{
    uint8_t *p = b->externalRam + (address - 0x18000000);
    if (write)
    {
        if (address + size > ramWatchAddress && address < ramWatchAddress + ramWatchLength)
            printf("IGS A27: ram[%08x] = %0*x (pc %08x r0 %08x r1 %08x r2 %08x lr %08x)\n", address, size * 2, value,
                   b->cpu.r[15], b->cpu.r[0], b->cpu.r[1], b->cpu.r[2], b->cpu.r[14]);
        memcpy(p, &value, size);
        return 0;
    }
    uint32_t v = 0;
    memcpy(&v, p, size);
    return v;
}

static uint32_t windowAccess(A27 *b, uint32_t address, int size, int write, uint32_t value)
{
    uint32_t o = address - 0x58000000;
    uint8_t *p = b->plxRam + o;
    if (write)
    {
        if (o >= watchOffset && o < watchOffset + watchLength)
            printf("IGS A27: window[%05x] = %0*x (pc %08x r1 %08x lr %08x)\n", o, size * 2, value, b->cpu.r[15], b->cpu.r[1], b->cpu.r[14]);
        if (size == 4)
            memcpy(p, &value, 4);
        else if (size == 2)
            memcpy(p, &value, 2);
        else
            *p = (uint8_t)value;
        return 0;
    }
    uint32_t v = 0;
    memcpy(&v, p, size);
    return v;
}

// The 93C66 EEPROM (x16): idle, its data out high (ready).
static char eepromPath[PATH_MAX];

enum
{
    EEPROM_COMMAND, // shifting the instruction in
    EEPROM_READ,    // shifting a word out
    EEPROM_WRITE,   // shifting a word in (WRITE, WRAL)
    EEPROM_DONE,
};

static void eepromSave(A27 *b)
{
    FILE *f = fopen(eepromPath, "wb");
    if (!f)
        return;
    for (int i = 0; i < 256; i++)
    {
        uint8_t word[2] = {(uint8_t)(b->eepromWords[i] >> 8), (uint8_t)b->eepromWords[i]};
        fwrite(word, 1, 2, f);
    }
    fclose(f);
}

static void eepromLoad(A27 *b)
{
    FILE *f = fopen(eepromPath, "rb");
    memset(b->eepromWords, 0xff, sizeof(b->eepromWords));
    if (!f)
        return;
    for (int i = 0; i < 256; i++)
    {
        uint8_t word[2];
        if (fread(word, 1, 2, f) != 2)
            break;
        b->eepromWords[i] = (uint16_t)(word[0] << 8 | word[1]);
    }
    fclose(f);
}

// A write of the port: bit 2 chip select, bit 3 the clock, bit 4 data in.
static void eepromPort(A27 *b, uint8_t old, uint8_t value)
{
    int select = value & 4, rising = (value & 8) && !(old & 8);
    int in = (value >> 4) & 1;

    if (!select)
    {
        b->eepromState = EEPROM_COMMAND;
        b->eepromShift = 0;
        b->eepromBits = 0;
        b->eepromOut = 1; // ready (the write is done at once)
        return;
    }
    if (!rising)
        return;
    switch (b->eepromState)
    {
    case EEPROM_COMMAND:
        if (!b->eepromBits && !in)
            return; // waiting for the start bit
        b->eepromShift = b->eepromShift << 1 | (uint32_t)in;
        if (++b->eepromBits < 11)
            return;
        {
            int opcode = (b->eepromShift >> 8) & 3, address = b->eepromShift & 0xff;
            b->eepromAddress = address;
            b->eepromShift = 0;
            b->eepromBits = 0;
            switch (opcode)
            {
            case 2: // READ: a dummy 0, then the word
                b->eepromOut = 0;
                b->eepromState = EEPROM_READ;
                break;
            case 1: // WRITE
                b->eepromState = EEPROM_WRITE;
                break;
            case 3: // ERASE
                if (b->eepromWritable)
                {
                    b->eepromWords[address] = 0xffff;
                    eepromSave(b);
                }
                b->eepromState = EEPROM_DONE;
                break;
            default:
                switch (address >> 6)
                {
                case 3: // EWEN
                    b->eepromWritable = 1;
                    break;
                case 0: // EWDS
                    b->eepromWritable = 0;
                    break;
                case 2: // ERAL
                    if (b->eepromWritable)
                    {
                        memset(b->eepromWords, 0xff, sizeof(b->eepromWords));
                        eepromSave(b);
                    }
                    break;
                case 1: // WRAL
                    b->eepromAddress = -1;
                    b->eepromState = EEPROM_WRITE;
                    return;
                }
                b->eepromState = EEPROM_DONE;
            }
        }
        return;
    case EEPROM_READ:
        // a bit out per clock, the next word after the last (sequential)
        b->eepromOut = (b->eepromWords[b->eepromAddress & 0xff] >> (15 - b->eepromBits)) & 1;
        if (++b->eepromBits == 16)
        {
            b->eepromBits = 0;
            b->eepromAddress = (b->eepromAddress + 1) & 0xff;
        }
        return;
    case EEPROM_WRITE:
        b->eepromShift = b->eepromShift << 1 | (uint32_t)in;
        if (++b->eepromBits < 16)
            return;
        if (b->eepromWritable)
        {
            if (b->eepromAddress < 0)
                for (int i = 0; i < 256; i++)
                    b->eepromWords[i] = (uint16_t)b->eepromShift;
            else
                b->eepromWords[b->eepromAddress] = (uint16_t)b->eepromShift;
            eepromSave(b);
        }
        b->eepromState = EEPROM_DONE;
        return;
    default:
        return;
    }
}

static uint32_t boardRead(Arm7 *cpu, uint32_t address, int size)
{
    A27 *b = cpu->board;
    if (b->plx && watchLength && address >= 0x58000000 && address < 0x58020000)
        return windowAccess(b, address, size, 0, 0);
    if (ramWatchLength && address >= 0x18000000 && address < 0x18000000 + EXTERNAL_RAM_SIZE)
        return ramAccess(b, address, size, 0, 0);

    (void)size;
    if (trace > 3)
        printf("IGS A27: read %08x at %08x\n", address, cpu->r[15]);
    switch (address)
    {
    case 0x38000000:
        if (trace > 2)
            printf("IGS A27: command read at %08x\n", cpu->r[15]);
        return b->command;
    case 0x68000000: // the PLX boards' command register
        if (b->plx)
            return b->bar3[0];
        break;
    case 0x58000000:
        if (trace > 2)
            printf("IGS A27: command acknowledged at %08x\n", cpu->r[15]);
        b->externalLine = 0;
        return 0xff;
    case 0x70000200:
    {
        uint8_t pending = b->irqPending;
        if (trace > 1 && pending != 0xff)
            printf("IGS A27: interrupts %02x (cycle %llu)\n", pending, (unsigned long long)cpu->cycles);
        b->irqPending = 0xff;
        updateIrq(b);
        return pending;
    }
    case 0x4000000c:
        if (b->eeprom && !b->eepromOut)
            return (0xff800007 | (0xfffff << 3)) & ~8u;
        return 0xff800007 | (0xfffff << 3);
    case 0x28000000:
    case 0x28000002:
        // (Percussion Master Kids, igsGame.h's a27Matrix 3: its switches
        // read low as two halfwords, bits 0-3 at 0x28000000, 1-5 at +2)
        if (matrixKind == 4)
            return address == 0x28000000 ? (uint8_t)~ezSwitches(b) : 0xffff;
        if (matrixKind == 3)
        {
            uint32_t sw = kidsSwitches(b);
            return address == 0x28000000 ? (uint16_t)~(sw & 0xf) : (uint16_t)~((sw >> 16) & 0x3e);
        }
        if (address == 0x28000002)
            break;
        return inputRead(b, 0);
    case 0x28100000:
        return inputRead(b, 1);
    case 0x28300000:
        return b->latch[0];
    case 0x28400000:
        return b->latch[1];
    case 0x28200000:
        return b->latch[2];
    }
    unknownAccess(address, "read", 0);
    return 0;
}

static void boardWrite(Arm7 *cpu, uint32_t address, uint32_t value, int size)
{
    A27 *b = cpu->board;
    if (b->plx && watchLength && address >= 0x58000000 && address < 0x58020000)
    {
        windowAccess(b, address, size, 1, value);
        return;
    }
    if (ramWatchLength && address >= 0x18000000 && address < 0x18000000 + EXTERNAL_RAM_SIZE)
    {
        ramAccess(b, address, size, 1, value);
        return;
    }

    if (address >= 0x50000000 && address < 0x50000400)
    {
        // the internal ROM's XOR table upload (a byte a word): into the
        // encrypted ROM's high bytes, each word pair of its index
        uint32_t index = (address - 0x50000000) >> 2;
        uint8_t change = (uint8_t)(b->xorTable[index] ^ value);
        b->xorTable[index] = (uint8_t)value;
        for (uint32_t at = index * 4; romCrypt && change && at < CRYPT_SIZE; at += 0x400)
        {
            b->rom[at + 1] ^= change;
            b->rom[at + 3] ^= change;
        }
        return;
    }
    (void)size;
    switch (address)
    {
    case 0x38000000:
        if (trace)
            printf("IGS A27: answer %02x\n", value & 0xff);
        if ((value & 0xff) != ANSWER_READY)
            b->answer = (uint8_t)value;
        // (EZ Touch's board, a27RawWindow 3: its answers a5 and 5a in turn,
        // each the end of an access)
        if ((value & 0xff) == ANSWER_READY || rawWindow >= 3)
            b->answered = 1;
        return;
    case 0x68000000:
        if (b->plx)
        {
            if (trace)
                printf("IGS A27: %.3f ms answer %02x (cycle %llu, pc %08x)\n", (nowNs() - b->wallStart) / 1e6, value & 0xff,
                       (unsigned long long)b->cpu.cycles, cpu->r[15]);
            if (getenv("IGS_A27_XCHG") && (value & 0xff) == 6)
            {
                uint32_t w[6];
                memcpy(w, b->plxRam, sizeof(w));
                fprintf(stderr, "IGS A27: %.3f reply %08x %08x %08x %08x %08x %08x\n", (nowNs() - b->wallStart) / 1e9, w[0], w[1],
                       w[2], w[3], w[4], w[5]);
            }
            if (trace > 1 && (value & 0xff) == 6)
            {
                printf("IGS A27: shared");
                for (int i = 0; i < 48; i++)
                    printf(" %02x", b->sharedRam[i]);
                printf("\nIGS A27: 5800  ");
                for (int i = 0; i < 48; i++)
                    printf(" %02x", b->plxRam[i]);
                printf("\n");
            }
            b->bar3[0] = (uint8_t)value;
            // (Percussion Master: 2 the request taken, 3 its reply in the
            // window)
            // (Percussion Master: 2, then 3 a request taken; 5, then 6 a
            // reply asked, in the window if one was ready)
            if (plxPccard && ((value & 0xff) == 3 || (value & 0xff) == 6))
            {
                b->answer = (uint8_t)value;
                b->answered = 1;
            }
            return;
        }
        break;
    case 0x70000100:
    case 0x70000104:
    {
        int n = (address >> 2) & 1;
        value &= 0xff;
        b->timerPeriod[n] = value ? (uint64_t)A27_TIMER_DIVISOR * (value + 1) : 0;
        // The PLX boards' timers run from a 65 MHz master clock (as the 2008
        // cabinets', igsA36.c): at the pccard boards' rate the firmware's
        // main loop, which the game waits on each frame, ran at 20 Hz.
        if (b->plx)
            b->timerPeriod[n] = b->timerPeriod[n] * 22 / 65;
        b->timerNext[n] = cpu->cycles + b->timerPeriod[n];
        return;
    }
    case 0x70000200:
        if (trace > 2 && b->irqEnable != (uint8_t)value)
            printf("IGS A27: interrupt mask %02x (line %d)\n", value & 0xff, b->externalLine);
        b->irqEnable = (uint8_t)value;
        // The PC's command stays raised until acknowledged: masked while it
        // came, it is pending once unmasked.
        if (b->externalLine)
            raiseIrq(b, IRQ_EXTERNAL);
        return;
    case 0x40000018:
        if (getenv("IGS_A27_OUTPUTS") && b->outPort != (value & 0x1f))
            printf("IGS A27: %.2f s out port %02x\n", (nowNs() - b->wallStart) / 1e9, value & 0x1f);
        if (b->eeprom)
            eepromPort(b, b->outPort, value & 0x1f);
        b->outPort = value & 0x1f;
        return;
    case 0x40000014:
    case 0xf0000008:
        return;
    case 0x28300000:
    case 0x28400000:
    case 0x28200000:
    {
        int n = address == 0x28300000 ? 0 : address == 0x28400000 ? 1 : 2;
        if (getenv("IGS_A27_OUTPUTS") && b->latch[n] != (uint8_t)value)
            printf("IGS A27: %.2f s latch %08x %02x\n", (nowNs() - b->wallStart) / 1e9, address, value & 0xff);
        b->latch[n] = (uint8_t)value;
        return;
    }
    }
    // The internal ROM: the firmware's first request copy goes there,
    // before it has set its buffers up.
    if (address < 0x4000)
        return;
    unknownAccess(address, "write", value);
}

// Runs the board to cycle end, its timers firing on the way; stops early
// once it has answered when untilAnswer.
static void runBoard(A27 *b, uint64_t end, int untilAnswer)
{
    Arm7 *cpu = &b->cpu;

    // (IQ Paradise 2008's: its board answered here, igsIq2008.c)
    if (comPortHeader)
    {
        cpu->cycles = end;
        return;
    }
    while (cpu->cycles < end && !cpu->halted && !(untilAnswer && b->answered))
    {
        uint64_t stop = end;

        for (int n = 0; n < 2; n++)
            if (b->timerPeriod[n] && b->timerNext[n] < stop)
                stop = b->timerNext[n];
        if (untilAnswer && stop > cpu->cycles + 1000)
            stop = cpu->cycles + 1000; // checks the answer now and then
        arm7Run(cpu, stop);
        for (int n = 0; n < 2; n++)
            if (b->timerPeriod[n] && cpu->cycles >= b->timerNext[n])
            {
                b->timerNext[n] += b->timerPeriod[n];
                raiseIrq(b, n);
            }
    }
}

static uint64_t wallCycles(A27 *b)
{
    // (no 64-bit division in the loader: libgcc is not linked)
    return (uint64_t)((double)(nowNs() - b->wallStart) * (A27_CLOCK / 1e9));
}

static void catchUp(A27 *b)
{
    uint64_t wall = wallCycles(b);

    if (wall > b->cpu.cycles + A27_CATCH_UP)
        b->cpu.cycles = wall - A27_CATCH_UP; // a long stall is not made up
    if (wall > b->cpu.cycles)
        runBoard(b, wall, 0);
}

static const uint32_t *romPatches; // igsGame.h's a27RomPatches

static int a27Start(const char *romPath)
{
    FILE *f = fopen(romPath, "rb");
    A27 *b;
    uint32_t table;

    // (a board answered at its port, igsIq2008.c, runs no ROM: none given)
    if (!f && !comPortHeader)
    {
        log_error("IGS A27: cannot open the board's ROM %s", romPath);
        return -1;
    }
    b = calloc(1, sizeof(*b));
    b->rom = calloc(1, ROM_SIZE);
    if (f && fread(b->rom, 1, ROM_SIZE, f) < 0x8000)
    {
        log_error("IGS A27: %s is too short", romPath);
        fclose(f);
        return -1;
    }
    if (f)
        fclose(f);
    // An encrypted ROM's address part (its table's comes with the upload)
    for (uint32_t i = 0; romCrypt && i < CRYPT_SIZE / 2; i++)
    {
        uint16_t flip = 0;
        for (int bit = 0; bit < 8; bit++)
        {
            const uint8_t *c = romCrypt[bit];
            int n = (int)((i >> c[0] & 1) | (i >> c[1] & 1) << 1 | (i >> c[2] & 1) << 2);
            flip |= (uint16_t)((c[3] >> n & 1) << bit);
        }
        b->rom[i * 2] ^= (uint8_t)flip;
    }
    // (the ROM's words patched: Percussion Master Kids' internal ROM
    // services pointed at Rock Fever 4's internal ROM's)
    for (const uint32_t *p = romPatches; p && p[0]; p += 2)
        if (p[0] + 4 <= ROM_SIZE)
            memcpy(b->rom + p[0], &p[1], 4);

    b->cpu.board = b;
    b->cpu.read = boardRead;
    b->cpu.write = boardWrite;
    arm7Map(&b->cpu, 0x08000000, ROM_SIZE, b->rom, 1);
    arm7Map(&b->cpu, 0x10000000, INTERNAL_RAM_SIZE, b->internalRam, 0);
    if (getenv("IGS_A27_RAMWATCH"))
        sscanf(getenv("IGS_A27_RAMWATCH"), "%lx,%lx", &ramWatchAddress, &ramWatchLength);
    if (!ramWatchLength)
        arm7Map(&b->cpu, 0x18000000, EXTERNAL_RAM_SIZE, b->externalRam, 0);
    arm7Map(&b->cpu, 0x48000000, SHARED_RAM_SIZE, b->sharedRam, 0);
    if (internalRomPath[0])
    {
        FILE *irom = fopen(internalRomPath, "rb");
        if (!irom || fread(b->internalRom, 1, sizeof(b->internalRom), irom) != sizeof(b->internalRom))
            log_error("IGS A27: cannot read the internal ROM %s", internalRomPath);
        if (irom)
            fclose(irom);
        arm7Map(&b->cpu, 0x00000000, sizeof(b->internalRom), b->internalRom, 1);
    }
    if (plxLink)
    {
        b->plx = 1;
        igsPm2008ArrowMenus = 1;
        // The PLX boards mirror the external ROM at 0x38000000: PM2's stage
        // charts (song table 0x0800ef38) point there, at the ROM's plain
        // upper half.
        arm7Map(&b->cpu, 0x38000000, ROM_SIZE, b->rom, 1);
        if (getenv("IGS_A27_WATCH"))
            sscanf(getenv("IGS_A27_WATCH"), "%lx,%lx", &watchOffset, &watchLength);
        if (!watchLength)
            arm7Map(&b->cpu, 0x58000000, sizeof(b->plxRam), b->plxRam, 0);
    }
    if (eepromPath[0])
    {
        b->eeprom = 1;
        b->eepromOut = 1;
        eepromLoad(b);
    }
    b->irqEnable = 0xff;
    b->irqPending = 0xff;
    for (int seat = 0; seat < 2; seat++)
        b->analog[seat][0] = 0x200;
    debugAnalog = getenv("IGS_A27_ANALOG");
    // IGS_A27_ANALOG=seat:channel:value[,...] (debugging; hexadecimal): in
    // place of the controls'
    for (const char *list = debugAnalog; list && *list;)
    {
        int seat, channel;
        unsigned int value;
        if (sscanf(list, "%d:%d:%x", &seat, &channel, &value) == 3 && seat >= 0 && seat < 2 && channel >= 0 &&
            channel < 3)
            b->analog[seat][channel] = (uint16_t)value;
        list = strchr(list, ',');
        list = list ? list + 1 : NULL;
    }

    // The internal ROM's part: the stacks (the external RAM's end, past what
    // the firmware uses), IRQs on, the external ROM's main in system mode.
    if (romCrypt && xorUpload)
    {
        // the internal ROM's table upload alone, returning to a loop (b .)
        // at the internal RAM's end
        uint32_t loop = 0xeafffffe, at = INTERNAL_RAM_SIZE - 4;
        memcpy(b->internalRam + at, &loop, 4);
        arm7Reset(&b->cpu, xorUpload, 0xd3);
        b->cpu.r[14] = 0x10000000 + at;
        arm7Run(&b->cpu, b->cpu.cycles + 100000);
        memset(b->internalRam + at, 0, 4);
    }
    memcpy(&table, b->rom + 0xc, 4);
    if ((table >> 24) == 0x08 && (!romCrypt || xorUpload))
    {
        uint32_t entry;
        memcpy(&entry, b->rom + (table - 0x08000000) + 8, 4);
        arm7Reset(&b->cpu, entry, 0x1f | 0x40); // system mode, FIQ off
        arm7SetStack(&b->cpu, 0x1f, 0x18100000);
        arm7SetStack(&b->cpu, 0x12, 0x180f0000);
        arm7SetStack(&b->cpu, 0x13, 0x180e0000);
        arm7SetStack(&b->cpu, 0x11, 0x180d0000);
        b->cpu.irqVector = 0x0800002c;
    }
    else if (internalRomPath[0])
    {
        // (EZ Touch's: its own vectors, no table) the internal ROM from its
        // reset, which starts the external ROM
        arm7Reset(&b->cpu, 0, 0xd3);
        b->cpu.irqVector = 0x18;
    }
    else if (!comPortHeader)
    {
        log_error("IGS A27: %s is not an IGS027A external ROM", romPath);
        return -1;
    }
    trace = getenv("IGS_TRACE") ? atoi(getenv("IGS_TRACE")) : 0;
    if (getenv("IGS_A27_BREAK"))
    {
        // IGS_A27_BREAK=address[,address...] (up to 8, hexadecimal)
        const char *list = getenv("IGS_A27_BREAK");
        for (int i = 0; i < 8 && *list; i++)
        {
            char *end;
            b->cpu.breakpoints[i] = (uint32_t)strtoul(list, &end, 16);
            list = *end == ',' ? end + 1 : end;
        }
    }
    // The board was on long before the game: its start-up done (it clears
    // any command pending), it waits for the game's first.
    runBoard(b, A27_BOOT, 0);
    b->wallStart = nowNs() - (uint64_t)(A27_BOOT * (1e9 / A27_CLOCK));
    board = b;
    return 0;
}

// --- EZ Touch's touch screen ---

// A MicroTouch controller on /dev/ttyS0: here one end of a socket pair, the
// other this thread's. Its commands (\x01 ... \r: Z, PN812, R, FT, MS, SE0,
// PL; R again when a touch stays put) all answered \x01 0 \r (done); its
// reports the format tablet's, five bytes: 0xc0 touching (0x80 lifted), X's
// low and high 7 bits, Y's (0..16383; the game scales them by its
// calibration, read here to match), from the mouse in the picture, its left
// button the finger, 100 a second while it is down.
static int touchFd = -1, touchScreen;
static int touchWidth = 640, touchHeight = 480; // the touch screen's: the game's frame
static uint32_t touchCalibration;

static int touchWrite(int fd, const void *data, size_t n)
{
#ifdef _WIN32
    return igsWinGameWrite(fd, data, n);
#else
    return (int)write(fd, data, n);
#endif
}

static void *touchThread(void *arg)
{
    int fd = (int)(intptr_t)arg, wasHeld = 0;
    uint8_t command[64];
    size_t got = 0;

    for (;;)
    {
#ifdef _WIN32
        // (the pair's ends are the game's descriptors: the loader's calls)
        if (igsWinGameReadable(fd, 10))
        {
            uint8_t c;
            if (igsWinGameRead(fd, &c, 1) != 1)
                return NULL;
#else
        fd_set set;
        struct timeval wait = {0, 10000};
        FD_ZERO(&set);
        FD_SET(fd, &set);
        if (select(fd + 1, &set, NULL, NULL, &wait) > 0)
        {
            uint8_t c;
            if (read(fd, &c, 1) != 1)
                return NULL;
#endif
            if (c == 0x01)
                got = 0;
            else if (c == '\r')
            {
                static const uint8_t done[3] = {0x01, '0', '\r'};
                if (trace)
                    printf("IGS touch: command %.*s\n", (int)got, (const char *)command);
                if (touchWrite(fd, done, sizeof(done)) < 0)
                    return NULL;
                got = 0;
            }
            else if (got < sizeof(command))
                command[got++] = c;
            continue;
        }
        int x, y, held;
        igsGeodeMouse(&x, &y, &held);
        // IGS_TOUCH_AT=x,y[,from,to] (debugging): the finger held there
        // (from..to s after the first touch report, ';' between taps)
        static uint64_t touchStart;
        if (!touchStart)
            touchStart = nowNs();
        for (const char *at = getenv("IGS_TOUCH_AT"); at && *at;)
        {
            int ax, ay;
            double from = 0, to = 1e9;
            int n = sscanf(at, "%d,%d,%lf,%lf", &ax, &ay, &from, &to);
            double t = (nowNs() - touchStart) / 1e9;
            if (n >= 2 && (n < 4 || (t >= from && t < to)))
            {
                x = ax, y = ay, held = 1;
                break;
            }
            at = strchr(at, ';');
            at = at ? at + 1 : NULL;
        }
        if (trace && held && touchCalibration)
        {
            static int shown;
            // (the game's point and screen size around its calibration)
            const volatile int *c = (const volatile int *)(uintptr_t)touchCalibration;
            if (shown++ % 50 == 0)
                printf("IGS touch: mouse %d,%d, the game's %d,%d (calibration %d..%d, %d..%d, screen %dx%d)\n", x, y,
                       c[-12], c[-11], c[2], c[0], c[3], c[1], c[-2], c[-1]);
        }
        if (!held && !wasHeld)
            continue;
        // (the screen's: 640x480, IQnet's 800x600)
        int sw = touchWidth, sh = touchHeight;
        x = x < 0 ? 0 : x > sw - 1 ? sw - 1 : x;
        y = y < 0 ? 0 : y > sh - 1 ? sh - 1 : y;
        // (the game's calibration inverted: its point is the mouse's)
        int maxX = 16000, maxY = 16000, minX = 0x4f, minY = 0x6b;
        if (touchCalibration)
        {
            const volatile int *c = (const volatile int *)(uintptr_t)touchCalibration;
            if (c[0] > c[2] && c[1] > c[3])
            {
                maxX = c[0];
                maxY = c[1];
                minX = c[2];
                minY = c[3];
            }
        }
        // (Y up, as the MicroTouch's: the game turns it over)
        int rx = minX + x * (maxX - minX) / sw, ry = minY + (sh - 1 - y) * (maxY - minY) / sh;
        unsigned tx = rx < 0 ? 0 : rx > 16383 ? 16383 : (unsigned)rx, ty = ry < 0 ? 0 : ry > 16383 ? 16383 : (unsigned)ry;
        uint8_t report[5] = {held ? 0xc0 : 0x80, tx & 0x7f, (tx >> 7) & 0x7f, ty & 0x7f, (ty >> 7) & 0x7f};
        if (touchWrite(fd, report, sizeof(report)) < 0)
            return NULL;
        wasHeld = held;
    }
}

static int touchOpen(void)
{
    int pair[2];
    if (touchFd >= 0)
        return touchFd;
#ifdef _WIN32
    if (igsWinGameSocketPair(pair) != 0)
        return -1;
#else
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0)
        return -1;
#endif
    pthread_t thread;
    if (pthread_create(&thread, NULL, touchThread, (void *)(intptr_t)pair[1]) != 0)
        return -1;
    pthread_detach(thread);
    // (the game's end as it opened the port: non-blocking)
#ifdef _WIN32
    igsWinGameNonBlocking(pair[0]);
#else
    fcntl(pair[0], F_SETFL, fcntl(pair[0], F_GETFL) | O_NONBLOCK);
#endif
    touchFd = pair[0];
    return touchFd;
}

// --- /dev/pccard0 ---

static int pccardFd = -1;

// IQnet's /dev/tdcr: IGS's RC4 driver. ioctl(fd, 1, block) keys it (the
// block: a word, the key from +4, its length at +0x104); read(fd, buffer,
// n) enciphers the caller's n bytes in place, from the key's start (the
// game's self-test: "Rd2TsgNeTV09" twice gives it back).
static int tdcrFd = -1;
static uint8_t tdcrKey[256];
static uint32_t tdcrKeyLength;

static void tdcrCipher(uint8_t *data, size_t count)
{
    uint8_t state[256];
    unsigned i, j = 0;

    for (i = 0; i < 256; i++)
        state[i] = (uint8_t)i;
    for (i = 0; i < 256 && tdcrKeyLength; i++)
    {
        uint8_t t = state[i];
        j = (j + t + tdcrKey[i % tdcrKeyLength]) & 0xff;
        state[i] = state[j];
        state[j] = t;
    }
    i = j = 0;
    for (size_t n = 0; n < count; n++)
    {
        i = (i + 1) & 0xff;
        uint8_t t = state[i];
        j = (j + t) & 0xff;
        state[i] = state[j];
        state[j] = t;
        data[n] ^= state[(state[i] + state[j]) & 0xff];
    }
}
static uint8_t position; // lseek's: the next write's command byte
static int (*realOpen)(const char *, int, ...);
static int (*realClose)(int);
static off_t (*realLseek)(int, off_t, int);
static ssize_t (*realRead)(int, void *, size_t);
static ssize_t (*realWrite)(int, const void *, size_t);
static char romPath[PATH_MAX];
static uint8_t request[REQUEST_SIZE]; // the last one (tracing)

__attribute__((force_align_arg_pointer)) static int pccardOpen(const char *path, int flags, ...)
{
    va_list ap;
    int mode;

    va_start(ap, flags);
    mode = va_arg(ap, int);
    va_end(ap);
    // (Percussion Master Kids' data beside its directory on the cabinet,
    // ../gamedata: here its own gamedata/)
    if (path && !strncmp(path, "../gamedata/", 12))
        path += 3;
    // (and the cabinet's ../linux/, the game's directory)
    if (path && !strncmp(path, "../linux/", 9))
        path += 9;
    if (path && touchScreen && !strcmp(path, "/dev/ttyS0"))
        return touchOpen();
    if (path && comPortHeader && !strcmp(path, "/dev/tdcr"))
    {
        if (tdcrFd < 0)
            tdcrFd = realOpen("/dev/null", O_RDWR);
        return tdcrFd;
    }
    if (path && !strcmp(path, "/dev/pccard0"))
    {
        if (!board && a27Start(romPath) != 0)
            return -1;
        if (pccardFd < 0)
            pccardFd = realOpen("/dev/null", O_RDWR);
        return pccardFd;
    }
    // the OSS sound device and mixer: common/ossDsp.c's (the loader's own
    // open bypassed by this hook)
    if (ossDspIsPath(path))
        return ossDspOpen(flags);
    if (ossMixerIsPath(path))
        return ossMixerOpen();
    // (the rest as igs.c redirects them: IQ Paradise 2008's /dev/roio)
    char buf[PATH_MAX];
    return realOpen(igsRedirectPath(path, buf, sizeof(buf)), flags, mode);
}

__attribute__((force_align_arg_pointer)) static int pccardIoctl(int fd, unsigned long request, void *arg)
{
    if (fd >= 0 && fd == tdcrFd)
    {
        if (request == 1 && arg)
        {
            const uint8_t *block = arg;
            memcpy(&tdcrKeyLength, block + 0x104, 4);
            if (tdcrKeyLength > sizeof(tdcrKey))
                tdcrKeyLength = sizeof(tdcrKey);
            memcpy(tdcrKey, block + 4, tdcrKeyLength);
        }
        return 0;
    }
    // (the rest the loader's own, filesystemShared.c's: the OSS mixer's)
#ifdef _WIN32
    static int (*bridgeIoctl)(int, unsigned long, void *);
    if (!bridgeIoctl)
        *(void **)&bridgeIoctl = igsWinSymbol("ioctl");
    return bridgeIoctl(fd, request, arg);
#else
    return ioctl(fd, request, arg);
#endif
}

__attribute__((force_align_arg_pointer)) static int pccardClose(int fd)
{
    // (the card's one descriptor, every open's: EZ Touch's parts each open
    // and close it, the others still using it; kept)
    if (fd >= 0 && (fd == pccardFd || fd == tdcrFd))
        return 0;
    if (ossDspIsFd(fd))
    {
        ossDspClose();
        return 0;
    }
    if (ossMixerIsFd(fd))
    {
        ossMixerClose();
        return 0;
    }
    return realClose(fd);
}

__attribute__((force_align_arg_pointer)) static off_t pccardLseek(int fd, off_t offset, int whence)
{
    if (fd >= 0 && fd == pccardFd)
    {
        // The game's sequence number goes on past 0xff (it skips 0xfe, its
        // start command): the board takes 0xf0 to 0xff as its own commands
        // (0xf0 to 0xf4, 0xff stop it), the driver kept the others below.
        position = offset == 0xfe ? 0xfe : (uint8_t)(offset % 0xf0);
        return offset;
    }
    return realLseek(fd, offset, whence);
}

// The cabinet's controls (its KEY TEST and driving calibration), per seat:
// the steering wheel, the gas and brake pedals (potentiometers 0, 2, 1),
// START, VIEW, TURBO and the gear shift. Seat 1's switches also carry the
// cabinet's: test, both seats' coins and service buttons.
#define SW_COIN1 0x0001
#define SW_TEST 0x0002
#define SW_SERVICE1 0x0004
#define SW_START 0x0100
#define SW_VIEW 0x0200
#define SW_TURBO 0x0400
#define SW_GEAR_DOWN 0x0800
#define SW_GEAR_UP 0x1000
#define SW_SERVICE2 0x2000
#define SW_COIN2 0x4000
// The pots' ends, past the calibration the cabinet's settings keep (wheel
// left 1023, centre 575, right 167; gas 1023 to 556, brake 956 to 524): the
// game clamps them.
#define WHEEL_LEFT 1023
#define WHEEL_CENTRE 575
#define WHEEL_RIGHT 150
#define PEDAL_RELEASED 1023
#define PEDAL_PRESSED 500
#define STICK_DEADZONE 0.12
// A coin: its switch held, then released, for that long of the board's
// time (the board reads its switches 20 times a second and takes a coin held
// for 2 to 13 of them; its time runs ahead of the wall clock when the game
// asks faster than its timer).
#define COIN_PULSE (A27_CLOCK * 3ull / 10)

static JVSIO *inputState(void)
{
    return getConfig()->inputMode == 2 ? getJVSIO() : desktopInputState();
}

// IGS_A27_COINS=seconds:seat[,...] (debugging): a coin at that time.
static int debugCoins(A27 *b, int seat)
{
    double now = (nowNs() - b->wallStart) / 1e9;
    int count = 0;

    for (const char *list = getenv("IGS_A27_COINS"); list && *list;)
    {
        double at;
        int s;
        if (sscanf(list, "%lf:%d", &at, &s) == 2 && s == seat && now >= at)
            count++;
        list = strchr(list, ',');
        list = list ? list + 1 : NULL;
    }
    return count;
}

static double clampUnit(double v)
{
    return v > 1 ? 1 : v < -1 ? -1 : v;
}

// The keyboard and pads (desktopInput.h: 1 / 2 start, 5 / 6 coins, F1
// service, F2 test, the arrows steer, Up is the gas and Down the brake,
// space TURBO, z VIEW, c / v gear down / up; a pad: left stick, R2 gas, L2
// brake, A TURBO, Y VIEW, L1 / R1 gear down / up, Start, Back coin), or
// evdev's JVS state (ANALOGUE_1..3 seat 1's wheel, gas, brake, 4..6 seat
// 2's; BUTTON_1 TURBO, 2 VIEW, 4 / 5 gear down / up).
static void controls(A27 *b)
{
    static int seenCoins[2] = {-1, -1}, pendingCoins[2];
    static uint64_t coinUntil[2];
    JVSIO *io = inputState();
    int evdev = getConfig()->inputMode == 2 && io->analogueMax > 0;

    b->switches[0] = b->switches[1] = 0;
    if (io->state.inputSwitch[SYSTEM] & BUTTON_TEST)
        b->switches[0] |= SW_TEST;
    for (int seat = 0; seat < 2; seat++)
    {
        unsigned int in = io->state.inputSwitch[PLAYER_1 + seat];
        double wheel, gas, brake;
        uint16_t sw = 0;

        if (in & BUTTON_START || desktopPlayerGamepadButton(seat, SDL_GAMEPAD_BUTTON_START))
            sw |= SW_START;
        if (in & BUTTON_2 || desktopPlayerGamepadButton(seat, SDL_GAMEPAD_BUTTON_NORTH))
            sw |= SW_VIEW;
        if (in & BUTTON_1)
            sw |= SW_TURBO;
        if (in & BUTTON_4 || desktopPlayerGamepadButton(seat, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER))
            sw |= SW_GEAR_DOWN;
        if (in & BUTTON_5 || desktopPlayerGamepadButton(seat, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER))
            sw |= SW_GEAR_UP;
        if (in & BUTTON_SERVICE)
            b->switches[0] |= seat ? SW_SERVICE2 : SW_SERVICE1;
        b->switches[seat] |= sw;

        wheel = desktopPlayerGamepadAxis(seat, SDL_GAMEPAD_AXIS_LEFTX) / 32768.0;
        if (wheel > -STICK_DEADZONE && wheel < STICK_DEADZONE)
            wheel = 0;
        gas = desktopPlayerGamepadAxis(seat, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) / 32767.0;
        brake = desktopPlayerGamepadAxis(seat, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) / 32767.0;
        if (evdev)
        {
            wheel += io->state.analogueChannel[ANALOGUE_1 + seat * 3] * 2.0 / io->analogueMax - 1;
            gas += io->state.analogueChannel[ANALOGUE_2 + seat * 3] / (double)io->analogueMax;
            brake += io->state.analogueChannel[ANALOGUE_3 + seat * 3] / (double)io->analogueMax;
        }
        wheel = clampUnit(wheel + !!(in & BUTTON_RIGHT) - !!(in & BUTTON_LEFT));
        gas = clampUnit(gas + !!(in & BUTTON_UP));
        brake = clampUnit(brake + !!(in & BUTTON_DOWN));
        if (gas < 0)
            gas = 0;
        if (brake < 0)
            brake = 0;
        if (!debugAnalog)
        {
            b->analog[seat][0] = (uint16_t)(wheel < 0 ? WHEEL_CENTRE - wheel * (WHEEL_LEFT - WHEEL_CENTRE)
                                                      : WHEEL_CENTRE - wheel * (WHEEL_CENTRE - WHEEL_RIGHT));
            b->analog[seat][1] = (uint16_t)(PEDAL_RELEASED - brake * (PEDAL_RELEASED - PEDAL_PRESSED));
            b->analog[seat][2] = (uint16_t)(PEDAL_RELEASED - gas * (PEDAL_RELEASED - PEDAL_PRESSED));
        }

        // Coins: each inserted one pulses the seat's coin switch.
        {
            int count = io->state.coinCount[seat] + debugCoins(b, seat);
            if (seenCoins[seat] >= 0 && count > seenCoins[seat])
                pendingCoins[seat] += count - seenCoins[seat];
            seenCoins[seat] = count;
            if (b->cpu.cycles >= coinUntil[seat] + COIN_PULSE && pendingCoins[seat] > 0)
            {
                pendingCoins[seat]--;
                coinUntil[seat] = b->cpu.cycles + COIN_PULSE;
            }
            if (b->cpu.cycles < coinUntil[seat])
                b->switches[0] |= seat ? SW_COIN2 : SW_COIN1;
        }
    }
}

// The wheels' motors, as the game asks the board for them: request byte
// 0x10 (seat 1), 0x12 (seat 2): bit 7 on, bit 6 the direction (set: to the
// left, as the MOTOR TEST's +31), bits 1-5 the strength (0-31). Seat 1's
// is the loader's force feedback device's constant force (a pad rumbles as
// hard).
#define MOTOR_SEAT1 0x10

static int ffbOpen = -1;

static void motor(const uint8_t *request, size_t count)
{
    static int last = -1;
    int value, strength;

    if (ffbOpen < 0)
        ffbOpen = evdevFfbOpen("IGS A27");
    if (!ffbOpen || count <= MOTOR_SEAT1)
        return;
    value = request[MOTOR_SEAT1];
    if (value == last)
        return;
    last = value;
    strength = (value & 0x80) ? (value >> 1) & 0x1f : 0;
    evdevFfbConstant((value & 0x40 ? 1.f : -1.f) * strength / 31.f);
}

// IGS_A27_SWITCHES=seconds:seat:mask[,...] (debugging): from that many
// seconds after the board's start, the seat's switches are mask (hex).
static void debugSwitches(A27 *b)
{
    const char *list = getenv("IGS_A27_SWITCHES");
    double now = (nowNs() - b->wallStart) / 1e9;
    int masks[2] = {-1, -1};

    while (list && *list)
    {
        char *end;
        double at = strtod(list, &end);
        int seat;
        unsigned int mask;

        if (sscanf(end, ":%d:%x", &seat, &mask) != 2 || seat < 0 || seat > 1)
            break;
        if (now >= at)
            masks[seat] = (int)mask;
        list = strchr(end, ',');
        list = list ? list + 1 : NULL;
    }
    for (int seat = 0; seat < 2; seat++)
        if (masks[seat] >= 0)
        {
            static int shown[2] = {-1, -1};
            if (shown[seat] != masks[seat])
                printf("IGS A27: %.1f s: seat %d switches %04x\n", now, seat + 1, masks[seat]);
            shown[seat] = masks[seat];
            b->switches[seat] = (uint16_t)masks[seat];
        }
}

__attribute__((force_align_arg_pointer)) static ssize_t pccardWrite(int fd, const void *buf, size_t count)
{
    A27 *b = board;

    if (ossDspIsFd(fd))
        return ossDspWrite(buf, count);
    if (fd < 0 || fd != pccardFd)
        return realWrite(fd, buf, count);
    catchUp(b);
    controls(b);
    debugSwitches(b);
    // (IQ Paradise 2008, a27RawWindow 4: its driver the card's ports as
    // they are. 0 its registers, written as (register, value): 7 the
    // board's interrupt (0x11 a request in the window, the board answers
    // a5; 0x22 it hands it over, 5a its end), 8 its reset. 1 the window.)
    if (rawWindow == 4)
    {
        const uint8_t *bytes = buf;
        if (position == 1)
        {
            // (its request's header, words 1 to 7, xored with word 0, the
            // key, itself RC4 ciphered: the key from the header's words the
            // game keeps; the board given the request past the key, as EZ
            // Touch's game hands it)
            uint32_t w[8] = {0};
            memcpy(w, buf, count < sizeof(w) ? count : sizeof(w));
            uint32_t key = comPortHeader ? w[1] ^ *comPortHeader : 0;
            for (int i = 1; i < 8; i++)
                w[i] ^= key;
            memset(b->sharedRam, 0, 0x400);
            if (count > 4)
            {
                size_t n = count - 4 < SHARED_RAM_SIZE ? count - 4 : SHARED_RAM_SIZE;
                memcpy(b->sharedRam, bytes + 4, n);
                memcpy(b->sharedRam, w + 1, n < 28 ? n : 28);
            }
            // (its board's services answered here: igsIq2008.c)
            igsIq2008Request((uint32_t *)b->sharedRam, count > 4 ? count - 4 : 0, comPortReply, sizeof(comPortReply));
            motor(b->sharedRam, count > 4 ? count - 4 : 0);
            return (ssize_t)count;
        }
        // (register 0: the game played, 0 none; igsIq2008.c's)
        if (count >= 2 && bytes[0] == 0 && comPortHeader)
        {
            igsIq2008Game(bytes[1]);
            return (ssize_t)count;
        }
        if (count >= 2 && bytes[0] == 7 && comPortHeader)
        {
            b->answer = bytes[1] == 0x11 ? 0xa5 : 0x5a;
            b->answered = 1;
            return (ssize_t)count;
        }
        if (count >= 2 && bytes[0] == 7)
        {
            if (trace)
                printf("IGS A27: interrupt %02x pc %08x\n", bytes[1], b->cpu.r[15]);
            b->command = 0;
            b->answered = 0;
            b->externalLine = 1;
            raiseIrq(b, IRQ_EXTERNAL);
            runBoard(b, b->cpu.cycles + A27_ANSWER_LIMIT, 1);
            if (!b->answered && trace)
                printf("IGS A27: no answer yet to the interrupt %02x (pc %08x)\n", bytes[1], b->cpu.r[15]);
            if (b->answered)
                runBoard(b, b->cpu.cycles + 20000, 0); // (into its wait)
        }
        return (ssize_t)count;
    }
    if (plxPccard)
    {
        // (its driver copies the request whole, its length (word 0) and
        // header: the first, Percussion Master's init at 0xfe, written with
        // no count and no checksum, the driver's: words 0, 1 and 2 and
        // bytes 0x1a, 0x1b added, in bytes 0x18 and 0x19)
        uint32_t length;
        memcpy(&length, buf, sizeof(length));
        size_t n = (size_t)length + 0x24;
        memcpy(b->plxRam, buf, n < sizeof(b->plxRam) ? n : sizeof(b->plxRam));
        if (position == 0xfe)
        {
            uint32_t w[3];
            memcpy(w, b->plxRam, sizeof(w));
            b->plxRam[0x18] = b->plxRam[0x19] = (uint8_t)(w[0] + w[1] + w[2] + b->plxRam[0x1a] + b->plxRam[0x1b]);
        }
    }
    else if (rawWindow && count == 0)
    {
        // (Percussion Master Kids' init, at 0xfe, no count: as Percussion
        // Master's above, the request whole and its checksum the driver's)
        uint32_t length, w[3];
        memcpy(&length, buf, sizeof(length));
        size_t n = (size_t)length + 0x24;
        memcpy(b->sharedRam, buf, n < SHARED_RAM_SIZE ? n : SHARED_RAM_SIZE);
        memcpy(w, b->sharedRam, sizeof(w));
        b->sharedRam[0x18] = b->sharedRam[0x19] = (uint8_t)(w[0] + w[1] + w[2] + b->sharedRam[0x1a] + b->sharedRam[0x1b]);
    }
    else if (rawWindow)
        memcpy(b->sharedRam, buf, count < SHARED_RAM_SIZE ? count : SHARED_RAM_SIZE);
    else
        memcpy(b->sharedRam, buf, count < REQUEST_SIZE ? count : REQUEST_SIZE);
    motor(buf, count);
    if (getenv("IGS_A27_REQDIFF"))
    {
        const uint8_t *now = buf;
        for (size_t i = 0; i < REQUEST_SIZE && i < count; i++)
            if (now[i] != request[i] && i != 0x18 && i != 0x19)
                printf("IGS A27: %.2f s request[%03zx] %02x -> %02x\n", (nowNs() - b->wallStart) / 1e9, i, request[i],
                       now[i]);
    }
    memcpy(request, buf, count < REQUEST_SIZE ? count : REQUEST_SIZE);
    b->command = position;
    // (Rock Fever 4's driver: the board's command byte follows the board's
    // last answer, the game's own count aside)
    // (0xf0 and up its status codes: the count wraps to 1)
    // (EZ Touch's, a27RawWindow 3: its own, 0xff; 0x5a and up are the
    // board's transfer steps)
    if (rawWindow && rawWindow != 3 && position != 0xfe)
        b->command = b->answer + 1 >= 0xf0 ? 1 : (uint8_t)(b->answer + 1);
    if (plxPccard)
        b->bar3[0] = 1; // a request in the window
    if (trace)
        printf("IGS A27: command %02x e/f %08x 308b %02x pc %08x\n", b->command, arm7Read32(&b->cpu, 0x180030b0),
               arm7Read32(&b->cpu, 0x18003088) >> 24, b->cpu.r[15]);
    // (EZ Touch, a27RawWindow 3: out of its session, a first interrupt calls
    // the board, which answers a5, ready; the second hands the request
    // over, 5a its end)
    if (rawWindow == 3 && b->answer != 0xa5)
    {
        b->answered = 0;
        b->externalLine = 1;
        raiseIrq(b, IRQ_EXTERNAL);
        for (int i = 0; b->answer != 0xa5 && i < 64; i++)
        {
            b->answered = 0;
            runBoard(b, b->cpu.cycles + A27_ANSWER_LIMIT / 64, 1);
        }
        runBoard(b, b->cpu.cycles + 20000, 0); // (into its wait)
    }
    b->answered = 0;
    b->externalLine = 1;
    raiseIrq(b, IRQ_EXTERNAL);
    if (plxPccard || rawWindow == 3)
    {
        runBoard(b, b->cpu.cycles + A27_ANSWER_LIMIT, 1);
        if (!b->answered)
            log_error("IGS A27: the board does not take the request (pc %08x)", b->cpu.r[15]);
        return (ssize_t)count;
    }
    return 1;
}

__attribute__((force_align_arg_pointer)) static ssize_t pccardRead(int fd, void *buf, size_t count)
{
    A27 *b = board;
    uint32_t place[2], offset;

    (void)count;
    if (fd >= 0 && fd == tdcrFd)
    {
        tdcrCipher(buf, count);
        return (ssize_t)count;
    }
    if (fd < 0 || fd != pccardFd)
        return realRead(fd, buf, count);
    // (IQ Paradise 2008, a27RawWindow 4: its status register, the board's
    // last answer in byte 1, or the window)
    if (rawWindow == 4)
    {
        catchUp(b);
        if (position == 1)
        {
            // (the reply: key 0, its word 0 the game's next 4 bytes of its
            // reply RC4 stream, from a copy of its state; the board's
            // results after it)
            uint8_t *out = buf;
            size_t n = count < SHARED_RAM_SIZE ? count : SHARED_RAM_SIZE;
            memset(out, 0, n);
            if (n > 4)
                memcpy(out + 4, comPortHeader ? comPortReply : b->sharedRam,
                       n - 4 < sizeof(comPortReply) ? n - 4 : sizeof(comPortReply));
            if (comPortReplyRc4 && n >= 4)
            {
                uint32_t st[258];
                memcpy(st, comPortReplyRc4, sizeof(st));
                uint32_t x = st[0], y = st[1];
                for (int k = 0; k < 4; k++)
                {
                    x = (x + 1) & 0xff;
                    uint32_t a = st[x + 2];
                    y = (y + a) & 0xff;
                    uint32_t c = st[y + 2];
                    st[x + 2] = c;
                    st[y + 2] = a;
                    out[k] = (uint8_t)st[((a + c) & 0xff) + 2];
                }
            }
            return (ssize_t)n;
        }
        // (the game polls it 2000 times at most, in less time than the
        // board's slower requests take: the board run up to its answer)
        // (IQ Paradise 2008's board, answered here: ready from the start)
        if (comPortHeader && !b->answer)
            b->answer = 0x5a;
        if (!b->answered && !comPortHeader)
            runBoard(b, b->cpu.cycles + A27_ANSWER_LIMIT, 1);
        uint8_t status[2] = {0, b->answer};
        memcpy(buf, status, count < 2 ? count : 2);
        return (ssize_t)(count < 2 ? count : 2);
    }
    // (EZ Touch, a27RawWindow 3: the reply in the window once the write was
    // answered)
    if (rawWindow == 3)
        b->answered = 1;
    if (plxPccard)
    {
        catchUp(b);
        b->bar3[0] = 4; // a reply asked
        b->answered = 0;
        b->externalLine = 1;
        raiseIrq(b, IRQ_EXTERNAL);
    }
    if (!b->answered)
        runBoard(b, b->cpu.cycles + A27_ANSWER_LIMIT, 1);
    if (!b->answered)
    {
        log_error("IGS A27: the board does not answer (pc %08x r4 %08x r5 %08x r6 %08x)", b->cpu.r[15], b->cpu.r[4],
                  b->cpu.r[5], b->cpu.r[6]);
        if (trace > 2)
        {
            for (int i = 0; i < 0x40; i += 4)
                printf("%08x%c", arm7Read32(&b->cpu, 0x180030a4 + i), i % 32 == 28 ? '\n' : ' ');
            printf("3088: %08x %08x\n", arm7Read32(&b->cpu, 0x18003088), arm7Read32(&b->cpu, 0x1800308c));
        }
        return 1000; // the game's own timeout
    }
    // (the request still pending, 0x18000003: its reply not ready, asked
    // again once the board's main loop had time)
    for (int retry = 0; plxPccard && (arm7Read32(&b->cpu, 0x18000000) >> 24) == 1 && retry < 1000; retry++)
    {
        runBoard(b, b->cpu.cycles + A27_STEP / 4, 0);
        b->bar3[0] = 4;
        b->answered = 0;
        b->externalLine = 1;
        raiseIrq(b, IRQ_EXTERNAL);
        runBoard(b, b->cpu.cycles + A27_ANSWER_LIMIT, 1);
    }
    if (plxPccard)
    {
        // (read with no count: the window's reply; its command port value
        // returned, the board's count of its replies, 0x18000078)
        size_t n = count && count < sizeof(b->plxRam) ? count : PLX_REPLY_SIZE;
        memcpy(buf, b->plxRam, n);
        plxUnscramble(b, buf, n);
        uint8_t value = (uint8_t)arm7Read32(&b->cpu, 0x18000078);
        // IGS_A27_WINDOW (debugging): each reply's start
        if (getenv("IGS_A27_WINDOW"))
        {
            printf("IGS A27: %.2f s reply %02x pending %u:", (nowNs() - b->wallStart) / 1e9, value,
                   arm7Read32(&b->cpu, 0x18000000) >> 24);
            for (int i = 0; i < 0x10; i++)
                printf(" %02x", b->plxRam[i]);
            printf(" |");
            for (int i = 0x80; i < 0x90; i++)
                printf(" %02x", b->plxRam[i]);
            printf("\n");
        }
        runBoard(b, b->cpu.cycles + A27_STEP, 0);
        return value ? value : 1;
    }
    if (rawWindow == 3)
    {
        // (EZ Touch: its request read back whole, the board's results in it)
        size_t n = count < SHARED_RAM_SIZE ? count : SHARED_RAM_SIZE;
        memcpy(buf, b->sharedRam, n);
        runBoard(b, b->cpu.cycles + A27_STEP, 0);
        return (ssize_t)n;
    }
    memcpy(place, b->sharedRam, sizeof(place));
    if (getenv("IGS_A27_WINDOW"))
    {
        printf("IGS A27: shared at the read:");
        for (int i = 0; i < 0x30; i++)
            printf(" %02x", b->sharedRam[i]);
        printf(" | 0x84:");
        for (int i = 0x84; i < 0x94; i++)
            printf(" %02x", b->sharedRam[i]);
        printf("\n");
    }
    // (Percussion Master Kids' board, igsGame.h's a27RawWindow 2: the
    // reply's second place in words)
    offset = 8 + place[0] * 1024 + place[1] * (rawWindow == 2 ? 4 : 1);
    if (offset + REPLY_SIZE > SHARED_RAM_SIZE)
    {
        log_error("IGS A27: reply out of the shared RAM (%x)", offset);
        offset = 8;
    }
    size_t replySize = REPLY_SIZE;
    // (Percussion Master Kids' board: its commands up to 1 KiB after the
    // header, longer than Rock Fever 4's replies: the whole reply)
    if (rawWindow == 2)
    {
        uint32_t length;
        memcpy(&length, b->sharedRam + offset, 4);
        replySize = REPLY_SIZE + (length < 0x400 ? length : 0x400);
        if (offset + replySize > SHARED_RAM_SIZE)
            replySize = SHARED_RAM_SIZE - offset;
    }
    memcpy(buf, b->sharedRam + offset, replySize);
    if (getenv("IGS_A27_REPLIES"))
    {
        const uint8_t *r = buf;
        uint32_t length;
        memcpy(&length, r, 4);
        printf("IGS A27: %.2f s reply (%u bytes):", (nowNs() - b->wallStart) / 1e9, length);
        for (unsigned i = 0; i < 16 && 4 + 2 * i < replySize; i++)
            printf(" %02x", r[4 + 2 * i] | r[5 + 2 * i] << 8);
        printf("\n");
    }
    // The board goes on with its step (it answers first): a frame passes
    // before the game's next command, which the board drops unless that
    // step is done.
    runBoard(b, b->cpu.cycles + A27_STEP, 0);
    if (trace == 2)
    {
        printf("IGS A27: %02x pc %08x copy %08x request state %02x %02x, reply", b->command, b->cpu.r[15],
               arm7Read32(&b->cpu, 0x180049a0), request[0x18], request[0x19]);
        for (int i = 0; i < 0x28; i++)
            printf(" %02x", ((uint8_t *)buf)[i]);
        printf("\n");
    }
    return 1;
}

// --- the PLX9030 link (Percussion Master 2, Plus) ---
//
// The game's statically linked PLX SDK opens the card and maps BAR2 (the
// RAM it shares with the board, at 0x58000000 there) and BAR3 (its command
// register, 0x68000000); it writes its command byte there, rings the board (a pulse
// on the PLX's GPIO, its doorbell function) and polls the register for the
// board's answer. The board runs on its own thread, at the wall clock's
// pace.

static void *plxBoardThread(void *arg)
{
    A27 *b = arg;
    // IGS_PEEK=address,length (debugging, hexadecimal): the game's memory
    // there, every 2 s
    const char *peek = getenv("IGS_PEEK");
    unsigned long peekAddress = 0, peekLength = 0;
    if (peek)
        sscanf(peek, "%lx,%lx", &peekAddress, &peekLength);
    for (unsigned n = 0;; n++)
    {
        pthread_mutex_lock(&b->lock);
        catchUp(b);
        pthread_mutex_unlock(&b->lock);
        usleep(1000);
        if (peekAddress && n % 2000 == 0)
        {
            printf("IGS A27: %.0f s peek %08lx:", (nowNs() - b->wallStart) / 1e9, peekAddress);
            for (unsigned long i = 0; i < peekLength; i++)
                printf(" %02x", ((const uint8_t *)peekAddress)[i]);
            printf("\n");
        }
    }
    return NULL;
}

// PlxPciDeviceOpen (device, &handle): the card found and opened, the board
// started.
__attribute__((force_align_arg_pointer)) static int plxOpen(void *device, int *handle)
{
    (void)device;
    if (!board)
    {
        pthread_t thread;
        if (a27Start(romPath) != 0)
            return 0x201;
        pthread_mutex_init(&board->lock, NULL);
        pthread_create(&thread, NULL, plxBoardThread, board);
    }
    *handle = 1;
    return 0x200; // ApiSuccess
}

// PlxPciBarMap (handle, bar, &address): BAR2 the shared RAM, BAR3 the
// command register, BAR0 (the PLX's own registers) a page of its own.
__attribute__((force_align_arg_pointer)) static int plxBarMap(int handle, unsigned bar, void **address)
{
    static uint32_t plxRegisters[0x400];
    (void)handle;
    if (!board)
        return 0x201;
    *address = bar == 2 ? (void *)board->plxRam : bar == 3 ? (void *)board->bar3 : (void *)plxRegisters;
    if (trace)
        printf("IGS A27: PLX BAR%u mapped at %p\n", bar, *address);
    return 0x200;
}

__attribute__((force_align_arg_pointer)) static int plxDone(void)
{
    return 0x200;
}

// The game's doorbell (handle): the board's interrupt.
__attribute__((force_align_arg_pointer)) static void plxDoorbell(void)
{
    A27 *b = board;
    if (!b)
        return;
    pthread_mutex_lock(&b->lock);
    if (trace)
        printf("IGS A27: %.3f ms doorbell, command %02x (cycle %llu)\n", (nowNs() - b->wallStart) / 1e6, b->bar3[0],
               (unsigned long long)b->cpu.cycles);
    b->externalLine = 1;
    raiseIrq(b, IRQ_EXTERNAL);
    if (getenv("IGS_A27_XCHG"))
    {
        uint32_t w[6];
        memcpy(w, b->plxRam, sizeof(w));
        fprintf(stderr, "IGS A27: %.3f request %08x %08x %08x %08x %08x %08x\n", (nowNs() - b->wallStart) / 1e9, w[0], w[1], w[2],
               w[3], w[4], w[5]);
        static unsigned frame;
        if ((w[1] == 0x0f || w[1] == 0x10) && w[0] >= 0x60 && frame++ % 60 == 0)
        {
            uint32_t p[26];
            memcpy(p, b->plxRam + 0x24, sizeof(p));
            fprintf(stderr, "IGS A27: payload");
            for (int i = 0; i < 26; i++)
                fprintf(stderr, " %08x", p[i]);
            fprintf(stderr, "\n");
        }
    }
    pthread_mutex_unlock(&b->lock);
}

// Percussion Master 2's song select (igsGame.h songList): the songs whose
// music the dump lacks left out of the list. A list entry (32 bytes) holds
// its chart (the stage chart table's row) at +4, 0x40 at +0 for "random";
// a chart's data names its song's files (./band2/song/<name>/...), or
// another row with the same ROM file (+8) does.
static uint32_t songCharts;
static int (*realSongList)(uint8_t *list, int rank);

static int chartSongDir(uint32_t chart, char *name, size_t size)
{
    static const char key[] = "./band2/song/";
    const uint8_t *row = (const uint8_t *)(uintptr_t)(songCharts + chart * 100);
    for (int pass = 0; pass < 2; pass++)
        for (uint32_t other = 0; other < 1000; other++)
        {
            const uint8_t *r = pass ? (const uint8_t *)(uintptr_t)(songCharts + other * 100) : row;
            uint32_t data;
            memcpy(&data, r, 4);
            if (data < 0x08048000 || data >= 0x08497000)
                break; // the table's end
            if (pass && strcmp((const char *)r + 8, (const char *)row + 8) != 0)
                continue;
            const char *p = memmem((const void *)(uintptr_t)data, 0x2000, key, sizeof(key) - 1);
            if (p)
            {
                p += sizeof(key) - 1;
                size_t n = strcspn(p, "/");
                if (n == 0 || n >= size)
                    return -1;
                memcpy(name, p, n);
                name[n] = 0;
                return 0;
            }
            if (!pass)
                break;
        }
    return -1;
}

__attribute__((force_align_arg_pointer)) static int songList(uint8_t *list, int rank)
{
    int count = realSongList(list, rank), kept = 0;
    uint8_t keep[256];
    if (count <= 0 || count > (int)sizeof(keep))
        return count;
    for (int i = 0; i < count; i++)
    {
        uint32_t tag, chart;
        char name[64], path[128];
        memcpy(&tag, list + 32 * i, 4);
        memcpy(&chart, list + 32 * i + 4, 4);
        keep[i] = 1;
        if (tag != 0x40 && chart < 1000 && chartSongDir(chart, name, sizeof(name)) == 0)
        {
            snprintf(path, sizeof(path), "./band2/song/%s/BG.wav", name);
            keep[i] = access(path, R_OK) == 0;
            if (!keep[i] && trace)
                printf("IGS A27: song %s left out (no %s)\n", name, path);
        }
        kept += keep[i];
    }
    // (only "random" left: the list as it was)
    if (kept < 2)
        return count;
    kept = 0;
    for (int i = 0; i < count; i++)
        if (keep[i])
        {
            if (kept != i)
                memmove(list + 32 * kept, list + 32 * i, 32);
            kept++;
        }
    return kept;
}

void igsA27Install(const IgsGame *game, const char *gameDir)
{
    // With evdev input the pads are evdev's (read twice otherwise).
    if (getConfig()->inputMode != 2)
    {
        desktopGamepadEnableTwoPlayers();
        desktopKeyboardEnableTwoPlayers();
    }
    snprintf(romPath, sizeof(romPath), "%s/%s", gameDir, game->a27Rom);
    if (game->a27InternalRom)
        snprintf(internalRomPath, sizeof(internalRomPath), "%s/%s", gameDir, game->a27InternalRom);
    touchScreen = game->a27Touch;
    touchWidth = game->frameWidth ? game->frameWidth : 640;
    touchHeight = game->frameHeight ? game->frameHeight : 480;
    touchCalibration = game->a27TouchCalibration;
    // (the game's code bytes, igsGame.h's a27CodePatches)
    for (int i = 0; i + 1 < 12 && game->a27CodePatches[i]; i += 2)
    {
        uint8_t *at = (uint8_t *)(uintptr_t)game->a27CodePatches[i];
        uint8_t *page = (uint8_t *)((uintptr_t)at & ~(uintptr_t)0xfff);
        mprotect(page, 0x2000, PROT_READ | PROT_WRITE | PROT_EXEC);
        *at = (uint8_t)game->a27CodePatches[i + 1];
        mprotect(page, 0x2000, PROT_READ | PROT_EXEC);
    }
    rawWindow = game->a27RawWindow;
    comPortHeader = (const uint32_t *)(uintptr_t)game->a27ComPort[0];
    comPortReplyRc4 = (const uint32_t *)(uintptr_t)game->a27ComPort[1];
    romPatches = game->a27RomPatches[0] ? game->a27RomPatches : NULL;
    romCrypt = NULL;
    xorUpload = game->a27XorUpload;
    for (int i = 0; i < 8; i++)
        if (game->a27Crypt[i][3])
            romCrypt = game->a27Crypt;
    if (game->a27Warning &&
        MH_CreateHook((void *)(uintptr_t)game->a27Warning, (void *)gameWarning, (void **)&realWarning) != MH_OK)
        log_error("IGS A27: cannot hook the warning screen");
    matrixKind = game->a27Matrix;
    if (game->a27Eeprom)
        snprintf(eepromPath, sizeof(eepromPath), "%s/%s", gameDir, game->a27Eeprom);
    if (game->a27PlxBoard)
        plxLink = plxPccard = 1;
    if (game->a36PlxOpen)
    {
        plxLink = 1;
        detourFunction(game->a36PlxOpen, (void *)plxOpen);
        detourFunction(game->a36PlxBarMap, (void *)plxBarMap);
        for (int i = 0; i < 6; i++)
            if (game->a36PlxDone[i])
                detourFunction(game->a36PlxDone[i], (void *)plxDone);
        detourFunction(game->a36PlxDoorbell, (void *)plxDoorbell);
        songCharts = game->songCharts;
        if (game->songList && MH_CreateHook((void *)(uintptr_t)game->songList, (void *)songList,
                                            (void **)&realSongList) != MH_OK)
            log_error("IGS A27: cannot hook the song list");
        return;
    }
    *(void **)&realOpen = hookExecutableImport("open", (void *)pccardOpen);
    *(void **)&realClose = hookExecutableImport("close", (void *)pccardClose);
    *(void **)&realLseek = hookExecutableImport("lseek", (void *)pccardLseek);
    *(void **)&realRead = hookExecutableImport("read", (void *)pccardRead);
    *(void **)&realWrite = hookExecutableImport("write", (void *)pccardWrite);
    if (comPortHeader)
        hookExecutableImport("ioctl", (void *)pccardIoctl);
    if (!realOpen || !realClose || !realLseek || !realRead || !realWrite)
        log_error("IGS A27: the game does not import its device's calls");
}
