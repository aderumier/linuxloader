// WMMT4's Banapassport (Amusement IC) card reader, after the Pacloader fork
// (es1Wmmt4Card.cpp). The game drives the reader through its BngRw library
// (linked in): its calls are answered here, their completion callbacks
// called at once, and a card is on the reader as soon as the game waits for
// one. The card (namcoEs1Card.c): made once per installation, kept in
// save/server/card.ini (ChipId, Serial): the game server
// (namcoEs1Wmmt4Rpc.c) knows the user by it.

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "namcoEs1Card.h"
#include "namcoEs1Wmmt4Server.h"
#include "../../minhook/include/MinHook.h"
#include "../log/log.h"

#define CARD_FILE "save/server/card.ini"
#define NBGIC_HEADER 0x13f // in the auth request's buffer

#define BNG_OK 1
#define BNG_BAD_DEVICE (-100)
#define BNG_NO_CARD (-102)

static NamcoEs1Card card;
static int cardPresent;

static void loadCard(void)
{
    static int loaded;
    if (loaded)
        return;
    loaded = 1;
    namcoEs1CardLoad(&card, CARD_FILE,
                     "; The Banapassport card the loader's reader holds (WMMT4): its FeliCa chip id\n"
                     "; (IDm then PMm) and its NBGIC serial (hex), which its access code is made from.\n"
                     "; The game server knows its user by them: keep this file with save/server/.\n");
}

// ---------------------------------------------------------------------------
// The BngRw library's calls (two readers: 0 and 1).

typedef void (*Done)(int device, int status, void *user);
typedef void (*Touched)(int device, int status, void *record, void *user);

static int badDevice(int device)
{
    return device < 0 || device > 1;
}

static int complete(int device, Done done, void *user)
{
    if (badDevice(device))
        return BNG_BAD_DEVICE;
    if (done)
        done(device, 0, user);
    return BNG_OK;
}

__attribute__((force_align_arg_pointer)) static int readerReady(int device)
{
    return badDevice(device) ? BNG_BAD_DEVICE : BNG_OK;
}

__attribute__((force_align_arg_pointer)) static int reset(int device, Done done, void *user)
{
    return complete(device, done, user);
}

__attribute__((force_align_arg_pointer)) static int attach(int device, int a, int b, int c, Done done, void *user)
{
    (void)a;
    (void)b;
    (void)c;
    return complete(device, done, user);
}

__attribute__((force_align_arg_pointer)) static int request(int device, int value, Done done, void *user)
{
    (void)value;
    return complete(device, done, user); // LED, beep
}

// The card's authentication: its NBGIC header into the request's buffer.
__attribute__((force_align_arg_pointer)) static int auth(int device, int a, int b, const void *version,
                                                         const char *requestText, const char *extra, Done done,
                                                         void *user)
{
    (void)a;
    (void)b;
    (void)version;
    (void)requestText;
    (void)extra;
    if (badDevice(device))
        return BNG_BAD_DEVICE;
    if (!cardPresent || !user)
        return BNG_NO_CARD;
    memcpy((uint8_t *)user + NBGIC_HEADER, card.header, sizeof(card.header));
    return complete(device, done, user);
}

// Waiting for a card: there is one (it is put on the reader then).
__attribute__((force_align_arg_pointer)) static int waitTouch(int device, int a, int b, Touched touched, void *user)
{
    (void)a;
    (void)b;
    if (badDevice(device))
        return BNG_BAD_DEVICE;
    cardPresent = 1;
    if (namcoEs1NetTrace)
        fprintf(stderr, "WMMT4 card: on reader %d\n", device);
    if (touched)
        touched(device, 0, card.record, user);
    return BNG_OK;
}

static void detour(uint32_t address, void *replacement)
{
    static const uint8_t entry[] = {0x55, 0x89, 0xe5};
    void *original;
    if (memcmp((const void *)(uintptr_t)address, entry, sizeof(entry)) != 0 ||
        MH_CreateHook((void *)(uintptr_t)address, replacement, &original) != MH_OK ||
        MH_EnableHook((void *)(uintptr_t)address) != MH_OK)
        log_error("WMMT4: card reader: cannot hook %#x", address);
}

void namcoEs1Wmmt4CardInstall(void)
{
    loadCard();
    MH_Initialize(); // already done is fine
    detour(0x08ac3e40, (void *)readerReady); // BngRw reader ready
    detour(0x08ac3182, (void *)readerReady); // reader start
    detour(0x08ac3ecc, (void *)attach);      // BngRwAttach
    detour(0x08ac39b0, (void *)reset);       // BngRwDevReset
    detour(0x08ac3774, (void *)request);     // BngRwReqLed
    detour(0x08ac3654, (void *)request);     // BngRwReqBeep
    detour(0x08ac3ad6, (void *)auth);        // BngRwReqAiccAuth
    detour(0x08ac387e, (void *)waitTouch);   // BngRwReqWaitTouch
}

// The card for another game's reader (5DX+, namcoEs1Wmmt5.c): its 168-byte
// record, the identity made or read once (save/server/card.ini).
const uint8_t *namcoEs1Wmmt4CardRecord(void)
{
    loadCard();
    return card.record;
}
