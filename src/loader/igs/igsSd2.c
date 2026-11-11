// Speed Driver 2 M207CNC: original decrypted EROM on an IGS036, connected
// through a PLX9030. The missing mask ROM is represented by its service
// interface, not an authentic ROM dump. Firmware owns game flow and physics.
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <SDL3/SDL_gamepad.h>

#include "igs.h"
#include "igsArm7.h"
#include "../common/desktopInput.h"
#include "../config/config.h"
#include "../hardware/lindbergh/jvs.h"
#include "../input/evdevFfb.h"
#include "../log/log.h"
#include "../patching/flowControl.h"

#define EXT_SIZE 0x1000000
#define SHARED_SIZE 0x20000

typedef struct
{
    Arm7 cpu;
    uint8_t *rom, *ext, *sram, *shared;
    uint8_t latch[8], command[0x1000], gpio[0x1000], control[0x1000];
    uint32_t enabled, pending, handlers[32], outputPort[4], random;
    uint64_t timerPeriod[2], timerNext[2];
    int active, pcRang;
} Sd2Board;

static Sd2Board *board;
static int trace;
static int ffbOpen = -1, ffbTrace;

__attribute__((destructor)) static void stopSd2Motor(void)
{
    if (ffbOpen > 0)
        evdevFfbConstant(0);
}

// The I/O board motor byte has enable in bit 7, direction in bit 6, and
// a six-bit magnitude with its bits reversed on the wire. The firmware
// already mixes the steering and road forces before building this packet.
static void motorPacket(Arm7 *cpu)
{
    if (arm7Read32(cpu, 0x20006b60) != 1 || arm7Read32(cpu, 0x20006b64) != 9)
        return;
    uint8_t sum = 0;
    for (int i = 0; i < 7; i++)
        sum += arm7Read32(cpu, 0x20006b68 + i * 4);
    if (sum != arm7Read32(cpu, 0x20006b84))
        return;
    uint8_t raw = arm7Read32(cpu, 0x20006b68);
    unsigned strength = 0;
    for (int i = 0; i < 6; i++)
        strength |= ((raw >> i) & 1) << (5 - i);
    float force = (raw & 0x80) ? ((raw & 0x40) ? 1.f : -1.f) * strength / 63.f : 0;
    static int last = -1;
    if (ffbTrace && raw != last)
    {
        printf("IGS SD2 FFB: motor %02x magnitude %u force %.3f\n", raw, strength, force);
        fflush(stdout);
        last = raw;
    }
    if (ffbOpen < 0)
        ffbOpen = evdevFfbOpen("IGS SD2");
    if (ffbOpen > 0)
        evdevFfbConstant(force);
}

static uint64_t sd2Now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + ts.tv_nsec;
}

static uint32_t memoryRead(Arm7 *cpu, uint32_t address, int size)
{
    (void)cpu;
    (void)size;
    if (address == 0xfffff214 || address == 0xfffa4014 || address == 0xfffa8014)
        return 0x202;
    return 0;
}

static void memoryWrite(Arm7 *cpu, uint32_t address, uint32_t value, int size)
{
    (void)size;
    // USART0 TX enable follows construction of the complete eight-byte
    // output packet. Read the queued frame, before emulating TX completion.
    if (address == 0xfffa4000 && (value & 0x40))
        motorPacket(cpu);
    if (trace >= 3)
        printf("IGS SD2: MMIO %08x = %08x\n", address, value);
}

static void putWord(uint32_t address, uint32_t value)
{
    Arm7 *cpu = &board->cpu;
    uint8_t *p = cpu->page[address >> ARM7_PAGE_SHIFT];
    if (!p || (address & 3))
    {
        log_error("IGS SD2: invalid service write %08x", address);
        cpu->halted = 1;
        return;
    }
    memcpy(p + (address & cpu->pageMask[address >> ARM7_PAGE_SHIFT]), &value, 4);
}

