// The A36 board of IGS's later PC games (Speed Driver 3, 2010) and the
// game's link to it, /dev/pccard0 (see igsGame.h's a36Rom).
//
// The board is IGS's E-3000: an IGS036 (an ARM946E-S with a 16 KiB internal
// ROM, not dumped) running its external ROM, which the game uploads at
// start (the internal ROM's loader) and the dump holds already loaded; and
// an FPGA on the PCI side, with the cipher the game decrypts its scripts
// with. The firmware keeps the game's key, its FRAM (settings, bookkeeping)
// and the cabinet's lock, and answers the game's commands. It is emulated
// as it is: the CPU (igsArm7.c, v5), the IGS036's interrupt controller and
// timers as MAME has them (src/mame/igs/igs036.cpp, atmel_arm_aic.cpp), and
// the board's side of the PCI link, found in the firmware:
//
//   0x00000000  the internal ROM: its vectors go to the external ROM's
//   0x02000000  internal SRAM (64 KiB)
//   0x10000000  the external ROM (the firmware, run from reset)
//   0x30000000  the window the PC maps as BAR0 (data)
//   0x40000000  the PC's BAR1: its command registers (a word each)
//   0x20000000  RAM (the E2200's firmware, Fish Hunter SKL 2's: its data
//               and stack; the E3000's leave it alone)
//   0x50000000  external SRAM
//   0x60000000  the data window's owner (0: the board, 1: the PC)
//   0x60000004  written 1: the PC's interrupt
//   0xfffa0000  timers; 0xfffff000 the interrupt controller, the PC's
//               interrupt on its line 12
//   0xfffa4000, 0xfffa8000  USARTs (Atmel's): the firmware's console on
//               the first, always ready to send
//
// The game's side (the IGS driver's /dev/pccard0): ioctl 0x40046602 picks
// the BAR mmap then maps, 0x6601 interrupts the board, 0x80046603 reads
// whether the board interrupted the PC (the game's thread polls it every
// millisecond), 0x40046604 acknowledges it, 0x6600 resets; 0xc0106610 is
// the FPGA's cipher. The firmware's upload (the game's P2A_Loader calls) is
// stood in for: the dump's ROM is the board's from the start.
//
// The board runs in a thread of its own, on its clock (A36_CLOCK, an
// instruction a cycle) kept to the wall clock; in the firmware's idle loop
// it sleeps until its next timer or the PC's interrupt.
//
// Speed Rider 2's board differs: its firmware calls seven internal-ROM
// services (romService), takes its USART1 interrupt as the FIQ, and talks
// to the cabinet's STM32 I/O controller there (igsStm32.c); the game's
// scripts take another cipher mask.

#include <errno.h>
#include <signal.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include "igsWin.h"
#include <windows.h>
#else
#include <dlfcn.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <execinfo.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

#include "igs.h"
#include "igsArm7.h"
#include "igsStm32.h"
#include "../common/desktopInput.h"
#include "../common/importHook.h"
#include "../config/config.h"
#include "../log/log.h"
#include "../patching/flowControl.h"
#include "../../minhook/include/MinHook.h"
#include "../input/tcpInput.h"

// (the loader logs errors only in the game's process)
#define say(...) (printf("IGS A36: " __VA_ARGS__), putchar('\n'), fflush(stdout))


#define A36_CLOCK 100000000
#define A36_SLICE (A36_CLOCK / 1000)
// Idle: the board checks for its idle loop every A36_IDLE_STEP cycles (it
// still wakes every slice: the PC's writes to the shared memory, which the
// firmware polls, wake nothing).
#define A36_IDLE_STEP 2000
#define TIMER_CLOCK 20000000
#define PLX_TIMER_CLOCK 65000000

#define ROM_SIZE 0x80000
#define SRAM_SIZE 0x10000
#define EXT_SRAM_SIZE 0x80000
#define RAM_SIZE 0x80000
#define BAR0_SIZE 0x100000
#define BAR1_SIZE 0x1000

#define AIC_PC 12
#define AIC_PLX_PC 3 // the 2008 cabinets' (their doorbell)
#define AIC_TIMER0 6

#define ARM946_ID 0x41059461

// The FPGA's cipher, per 16-byte block: each plaintext byte is eight
// consecutive cipher bits, wrapping inside one 64-bit half of the block, then
// a mask XORed (by key). The runs' first bits, plaintext byte 0 to 15, were
// found from Speed Driver 3's 1936 encrypted scripts alone (the 8-bit windows
// with the lowest entropy, the bytes' order from text bigrams), and checked by
// the game's own FpgaBufferDecode test (length and byte-chain sum) on every
// file: tools/igs-a36-cipher.py.
static const uint8_t cipherRuns[16] = {115, 83, 67, 9, 1, 99, 75, 33, 25, 49, 91, 57, 17, 107, 41, 123};

// cipherPerm[i]: the plaintext bit cipher bit i becomes
static uint8_t cipherPerm[128];

static void cipherPermInit(void)
{
    for (int j = 0; j < 16; j++)
        for (int k = 0; k < 8; k++)
            cipherPerm[(cipherRuns[j] & 64) | ((cipherRuns[j] + k) & 63)] = (uint8_t)(j * 8 + k);
}

static const struct
{
    uint8_t key[16], mask[16];
} cipherKeys[] = {
    // Speed Driver 3 (the key: the firmware's command 6; the mask: from its
    // scripts with the runs above, tools/igs-a36-cipher.py)
    {{0x4e, 0x67, 0xd5, 0x98, 0xe7, 0x3e, 0x6a, 0x6f, 0x67, 0x1d, 0x87, 0xcd, 0xa7, 0x13, 0xb2, 0x7c},
     {0xf1, 0x87, 0x83, 0x16, 0x41, 0x97, 0x31, 0x71, 0xde, 0x7f, 0x76, 0x2b, 0x95, 0x33, 0x3c, 0x5a}},
};

typedef struct
{
    uint32_t smr[32], svr[32];
    uint32_t enabled, pending, status, coreStatus, spurious, debug, fast;
    int level[9], levelIndex;
} Aic;

typedef struct
{
    Arm7 cpu;
    uint8_t irom[0x4000];
    uint8_t *rom;
    uint8_t sram[SRAM_SIZE];
    uint8_t extSram[EXT_SRAM_SIZE];
    uint8_t ram[RAM_SIZE];
    uint8_t *bar[2];
    uint32_t owner;
    Aic aic;
    uint32_t timer[3][16];
    int timerEnabled[3];
    uint64_t timerNext[3]; // in cycles; 0: stopped
    uint32_t idleFrom, idleTo;
    // the cabinet's STM32 (Speed Rider 2), on this USART (stm32Usart - 1)
    int stm32Usart, stm32Line;
    // the E2200: the PC's commands held back until the upload (loaderLoad)
    int held;
    IgsStm32 stm32;

    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t wake;
    int pcInterrupt;   // the PC's interrupt, to raise
    int boardInterrupt; // the board's to the PC, pending
    int running;
    uint64_t wallStart;
} A36;

static A36 *board;
static int trace;
// the 2008 cabinets' board (igsGame.h's a36PlxOpen) and its command
// ports: two words each way, the PC's latched at its doorbell
static int plxBoard;
#define PLX_RAM_SIZE 0x1000000
#define PLX_SHARED_SIZE 0x20000
#define PLX_BOOT_CYCLES 6000000ull
static uint32_t plxIn[2], plxOut[2];
// igsGame.h's a36ExternalVectors (Vibraphone): no internal ROM; its
// firmware reads the PC's command words at 0x40000100 and 0x40000104 and
// writes its reply's there (the PC's ports, their other latch)
static int externalVectors;
static volatile int boardAnswers; // (its interrupts to the PC)
// (and its 64 registers at 0x40000000 (bank 1): its messages' offsets in
// the shared RAM, which only it reads back)
static uint32_t a2pRegisters[64];
// Its messages in the shared RAM (a header, its type and size, then its
// data): RC4 on the game's side, keyed "IGS0" (the board's) and "PC_S"
// (the game's), each a stream across the messages; plain on its firmware's
// (its own RC4 never called). Ciphered here, as the game reads and writes
// them: the header, then the data (its size plus its low 3 bits, the
// game's).
typedef struct
{
    uint8_t i, j, s[256];
} Rc4;
static Rc4 boardStream, gameStream;
static int boardMessage, gameDoorbells;

static void rc4Key(Rc4 *r, const char *key)
{
    size_t n = strlen(key);
    uint8_t j = 0;
    for (int i = 0; i < 256; i++)
        r->s[i] = (uint8_t)i;
    for (int i = 0; i < 256; i++)
    {
        uint8_t t = r->s[i];
        j = (uint8_t)(j + t + (uint8_t)key[i % n]);
        r->s[i] = r->s[j];
        r->s[j] = t;
    }
    r->i = r->j = 0;
}

static void rc4(Rc4 *r, uint8_t *data, uint32_t size)
{
    for (uint32_t n = 0; n < size; n++)
    {
        r->i++;
        uint8_t t = r->s[r->i];
        r->j = (uint8_t)(r->j + t);
        r->s[r->i] = r->s[r->j];
        r->s[r->j] = t;
        data[n] ^= r->s[(uint8_t)(t + r->s[r->i])];
    }
}

// A message at the shared RAM's start, ciphered (encrypt: its size read
// before) or deciphered (its size read after)
static void a2pCipher(Rc4 *r, uint8_t *ram, int encrypt)
{
    uint32_t size;
    if (encrypt)
        memcpy(&size, ram + 4, 4);
    rc4(r, ram, 8);
    if (!encrypt)
        memcpy(&size, ram + 4, 4);
    size += size & 7;
    if (size > PLX_SHARED_SIZE - 8)
    {
        say("message size %08x?", size);
        return;
    }
    rc4(r, ram + 8, size);
}
static uint8_t doorbellByte;
static uint64_t nowNs(void);

// A command word's bytes on the PC's side: BAR3's even offsets, its high
// byte first (the second word from 8: its low byte, at 0xe, the doorbell).
static void plxPortsPublish(uint8_t *ports)
{
    for (int i = 0; i < 2; i++)
        for (int n = 0; n < 4; n++)
            ports[i * 8 + n * 2] = (uint8_t)(plxOut[i] >> (8 * n));
}

// The cabinet's switches: a matrix, its row (0..3) strobed low on the
// GPIO port 0's low nibble, read at 0x03400000 (16 bits, active low): the
// row's byte of the switches' first word, then of their second's. Here
// active high, the two words.
static uint32_t plxInputs[2], plxPort0;
// Rock Fever 5: its internal ROM's services here (rf5Service), its controls
static int rf5Services;
#define PANDA_SERVICES 2 // Panda Family's internal ROM (rf5Service)
// Panda Family's settings in the board's battery-backed SRAM (0xc3c bytes
// at 0x02001004, the game's SettingData): kept in this file
#define PANDA_SETTINGS 0x02001004
#define PANDA_SETTINGS_SIZE 0xc3c
static char pandaSettingsPath[PATH_MAX];

// The settings file written by a thread of its own: the game saves them at
// every idle tick, and a file write in the board's thread (slow on Windows,
// its scanner on each one) holds the firmware in the middle of the PC's
// exchange: the game's ShareRAM checksum check then failed (assert).
static pthread_mutex_t pandaNvLock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t pandaNvWake = PTHREAD_COND_INITIALIZER;
static uint8_t pandaNvCopy[PANDA_SETTINGS_SIZE];
static int pandaNvDirty, pandaNvStarted;

static void *pandaNvWriter(void *arg)
{
    static uint8_t data[PANDA_SETTINGS_SIZE];

    (void)arg;
    for (;;)
    {
        pthread_mutex_lock(&pandaNvLock);
        while (!pandaNvDirty)
            pthread_cond_wait(&pandaNvWake, &pandaNvLock);
        memcpy(data, pandaNvCopy, sizeof(data));
        pandaNvDirty = 0;
        pthread_mutex_unlock(&pandaNvLock);
        FILE *f = fopen(pandaSettingsPath, "wb");
        if (f)
        {
            fwrite(data, 1, sizeof(data), f);
            fclose(f);
        }
    }
    return NULL;
}

static void pandaNvSave(const uint8_t *settings)
{
    pthread_mutex_lock(&pandaNvLock);
    memcpy(pandaNvCopy, settings, sizeof(pandaNvCopy));
    pandaNvDirty = 1;
    if (!pandaNvStarted)
    {
        pthread_t thread;
        pandaNvStarted = 1;
        if (pthread_create(&thread, NULL, pandaNvWriter, NULL) == 0)
            pthread_detach(thread);
    }
    pthread_cond_signal(&pandaNvWake);
    pthread_mutex_unlock(&pandaNvLock);
}

