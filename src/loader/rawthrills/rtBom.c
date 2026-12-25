// Barrel of Monkeys (PlayMechanix g6 engine, built Oct 6 2014).
//
// Its data/prod files (layouts, texts, adjustment and audit definitions,
// shaders, struct headers) are compressed and AES-encrypted with keys derived
// from two secrets only the dongle can decrypt, and no recording of those
// answers exists. The game folder carries them as plain files instead
// (tools/rt-bom-data.py, docs/barrel-of-monkeys.md), as Monopoly's does
// (rtMono.c), and the game is made to read them so:
//
// - FileKeyInit (0x8111d50) and the file check (0x808e590) are answered 0
//   (rtGames.c stubs).
// - The three file openers classify a file by the flags its lookup
//   (0x8292e3e) returns, (flags & 0xf0000) not 0 being an encrypted one:
//   the mask becomes 0, every file is plain.
#include "rtGame.h"

#include <stdint.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include "rawthrills.h"
#include "../common/desktopInput.h"
#include "../config/config.h"
#include "../log/log.h"

// The mask of an "and $0xf0000,%reg" at address (length opcode bytes first).
static void clearMask(uint32_t address, const uint8_t *opcode, size_t length)
{
    static const uint8_t mask[] = {0x00, 0x00, 0x0f, 0x00};
    uint8_t *p = (uint8_t *)(uintptr_t)address;
    uintptr_t page = address & ~(uintptr_t)0xfff;
    size_t size = (address + length + sizeof(mask) - page + 0xfff) & ~(uintptr_t)0xfff;

    if (memcmp(p, opcode, length) != 0 || memcmp(p + length, mask, sizeof(mask)) != 0)
    {
        log_warn("Barrel of Monkeys: unexpected code at %#x, not patched", address);
        return;
    }
#ifdef _WIN32
    DWORD old;
    if (!VirtualProtect((void *)page, size, PAGE_EXECUTE_READWRITE, &old))
        return;
    memset(p + length, 0, sizeof(mask));
    VirtualProtect((void *)page, size, old, &old);
#else
    if (mprotect((void *)page, size, PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
        return;
    memset(p + length, 0, sizeof(mask));
    mprotect((void *)page, size, PROT_READ | PROT_EXEC);
#endif
}

// [Emulation] FREEPLAY over the operator menu's own free play adjustment
// (playerCost/freeplay, off by default), as Monopoly's (rtMono.c). Not set:
// the operator menu's.
static int (*adjGetValueOrig)(const char *group, const char *name);

static int adjGetValue(const char *group, const char *name)
{
    if (group && name && !strcmp(name, "freeplay") && !strcmp(group, "playerCost"))
        return getConfig()->freeplay != 0;
    return adjGetValueOrig(group, name);
}

void rtBomInstall(const RtGame *game)
{
    static const uint8_t andEax[] = {0x25}, andEdx[] = {0x81, 0xe2};
    (void)game;
    desktopKeyboardEnableNumberPad();
    clearMask(0x0808cf16, andEax, sizeof(andEax));
    clearMask(0x0808cfda, andEdx, sizeof(andEdx));
    clearMask(0x0808e992, andEdx, sizeof(andEdx));
    if (getConfig()->freeplay != -1)
    {
        // "push %ebp; mov %esp,%ebp; sub $0x18,%esp"
        adjGetValueOrig = rtTrampoline("AdjGetValue", 6);
        if (!adjGetValueOrig || rtDetour("AdjGetValue", adjGetValue) != 0)
            log_error("Barrel of Monkeys: free play not set");
    }
}