// A NUL-terminated string in the firmware's memory (at most 63 characters)
static const char *firmwareString(Arm7 *cpu, uint32_t address)
{
    static char text[64];
    size_t i = 0;
    for (; i < sizeof(text) - 1; i++)
    {
        uint8_t *p = cpu->page[(address + i) >> ARM7_PAGE_SHIFT];
        if (!p || !(text[i] = (char)p[(address + i) & cpu->pageMask[(address + i) >> ARM7_PAGE_SHIFT]]))
            break;
    }
    text[i] = 0;
    return text;
}

// The missing internal ROM's services, as the EROM uses them: its veneers
// at 0x1003050c..0x100305fc (ldr pc,[pc,#-4] then the service's address)
// name 31 entry points. Each one below was worked out from its call sites
// in the EROM (docs/speed-driver-2.md, "Internal-ROM services"). Unknown
// service entry points stop the CPU.
static void maskService(Arm7 *cpu, uint32_t address)
{
    Sd2Board *b = cpu->board;
    uint32_t a = cpu->r[0], v = cpu->r[1], n = cpu->r[2];
    if (trace >= 3)
        printf("IGS SD2: service %04x (%08x %08x %08x) lr=%08x\n", address, a, v, n, cpu->r[14]);
    cpu->r[0] = 0;
    switch (address)
    {
    case 0x144: // end of interrupt (r0 source): last call of every handler
        b->pending &= ~(1u << (a & 31));
        b->active = -1;
        cpu->irq = 0;
        break;
    case 0xc4: // enable interrupt source r0 (after 0x15c)
        b->enabled |= 1u << (a & 31);
        break;
    case 0x15c: // interrupt source r0, priority r1, handler r2
        if (a >= 32)
            goto invalid;
        b->handlers[a] = n;
        break;
    case 0x134c: // timer r0: period r1 of clock r2 (MCK/2, /8, /32, /128,
                 // /1024; MCK 65 MHz, the EROM's baud computation 0x1000e7fc)
    {
        static const unsigned divisors[] = {2, 8, 32, 128, 1024};
        if (a >= 3 || n >= 5 || !v)
            goto invalid;
        b->timerPeriod[a] = (uint64_t)v * divisors[n] * 1000 / 65;
        b->timerNext[a] = sd2Now() + b->timerPeriod[a];
        break;
    }
    case 0x200: // no request from the PC yet: the EROM blinks GPIO bit 0
                // (0x1000e126) until this is 0, then enters its main loop
        cpu->r[0] = !b->pcRang;
        break;
    case 0x20c: // the PC's command latch into r0's two words
        putWord(a, b->command[6]);
        putWord(a + 4, 0);
        break;
    case 0x280: // command latch r0 (0..7) to the PC = r1
        if (a >= 8)
            goto invalid;
        b->latch[a] = (uint8_t)v;
        break;
    case 0x4b0: cpu->r[0] = b->outputPort[a & 3]; break; // output port r0
    case 0x500: b->outputPort[a & 3] = v; break; // (read-modify-write)
    case 0xb10: if (!v) goto invalid; cpu->r[0] = a / v; break;
    case 0xbd0: if (!v) goto invalid; cpu->r[0] = a % v; break;
    case 0xd70: // a random number (the EROM takes it modulo 26, 14...)
        b->random = b->random * 1664525u + 1013904223u;
        cpu->r[0] = b->random;
        break;
    case 0x14e0: // assert(r0), r1 the source file, r2 its line
        if (!a)
            log_error("IGS SD2: firmware assertion %s:%u", firmwareString(cpu, v), n);
        break;
    // The board identity, bytes 3, 5, 7, 9 and 10 of the EROM's version
    // block (0x1000ebec): the EROM stops unless 3, 5 and 9 are 1, 1 and
    // 200 (0x1000ec34), and the game (0x080adf92) checks the same three,
    // and that byte 7 is in the hundreds of its own version and the EROM's
    // (207, 0xcf).
    case 0x1514: case 0x151c: cpu->r[0] = 1; break;
    case 0x1524: cpu->r[0] = 200; break;
    case 0x150c: cpu->r[0] = 207; break;
    case 0x152c: break;
    // Results unused: timer housekeeping in the timer handlers (0x12e4,
    // 0x12d0, 0x1318), the doorbell handler's (0x244, 0x228), the link
    // reset on entering the main loop (0x1410, 0x142c, 0x1448), set-up (0x1f4, 0xd44, 0xde4, 0x13ec)
    // and the PC notification after a published latch (0x264): the PC
    // here reads the latches synchronously.
    case 0x12e4: case 0x12d0: case 0x1318: case 0x244: case 0x228:
    case 0x1410: case 0x142c: case 0x1448: case 0x1f4: case 0xd44:
    case 0xde4: case 0x13ec: case 0x264:
        break;
    default:
    invalid:
        log_error("IGS SD2: unsupported mask-ROM service %08x from %08x (%08x %08x %08x)", address, cpu->r[14], a,
                  v, n);
        cpu->halted = 1;
        return;
    }
    cpu->r[15] = cpu->r[14] & ~1u;
    cpu->cpsr = (cpu->cpsr & ~0x20u) | ((cpu->r[14] & 1) ? 0x20 : 0);
}