static uint32_t plxMatrix(void)
{
    // the controls sampled at most every 5 ms (the matrix is read 800
    // times a second)
    static uint64_t nextSample;
    if (nowNs() >= nextSample)
    {
        nextSample = nowNs() + 5000000;
        (rf5Services ? igsRf5Sample : igsPm2008Sample)(plxInputs);
    }
    uint8_t bits[8];
    memcpy(bits, plxInputs, 8);
    igsDebugBits(bits, 64);
    int row = (plxPort0 & 0xf) == 0xe ? 0 : (plxPort0 & 0xf) == 0xd ? 1 : (plxPort0 & 0xf) == 0xb ? 2
              : (plxPort0 & 0xf) == 0x7 ? 3 : -1;
    if (row < 0)
        return 0xffff;
    return ~(bits[row] | bits[4 + row] << 8) & 0xffff;
}

static void plxPortsLatch(const uint8_t *ports)
{
    for (int i = 0; i < 2; i++)
    {
        plxIn[i] = 0;
        for (int n = 0; n < 4; n++)
            plxIn[i] |= (uint32_t)ports[i * 8 + n * 2] << (8 * n);
    }
}
// Speed Driver 3 (its executable's file CRC): its game's and firmware's
// variables in the traces, at its own addresses
static int sd3;

