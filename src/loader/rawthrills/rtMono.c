// Monopoly (PlayMechanix g5 engine, built Feb 12 2015).
//
// Its data/prod files (layouts, translations, adjustment and audit
// definitions, shaders) are compressed and AES-encrypted with keys derived
// from two secrets only the dongle can decrypt, and no recording of those
// answers exists. The game folder carries them decrypted instead (a
// decrypted data/prod, see docs/monopoly.md), and the game is made to read
// them as plain files:
//
// - FileKeyInit (0x810ae00), called by the key setup at 0x810b2d0, is
//   answered 0: no dongle secrets are decrypted (rtGames.c stub).
// - The file integrity check at 0x80a1400 answers 0 (rtGames.c stub).
// - The file opener at 0x80a16c0 classifies each file by the flags its
//   lookup (0x826f73e) returns: (flags & 0xf0000) == 0x10000 or 0x60000 is
//   an encrypted file. "and $0xf0000,%eax" at 0x80a16f9 becomes
//   "xor %eax,%eax" (and three nops): every file is plain.
//
// Its spinner (a USB wheel with notches, libusb) is not there: its backend
// (io_spinner, 0x8141b30) fails to open it and is left out of io_loop.
// rtMonoIoFrame feeds its slot as the backend would: the wheel's counts
// since the last report (signed, the calibration's +-10 at full speed) in
// the analog slot at 0x8964960, through io_input_analog_update.
#include "rtGame.h"

#include <math.h>
#include <stdint.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include <SDL3/SDL_gamepad.h>

#include "rawthrills.h"
#include "../common/desktopInput.h"
#include "../config/config.h"
#include "../hardware/lindbergh/jvs.h"
#include "../log/log.h"