static double unit(double value)
{
    return value < 0 ? 0 : value > 1 ? 1 : value;
}

// The I/O board's incoming serial packet: active-low switches (LE), then
// steering, brake and throttle (BE), and the byte-sum checksum. Feed the
// firmware's USART receive buffer; its debounce/calibration remains active.
static void sampleInputs(void)
{
    static int lastCoins = -1;
    static uint64_t coinUntil;
    JVSIO *io = getConfig()->inputMode == 2 ? getJVSIO() : desktopKeyboardState();
    unsigned player = io->state.inputSwitch[PLAYER_1];
    uint64_t switches = 0;
    double turn = desktopGamepadAxis(SDL_GAMEPAD_AXIS_LEFTX) / 32768.0;
    double gas = desktopGamepadAxis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) / 32767.0;
    double brake = desktopGamepadAxis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER) / 32767.0;
    uint64_t now = sd2Now();
    if (getConfig()->inputMode == 2 && io->analogueMax > 0)
    {
        turn = io->state.analogueChannel[ANALOGUE_1] * 2.0 / io->analogueMax - 1;
        gas = io->state.analogueChannel[ANALOGUE_2] / (double)io->analogueMax;
        brake = io->state.analogueChannel[ANALOGUE_3] / (double)io->analogueMax;
    }
    if (player & BUTTON_LEFT) turn = -1;
    if (player & BUTTON_RIGHT) turn = 1;
    if (player & BUTTON_UP) gas = 1;
    if (player & BUTTON_DOWN) brake = 1;
    if (lastCoins >= 0 && io->state.coinCount[0] != lastCoins)
        coinUntil = now + 250000000;
    lastCoins = io->state.coinCount[0];
    // SD2's host switch words use the cabinet's io.inf indices. The
    // firmware combines these with the serial ADCs and owns all key edges.
    if (now < coinUntil) switches |= 1ull << 5;
    if (io->state.inputSwitch[SYSTEM] & BUTTON_TEST) switches |= 1ull << 37;
    if (player & BUTTON_SERVICE) switches |= 1ull << 36;
    if (player & BUTTON_START) switches |= 1ull << 52;
    if (player & BUTTON_2) switches |= 1ull << 49;
    if (player & BUTTON_1) switches |= 1ull << 53;
    if (player & BUTTON_5) switches |= 1ull << 11;
    if (player & BUTTON_4) switches |= 1ull << 12;
    // Firmware keymap 0x1003235c: logical wheel-left/right (17/20)
    // use io.inf A/F (58/22), independently of the analogue steering ADC.
    if (player & BUTTON_LEFT) switches |= 1ull << 58;
    if (player & BUTTON_RIGHT) switches |= 1ull << 22;
    if (trace)
    {
        static uint64_t last;
        if (switches != last)
            printf("IGS SD2: switches %016llx\n", (unsigned long long)switches);
        last = switches;
    }
    memcpy(board->shared + 8, &switches, sizeof(switches));
    uint16_t adc[] = {(uint16_t)(unit((turn + 1) / 2) * 1024),
                      (uint16_t)(4 + unit(brake) * 1020), (uint16_t)(4 + unit(gas) * 1020)};
    uint8_t packet[9] = {0xff, 0xff};
    for (int i = 0; i < 3; i++)
    {
        packet[2 + i * 2] = (uint8_t)(adc[i] >> 8);
        packet[3 + i * 2] = (uint8_t)adc[i];
    }
    for (int i = 0; i < 8; i++) packet[8] += packet[i];
    putWord(0x20006d68, 1);
    putWord(0x20006d6c, 9);
    putWord(0x20006b5c, 1);
    for (int i = 0; i < 9; i++) putWord(0x20006d70 + i * 4, packet[i]);
}