static uint64_t nowNs(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

static void unknownAccess(uint32_t address, const char *what, uint32_t value)
{
    static uint32_t seen[64];
    static int count;

    if (trace >= 3)
    {
        say("%s %08x (%08x) at %08x", what, address, value, board->cpu.r[15]);
        return;
    }
    for (int i = 0; i < count; i++)
        if (seen[i] == address)
            return;
    // (the first 64 only: Percussion Master 2008 reads past its logo
    // pages' table, as on the cabinet, a stream of them)
    if (count >= 64)
        return;
    seen[count++] = address;
    say("unknown %s %08x (%08x) at %08x", what, address, value, board->cpu.r[15]);
}

// --- the interrupt controller (MAME's atmel_arm_aic.cpp) ---

static int aicLevel(Aic *a)
{
    return a->level[a->levelIndex];
}

static void aicCheck(A36 *b)
{
    Aic *a = &b->aic;
    uint32_t mask = a->enabled & a->pending & ~a->fast;

    a->coreStatus = 0;
    for (int i = 31; i >= 0 && mask; i--)
        if ((mask & (1u << i)) && (int)(a->smr[i] & 7) > aicLevel(a))
        {
            a->coreStatus |= 2;
            break;
        }
    if (a->enabled & a->pending & a->fast)
        a->coreStatus |= 1;
    b->cpu.irq = (a->coreStatus & ~a->debug & 2) != 0;
    b->cpu.fiq = (a->coreStatus & ~a->debug & 1) != 0;
}

static void aicSetIrq(A36 *b, int line, int state)
{
    if (state)
        b->aic.pending |= 1u << line;
    else if (b->aic.smr[line] & 0x40)
        b->aic.pending &= ~(1u << line);
    aicCheck(b);
}

static uint32_t aicVector(A36 *b)
{
    Aic *a = &b->aic;
    uint32_t mask = a->enabled & a->pending & ~a->fast, vector = a->spurious;

    if (mask)
    {
        int priority = aicLevel(a), found = -1;
        for (int i = 31; i >= 0; i--)
            if ((mask & (1u << i)) && (int)(a->smr[i] & 7) >= priority)
            {
                found = i;
                priority = a->smr[i] & 7;
            }
        if (found > 0)
        {
            a->status = (uint32_t)found;
            vector = a->svr[found];
            if (a->levelIndex < 8)
                a->level[++a->levelIndex] = (int)(a->smr[found] & 7);
            if (a->smr[found] & 0x20)
                a->pending &= ~(1u << found); // edge triggered
        }
    }
    a->coreStatus &= ~2u;
    b->cpu.irq = 0;
    return vector;
}

static uint32_t aicRead(A36 *b, uint32_t offset)
{
    Aic *a = &b->aic;

    if (offset < 0x80)
        return a->smr[offset / 4];
    if (offset < 0x100)
        return a->svr[(offset - 0x80) / 4];
    switch (offset)
    {
    case 0x100:
        return aicVector(b);
    case 0x104:
    {
        uint32_t fast = a->enabled & a->pending & a->fast;
        for (int i = 0; i < 32; i++)
            if ((fast & (1u << i)) && (a->smr[i] & 0x20))
                a->pending &= ~(1u << i); // edge triggered
        aicCheck(b);
        return fast ? a->svr[0] : a->spurious;
    }
    case 0x108:
        return a->status;
    case 0x10c:
        return a->pending;
    case 0x110:
        return a->enabled;
    case 0x114:
        return a->coreStatus;
    case 0x148:
        return a->fast;
    }
    unknownAccess(0xfffff000 + offset, "read", 0);
    return 0;
}

static void aicWrite(A36 *b, uint32_t offset, uint32_t value)
{
    Aic *a = &b->aic;

    if (offset < 0x80)
    {
        a->smr[offset / 4] = value;
        return;
    }
    if (offset < 0x100)
    {
        a->svr[(offset - 0x80) / 4] = value;
        return;
    }
    switch (offset)
    {
    case 0x120:
        a->enabled |= value;
        break;
    case 0x124:
        a->enabled &= ~value;
        break;
    case 0x128:
        a->pending &= ~value;
        break;
    case 0x12c:
        a->pending |= value;
        break;
    case 0x130:
        a->status = 0;
        if (a->levelIndex)
            a->levelIndex--;
        break;
    case 0x100:
        return; // IVR written: the end of a read in protect mode, not used
    case 0x134:
        a->spurious = value;
        return;
    case 0x138:
        a->debug = value;
        break;
    case 0x140:
        a->fast |= value;
        break;
    case 0x144:
        a->fast &= ~value | 1;
        break;
    default:
        unknownAccess(0xfffff000 + offset, "write", value);
        return;
    }
    aicCheck(b);
}

// --- timers (MAME's igs036.cpp) ---

// the timers' master clock, when the game's board differs (igsGame.h's
// a36TimerClock)
static uint32_t timerMaster;

static uint32_t timerClock(A36 *b, int n)
{
    static const uint32_t divisors[4] = {2, 8, 32, 128};
    uint32_t clock = b->timer[n][1] & 7;
    // (the 2008 cabinets': their master clock, 65 MHz as Speed Driver 2's)
    uint32_t master = timerMaster ? timerMaster : plxBoard ? PLX_TIMER_CLOCK : TIMER_CLOCK;
    return clock < 4 ? master / divisors[clock] : clock == 4 ? 32768 : 0;
}

static void timerSchedule(A36 *b, int n)
{
    uint32_t clock = timerClock(b, n);
    if (b->timerEnabled[n] && clock)
    {
        uint32_t ticks = b->timer[n][7] ? b->timer[n][7] : 0x10000;
        b->timerNext[n] = b->cpu.cycles + (uint64_t)((double)ticks * A36_CLOCK / clock);
    }
    else
        b->timerNext[n] = 0;
}

static void timerExpired(A36 *b, int n)
{
    b->timer[n][8] |= 0x10;
    if (b->timer[n][11] & 0x10)
        aicSetIrq(b, AIC_TIMER0 + n, 1);
    timerSchedule(b, n);
}

static uint32_t timerRead(A36 *b, uint32_t offset)
{
    uint32_t n = offset / 0x40, reg = (offset % 0x40) / 4;

    if (n >= 3)
        return 0;
    if (reg == 4)
    {
        uint32_t clock = timerClock(b, (int)n), ticks = b->timer[n][7] ? b->timer[n][7] : 0x10000;
        if (!b->timerNext[n] || !clock)
            return 0;
        uint64_t left = b->timerNext[n] > b->cpu.cycles ? b->timerNext[n] - b->cpu.cycles : 0;
        return (ticks - (uint32_t)((double)left * clock / A36_CLOCK)) & 0xffff;
    }
    if (reg == 8)
    {
        uint32_t v = b->timer[n][8] | (b->timerEnabled[n] ? 0x10000 : 0);
        b->timer[n][8] = 0;
        aicSetIrq(b, AIC_TIMER0 + (int)n, 0);
        return v;
    }
    return b->timer[n][reg];
}

static void timerWrite(A36 *b, uint32_t offset, uint32_t value)
{
    uint32_t n = offset / 0x40, reg = (offset % 0x40) / 4;

    if (trace >= 2)
        say("timer %u register %u = %08x", n, reg, value);
    if (n >= 3)
    {
        if (offset == 0xc0 && (value & 1))
            for (int i = 0; i < 3; i++)
                timerSchedule(b, i);
        return;
    }
    switch (reg)
    {
    case 0:
        if (value & 1)
            b->timerEnabled[n] = 1;
        if (value & 2)
            b->timerEnabled[n] = 0;
        timerSchedule(b, (int)n);
        break;
    case 9:
    case 10:
    {
        // (the line, the status and mask's: an edge only as it rises;
        // Vibraphone writes 0 there, its compare status still set)
        int was = (b->timer[n][8] & b->timer[n][11] & 0x10) != 0;
        if (reg == 9)
            b->timer[n][11] |= value;
        else
            b->timer[n][11] &= ~value;
        int now = (b->timer[n][8] & b->timer[n][11] & 0x10) != 0;
        if (now != was || !now)
            aicSetIrq(b, AIC_TIMER0 + (int)n, now);
        break;
    }
    case 4:
    case 8:
    case 11:
        break;
    default:
        b->timer[n][reg] = value;
        if (reg == 1 || reg == 7)
            timerSchedule(b, (int)n);
        break;
    }
}

// --- the firmware's console (its USARTs, the debug UART) ---

static void console(int port, uint32_t value)
{
    static char line[3][256];
    static int length[3];

    if (value == '\n' || length[port] == (int)sizeof(line[port]) - 1)
    {
        line[port][length[port]] = '\0';
        if (trace)
            say("console %d: %s", port, line[port]);
        length[port] = 0;
    }
    else if (value != '\r')
        line[port][length[port]++] = (char)value;
}

// --- the cabinet's STM32 (Speed Rider 2) ---

// Its USART's interrupt (AIC line 4 + USART, the firmware's fast one),
// edge triggered: taken when the USART starts asking for it. Each byte
// takes STM32_BYTE cycles (115200 baud would be 8700), and ends only out
// of the handler (FIQs masked): its last act clears the interrupt.
#define STM32_BYTE 1000
// (a game's own: igsGame.h's a36Stm32ByteCycles)
static uint32_t stm32Byte = STM32_BYTE;

static void stm32Interrupt(A36 *b)
{
    int line = igsStm32Interrupt(&b->stm32);

    if (line && !b->stm32Line)
        aicSetIrq(b, 3 + b->stm32Usart, 1);
    b->stm32Line = line;
}

static int fishBoard; // (igsGame.h's a36FishBoard, below)

static uint32_t stm32Access(A36 *b, uint32_t offset, uint32_t value, int write)
{
    uint32_t result = 0;

    pthread_mutex_lock(&b->lock);
    if (!write)
        result = igsStm32Read(&b->stm32, offset);
    else if (igsStm32Write(&b->stm32, offset, value) < 0)
        b->cpu.halted = 1;
    pthread_mutex_unlock(&b->lock);
    // unpaced (Panda Family), a byte moved or an interrupt enabled is the
    // next edge; Vibraphone's FPGA, its FIQ handler clearing the line as it
    // leaves: any edge once out of it (the board's loop)
    if (!b->stm32.paced && (write ? offset == 0x1c || offset == 0x08 : offset == 0x18))
        b->stm32Line = 0;
    if (fishBoard == 10 && (b->cpu.cpsr & 0x40))
    {
        b->stm32Line = 0; // (raised once out of the handler, which clears it)
        if (trace >= 3)
            say("USART%d %s %02x %08x at %08x (FIQ)", b->stm32Usart - 1, write ? "write" : "read", offset,
                write ? value : result, b->cpu.r[15]);
        return result;
    }
    stm32Interrupt(b);
    static int shown;
    if (trace >= 3 && shown < 200)
    {
        shown++;
        say("USART%d %s %02x %08x at %08x", b->stm32Usart - 1, write ? "write" : "read", offset, write ? value : result,
            b->cpu.r[15]);
    }
    return result;
}

// --- the board's memory ---

// the RAM at 0x20000000 when more than RAM_SIZE (igsGame.h's a36RamSize)
static uint32_t ramSize, extSramSize;

// the board's clock kept to the wall clock when behind (igsGame.h's a36CatchUp)
static int catchUp;

// the E2100's DIP switches (igsGame.h's a36Dips)
static int e2100Dips;
static uint8_t dips;

static uint32_t boardRead(Arm7 *cpu, uint32_t address, int size)
{
    A36 *b = cpu->board;

    (void)size;
    if (address >= 0xfffff000 && address < 0xfffff200)
        return aicRead(b, address & 0xffc);
    if (address >= 0xfffa0000 && address < 0xfffa0100)
        return timerRead(b, address & 0xfc);
    if (plxBoard && (address == 0x03660000 || address == 0x03680000))
        return plxIn[address == 0x03680000];
    if (externalVectors && (address & ~4u) == 0x40000100)
        return plxIn[(address >> 2) & 1];
    if (externalVectors && address >= 0x40000000 && address < 0x40000100)
        return a2pRegisters[(address >> 2) & 63];
    if (plxBoard && address == 0x03400000)
        return plxMatrix();
    // (its copy routine, past the logo pages' table: unmapped, read as 0)
    if (plxBoard && cpu->r[15] >= 0x30080200 && cpu->r[15] < 0x30080420)
        return 0;
    if ((address & ~3u) == 0x60000000)
        return b->owner;
    if (e2100Dips && address == 0x03900000)
        return ~(uint32_t)dips; // the DIP switches, active low
    if (address == 0x60000042 || address == 0x60000044)
        return 0; // Speed Rider 2: read at its start, not used
    if (address == 0xfffffa08)
        return 4; // decryption on
    if (address == 0xfffffa0c)
        return 0x180;
    if (address >= 0xfffff400 && address < 0xfffff500)
    {
        static int shown;
        static unsigned counts[64];
        static uint64_t nextShow;
        if (envOnce("IGS_GPIO_TRACE"))
        {
            counts[(address & 0xff) >> 2]++;
            if (shown++ < 50)
                say("GPIO read %08x at %08x", address, cpu->r[15]);
            if (nowNs() > nextShow)
            {
                nextShow = nowNs() + 5000000000ull;
                for (int i = 0; i < 64; i++)
                    if (counts[i])
                        say("GPIO reads of %08x: %u", 0xfffff400 + i * 4, counts[i]);
            }
        }
        // the 2008 cabinets': port 0's output, read back
        if (plxBoard && address == 0xfffff438)
            return plxPort0;
        return 0; // GPIO
    }
    if (b->stm32Usart && (address & ~0xffu) == 0xfffa0000 + b->stm32Usart * 0x4000u)
        return stm32Access(b, address & 0xff, 0, 0);
    if (address == 0xfffff214 || address == 0xfffa4014 || address == 0xfffa8014)
        return 0x202; // the USARTs, the debug UART: ready to send
    if ((address & 0xffffbfe0) == 0xfffa0000 && (address & 0xc000))
        return 0; // the USARTs' other registers
    unknownAccess(address, "read", 0);
    return 0;
}

static void boardWrite(Arm7 *cpu, uint32_t address, uint32_t value, int size)
{
    A36 *b = cpu->board;

    (void)size;
    if (externalVectors && address >= 0x40000000 && address < 0x40000100)
    {
        a2pRegisters[(address >> 2) & 63] = value;
        if (((address >> 2) & 63) == 0x1e)
            boardMessage = 1; // (its last write for a message)
        if (trace >= 2)
            say("register %u = %08x", (address >> 2) & 63, value);
        return;
    }
    if (externalVectors && (address & ~4u) == 0x40000100)
    {
        plxOut[(address >> 2) & 1] = value;
        plxPortsPublish(b->bar[1]);
        if (trace >= 2 && (address & 4))
            say("reply %08x %08x", plxOut[0], plxOut[1]);
        return;
    }
    if (plxBoard)
        switch (address)
        {
        case 0x03600000: // the reply's words
        case 0x03620000:
            plxOut[address == 0x03620000] = value;
            return;
        case 0x03640000: // ready for the PC
            plxPortsPublish(b->bar[1]);
            if (trace >= 2)
                say("reply %08x %08x", plxOut[0], plxOut[1]);
            return;
        case 0x036a0000: // the PC's interrupt acknowledged
        case 0x50000000: // a latch
            return;
        case 0xfffff430: // GPIO port 0's outputs set, cleared
            plxPort0 |= value & 0xffff;
            return;
        case 0xfffff434:
            plxPort0 &= ~value;
            return;
        case 0x60000000: // the lamps' latch (the matrix's strobe beside)
            return;
        }
    if (address >= 0xfffff000 && address < 0xfffff200)
    {
        aicWrite(b, address & 0xffc, value);
        return;
    }
    if (address >= 0xfffa0000 && address < 0xfffa0100)
    {
        timerWrite(b, address & 0xfc, value);
        return;
    }
    if ((address & ~3u) == 0x60000000)
    {
        b->owner = value;
        return;
    }
    if ((address & ~3u) == 0x60000008)
        return; // Speed Rider 2: around its STM32's packets (a transceiver's direction?)
    if ((address & ~3u) == 0x60000004)
    {
        if ((value & 1) && externalVectors)
        {
            // (Vibraphone's command answered: the game waits on its
            // sequence number, plus one, in the ports' first byte)
            if (boardMessage)
            {
                // (a coin: its report's switch 15 (the game's coin, counted
                // at each report while set) in one, a report between two)
                uint32_t *ram = (uint32_t *)b->bar[0];
                static int coinGap;
                if (ram[0] == 1 && ram[1] == 0x28)
                {
                    if (!coinGap && b->stm32.vibraphoneCoins > 0)
                    {
                        ram[2] |= 0x8000;
                        b->stm32.vibraphoneCoins--;
                        coinGap = 1;
                    }
                    else
                        coinGap = 0;
                }
                if (trace >= 2)
                {
                    say("message %08x %08x: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x", ram[0], ram[1],
                        ram[2], ram[3], ram[4], ram[5], ram[6], ram[7], ram[8], ram[9], ram[10], ram[11]);
                }
                a2pCipher(&boardStream, b->bar[0], 1);
                boardMessage = 0;
            }
            plxOut[0] = (plxOut[0] & ~0xffu) | ((plxIn[0] + 1) & 0xff);
            plxPortsPublish(b->bar[1]);
            boardAnswers++;
            if (trace >= 2)
                say("answer %08x %08x", plxOut[0], plxOut[1]);
        }
        if (value & 1)
        {
            if (trace)
            {
                uint32_t out = arm7Read32(cpu, 0x0200677c), count = arm7Read32(cpu, 0x02000008);
                uint32_t *window = (uint32_t *)b->bar[0];
                say("interrupt to the PC: function %u command %u count %u in %05x out %05x (game %05x) data %08x %08x %08x %08x",
                    arm7Read32(cpu, 0x02000000), arm7Read32(cpu, 0x02000004), count, arm7Read32(cpu, 0x02000030), out,
                    trace >= 2 && sd3 ? *(volatile uint32_t *)0x09755338 : 0, window[out - count], window[out - count + 1],
                    window[out - count + 2], window[out - count + 3]);
            }
            pthread_mutex_lock(&b->lock);
            b->boardInterrupt = 1;
            pthread_mutex_unlock(&b->lock);
        }
        return;
    }
    if (b->stm32Usart && (address & ~0xffu) == 0xfffa0000 + b->stm32Usart * 0x4000u)
    {
        stm32Access(b, address & 0xff, value, 1);
        return;
    }
    if (address == 0xfffff21c || address == 0xfffa401c || address == 0xfffa801c)
    {
        console(address == 0xfffff21c ? 2 : (address >> 15) & 1, value);
        return;
    }
    if ((address & 0xffff3e00) == 0xfffa0000 && (address & 0xc000))
    {
        static int shown;
        if (envOnce("IGS_GPIO_TRACE") && (address & 0x8000) && shown++ < 400)
            say("USART1 write %03x %08x at %08x", address & 0x1ff, value, cpu->r[15]);
        return; // the USARTs' set-up
    }
    if (address >= 0xffffec00) // memory controller, bus matrix, UART, GPIO, reset, RTT, watchdog
        return;
    unknownAccess(address, "write", value);
}

uint32_t igsA36ExtSram(uint32_t address)
{
    uint32_t value = 0;
    if (board && address >= 0x50000000 && address + 4 <= 0x50000000 + EXT_SRAM_SIZE)
        memcpy(&value, board->extSram + (address - 0x50000000), 4);
    return value;
}

unsigned igsA36Rom32(unsigned address)
{
    return board && address >= 0x10000000 && address < 0x10200000 ? arm7Read32(&board->cpu, address) : 0;
}

// --- the internal ROM's services ---

// Speed Rider 2's and Speed Driver 4's firmware call the internal ROM through a table of seven
// functions in SRAM (romServices), which the internal ROM fills at boot:
// each is here an address in our internal ROM, below 0x4000, where the CPU
// calls romService instead. Their arguments and result go through the
// firmware's own wrappers (0x10004f8c); 4 divides the clock by the baud
// rate, 1 hands the data window over (0 the board, 1 the PC), 0
// interrupts the PC (A2P_Comm_iSendInterrupt), 2 a random number
// (Percussion Master 3). The others are not seen called.
#define SERVICE_BASE 0x100
#define SERVICES 7

static uint32_t romServices;


// (igsGame.h's a36ExternalVectors: no internal ROM, the vectors the
// firmware's)
static void vectorService(Arm7 *cpu, uint32_t address)
{
    if (address < 0x20)
    {
        cpu->r[15] = 0x10000000 + address;
        return;
    }
    log_error("IGS A36: the firmware ran into the internal ROM at %08x (from %08x)", address, cpu->r[14]);
    cpu->halted = 1;
}

static void romService(Arm7 *cpu, uint32_t address)
{
    A36 *b = cpu->board;
    uint32_t n = (address - SERVICE_BASE) / 4;

    if (address < 0x20)
    {
        // the vectors (an IRQ's too): the external ROM's
        cpu->r[15] = 0x10000000 + address;
        return;
    }
    if (trace >= 3)
        say("service %u (%08x %08x) from %08x", n, cpu->r[0], cpu->r[1], cpu->r[14]);
    switch (address < SERVICE_BASE || (address & 3) ? SERVICES : n)
    {
    case 0:
        if (trace)
            say("interrupt to the PC (service 0, from %08x)", cpu->r[14]);
        pthread_mutex_lock(&b->lock);
        b->boardInterrupt = 1;
        pthread_mutex_unlock(&b->lock);
        cpu->r[0] = 0;
        break;
    case 1:
        b->owner = cpu->r[0];
        break;
    case 3:
        cpu->r[0] = cpu->r[1] ? cpu->r[0] % cpu->r[1] : 0;
        break;
    case 4:
        cpu->r[0] = cpu->r[1] ? cpu->r[0] / cpu->r[1] : 0;
        break;
    case 2:
    {
        // a random number (Percussion Master 3's firmware: its packets' keys
        // and fillers)
        static uint32_t seed = 0x2545f491;
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        cpu->r[0] = seed;
        break;
    }
    case 5: case 6:
        say("service %u (%08x %08x) from %08x: not known, ignored", n, cpu->r[0], cpu->r[1], cpu->r[14]);
        cpu->r[0] = 0;
        break;
    default:
        log_error("IGS A36: the internal ROM at %08x, from %08x", address, cpu->r[14]);
        cpu->halted = 1;
        return;
    }
    cpu->r[15] = cpu->r[14] & ~1u;
    cpu->cpsr = (cpu->cpsr & ~0x20u) | ((cpu->r[14] & 1) ? 0x20 : 0);
}

// --- Rock Fever 5's internal ROM ---

// Rock Fever 5's firmware calls its internal ROM (not in the package, unlike
// Percussion Master 2008's) at entry points of its own: here. The firmware
// starts at 0x10000000 (its table of entries: 0 main, 1 the timer's tick,
// 7 the PC's command, 8 a USART's) in supervisor mode, IRQs on, the
// internal ROM's stacks set. Its interrupts: the AIC's vectors are internal
// ROM handlers (0x9e8 the PC, 0xab4 timer 0, 0xce0/0xd38 USART0/1), which
// call the entries in IRQ mode; their returns come back to RF5_IRQ_RETURN.
// The USARTs serve only the factory test (the drums and guitars are a
// switch matrix, as Percussion Master 2008's).
#define RF5_IRQ_RETURN 0x3f00
#define RF5_HALT 0x3f10


static void rf5Interrupt(Arm7 *cpu, A36 *b)
{
    uint32_t vector = aicVector(b), line = b->aic.status, entry, sp = cpu->r[13] - 32;

    switch (vector)
    {
    case 0x9e8: // the PC's doorbell (its command words latched)
        aicSetIrq(b, AIC_PLX_PC, 0);
        entry = 0x10000054;
        break;
    case 0xc54: // Panda Family's: the PC's doorbell (polled by the firmware)
        aicSetIrq(b, AIC_PLX_PC, 0);
        aicWrite(b, 0x130, 0);
        arm7ExceptionReturn(cpu, cpu->r[14] - 4);
        return;
    case 0xab4: // timer 0's tick
    case 0xc74: // (Panda Family's)
        timerRead(b, 0x20);
        entry = 0x1000000c;
        break;
    case 0xce0:
    case 0xd38:
        entry = 0x10000060;
        break;
    case 0xe34: // Panda Family's USARTs (its I/O board on USART0, line 4)
        entry = 0x10000054;
        break;
    default:
        if (trace)
            say("rf5: interrupt vector %08x (line %u)", vector, line);
        aicWrite(b, 0x130, 0);
        arm7ExceptionReturn(cpu, cpu->r[14] - 4);
        return;
    }
    // push {r0-r3, r12, lr} and the line
    uint32_t saved[8] = {cpu->r[0], cpu->r[1], cpu->r[2], cpu->r[3], cpu->r[12], cpu->r[14], line, 0};
    for (int i = 0; i < 8; i++)
        arm7Write32(cpu, sp + i * 4, saved[i]);
    cpu->r[13] = sp;
    cpu->r[0] = vector == 0xd38 || (vector == 0xe34 && line != 4);
    cpu->r[14] = RF5_IRQ_RETURN;
    cpu->r[15] = entry;
}

static void rf5Service(Arm7 *cpu, uint32_t address)
{
    A36 *b = cpu->board;
    uint32_t r0 = cpu->r[0], r1 = cpu->r[1], r2 = cpu->r[2];

    if (trace >= 3 && address != 0x18 && address != RF5_IRQ_RETURN)
        say("rf5 service %04x (%08x %08x %08x) from %08x", address, r0, r1, r2, cpu->r[14]);
    if (rf5Services == PANDA_SERVICES)
    {
        // Panda Family's internal ROM: the same services at its own
        // addresses, and a few of its own
        switch (address)
        {
        case 0x260: address = 0x248; break; // register an interrupt
        case 0x1c8: address = 0x1b0; break; // enable an interrupt
        case 0x14d4: address = 0x18c0; break; // start a timer
        case 0x300: address = 0x2f8; break; // the PC's command words
        case 0x374: address = 0x36c; break; // the reply's words, ready
        case 0x124c: address = 0x39c; break; // a GPIO port's pins
        case 0x1210: // a GPIO port written: port, 0, value
            address = 0x3ec;
            r1 = r2;
            break;
        case 0xf50: // a division
            cpu->r[0] = r1 ? r0 / r1 : 0;
            address = 0xdb0;
            break;
        case 0x10d0: // words copied: destination, source, count
            for (uint32_t i = 0; i < r2 && i < 0x10000; i++)
                arm7Write32(cpu, r0 + i * 4, arm7Read32(cpu, r1 + i * 4));
            if (r0 == PANDA_SETTINGS && pandaSettingsPath[0])
            {
                // the game's settings saved: the battery's SRAM, here a file
                pandaNvSave(b->sram + (PANDA_SETTINGS - 0x02000000));
            }
            address = 0xdb0;
            break;
        case 0x10f8: // words filled: destination, value, count
            for (uint32_t i = 0; i < r2 && i < 0x10000; i++)
                arm7Write32(cpu, r0 + i * 4, r1);
            address = 0xdb0;
            break;
        case 0x15d4: // the firmware's assertion
            log_error("IGS A36: Panda Family's firmware failed (%u) at %08x", r0, cpu->r[14]);
            cpu->halted = 1;
            return;
        case 0x2ac: case 0x131c: case 0x16d8: case 0x1680: case 0x16ac: case 0x594: case 0x35c:
        case 0x1594: case 0x15bc: case 0x181c: case 0x21c4:
            // the window's owner, the LEDs, the USARTs' lines, the
            // link's set-up: nothing here
            if (trace >= 2)
                say("panda service %04x (%08x %08x %08x) from %08x", address, r0, r1, r2, cpu->r[14]);
            address = 0xdb0;
            break;
        case 0x18: case RF5_IRQ_RETURN: case RF5_HALT:
            break;
        default:
            if (address >= 0x20)
                address |= 0x10000; // not known
            break;
        }
    }
    switch (address)
    {
    case 0x18:
        rf5Interrupt(cpu, b);
        return;
    case RF5_IRQ_RETURN:
    {
        uint32_t sp = cpu->r[13], saved[8];
        for (int i = 0; i < 8; i++)
            saved[i] = arm7Read32(cpu, sp + i * 4);
        aicWrite(b, 0x130, 0); // EOICR
        cpu->r[0] = saved[0];
        cpu->r[1] = saved[1];
        cpu->r[2] = saved[2];
        cpu->r[3] = saved[3];
        cpu->r[12] = saved[4];
        cpu->r[14] = saved[5];
        cpu->r[13] = sp + 32;
        arm7ExceptionReturn(cpu, saved[5] - 4);
        return;
    }
    case 0x248: // register an interrupt: SMR, SVR
        if (r0 < 32)
        {
            aicWrite(b, r0 * 4, r1);
            aicWrite(b, 0x80 + r0 * 4, r2);
        }
        break;
    case 0x1b0: // enable an interrupt
        if (r0 < 32)
            aicWrite(b, 0x120, 1u << r0);
        break;
    case 0x18c0: // start a timer: channel, RC, clock selection; its RC compare interrupt
        if (r0 < 3)
        {
            timerWrite(b, r0 * 0x40 + 0x04, r2 | 0x4000);
            timerWrite(b, r0 * 0x40 + 0x1c, r1);
            timerWrite(b, r0 * 0x40 + 0x28, ~0x10u);
            timerWrite(b, r0 * 0x40 + 0x24, 0x10);
            timerWrite(b, r0 * 0x40, 5);
        }
        break;
    case 0x2f8: // the PC's command words
        arm7Write32(cpu, r0, boardRead(cpu, 0x03660000, 4));
        arm7Write32(cpu, r0 + 4, boardRead(cpu, 0x03680000, 4));
        break;
    case 0x36c: // the reply's words, then ready
        boardWrite(cpu, 0x03600000, arm7Read32(cpu, r0), 4);
        boardWrite(cpu, 0x03620000, arm7Read32(cpu, r0 + 4), 4);
        /* fall through */
    case 0x350: // the reply ready for the PC
        boardWrite(cpu, 0x03640000, 0xffffffff, 4);
        break;
    case 0x39c: // a GPIO port's outputs
        cpu->r[0] = r0 == 0 ? boardRead(cpu, 0xfffff438, 4) : 0;
        break;
    case 0x3ec: // a GPIO port written
        if (r0 == 0)
        {
            boardWrite(cpu, 0xfffff430, r1 & 0xffff, 4);
            boardWrite(cpu, 0xfffff434, ~r1 & 0xffff, 4);
        }
        break;
    case 0xdb0: // the debug LEDs blinked
        break;
    case 0x2038: // a USART's interrupt
    case 0x1974: case 0x1ef0: case 0x1f4c: case 0x19d8: case 0x1b90: case 0x1b18: case 0x1e6c:
        break;
    case 0x1a68: case 0x1ed4: // the factory test's USART loop: nothing received
        cpu->r[0] = 0;
        break;
    case RF5_HALT:
        log_error("IGS A36: Rock Fever 5's firmware returned");
        cpu->halted = 1;
        return;
    default:
        if (address < 0x20)
            log_error("IGS A36: exception %02x at %08x", address, cpu->r[14]);
        else
            log_error("IGS A36: unknown internal ROM service %04x from %08x", address, cpu->r[14]);
        cpu->halted = 1;
        return;
    }
    cpu->r[15] = cpu->r[14] & ~1u;
    cpu->cpsr = (cpu->cpsr & ~0x20u) | ((cpu->r[14] & 1) ? 0x20 : 0);
}

// --- the board's thread ---

static uint64_t wallCycles(A36 *b)
{
    return (uint64_t)((double)(nowNs() - b->wallStart) * (A36_CLOCK / 1e9));
}

static uint64_t nextTimer(A36 *b, uint64_t limit)
{
    for (int n = 0; n < 3; n++)
        if (b->timerNext[n] && b->timerNext[n] < limit)
            limit = b->timerNext[n];
    return limit;
}

static int idle(A36 *b)
{
    uint32_t pc = b->cpu.r[15];
    return b->idleFrom && pc >= b->idleFrom && pc <= b->idleTo && !b->cpu.irq;
}

static void *boardThread(void *arg)
{
    A36 *b = arg;
    Arm7 *cpu = &b->cpu;

    uint64_t nextReport = 0;

    b->wallStart = nowNs();
    while (b->running && !cpu->halted)
    {
        uint64_t wall = wallCycles(b), end;

        if (trace >= 2 && cpu->cycles >= nextReport)
        {
            nextReport = cpu->cycles + A36_CLOCK;
            say("pc %08x cpsr %08x irq %d aic enabled %08x pending %08x level %d smr12 %08x svr12 %08x smr7 %08x svr7 %08x",
                cpu->r[15], cpu->cpsr, cpu->irq, b->aic.enabled, b->aic.pending, b->aic.levelIndex, b->aic.smr[12],
                b->aic.svr[12], b->aic.smr[7], b->aic.svr[7]);
            if (b->stm32Usart)
                say("  USART%d: line %d smr %08x, csr %08x imr %08x", b->stm32Usart - 1, 3 + b->stm32Usart,
                    b->aic.smr[3 + b->stm32Usart], igsStm32Read(&b->stm32, 0x14), b->stm32.mask);
            if (trace >= 3)
            {
                // the callers, through the firmware's APCS frames (fp: the
                // saved pc; fp - 4 the return address, fp - 12 the caller's fp)
                char chain[160];
                size_t n = 0;
                uint32_t fp = cpu->r[11];
                for (int i = 0; i < 8 && fp >= 0x02000000 && n < sizeof(chain) - 12; i++)
                {
                    n += (size_t)snprintf(chain + n, sizeof(chain) - n, " %08x", arm7Read32(cpu, fp - 4));
                    fp = arm7Read32(cpu, fp - 12);
                }
                chain[n] = '\0';
                say("  callers:%s; r0-r3 %08x %08x %08x %08x sp %08x", chain, cpu->r[0], cpu->r[1], cpu->r[2], cpu->r[3],
                    cpu->r[13]);
            }
        }

        // IGS_WATCH=address,... (debugging): those external SRAM words shown
        // when they change, with the time (CLOCK_REALTIME)
        if (getenv("IGS_WATCH"))
        {
            static uint32_t watched[16], last[16];
            static int count = -1;
            if (count < 0)
            {
                count = 0;
                for (const char *p = getenv("IGS_WATCH"); *p && count < 16;)
                {
                    char *end;
                    watched[count++] = (uint32_t)strtoul(p, &end, 0);
                    p = *end == ',' ? end + 1 : end;
                    if (end == p && *p != ',')
                        break;
                }
            }
            for (int i = 0; i < count; i++)
            {
                uint32_t value = igsA36ExtSram(watched[i]);
                if (value != last[i])
                {
                    struct timespec wall;
                    clock_gettime(CLOCK_REALTIME, &wall);
                    printf("IGS: watch %08x %u -> %u (%.2f)\n", watched[i], last[i], value,
                           wall.tv_sec + wall.tv_nsec / 1e9);
                    last[i] = value;
                }
            }
        }

        // IGS_RAMDUMP=path (debugging): the board's RAM, SRAM and external SRAM written
        // to path.<n> every 5 s
        if (envOnce("IGS_RAMDUMP"))
        {
            static uint64_t nextDump;
            static int dumps;
            if (nowNs() > nextDump)
            {
                char name[PATH_MAX];
                nextDump = nowNs() + 5000000000ull;
                snprintf(name, sizeof(name), "%s.%d", envOnce("IGS_RAMDUMP"), dumps++);
                FILE *f = fopen(name, "wb");
                if (f)
                {
                    fwrite(b->ram, 1, sizeof(b->ram), f);
                    fwrite(b->sram, 1, sizeof(b->sram), f);
                    fwrite(b->extSram, 1, sizeof(b->extSram), f);
                    fclose(f);
                }
            }
        }

        pthread_mutex_lock(&b->lock);
        if (b->pcInterrupt)
        {
            b->pcInterrupt = 0;
            pthread_mutex_unlock(&b->lock);
            if (trace)
            {
                uint32_t *regs = (uint32_t *)b->bar[1];
                say("interrupt from the PC: %08x %08x %08x %08x %08x %08x", regs[0], regs[1], regs[2], regs[3], regs[4],
                    regs[5]);
            }
            aicSetIrq(b, plxBoard && !externalVectors ? AIC_PLX_PC : AIC_PC, 1); // (Vibraphone's: its own line 12)
        }
        else if (catchUp && wall > cpu->cycles + A36_SLICE && !(b->stm32Usart && igsStm32Busy(&b->stm32)))
        {
            // behind the clock (a firmware that only polls, with no idle
            // loop of its own: Ocean Party's): its time passes at once
            pthread_mutex_unlock(&b->lock);
            cpu->cycles = wall;
        }
        else if (cpu->cycles > wall || idle(b))
        {
            // ahead of the clock, or idle: wait for it, the next timer or
            // the PC's interrupt
            uint64_t until = cpu->cycles > wall ? cpu->cycles : nextTimer(b, wall + A36_SLICE);
            uint64_t ns = (uint64_t)((double)(until > wall ? until - wall : 0) * (1e9 / A36_CLOCK));
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            // (no 64-bit division in the loader: libgcc is not linked)
            {
                double t = (double)ts.tv_nsec + (double)ns;
                time_t seconds = (time_t)(t / 1e9);
                ts.tv_sec += seconds;
                ts.tv_nsec = (long)(t - (double)seconds * 1e9);
            }
            if (ns > 1000)
                pthread_cond_timedwait(&b->wake, &b->lock, &ts);
            pthread_mutex_unlock(&b->lock);
            if (idle(b) && !b->pcInterrupt)
            {
                // idle time passes at once, but not over an STM32 exchange
                // (its bytes paced by steps, its timeout a timer): behind
                // the clock (a slow host), the jump would time it out
                uint64_t now = wallCycles(b);
                if (now > cpu->cycles && !(b->stm32Usart && igsStm32Busy(&b->stm32)))
                    cpu->cycles = now;
            }
        }
        else
            pthread_mutex_unlock(&b->lock);

        end = cpu->cycles + A36_SLICE;
        while (cpu->cycles < end && !cpu->halted)
        {
            uint64_t stop = nextTimer(b, end);
            if (b->stm32Usart && stop > cpu->cycles + stm32Byte)
                stop = cpu->cycles + stm32Byte;
            // in short steps, so the idle loop is seen soon after it starts
            if (b->idleFrom && stop > cpu->cycles + A36_IDLE_STEP)
                stop = cpu->cycles + A36_IDLE_STEP;
            arm7Run(cpu, stop);
            if (b->stm32Usart)
            {
                pthread_mutex_lock(&b->lock);
                if (!(cpu->cpsr & 0x40))
                    igsStm32Tick(&b->stm32);
                pthread_mutex_unlock(&b->lock);
                // (Vibraphone's FPGA: its edge out of the FIQ handler)
                if (fishBoard != 10 || !(cpu->cpsr & 0x40))
                    stm32Interrupt(b);
            }
            for (int n = 0; n < 3; n++)
                if (b->timerNext[n] && cpu->cycles >= b->timerNext[n])
                    timerExpired(b, n);
            if (idle(b))
                break;
        }
    }
    if (cpu->halted)
        log_error("IGS A36: the board stopped");
    return NULL;
}

static int stm32Usart;
static uint16_t stm32Pots[4][3];
static int stm32Throttle;
static int fishBoard;

// The E2200: the board runs from the start, the PC's commands passed on
// from the upload on
static int announce;
// the upload's header (igsGame.h's a36Project)
static const char *project, *projectArea;
static uint16_t projectVersion;

// the external ROM's size (ROM_SIZE at least), the internal ROM's path
// The IGS036's external ROM encryption, undone: each 16-bit word (its index
// the address) rotated by an amount the address chooses, its bits swapped,
// then XORed with bits of the game's 256-byte key, each bit of the word
// taking its key bit only when its address trigger matches (otherwise a
// fixed bit).

#define B(x, n) (((x) >> (n)) & 1)

// the rotation's conditions, of the address (a): 0, 1, bit 3, its
// complement, bit 4, its complement, bit 7, its complement, 3 ^ 7, its
// complement, 4 ^ 7, its complement, !(3 | 4), 3 | !4
enum { C0, C1, B3, N3, B4, N4, B7, N7, X37, XN37, X47, XN47, NOR34, IMPL43 };

static int igs036Condition(int c, uint32_t a)
{
    switch (c)
    {
    case C0: return 0;
    case C1: return 1;
    case B3: return B(a, 3);
    case N3: return B(a, 3) ^ 1;
    case B4: return B(a, 4);
    case N4: return B(a, 4) ^ 1;
    case B7: return B(a, 7);
    case N7: return B(a, 7) ^ 1;
    case X37: return B(a, 3) ^ B(a, 7);
    case XN37: return B(a, 3) ^ B(a, 7) ^ 1;
    case X47: return B(a, 4) ^ B(a, 7);
    case XN47: return B(a, 4) ^ B(a, 7) ^ 1;
    case NOR34: return (B(a, 3) | B(a, 4)) ^ 1;
    default: return B(a, 3) | (B(a, 4) ^ 1);
    }
}

static const uint8_t igs036Enabling[16][4] = {
    {B3, N3, B3, N3}, {B3, N3, B3, N3}, {B4, B4, B4, B4}, {B4, N4, B4, N4},
    {B3, B3, B3, B3}, {NOR34, B7, B7, C0}, {C0, C1, C0, C1},
    {IMPL43, X37, XN37, N3}, {B3, B3, N3, N3}, {B4, B4, N4, N4},
    {C0, C0, C0, C0}, {NOR34, B7, N7, C1}, {B3, N3, B3, N3},
    {C0, C1, C1, C0}, {B4, N4, B4, N4}, {C0, C0, C0, C0},
};
static const uint8_t igs036Direction[4][8] = {
    {B3, X37, XN37, N3, B3, X37, XN37, N3},
    {C0, N7, N7, C0, C0, N7, N7, C0},
    {B4, X47, XN47, N4, B4, X47, XN47, N4},
    {B3, N7, B7, C0, C1, N7, B7, C0},
};
static const uint32_t igs036Triggers[16][2] = {
    {0x000101, 0x000001}, {0x000802, 0x000800}, {0x000204, 0x000004}, {0x000408, 0x000408},
    {0x010010, 0x000010}, {0x020020, 0x000020}, {0x040040, 0x000040}, {0x080080, 0x080080},
    {0x100100, 0x000100}, {0x200200, 0x200000}, {0x400400, 0x400000}, {0x800801, 0x000001},
    {0x001004, 0x001000}, {0x002010, 0x002000}, {0x004040, 0x000040}, {0x008100, 0x008100},
};
static const uint8_t igs036Swap[16] = {10, 9, 8, 7, 0, 15, 6, 5, 14, 13, 4, 3, 12, 11, 2, 1};
static const uint8_t igs036Groups[4][4] = {{15, 11, 7, 5}, {14, 9, 3, 2}, {13, 10, 6, 1}, {12, 8, 4, 0}};
#define IGS036_FIXED 0x1a3a

static int igs036Enabled(uint32_t a, const uint8_t *group)
{
    for (int i = 0; i < 4; i++)
        if (B(a, 8 + group[i]))
        {
            uint32_t aux = a ^ (0x1b * B(a, 2));
            return igs036Condition(igs036Enabling[group[i]][aux & 3], aux);
        }
    return 0;
}

static int igs036Sign(uint32_t a, const uint8_t *group)
{
    return igs036Condition(igs036Direction[group[0] & 3][a & 7], a) * 2 - 1;
}

static int igs036Rotation(uint32_t a)
{
    int e0 = igs036Enabled(a, igs036Groups[0]);
    int rot = e0 * igs036Sign(a, igs036Groups[0]) * 9;
    for (int g = 1; g < 4; g++)
        rot += (e0 ^ igs036Enabled(a, igs036Groups[g])) * igs036Sign(a, igs036Groups[g]) * (1 << (g - 1));
    int s0 = B(a, 0) * 2 - 1;
    int r2 = 4 * B(a, 0) + B(a, 4) * s0 + 4 * B(a, 3) * s0;
    r2 *= (B(a, 7) | (B(a, 0) ^ B(a, 1) ^ 1)) * 2 - 1;
    r2 += 2 * ((B(a, 0) ^ B(a, 1)) & (B(a, 7) ^ 1));
    return (rot + r2) & 0xf;
}

static void igs036Decrypt(uint8_t *rom, uint32_t size, const uint8_t *key)
{
    for (uint32_t a = 0; a < size / 2; a++)
    {
        uint32_t w = rom[a * 2] | rom[a * 2 + 1] << 8, rot = (uint32_t)igs036Rotation(a), out = 0;
        w = ((w << rot) | (w >> ((16 - rot) & 15))) & 0xffff;
        for (int k = 0; k < 16; k++)
            out |= B(w, igs036Swap[k]) << (15 - k);
        for (int i = 0; i < 16; i++)
            out ^= ((a & igs036Triggers[i][0]) == igs036Triggers[i][1] ? B(key[a & 0xff], i & 7) : B(IGS036_FIXED, i)) << i;
        rom[a * 2] = (uint8_t)out;
        rom[a * 2 + 1] = (uint8_t)(out >> 8);
    }
}
#undef B

static uint32_t romSize = ROM_SIZE;
static const uint8_t *romKey, *romFpgaMask;
static uint32_t romOffset;
static char internalRomPath[PATH_MAX];

static int a36Start(const char *romPath, uint32_t idleFrom, uint32_t idleTo)
{
    FILE *f = fopen(romPath, "rb");
    A36 *b;

    if (!f)
    {
        log_error("IGS A36: cannot open the board's ROM %s", romPath);
        return -1;
    }
    b = calloc(1, sizeof(*b));
    // (the 2008 cabinets' firmware: 8 MiB)
    fseek(f, 0, SEEK_END);
    long length = ftell(f);
    fseek(f, 0, SEEK_SET);
    romSize = length > ROM_SIZE && !romOffset ? (uint32_t)length : ROM_SIZE;
    b->rom = calloc(1, romSize);
    fseek(f, (long)romOffset, SEEK_SET);
    if (fread(b->rom, 1, romSize, f) != romSize && romOffset)
        log_error("IGS A36: %s has no firmware at %#x", romPath, romOffset);
    fclose(f);
    if (romFpgaMask)
    {
        // the FPGA's cipher, as the upload goes through it
        static pthread_once_t once = PTHREAD_ONCE_INIT;
        pthread_once(&once, cipherPermInit);
        for (uint32_t at = 0; at + 16 <= romSize; at += 16)
        {
            uint8_t block[16] = {0};
            for (int i = 0; i < 128; i++)
                if (b->rom[at + (uint32_t)(i >> 3)] >> (i & 7) & 1)
                    block[cipherPerm[i] >> 3] |= (uint8_t)(1 << (cipherPerm[i] & 7));
            for (int i = 0; i < 16; i++)
                b->rom[at + (uint32_t)i] = block[i] ^ romFpgaMask[i];
        }
    }
    if (romKey)
        igs036Decrypt(b->rom, romSize, romKey);
    for (int i = 0; i < 2; i++)
#ifdef _WIN32
        b->bar[i] = VirtualAlloc(NULL, i ? BAR1_SIZE : BAR0_SIZE, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
#else
        b->bar[i] = mmap(NULL, i ? BAR1_SIZE : BAR0_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
#endif

    // The internal ROM's vectors: ldr pc, [pc, #0x18] to the external
    // ROM's (its own vector table at its start); or the dump's own.
    FILE *internal = internalRomPath[0] ? fopen(internalRomPath, "rb") : NULL;
    if (internalRomPath[0] && (!internal || fread(b->irom, 1, sizeof(b->irom), internal) != sizeof(b->irom)))
        log_error("IGS A36: cannot read the internal ROM %s", internalRomPath);
    if (internal)
        fclose(internal);
    for (uint32_t i = 0; i < 8 && !internal; i++)
    {
        uint32_t ldr = 0xe59ff018, target = 0x10000000 + i * 4;
        memcpy(b->irom + i * 4, &ldr, 4);
        memcpy(b->irom + 0x20 + i * 4, &target, 4);
    }

    b->cpu.board = b;
    b->cpu.read = boardRead;
    b->cpu.write = boardWrite;
    b->cpu.v5 = 1;
    b->cpu.cp15[0] = ARM946_ID;
    arm7Map(&b->cpu, 0x00000000, sizeof(b->irom), b->irom, 1);
    arm7Map(&b->cpu, 0x02000000, SRAM_SIZE, b->sram, 0);
    arm7Map(&b->cpu, 0x10000000, romSize, b->rom, 1);
    if (plxBoard)
    {
        // The 2008 cabinets' (as Speed Driver 2's): the ROM again at
        // 0x30000000, 16 MiB of RAM, the RAM the PC shares (its BAR2) at
        // 0x40000000.
        arm7Map(&b->cpu, 0x20000000, PLX_RAM_SIZE, calloc(1, PLX_RAM_SIZE), 0);
        if (externalVectors)
        {
            // (Vibraphone's: the shared RAM at 0x30000000, the PC's command
            // ports at 0x40000100 (boardRead, boardWrite))
            arm7Map(&b->cpu, 0x30000000, PLX_SHARED_SIZE, b->bar[0], 0);
        }
        else
        {
            arm7Map(&b->cpu, 0x30000000, romSize, b->rom, 1);
            arm7Map(&b->cpu, 0x40000000, PLX_SHARED_SIZE, b->bar[0], 0);
        }
    }
    else
    {
        arm7Map(&b->cpu, 0x30000000, BAR0_SIZE, b->bar[0], 0);
        arm7Map(&b->cpu, 0x40000000, BAR1_SIZE, b->bar[1], 0);
        if (extSramSize > EXT_SRAM_SIZE)
            arm7Map(&b->cpu, 0x50000000, extSramSize, calloc(1, extSramSize), 0);
        else
            arm7Map(&b->cpu, 0x50000000, EXT_SRAM_SIZE, b->extSram, 0);
        // (Hero of Robots' firmware: 16 MiB, its own)
        if (ramSize > RAM_SIZE)
            arm7Map(&b->cpu, 0x20000000, ramSize, calloc(1, ramSize), 0);
        else
            arm7Map(&b->cpu, 0x20000000, RAM_SIZE, b->ram, 0);
    }
    b->cpu.irqVector = 0x18;
    b->aic.fast = 1;
    b->aic.level[0] = -1;
    b->idleFrom = idleFrom;
    b->idleTo = idleTo;
    b->stm32Usart = stm32Usart;
    igsStm32Init(&b->stm32, "IGS A36", trace);
    b->stm32.fish = fishBoard;
    if (stm32Usart)
    {
        if (stm32Pots[0][2])
        {
            memcpy(b->stm32.pots, stm32Pots, sizeof(b->stm32.pots));
            b->stm32.throttle = stm32Throttle;
        }
        // the rider on the seat; edges paced for the firmware's fast
        // interrupt (not Panda Family's: its firmware runs with FIQs
        // masked, which stops the pace)
        b->stm32.rider = 1;
        b->stm32.paced = fishBoard != 9;
    }
    arm7Reset(&b->cpu, internal ? 0 : 0x10000000, 0xd3);
    if (rf5Services)
    {
        // what its internal ROM does before the firmware
        b->cpu.service = rf5Service;
        arm7Reset(&b->cpu, 0x10000000, 0x53);
        arm7SetStack(&b->cpu, 0x12, 0x2001fa00);
        arm7SetStack(&b->cpu, 0x11, 0x2001f800);
        arm7SetStack(&b->cpu, 0x17, 0x2001fc00);
        arm7SetStack(&b->cpu, 0x1b, 0x2001fe00);
        arm7SetStack(&b->cpu, 0x13, 0x2001f600);
        b->cpu.r[14] = RF5_HALT;
        if (rf5Services == PANDA_SERVICES)
        {
            // its settings as last saved, or a new board's: not valid (the
            // game then sets its defaults, and saves them)
            uint8_t *settings = b->sram + (PANDA_SETTINGS - 0x02000000);
            memset(settings, 0xff, PANDA_SETTINGS_SIZE);
            FILE *f = pandaSettingsPath[0] ? fopen(pandaSettingsPath, "rb") : NULL;
            if (f)
            {
                if (fread(settings, 1, PANDA_SETTINGS_SIZE, f) != PANDA_SETTINGS_SIZE)
                    memset(settings, 0xff, PANDA_SETTINGS_SIZE);
                fclose(f);
            }
        }
    }
    if (externalVectors && !b->cpu.service)
        b->cpu.service = vectorService;
    if (romServices)
    {
        b->cpu.service = romService;
        for (uint32_t i = 0; i < SERVICES; i++)
        {
            uint32_t entry = SERVICE_BASE + i * 4;
            memcpy(b->sram + (romServices - 0x02000000) + i * 4, &entry, 4);
        }
    }
    if (project)
    {
        // the upload's header, which the firmware was not uploaded with
        uint8_t *info = b->sram + 0xf000;
        strncpy((char *)info, project, 0x30);
        if (projectArea)
            strncpy((char *)info + 0x58, projectArea, 0x18);
        memcpy(info + 0x9c, &projectVersion, 2);
    }
    for (const char *list = getenv("IGS_A27_BREAK"); list && *list;)
    {
        char *end;
        uint32_t address = (uint32_t)strtoul(list, &end, 16);
        for (int i = 0; i < 8; i++)
            if (!b->cpu.breakpoints[i])
            {
                b->cpu.breakpoints[i] = address;
                break;
            }
        list = *end == ',' ? end + 1 : end;
        if (end == list && *end != ',')
            break;
    }

    pthread_mutex_init(&b->lock, NULL);
    pthread_cond_init(&b->wake, NULL);
    b->running = 1;
    b->held = announce;
    board = b;
    if (pthread_create(&b->thread, NULL, boardThread, b) != 0)
    {
        log_error("IGS A36: cannot start the board");
        return -1;
    }
    pthread_setname_np(b->thread, "igs-a36");
    say("board started (%s)", romPath);
    return 0;
}

// --- the FPGA's cipher ---

// The game's own mask (Speed Rider 2: SD3's key, another mask), else the
// key's.
static const uint8_t *gameMask;
// The game's own keys' masks (igsGame.h's a36CipherKeys).
static const uint8_t (*gameKeys)[2][16];
static int gameKeyCount;
// Speed Driver 4: the mask changes every 64 KiB (from the key set, here
// from a file's first request): the game's table, chunk the next one.
static const uint8_t (*chunkMasks)[16];
static int chunkCount, chunk;

static void cipher(const uint8_t *in, uint8_t *out, uint32_t size, const uint8_t *key, int decrypt)
{
    const uint8_t *mask = gameMask;
    uint8_t block[16], m[16];
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, cipherPermInit);

    // IGS_KEYS (debugging): each key the game sets shown once
    if (getenv("IGS_KEYS"))
    {
        static uint8_t seen[32][16];
        static int seenCount;
        int known = 0;
        for (int i = 0; i < seenCount; i++)
            known |= !memcmp(seen[i], key, 16);
        if (!known && seenCount < 32)
        {
            memcpy(seen[seenCount++], key, 16);
            char hex[33];
            for (int i = 0; i < 16; i++)
                snprintf(hex + i * 2, 3, "%02x", key[i]);
            say("cipher key %s (%s %u bytes)", hex, decrypt ? "decrypt" : "encrypt", size);
        }
    }

    for (int i = 0; i < gameKeyCount; i++)
        if (!memcmp(gameKeys[i][0], key, 16))
            mask = gameKeys[i][1];
    for (size_t i = 0; !mask && i < sizeof(cipherKeys) / sizeof(cipherKeys[0]); i++)
        if (!memcmp(cipherKeys[i].key, key, 16))
            mask = cipherKeys[i].mask;
    if (!mask)
    {
        static int warned;
        if (!warned++)
        {
            char hex[33];
            for (int i = 0; i < 16; i++)
                snprintf(hex + i * 2, 3, "%02x", key[i]);
            say("unknown cipher key %s, data left as is", hex);
        }
        if (trace >= 2)
        {
            char data[33];
            for (int i = 0; i < 16 && (uint32_t)i < size; i++)
                snprintf(data + i * 2, 3, "%02x", in[i]);
            say("unknown key's request: %s %u bytes, %s", decrypt ? "decrypt" : "encrypt", size, data);
        }
        memmove(out, in, size);
        return;
    }
    if (decrypt)
    {
        // the mask moved as the bits are
        memset(m, 0, sizeof(m));
        for (int i = 0; i < 128; i++)
            if (mask[cipherPerm[i] >> 3] >> (cipherPerm[i] & 7) & 1)
                m[i >> 3] |= (uint8_t)(1 << (i & 7));
        mask = m;
    }
    for (uint32_t at = 0; at + 16 <= size; at += 16)
    {
        memset(block, 0, sizeof(block));
        for (int i = 0; i < 128; i++)
        {
            int from = decrypt ? cipherPerm[i] : i, to = decrypt ? i : cipherPerm[i];
            if (in[at + (uint32_t)(from >> 3)] >> (from & 7) & 1)
                block[to >> 3] |= (uint8_t)(1 << (to & 7));
        }
        for (int i = 0; i < 16; i++)
            out[at + (uint32_t)i] = block[i] ^ mask[i];
    }
}

// --- /dev/pccard0 ---

static int pccardFds[4] = {-1, -1, -1, -1};
static int selectedBar;
static char romPath[PATH_MAX];
static uint32_t romIdle[2];
static int (*realOpen)(const char *, int, ...);
static int (*realClose)(int);
static int (*realIoctl)(int, unsigned long, ...);
static void *(*realMmap)(void *, size_t, int, int, int, off_t);

static int isPccard(int fd)
{
    for (int i = 0; i < 4; i++)
        if (fd >= 0 && pccardFds[i] == fd)
            return 1;
    return 0;
}

__attribute__((force_align_arg_pointer)) static int pccardOpen(const char *path, int flags, ...)
{
    va_list ap;
    int mode;

    va_start(ap, flags);
    mode = va_arg(ap, int);
    va_end(ap);
    if (path && !strcmp(path, "/dev/pccard0"))
    {
        int fd = realOpen("/dev/null", O_RDWR);
        for (int i = 0; i < 4; i++)
            if (pccardFds[i] < 0)
            {
                pccardFds[i] = fd;
                break;
            }
        if (trace)
            say("/dev/pccard0 opened (%d)", fd);
        return fd;
    }
    // The game's other opens come here too, not to the loader's open: the
    // cabinet's paths mapped (its serial ports: none).
    char buf[PATH_MAX];
    return realOpen(igsRedirectPath(path, buf, sizeof(buf)), flags, mode);
}

__attribute__((force_align_arg_pointer)) static int pccardClose(int fd)
{
    for (int i = 0; i < 4; i++)
        if (fd >= 0 && pccardFds[i] == fd)
            pccardFds[i] = -1;
    return realClose(fd);
}

typedef struct
{
    uint8_t *data;
    uint32_t unused, size, flags;
} CipherBuffer;

typedef struct
{
    int32_t decrypt;
    CipherBuffer *in, *out;
    const uint8_t *key;
} CipherRequest;

__attribute__((force_align_arg_pointer)) static int pccardIoctl(int fd, unsigned long request, ...)
{
    va_list ap;
    void *arg;

    va_start(ap, request);
    arg = va_arg(ap, void *);
    va_end(ap);
    if (!isPccard(fd))
        return realIoctl(fd, request, arg);
    if (plxBoard)
    {
        // The 2008 cabinets' /dev/pccard0: only its driver's check (IGS's
        // "asic27" protection driver), the argument answered as the driver
        // does; the game's decoy requests among them, their answers unused.
        uint32_t value = (uint32_t)(uintptr_t)arg;
        switch (request & 0xffffffffu)
        {
        case 0x64:
            return (int)(value | 0xc8000000);
        case 0x6e:
            return (int)(value | 0xd0000000);
        case 0x96:
            return (int)(value | 0xa8000000);
        case 0xa0:
            return (int)(value | 0xb0000000);
        case 0xfd:
            return (int)(value ^ 0xd4aa268a);
        default:
            return (int)value;
        }
    }
    switch (request & 0xffffffffu)
    {
    case 0x6600: // reset
        if (trace)
            say("reset (ignored)");
        // The E2200's board answers as its internal ROM's loader would after
        // a reset: ready (the PC waits for its interrupt).
        if (board && board->held)
        {
            pthread_mutex_lock(&board->lock);
            board->boardInterrupt = 1;
            pthread_mutex_unlock(&board->lock);
        }
        return 0;
    case 0x6601: // the board's interrupt
        // The E2200's upload commands are its internal ROM's loader's, not
        // the firmware's: before the upload, not passed on (the firmware
        // would answer with a packet the PC does not read, its checksums
        // then a step ahead of the PC's).
        if (board && board->held)
        {
            pthread_mutex_lock(&board->lock);
            board->boardInterrupt = 1; // the loader's answer
            pthread_mutex_unlock(&board->lock);
            return 0;
        }
#ifndef _WIN32
        if (trace >= 3)
        {
            void *frames[12];
            int n = backtrace(frames, 12);
            say("the PC's command from:");
            backtrace_symbols_fd(frames, n, 1);
        }
#endif
        if (board)
        {
            pthread_mutex_lock(&board->lock);
            if (board->stm32Usart)
                igsStm32Sample(&board->stm32);
            board->pcInterrupt = 1;
            pthread_cond_signal(&board->wake);
            pthread_mutex_unlock(&board->lock);
        }
        return 0;
    case 0x40046602: // the BAR mmap maps
        selectedBar = arg ? *(int *)arg : 0;
        return 0;
    case 0x80046603: // the board interrupted the PC
        if (arg)
        {
            int pending = 0;
            if (board)
            {
                pthread_mutex_lock(&board->lock);
                pending = board->boardInterrupt;
                pthread_mutex_unlock(&board->lock);
            }
            *(int *)arg = pending;
            if (pending && trace >= 2 && sd3)
            {
                uint32_t slot = *(volatile uint32_t *)0x097bf58c, *regs = (uint32_t *)board->bar[1];
                say("the PC takes the interrupt: slot %u: %08x %08x %08x %08x, reply offset %05x", slot, regs[slot],
                    regs[slot + 1], regs[slot + 2], regs[slot + 3], *(volatile uint32_t *)0x09755338);
            }
        }
        return 0;
    case 0x40046604: // acknowledged
        if (board)
        {
            pthread_mutex_lock(&board->lock);
            board->boardInterrupt = 0;
            pthread_mutex_unlock(&board->lock);
        }
        return 0;
    case 0x6614: // the cipher's "CBC mode" on and off (Speed Driver 4): its
    case 0x6615: // scripts decrypt block by block all the same
        return 0;
    case 0xc0106610: // the FPGA's cipher
    {
        CipherRequest *r = arg;
        if (!r || !r->in || !r->out || !r->key)
            return -1;
        if (!chunkMasks)
        {
            cipher(r->in->data, r->out->data, r->in->size, r->key, r->decrypt);
            if (trace >= 2)
                say("cipher: %s %u bytes: %02x%02x%02x%02x%02x%02x%02x%02x", r->decrypt ? "decrypt" : "encrypt",
                    r->in->size, r->out->data[0], r->out->data[1], r->out->data[2], r->out->data[3], r->out->data[4],
                    r->out->data[5], r->out->data[6], r->out->data[7]);
            return 0;
        }
        // Speed Driver 4: each 64 KiB takes the next mask; a file comes as
        // 64 KiB requests, its last one shorter (or as one request).
        for (uint32_t at = 0; at < r->in->size; at += 0x10000)
        {
            uint32_t size = r->in->size - at < 0x10000 ? r->in->size - at : 0x10000;
            const uint8_t *saved = gameMask;
            if (chunk >= chunkCount)
            {
                say("cipher chunk %d past the %d masks known, data left as is", chunk, chunkCount);
                memmove(r->out->data + at, r->in->data + at, size);
            }
            else
            {
                gameMask = chunkMasks[chunk];
                cipher(r->in->data + at, r->out->data + at, size, r->key, r->decrypt);
                gameMask = saved;
            }
            chunk = size == 0x10000 ? chunk + 1 : 0;
        }
        if (r->in->size > 0x10000 || r->in->size % 0x10000)
            chunk = 0;
        return 0;
    }
    }
    say("unknown ioctl %08lx", request);
    errno = EINVAL;
    return -1;
}

__attribute__((force_align_arg_pointer)) static void *pccardMmap(void *address, size_t length, int prot, int flags, int fd, off_t offset)
{
    if (!isPccard(fd))
        return realMmap(address, length, prot, flags, fd, offset);
    if (!board || selectedBar < 0 || selectedBar > 1 || length > (size_t)(selectedBar ? BAR1_SIZE : BAR0_SIZE))
    {
        log_error("IGS A36: cannot map BAR%d (%zu bytes)", selectedBar, length);
        return MAP_FAILED;
    }
    if (trace)
        say("BAR%d mapped (%zu bytes) at %p", selectedBar, length, (void *)board->bar[selectedBar]);
    return board->bar[selectedBar];
}

// The game's upload of the firmware (P2A_Loader*): the board runs the
// dump's from the first.
__attribute__((force_align_arg_pointer)) static int loaderDone(void)
{
    return 0;
}

__attribute__((force_align_arg_pointer)) static int loaderLoad(void)
{
    say("the firmware not uploaded, the board runs %s", romPath);
    if (!board && a36Start(romPath, romIdle[0], romIdle[1]) != 0)
        return -1;
    if (board->held)
    {
        // The E2200: the upload done, the firmware takes the PC's commands,
        // and announces itself as after its upload (the PC waits for it).
        pthread_mutex_lock(&board->lock);
        board->held = 0;
        board->boardInterrupt = 1;
        pthread_mutex_unlock(&board->lock);
    }
    return 0;
}

// OIS's joystick scan: an empty std::vector<JoyStickInfo> (three null
// pointers, returned through the caller's pointer as i386 returns structs).
typedef struct
{
    void *begin, *end, *capacity;
} EmptyVector;

__attribute__((force_align_arg_pointer)) static EmptyVector noJoysticks(void)
{
    EmptyVector none = {NULL, NULL, NULL};
    return none;
}

// Power Truck's lamp functions (lamp_control.lua) blink on timer % 2 < 1
// and > 1, and return nothing at exactly 1: the cast to the lamp's byte
// fails, which luabind (built without exceptions) asserts on. The lamp is
// off instead.
__attribute__((force_align_arg_pointer)) static unsigned char lampOff(void *L, const void *type)
{
    (void)L;
    (void)type;
    return 0;
}

// The game's Lua errors (luabind's error callback): the message on top of
// the stack.
static const char *(*luaToLString)(void *L, int index, size_t *length);
static int (*realLuaPCall)(void *, int, int, int);

__attribute__((force_align_arg_pointer)) static void luaError(void *L)
{
    const char *message = luaToLString(L, -1, NULL);
    printf("IGS: Lua error: %s\n", message ? message : "(no message)");
    fflush(stdout);
}

// State::open replaces the error callback for each Lua state. Override the
// getter instead so errors remain visible after those initialisations.
__attribute__((force_align_arg_pointer)) static void (*getLuaErrorCallback(void))(void *)
{
    return luaError;
}

__attribute__((force_align_arg_pointer)) static int luaPCall(void *L, int nargs, int results, int handler)
{
    int status = realLuaPCall(L, nargs, results, handler);
    if (status)
        luaError(L);
    return status;
}

#ifndef _WIN32
// IGS_TRACE (debugging): SIGRTMIN + 3 sent to a thread shows where it is (its
// eip and the return addresses up its ebp chain).
static void showThread(int sig, siginfo_t *info, void *context)
{
    ucontext_t *uc = context;
    uint32_t eip = (uint32_t)uc->uc_mcontext.gregs[REG_EIP], ebp = (uint32_t)uc->uc_mcontext.gregs[REG_EBP];
    char line[256];
    int n = snprintf(line, sizeof(line), "IGS: thread %ld at %08x:", (long)syscall(SYS_gettid), eip);

    (void)sig;
    (void)info;
    for (int i = 0; i < 10 && ebp >= 0x08048000 && ebp < 0xc0000000 && n < (int)sizeof(line) - 10; i++)
    {
        uint32_t *frame = (uint32_t *)(uintptr_t)ebp;
        n += snprintf(line + n, sizeof(line) - (size_t)n, " %08x", frame[1]);
        if (frame[0] <= ebp)
            break;
        ebp = frame[0];
    }
    line[n++] = '\n';
    write(1, line, (size_t)n);
    // the stack's words that look like the game's return addresses (its
    // code, 0x08048000..0x08480000: for frames without ebp)
    uint32_t *sp = (uint32_t *)(uintptr_t)uc->uc_mcontext.gregs[REG_ESP];
    n = snprintf(line, sizeof(line), "IGS:   stack:");
    for (int i = 0; i < 2048 && n < (int)sizeof(line) - 10; i++)
        if (sp[i] >= 0x08048000 && sp[i] < 0x08480000)
            n += snprintf(line + n, sizeof(line) - (size_t)n, " %08x", sp[i]);
    line[n++] = '\n';
    write(1, line, (size_t)n);
    // IGS_DUMP=address:words (debugging): memory shown too
    const char *dump = getenv("IGS_DUMP");
    if (dump)
    {
        char *end;
        uint32_t *at;
        // bar0+offset, bar1+offset: in the board's windows
        if (!strncmp(dump, "bar", 3) && board && (dump[3] == '0' || dump[3] == '1') && dump[4] == '+')
            at = (uint32_t *)(board->bar[dump[3] - '0'] + strtoul(dump + 5, &end, 16));
        else if (!strncmp(dump, "ram+", 4) && board) // the board's 0x20000000
            at = (uint32_t *)(board->ram + strtoul(dump + 4, &end, 16));
        else
            at = (uint32_t *)(uintptr_t)strtoul(dump, &end, 16);
        int words = *end == ':' ? atoi(end + 1) : 16;
        for (int i = 0; i < words; i += 8)
        {
            n = snprintf(line, sizeof(line), "IGS:   %08x:", (uint32_t)(uintptr_t)(at + i));
            for (int j = i; j < i + 8 && j < words; j++)
                n += snprintf(line + n, sizeof(line) - (size_t)n, " %08x", at[j]);
            line[n++] = '\n';
            write(1, line, (size_t)n);
        }
    }
}
#endif

// IGS_TRACE=3: where the game's stack check failed.
__attribute__((force_align_arg_pointer)) static void stackCheckFailed(void)
{
    say("stack check failed, called from %p", __builtin_return_address(0));
    abort();
}

// --- the 2008 cabinets' PLX9030 link (igsGame.h's a36PlxOpen) ---

// PlxPciDeviceOpen (device, &handle): the card found and opened.
__attribute__((force_align_arg_pointer)) static int plxOpen(void *device, int *handle)
{
    (void)device;
    // The board's internal ROM tests its memory first, the shared RAM's
    // among it, which the game clears once it has the card: the card is
    // the game's once the tests are done (4.2 M cycles).
    for (int i = 0; i < 2000 && board && board->cpu.cycles < PLX_BOOT_CYCLES; i++)
        usleep(1000);
    // Vibraphone's firmware: a PC interrupt long before the game (at
    // power-on), answered by its hello; the game's first command then gets
    // its first message. Raised until answered (its handler installed and
    // waited on).
    for (int i = 0; externalVectors && board && !boardAnswers && i < 100; i++)
    {
        pthread_mutex_lock(&board->lock);
        board->pcInterrupt = 1;
        pthread_cond_signal(&board->wake);
        pthread_mutex_unlock(&board->lock);
        usleep(30000);
    }
    *handle = 1;
    return 0x200; // ApiSuccess
}

// PlxPciBarMap (handle, bar, &address): BAR2 the data window, BAR3 the
// command registers, BAR0 (the PLX's own registers) a page of its own.
__attribute__((force_align_arg_pointer)) static int plxBarMap(int handle, unsigned bar, void **address)
{
    static uint32_t plxRegisters[0x400];
    (void)handle;
    if (!board)
        return 0x201;
    *address = bar == 2 ? (void *)board->bar[0] : bar == 3 ? (void *)board->bar[1] : (void *)plxRegisters;
    if (trace)
        say("PLX BAR%u mapped at %p", bar, *address);
    return 0x200;
}

// The game's search for the card: its DEVICE_LOCATION's device and vendor
// ids, a PLX9030.
__attribute__((force_align_arg_pointer)) static int plxFind(uint8_t *device)
{
    uint16_t ids[2] = {0x9030, 0x10b5};
    memcpy(device + 2, ids, sizeof(ids));
    return 1;
}

__attribute__((force_align_arg_pointer)) static int plxDone(void)
{
    return 0x200;
}

// The SDK's PlxPciDeviceFind (location, &count) (igsGame.h's
// a36PlxImports): a PLX9030, the one (DEVICE_LOCATION: bus, slot, device
// id, vendor id)
__attribute__((force_align_arg_pointer)) static int plxSdkFind(uint8_t *location, uint32_t *count)
{
    if (location)
    {
        uint16_t ids[2] = {0x9030, 0x10b5};
        memcpy(location + 2, ids, sizeof(ids));
    }
    if (count)
        *count = 1;
    return 0x200;
}

// The game's write to BAR3 + 0xe: the board's interrupt.
__attribute__((force_align_arg_pointer)) static void plxDoorbell(void)
{
    if (!board)
        return;
    board->bar[1][0xe] = doorbellByte;
    pthread_mutex_lock(&board->lock);
    plxPortsLatch(board->bar[1]);
    if (board->stm32Usart)
        igsStm32Sample(&board->stm32); // (Panda Family's I/O board)
    if (trace >= 2)
        say("command %08x %08x", plxIn[0], plxIn[1]);
    // (Vibraphone's: its message, after its first doorbell (the board's
    // reset))
    if (externalVectors && gameDoorbells++)
    {
        a2pCipher(&gameStream, board->bar[0], 0);
        if (trace >= 2)
        {
            uint32_t *ram = (uint32_t *)board->bar[0];
            say("game message %08x %08x: %08x %08x %08x %08x", ram[0], ram[1], ram[2], ram[3], ram[4], ram[5]);
        }
    }
    board->pcInterrupt = 1;
    pthread_cond_signal(&board->wake);
    pthread_mutex_unlock(&board->lock);
}

// The upload's functions in a library (igsGame.h's a36Library), by their
// names: a36Loader's order.
static const char *const loaderSymbols[5] = {"_Z16P2A_Loader_iIniti", "_Z17P2A_Loader_iResetv",
                                             "_Z18P2A_Loader_iUnIniti", "_Z30P2A_LoaderAdv_iLoadDataPointerPhi",
                                             "_Z22P2A_LoaderAdv_iWaitINTi"};
static const IgsGame *libraryGame;

// The PC's command registers (BAR1) are two on the board, one each way: a
// read gives the board's, never what the PC wrote. The library's command
// register functions (Crazy Shoot's: FPGA_Comm_iReadCmd, iWriteCmd) stand
// in: a port still holding the PC's own word reads 0, nothing from the
// board.
#define CMD_PORTS (BAR1_SIZE / 4)
static uint32_t pcWord[CMD_PORTS];
static uint8_t pcWrote[CMD_PORTS];

__attribute__((force_align_arg_pointer)) static int libraryWriteCmd(unsigned port, uint32_t value)
{
    if (!board || port >= CMD_PORTS)
        return -1;
    volatile uint32_t *regs = (volatile uint32_t *)board->bar[1];
    pcWord[port] = value;
    pcWrote[port] = 1;
    regs[port] = value;
    return 0;
}

__attribute__((force_align_arg_pointer)) static int libraryReadCmd(unsigned port, uint32_t *value)
{
    if (!board || port >= CMD_PORTS || !value)
        return -1;
    uint32_t v = ((volatile uint32_t *)board->bar[1])[port];
    *value = pcWrote[port] && v == pcWord[port] ? 0 : v;
    return 0;
}


static void libraryLoaded(const char *file, void *handle)
{
    if (!strstr(file, libraryGame->a36Library))
        return;
    // its /dev/pccard0 (its own imports, not the executable's)
#ifdef _WIN32
    // (a library's own imports: not on Windows yet, Crazy Shoot's plugin)
    log_error("IGS A36: %s's board link is not available on Windows", file);
#else
    hookLibraryImport(handle, "open", (void *)pccardOpen);
    hookLibraryImport(handle, "close", (void *)pccardClose);
    hookLibraryImport(handle, "ioctl", (void *)pccardIoctl);
    hookLibraryImport(handle, "mmap", (void *)pccardMmap);
#endif
    // (iInit left to run: it sets up the link, P2A_Comm_iInit's table of
    // the board's functions, which the plugin calls through)
    for (int i = 1; i < 5; i++)
    {
        void *f = dlsym(handle, loaderSymbols[i]);
        if (f)
            detourFunction((size_t)f, i == 3 ? (void *)loaderLoad : (void *)loaderDone);
        else
            say("%s: no %s", file, loaderSymbols[i]);
    }
    void *readCmd = dlsym(handle, "_Z18FPGA_Comm_iReadCmdjPj"), *writeCmd = dlsym(handle, "_Z19FPGA_Comm_iWriteCmdjj");
    if (readCmd && writeCmd)
    {
        detourFunction((size_t)readCmd, (void *)libraryReadCmd);
        detourFunction((size_t)writeCmd, (void *)libraryWriteCmd);
    }
    igsHaspLibrary(handle);
    MH_EnableHook(MH_ALL_HOOKS); // (detourFunction's, made after the loader's start)
}

void igsA36Install(const IgsGame *game, const char *gameDir)
{
    trace = getenv("IGS_TRACE") ? atoi(getenv("IGS_TRACE")) : 0;
    sd3 = game->fileCrc32 == 0x760014aa;
    snprintf(romPath, sizeof(romPath), "%s/%s", gameDir, game->a36Rom);
    romKey = game->a36RomKey;
    romOffset = game->a36RomOffset;
    romFpgaMask = game->a36RomFpgaMask;
    romIdle[0] = game->a36Idle[0];
    romIdle[1] = game->a36Idle[1];
    romServices = game->a36Services;
    externalVectors = game->a36ExternalVectors;
    rc4Key(&boardStream, "IGS0");
    rc4Key(&gameStream, "PC_S");
    project = game->a36Project;
    projectArea = game->a36ProjectArea;
    projectVersion = game->a36ProjectVersion;
    stm32Usart = game->a36Stm32Usart;
    memcpy(stm32Pots, game->a36Stm32Pots, sizeof(stm32Pots));
    stm32Throttle = game->a36Stm32Throttle;
    fishBoard = game->a36FishBoard;
    e2100Dips = game->a36E2100Dips;
    timerMaster = game->a36TimerClock;
    catchUp = game->a36CatchUp;
    ramSize = game->a36RamSize;
    if (game->a36Stm32ByteCycles)
        stm32Byte = game->a36Stm32ByteCycles;
    extSramSize = game->a36ExtSramSize;
    dips = getenv("IGS_DIPS") ? (uint8_t)strtoul(getenv("IGS_DIPS"), NULL, 16) : game->a36Dips;
    plxBoard = game->a36PlxOpen != 0 || game->a36PlxImports;
    doorbellByte = game->a36PlxDoorbellByte;
    for (int i = 0; i < 16; i++)
        if (game->a36CipherMask[i])
            gameMask = game->a36CipherMask;
    chunkMasks = game->a36CipherChunkMasks;
    gameKeys = game->a36CipherKeys;
    gameKeyCount = game->a36CipherKeyCount;
    chunkCount = game->a36CipherChunks;
    if (stm32Usart && !inputFromBoard())
    {
        desktopGamepadEnable();
        if (fishBoard == 1 || (fishBoard >= 5 && fishBoard < 9))
        {
            // four seats: WASD and the second pad for player 2, JKL and the
            // keypad for 3 and 4, with the third and fourth pads
            desktopGamepadEnableTwoPlayers();
            desktopKeyboardEnableTwoPlayers();
        }
        else if (fishBoard == 3 || fishBoard == 4 || fishBoard == 11)
            desktopGamepadEnableTwoPlayers(); // the two drums' players, Ocean Party's and SangoMario's seats
    }
    if (plxBoard && !inputFromBoard())
    {
        desktopGamepadEnable();
        desktopGamepadEnableTwoPlayers();
    }
    // (/dev/pccard0: not Panda Family's nor Vibraphone's, their card the PLX
    // SDK's)
    if (!game->a36PlxImports && !game->a36PlxSdkFind)
    {
        *(void **)&realOpen = hookExecutableImport("open", (void *)pccardOpen);
        *(void **)&realClose = hookExecutableImport("close", (void *)pccardClose);
        *(void **)&realIoctl = hookExecutableImport("ioctl", (void *)pccardIoctl);
        *(void **)&realMmap = hookExecutableImport("mmap", (void *)pccardMmap);
    }
    if (trace >= 3)
        hookExecutableImport("__stack_chk_fail", (void *)stackCheckFailed);
#ifndef _WIN32
    if (trace)
    {
        struct sigaction sa = {0};
        sa.sa_sigaction = showThread;
        sa.sa_flags = SA_SIGINFO | SA_RESTART;
        sigaction(SIGRTMIN + 3, &sa, NULL);
    }
#endif
    // IGS_PATCH=address:hex bytes[,...] (debugging): the game's code patched
    for (const char *list = getenv("IGS_PATCH"); list && *list;)
    {
        char bytes[256];
        char *end;
        uint32_t address = (uint32_t)strtoul(list, &end, 16);
        size_t n = 0;
        if (*end != ':')
            break;
        for (end++; *end && *end != ',' && n < sizeof(bytes) - 1; end++)
            bytes[n++] = *end;
        bytes[n] = '\0';
        patchMemoryFromString(address, bytes);
        say("patched %08x with %s", address, bytes);
        list = *end == ',' ? end + 1 : end;
    }
    if ((!realOpen || !realClose || !realIoctl || !realMmap) && !game->a36Library)
        log_error("IGS A36: the game's open, close, ioctl or mmap import is missing");
    // The SDL games open the OSS mixer, which the loader's own open and
    // ioctl emulate (common/ossDsp.c): their other calls go there, not past
    // the loader to libc.
    if (game->a36Sdl || game->a36Library)
    {
        *(void **)&realOpen = dlsym(RTLD_DEFAULT, "open");
        *(void **)&realClose = dlsym(RTLD_DEFAULT, "close");
        *(void **)&realIoctl = dlsym(RTLD_DEFAULT, "ioctl");
        *(void **)&realMmap = dlsym(RTLD_DEFAULT, "mmap");
    }
    *(void **)&luaToLString = (void *)(uintptr_t)game->luaToLString;
    if (game->luabindGetErrorCallback && luaToLString)
        detourFunction(game->luabindGetErrorCallback, (void *)getLuaErrorCallback);
    if (trace && game->luaPCall && luaToLString &&
        MH_CreateHook((void *)(uintptr_t)game->luaPCall, (void *)luaPCall, (void **)&realLuaPCall) != MH_OK)
        log_error("IGS A36: cannot hook Lua protected calls");
    if (game->oisScanJoys)
        detourFunction(game->oisScanJoys, (void *)noJoysticks);
    if (game->luabindByteCastFailed)
        detourFunction(game->luabindByteCastFailed, (void *)lampOff);
    if (game->a36ReplyPublish)
    {
        // The reply's three loads and stores up to the epilogue (lea
        // -0xc(%ebp),%esp), the wait's movb $0,disp8(%r) among them (SD3
        // and SR2 clear it first, SD4 before the last store): the movb
        // moved after the stores.
        const uint8_t *code = (const uint8_t *)(uintptr_t)game->a36ReplyPublish;
        uint8_t reordered[32];
        size_t end = 0, wait = SIZE_MAX, n = 0;
        while (end + 3 < sizeof(reordered) && !(code[end] == 0x8d && code[end + 1] == 0x65 && code[end + 2] == 0xf4))
            end++;
        for (size_t i = 0; i + 3 < end && wait == SIZE_MAX; i++)
            if (code[i] == 0xc6 && (code[i + 1] & 0xc0) == 0x40 && code[i + 3] == 0)
                wait = i;
        if (end + 3 < sizeof(reordered) && wait != SIZE_MAX)
        {
            char hex[sizeof(reordered) * 2 + 1];
            for (size_t i = 0; i < end; i++)
                if (i < wait || i >= wait + 4)
                    reordered[n++] = code[i];
            memcpy(reordered + n, code + wait, 4);
            for (size_t i = 0; i < end; i++)
                snprintf(hex + i * 2, 3, "%02x", reordered[i]);
            patchMemoryFromString(game->a36ReplyPublish, hex);
        }
        else
            say("dispatchAction's reply at %08x not recognised, left as is", game->a36ReplyPublish);
    }
    if (game->a36Library)
    {
        libraryGame = game;
        dlopenObserve(libraryLoaded);
    }
    for (int i = 0; i < 5; i++)
        if (game->a36Loader[i] && i != 3)
            detourFunction(game->a36Loader[i], (void *)loaderDone);
    if (game->a36Loader[3])
        detourFunction(game->a36Loader[3], (void *)loaderLoad);
    // The games waiting for the uploaded firmware (a36Loader[4]: MuziBox,
    // Percussion Master 3) set up their link to the board (its BAR maps)
    // before the upload: the board runs from the start, the upload only
    // stood in for.
    announce = game->a36Loader[3] && !game->a36Loader[0];
    if (game->a36InternalRom)
        snprintf(internalRomPath, sizeof(internalRomPath), "%s/%s", gameDir, game->a36InternalRom);
    rf5Services = game->a36Rf5Services;
    if (rf5Services == PANDA_SERVICES)
        snprintf(pandaSettingsPath, sizeof(pandaSettingsPath), "%s/pf_data/igs036.nv", gameDir);
    if (game->a36PlxOpen)
    {
        detourFunction(game->a36PlxOpen, (void *)plxOpen);
        detourFunction(game->a36PlxBarMap, (void *)plxBarMap);
        for (int i = 0; i < 6; i++)
            if (game->a36PlxDone[i])
                detourFunction(game->a36PlxDone[i], (void *)plxDone);
        detourFunction(game->a36PlxDoorbell, (void *)plxDoorbell);
        if (game->a36PlxFind)
            detourFunction(game->a36PlxFind, (void *)plxFind);
        if (game->a36PlxSdkFind)
            detourFunction(game->a36PlxSdkFind, (void *)plxSdkFind);
    }
    if (game->a36PlxImports)
    {
        hookExecutableImport("PlxPciDeviceFind", (void *)plxSdkFind);
        hookExecutableImport("PlxPciDeviceOpen", (void *)plxOpen);
        hookExecutableImport("PlxPciBarMap", (void *)plxBarMap);
        hookExecutableImport("PlxPciBoardReset", (void *)plxDone);
        detourFunction(game->a36PlxDoorbell, (void *)plxDoorbell);
        // the game's clearing of its command ports: here they are the
        // board's reply too (its first, which the game waits for)
        for (int i = 0; i < 6; i++)
            if (game->a36PlxDone[i])
                detourFunction(game->a36PlxDone[i], (void *)plxDone);
    }
    if (!game->a36Loader[3] || announce || game->a36Loader[4])
        a36Start(romPath, romIdle[0], romIdle[1]);
}
