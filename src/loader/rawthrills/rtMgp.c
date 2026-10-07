// MotoGP (Raw Thrills, g6): the game's own install (rtGames.c's .install).
//
// Linked cabinets (LAN play): each needs its own number, the adjustment
// "gameOptions/LANCabNumber" (1 by default, set in the test menu); two with
// the same one raise DUP_CAB_NUM in the attract mode. [Network]
// CABINET_NUMBER, 1..8, sets it over the saved value (a read-only install
// could not keep it): the game reads its adjustments through AdjGetInt
// (0x81a11c0, "sub $0x1c,%esp; mov 0x24(%esp),%eax"), which is wrapped. The
// cabinet's eth0 is simulated (rawthrills.c): [Network] NIC_NAME names the
// host's adapter the link goes through.
//
// The wheel's force feedback: rtMgpFfb.c.

#include <stdint.h>
#include <string.h>

#include "rawthrills.h"
#include "../config/config.h"
#include "../log/log.h"

#define ADJ_GET_INT_PROLOGUE 7

static int cabinetNumber;
static int (*adjGetIntOrig)(const char *section, const char *name);

static int adjGetInt(const char *section, const char *name)
{
    if (section && name && !strcmp(section, "gameOptions") && !strcmp(name, "LANCabNumber"))
        return cabinetNumber;
    return adjGetIntOrig(section, name);
}

static void installCabinetNumber(void)
{
    int n = getConfig()->cabinetNumber;

    if (n < 1 || n > 8)
        return;
    *(void **)&adjGetIntOrig = rtTrampoline("AdjGetInt", ADJ_GET_INT_PROLOGUE);
    if (!adjGetIntOrig || rtDetour("AdjGetInt", (void *)adjGetInt) != 0)
    {
        log_warn("Raw Thrills: MotoGP's cabinet number not set (AdjGetInt not found)");
        return;
    }
    cabinetNumber = n;
    log_info("Raw Thrills: MotoGP LAN cabinet number %d", n);
}

void rtMgpInstall(const RtGame *game)
{
    (void)game;
    rtMgpFfbInstall();
    installCabinetNumber();
}