static void patchBytes(uint32_t address, const uint8_t *from, const uint8_t *to, size_t length)
{
    uint8_t *p = (uint8_t *)(uintptr_t)address;
    uintptr_t page = address & ~(uintptr_t)0xfff;
    size_t size = (address + length - page + 0xfff) & ~(uintptr_t)0xfff;

    if (memcmp(p, from, length) != 0)
    {
        log_warn("Monopoly: unexpected code at %#x, not patched", address);
        return;
    }
#ifdef _WIN32
    DWORD old;
    if (!VirtualProtect((void *)page, size, PAGE_EXECUTE_READWRITE, &old))
        return;
    memcpy(p, to, length);
    VirtualProtect((void *)page, size, old, &old);
#else
    if (mprotect((void *)page, size, PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
        return;
    memcpy(p, to, length);
    mprotect((void *)page, size, PROT_READ | PROT_EXEC);
#endif
}

// [Emulation] FREEPLAY over the operator menu's own free play adjustment
// (playerCost/freeplay, off by default: $1.00 a game), which the game reads
// each time it needs it. Not set: the operator menu's.
static int (*adjGetValueOrig)(const char *group, const char *name);

static int adjGetValue(const char *group, const char *name)
{
    if (group && name && !strcmp(name, "freeplay") && !strcmp(group, "playerCost"))
        return getConfig()->freeplay != 0;
    return adjGetValueOrig(group, name);
}

void rtMonoInstall(const RtGame *game)
{
    static const uint8_t andMask[] = {0x25, 0x00, 0x00, 0x0f, 0x00}; // and $0xf0000,%eax
    static const uint8_t zero[] = {0x31, 0xc0, 0x90, 0x90, 0x90};    // xor %eax,%eax; nop x3
    // The shader prefix "#version 150 core\n" (built by immediates at
    // 0x80ffe91..0x80ffea5) becomes "#version 140     \n": the shaders
    // use texture2D and gl_FragColor, which the core profile rejects, and
    // uniform blocks, which need 1.40 (in a compatibility context, 1.40
    // keeps the old built-ins).
    static const uint8_t v150[] = {0x20, 0x31, 0x35, 0x30}, v140[] = {0x20, 0x31, 0x34, 0x30};
    static const uint8_t core[] = {0x20, 0x63, 0x6f, 0x72}, blank[] = {0x20, 0x20, 0x20, 0x20};
    static const uint8_t coreEnd[] = {0x65, 0x0a}, blankEnd[] = {0x20, 0x0a};
    (void)game;
    patchBytes(0x080a16f9, andMask, zero, sizeof(zero));
    patchBytes(0x080ffe94, v150, v140, sizeof(v140));
    patchBytes(0x080ffe9b, core, blank, sizeof(blank));
    patchBytes(0x080ffea3, coreEnd, blankEnd, sizeof(blankEnd));
    if (getConfig()->freeplay != -1)
    {
        // "push %ebp; mov %esp,%ebp; sub $0x18,%esp"
        adjGetValueOrig = rtTrampoline("AdjGetValue", 6);
        if (!adjGetValueOrig || rtDetour("AdjGetValue", adjGetValue) != 0)
            log_error("Monopoly: free play not set");
    }
}

// The spinner's slot and its update (io_spinner_loop's call).
#define MONO_SPINNER_SLOT 0x08964960
#define MONO_ANALOG_UPDATE 0x0813f1f0
// Counts a report at full speed (spinnerCalibration's maxPosSpin), a notch
// of the wheel, and how long a push is held before it spins rather than
// moves a notch (the menus step once a notch).
#define SPIN_MAX 10
#define SPIN_NOTCH 21
#define SPIN_SETTLE_MS 150
// Let go, the wheel keeps this share of its speed each frame.
#define SPIN_COAST 0.7
#define SPIN_DEADZONE 8000
// Mouse: a window's width is this many counts.
#define SPIN_MOUSE_WIDTH 400

// The push, -1..1: the left stick's X, else the left/right switches (the
// arrows, the d-pad).
static double spinPush(JVSIO *io)
{
    int x = desktopGamepadAxis(SDL_GAMEPAD_AXIS_LEFTX);
    uint32_t sw = io->state.inputSwitch[PLAYER_1];

    if (x < -SPIN_DEADZONE || x > SPIN_DEADZONE)
        return (x < 0 ? x + SPIN_DEADZONE : x - SPIN_DEADZONE) / (32767.0 - SPIN_DEADZONE);
    if ((sw & BUTTON_LEFT) && !(sw & BUTTON_RIGHT))
        return -1;
    if ((sw & BUTTON_RIGHT) && !(sw & BUTTON_LEFT))
        return 1;
    return 0;
}

void rtMonoIoFrame(JVSIO *io)
{
    static int notchLeft, lastMouse, lastDir;
    static uint64_t pushedAt;
    static double carry, spin, coast;
    void (*update)(void *slot, float raw) = (void (*)(void *, float))(uintptr_t)MONO_ANALOG_UPDATE;
    uint64_t now = rtNowMs();
    double push = spinPush(io), counts = 0;
    int dir = push < 0 ? -1 : push > 0 ? 1 : 0;

    // A push moves a notch; held past the settle time, the wheel spins
    // with it, and let go it coasts down: the roll (0x8074cc0) waits for
    // the wheel to slow down, a few frames still turning but slower, and
    // a wheel stopped dead never rolls the dice.
    if (dir && dir != lastDir)
    {
        notchLeft = dir * SPIN_NOTCH;
        pushedAt = now;
        coast = 0;
    }
    if (!dir && lastDir && spin)
        coast = spin * SPIN_COAST;
    lastDir = dir;
    spin = 0;
    if (notchLeft)
    {
        int step = notchLeft > SPIN_MAX ? SPIN_MAX : notchLeft < -SPIN_MAX ? -SPIN_MAX : notchLeft;
        notchLeft -= step;
        counts = step;
    }
    else if (dir && now - pushedAt >= SPIN_SETTLE_MS)
        counts = spin = push * SPIN_MAX;
    else if (coast)
    {
        counts = coast;
        coast = fabs(coast * SPIN_COAST) < 1 ? 0 : coast * SPIN_COAST;
    }

    // The mouse (or an evdev spinner on the first analog channel): its
    // moves, not where it is (0: off the window).
    int mouse = io->state.analogueChannel[ANALOGUE_1];
    if (mouse > 0 && lastMouse > 0 && io->analogueMax > 0)
    {
        int delta = mouse - lastMouse;
        if (delta > -io->analogueMax / 2 && delta < io->analogueMax / 2)
            counts += (double)delta * SPIN_MOUSE_WIDTH / io->analogueMax;
    }
    lastMouse = mouse;

    counts += carry;
    int whole = (int)counts;
    carry = counts - whole;
    if (whole > 127)
        whole = 127;
    else if (whole < -127)
        whole = -127;
    update((void *)(uintptr_t)MONO_SPINNER_SLOT, (float)whole);
}