// Run synchronously at the PLX boundary: no unsynchronised host/ARM writes
// to the shared window. Timers follow monotonic time, independently of PC
// frame rate. The game waits for the previous sequence before using it.
static void boardStep(unsigned instructions)
{
    Sd2Board *b = board;
    uint64_t now = sd2Now(), end = b->cpu.cycles + instructions;
    for (int i = 0; i < 2; i++)
        if (b->timerPeriod[i] && now >= b->timerNext[i])
        {
            b->pending |= 1u << (6 + i);
            b->timerNext[i] = now + b->timerPeriod[i];
        }
    while (b->cpu.cycles < end && !b->cpu.halted)
    {
        if (b->active < 0 && (b->cpu.cpsr & 0x1f) != 0x12)
        {
            uint32_t pending = b->enabled & b->pending;
            b->cpu.irq = 0;
            for (int i = 0; i < 32; i++)
                if ((pending & (1u << i)) && b->handlers[i])
                {
                    b->active = i;
                    b->cpu.irqVector = b->handlers[i] & ~1u;
                    b->cpu.irq = 1;
                    break;
                }
        }
        arm7Run(&b->cpu, b->cpu.cycles + 128);
        if (b->active >= 0 && (b->cpu.cpsr & 0x1f) == 0x12)
            b->cpu.irq = 0;
    }
}

__attribute__((force_align_arg_pointer)) static int plxFind(unsigned char *device)
{
    device[2] = 0x30; device[3] = 0x90;
    device[4] = 0xb5; device[5] = 0x10;
    return 1;
}

__attribute__((force_align_arg_pointer)) static int plxOpen(void *device, int *handle)
{
    (void)device;
    *handle = open("/dev/null", O_RDWR);
    return 0x200;
}

__attribute__((force_align_arg_pointer)) static int plxMap(int handle, unsigned char bar, void **address)
{
    (void)handle;
    *address = bar == 2 ? board->shared : board->command;
    return 0x200;
}

__attribute__((force_align_arg_pointer)) static unsigned plxRead(int handle, unsigned offset, unsigned *status)
{
    (void)handle; (void)offset;
    if (status) *status = 0x200;
    return 0;
}

__attribute__((force_align_arg_pointer)) static void doorbell(void)
{
    sampleInputs();
    board->pcRang = 1;
    board->pending |= 1u << 3;
    boardStep(100000);
}

__attribute__((force_align_arg_pointer)) static unsigned commandRead(unsigned char port)
{
    boardStep(10000);
    if (trace >= 2)
    {
        static uint64_t next;
        uint64_t now = sd2Now();
        if (now >= next)
        {
            next = now + 1000000000;
            printf("IGS SD2: pc %08x cpsr %08x enabled %08x pending %08x active %d ticks %u/%u seq %02x shared %02x PC %02x latch %02x\n",
                   board->cpu.r[15], board->cpu.cpsr, board->enabled, board->pending, board->active,
                   arm7Read32(&board->cpu, 0x20000150), arm7Read32(&board->cpu, 0x20000154),
                   board->latch[0], board->shared[0x3000], *(unsigned char *)0x08c20844, board->command[6]);
        }
    }
    return port < 8 ? board->latch[port] : 0;
}

