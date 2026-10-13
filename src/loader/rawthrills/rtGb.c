// Ghostbusters Arcade: enable its IR backend, handle an absent shader backup
// listed in the shipping integrity manifest, and give its memory pools room
// for the test menu's saves.

#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "rawthrills.h"
#include "../log/log.h"

static int (*inputInitOrig)(int flags);
static int (*checkFileOrig)(const char *path, void *buffer, int length);

static int inputInit(int flags)
{
    // This build requests 0x482 even though its default gun map needs IR.
    return inputInitOrig(flags | 4);
}

static int checkFile(const char *path, void *buffer, int length)
{
    static const char backup[] = "/pm/g6/ghostb/data/prod/shaders/shader7_sk/vert.gls.bak";
    char local[PATH_MAX];

    // Only the checksum-only request for this unused, missing backup is
    // exempt. A present backup and every runtime asset are still checked.
    if (path && !buffer && !strcmp(path, backup))
    {
        int n = snprintf(local, sizeof(local), "%s/%s", rtGameDir(), backup + 4);
        if (n > 0 && n < (int)sizeof(local) && access(local, F_OK) != 0 && errno == ENOENT)
            return 0;
    }
    return checkFileOrig(path, buffer, length);
}

// The engine's memory pools (MMS_Init, 0x80d0420, from 0x807f219): block
// counts per class at 0x8a75060, for the sizes at 0x8a75020 (32 bytes to
// 512 KB). They never grow, and a class that is full hands the request up
// the ladder: the boot already fills the 32, 64 and 512 byte classes, and
// the test menu's save (its audit XML trees, recenthistory's 7000 nodes)
// then takes a 512 KB block per small object until that class is empty too
// and MMS_Alloc retries forever ("could not find requested 1 blocks in pool
// 524288"): the game hangs on save. The five small classes get 4 times their
// blocks (about 74 MB more): nothing overflows at boot or on save any more.
// Not much further: a class holds at most 63 sub pools of 8192 blocks, which
// the 64 byte class (81920 blocks) passes at 7 times.
#define GB_POOL_COUNTS 0x08a75060u
#define GB_SMALL_CLASSES 5

static void growSmallPools(void)
{
    volatile uint32_t *counts = (volatile uint32_t *)(uintptr_t)GB_POOL_COUNTS;
    for (int i = 0; i < GB_SMALL_CLASSES; i++)
        counts[i] *= 4;
}

void rtGbInstall(const RtGame *game)
{
    (void)game;
    growSmallPools();
    inputInitOrig = rtTrampoline("InputInit", 6);
    if (!inputInitOrig || rtDetour("InputInit", inputInit) != 0)
        log_error("Ghostbusters: IR input backend could not be enabled");
    // push ebp; mov esp,ebp; sub $0x1d8,esp (9 whole bytes).
    checkFileOrig = rtTrampoline("CheckFileIntegrity", 9);
    if (!checkFileOrig || rtDetour("CheckFileIntegrity", checkFile) != 0)
        log_error("Ghostbusters: missing shader backup exception could not be installed");
}