static void boardStart(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
    {
        log_error("IGS SD2: cannot open EROM %s", path);
        exit(EXIT_FAILURE);
    }
    board = calloc(1, sizeof(*board));
    if (!board)
    {
        log_error("IGS SD2: cannot allocate board state");
        exit(EXIT_FAILURE);
    }
    Sd2Board *b = board;
    b->rom = calloc(1, 0x800000);
    b->ext = calloc(1, EXT_SIZE);
    b->sram = calloc(1, 0x10000);
    b->shared = calloc(1, SHARED_SIZE);
    if (!b->rom || !b->ext || !b->sram || !b->shared)
    {
        log_error("IGS SD2: cannot allocate board memory");
        exit(EXIT_FAILURE);
    }
    if (fread(b->rom, 1, 0x80000, f) != 0x80000 || fgetc(f) != EOF)
    {
        log_error("IGS SD2: EROM must be exactly 512 KiB");
        exit(EXIT_FAILURE);
    }
    fclose(f);
    trace = getenv("IGS_TRACE") ? atoi(getenv("IGS_TRACE")) : 0;
    ffbTrace = getenv("IGS_FFB_TRACE") != NULL;
    uint64_t seed = sd2Now();
    b->random = (uint32_t)(seed ^ seed >> 32);
    b->active = -1;
    Arm7 *cpu = &b->cpu;
    cpu->board = b;
    cpu->read = memoryRead;
    cpu->write = memoryWrite;
    cpu->service = maskService;
    cpu->v5 = 1;
    cpu->cp15[0] = 0x41059461;
    arm7Map(cpu, 0x02000000, 0x10000, b->sram, 0);
    arm7Map(cpu, 0x10000000, 0x800000, b->rom, 0);
    arm7Map(cpu, 0x20000000, EXT_SIZE, b->ext, 0);
    arm7Map(cpu, 0x30000000, 0x800000, b->rom, 0);
    arm7Map(cpu, 0x40000000, SHARED_SIZE, b->shared, 0);
    arm7Map(cpu, 0x50000000, sizeof(b->gpio), b->gpio, 0);
    arm7Map(cpu, 0x60000000, sizeof(b->control), b->control, 0);
    // The IGS036 internal ROM's reset (Percussion Master 2008's dump,
    // 0x280c..0x2848): IRQ, FIQ, abort and undefined stacks, then SVC with
    // FIQ masked (CPSR 0x53) before it enters the EROM.
    arm7Reset(cpu, 0x10000000, 0x53);
    arm7SetStack(cpu, 0x12, 0x2001fa00);
    arm7SetStack(cpu, 0x11, 0x2001f800);
    arm7SetStack(cpu, 0x17, 0x2001fc00);
    arm7SetStack(cpu, 0x1b, 0x2001fe00);
    arm7SetStack(cpu, 0x13, 0x2001f600);
    // Initialisation advances to the firmware's first frame boundary.
    boardStep(2000000);
    printf("IGS SD2: EROM started, pc=%08x\n", cpu->r[15]);
}

void igsSd2Install(const IgsGame *game, const char *dir)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", dir, game->sd2Rom);
    boardStart(path);
    detourFunction(0x0810fd76, plxFind);
    detourFunction(0x08337e10, plxOpen);
    detourFunction(0x08338250, plxMap);
    detourFunction(0x083387f0, plxRead);
    detourFunction(0x0811012a, doorbell);
    detourFunction(0x0811013c, commandRead);
    if (getConfig()->inputMode != 2)
        desktopGamepadEnable();
}
