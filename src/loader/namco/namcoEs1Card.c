// The Banapassport (Amusement IC) card of the Namco ES1 games' readers,
// after the Pacloader fork (banapassport.cpp, nbgiCodec.cpp): a FeliCa chip
// id (IDm and PMm, 32 hex digits) and an NBGIC serial, from which the card's
// 20-digit access code is computed, and its NBGIC header (Blowfish, the
// game's libcrypto) the games decode it from. Made once per installation,
// kept in an ini file of the game's (ChipId, Serial): its server knows the
// user by it. Each game's reader (its BngRw library) is its own.

#ifdef _WIN32
#include "namcoWin.h"
#else
#include <dlfcn.h>
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "namcoEs1Card.h"
#include "namcoEs1Net.h"
#include "../log/log.h"

#define IDM 0x1c
#define PMM 0x24
#define CHIP_ID 0x2c
#define ACCESS_CODE 0x50

// A real card's record ("NBGIC6" at 0x78 is the card type).
static const uint8_t templateRecord[NAMCO_ES1_CARD_RECORD_SIZE] = {
    0x01, 0x01, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x92, 0x2e, 0x58, 0x32, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7f, 0x5c, 0x97, 0x44, 0xf0, 0x88, 0x04, 0x00, 0x43, 0x26,
    0x2c, 0x33, 0x00, 0x04, 0x06, 0x10, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30,
    0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x00, 0x00,
    0x00, 0x00, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30,
    0x30, 0x30, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x4e, 0x42, 0x47, 0x49, 0x43, 0x36, 0x00, 0x00, 0xfa, 0xe9, 0x69, 0x00, 0xf6, 0x03, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};
// ---------------------------------------------------------------------------
// NBGIC6: its data key (the header's Blowfish key), and the access code's
// key (prefix 307, a bit permutation and an addend).

static const uint8_t dataKey[56] = {
    0x4F, 0xFE, 0x5E, 0x7C, 0x5E, 0x3B, 0x70, 0x0D, 0xAE, 0xB6, 0x49, 0xDE, 0x37, 0x96, 0xB2, 0xEC, 0xB7, 0x13, 0xDE,
    0x8F, 0x43, 0x2E, 0xED, 0x77, 0xBA, 0x84, 0x96, 0x1D, 0xA7, 0xC0, 0x88, 0xA4, 0x6C, 0xFB, 0x5A, 0xC8, 0x2E, 0xE0,
    0xF0, 0xB4, 0xF3, 0xE8, 0x54, 0x69, 0x7E, 0x77, 0x20, 0xBE, 0x1A, 0x8C, 0x48, 0x6E, 0x40, 0x7C, 0x7D, 0xD6,
};
static const uint8_t permutation[56] = {
    0x32, 0x03, 0x30, 0x37, 0x16, 0x08, 0x29, 0x09, 0x05, 0x19, 0x13, 0x2E, 0x1D, 0x18, 0x23, 0x2B, 0x15, 0x2A, 0x17,
    0x0F, 0x0B, 0x06, 0x26, 0x14, 0x1E, 0x21, 0x04, 0x0D, 0x00, 0x02, 0x0C, 0x25, 0x34, 0x28, 0x07, 0x1C, 0x1A, 0x2D,
    0x2C, 0x0E, 0x24, 0x31, 0x1B, 0x10, 0x11, 0x2F, 0x27, 0x0A, 0x01, 0x1F, 0x20, 0x33, 0x36, 0x12, 0x35, 0x22,
};
#define ACCESS_ADDEND 0x5B0D3FEA400D5700ULL
#define ACCESS_PRODUCT 307

// The header: version 2.00, "NBGIC6", then (serial, unknown, flags, xor
// check) Blowfish-encrypted, each 32-bit half byte-swapped around it.
static int encodeHeader(uint8_t header[16], uint32_t serial, uint16_t unknown, uint8_t flags)
{
    void *crypto = dlopen("libcrypto.so.0.9.8", RTLD_NOW | RTLD_NOLOAD);
    void (*setKey)(void *, int, const uint8_t *) = crypto ? dlsym(crypto, "BF_set_key") : NULL;
    void (*ecb)(const uint8_t *, uint8_t *, void *, int) = crypto ? dlsym(crypto, "BF_ecb_encrypt") : NULL;
    uint32_t schedule[18 + 4 * 256];
    uint8_t payload[8] = {(uint8_t)serial, (uint8_t)(serial >> 8), (uint8_t)(serial >> 16), (uint8_t)(serial >> 24),
                          (uint8_t)unknown, (uint8_t)(unknown >> 8), flags, 0},
            in[8], out[8];

    if (!setKey || !ecb)
        return 0;
    for (int i = 0; i < 7; i++)
        payload[7] ^= payload[i];
    setKey(schedule, sizeof(dataKey), dataKey);
    for (int half = 0; half < 2; half++)
        for (int b = 0; b < 4; b++)
            in[half * 4 + b] = payload[half * 4 + 3 - b];
    ecb(in, out, schedule, 1); // BF_ENCRYPT
    memset(header, 0, 16);
    header[0] = 0x00;
    header[1] = 0x02;
    memcpy(header + 2, "NBGIC6", 6);
    for (int half = 0; half < 2; half++)
        for (int b = 0; b < 4; b++)
            header[8 + half * 4 + b] = out[half * 4 + 3 - b];
    return 1;
}

static void setBit(uint8_t data[8], int bit, int value)
{
    uint8_t mask = (uint8_t)(1u << (7 - bit % 8));
    if (value)
        data[bit / 8 + 1] |= mask;
    else
        data[bit / 8 + 1] &= (uint8_t)~mask;
}

static void setBits(uint8_t data[8], int start, int bits, uint32_t value)
{
    for (int i = 0; i < bits; i++)
        setBit(data, start + i, (value >> (bits - 1 - i)) & 1);
}

// The access code: "307" and 17 digits.
void namcoEs1CardAccessCode(uint32_t serial, char code[21])
{
    uint32_t product = ACCESS_PRODUCT;
    uint8_t bcc = 0, data[8] = {0}, temp[8] = {0}, result[8], addend[8];
    uint32_t swapped = (serial >> 24) | ((serial >> 8) & 0xff00) | ((serial << 8) & 0xff0000) | (serial << 24);
    unsigned carry = 0;

    for (int i = 0; i < 4; i++)
        bcc ^= (uint8_t)(product >> (i * 8)) ^ (uint8_t)(serial >> (i * 8));
    product = ((product & 3) << 8) | (product >> 2);
    setBits(data, 0, 2, (bcc % 11) & 3);
    setBits(data, 2, 10, product);
    setBits(data, 12, 4, 0);
    setBits(data, 16, 32, swapped);
    setBits(data, 48, 8, bcc);
    for (int i = 0; i < 56; i++)
        if (data[i / 8 + 1] & (1u << (7 - i % 8)))
            setBit(temp, permutation[i] % 56, 1);
    // temp + the addend's bytes in memory order (little-endian), big-endian
    uint64_t a = ACCESS_ADDEND;
    memcpy(addend, &a, 8);
    for (int i = 7; i >= 0; i--)
    {
        unsigned sum = temp[i] + addend[i] + carry;
        result[i] = (uint8_t)sum;
        carry = sum >> 8;
    }
    // 17 decimal digits of the big-endian result
    char reversed[32];
    int count = 0;
    for (;;)
    {
        unsigned remainder = 0, nonzero = 0;
        for (int i = 0; i < 8; i++)
        {
            unsigned dividend = (remainder << 8) + result[i];
            result[i] = (uint8_t)(dividend / 10);
            remainder = dividend % 10;
            nonzero |= result[i];
        }
        if ((!nonzero && !remainder) || count == 31)
            break;
        reversed[count++] = (char)('0' + remainder);
    }
    while (count < 17)
        reversed[count++] = '0';
    memcpy(code, "307", 3);
    for (int i = 0; i < 17; i++)
        code[3 + i] = reversed[16 - i];
    code[20] = 0;
}

// ---------------------------------------------------------------------------
// The card's identity.

static int hexDigit(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// The directories of a file's path made (as mkdir -p).
static void makeDirectories(const char *path)
{
    char dir[512];
    snprintf(dir, sizeof(dir), "%s", path);
    for (char *p = dir + 1; *p; p++)
        if (*p == '/')
        {
            *p = 0;
            mkdir(dir, 0755);
            *p = '/';
        }
}

int namcoEs1CardLoad(NamcoEs1Card *card, const char *path, const char *comment)
{
    char chip[64] = "", line[128];
    unsigned serial = 0;
    FILE *f = fopen(path, "r");

    while (f && fgets(line, sizeof(line), f))
    {
        sscanf(line, "ChipId = %63s", chip);
        sscanf(line, "ChipId=%63s", chip);
        if (sscanf(line, "Serial = %x", &serial) != 1)
            sscanf(line, "Serial=%x", &serial);
    }
    if (f)
        fclose(f);
    if (strlen(chip) != 32 || !serial)
    {
        // A new card: a random IDm on the default PMm, a random serial.
        srand((unsigned)time(NULL) ^ (unsigned)getpid() << 8);
        snprintf(chip, sizeof(chip), "%08X%08X43262C3300040610", (unsigned)rand() ^ (unsigned)rand() << 16,
                 (unsigned)rand() ^ (unsigned)rand() << 16);
        serial = ((unsigned)rand() ^ (unsigned)rand() << 16) & 0x00ffffff;
        if (!serial)
            serial = 0x0069e9fa;
        makeDirectories(path);
        if ((f = fopen(path, "w")))
        {
            fprintf(f, "%sChipId = %s\nSerial = %06X\n", comment ? comment : "", chip, serial);
            fclose(f);
        }
    }
    memset(card, 0, sizeof(*card));
    memcpy(card->chipId, chip, 32);
    card->serial = serial;
    memcpy(card->record, templateRecord, sizeof(card->record));
    for (int i = 0; i < 8; i++)
    {
        card->record[IDM + i] = (uint8_t)(hexDigit(chip[2 * i]) << 4 | hexDigit(chip[2 * i + 1]));
        card->record[PMM + i] = (uint8_t)(hexDigit(chip[16 + 2 * i]) << 4 | hexDigit(chip[16 + 2 * i + 1]));
    }
    namcoEs1CardAccessCode(serial, card->accessCode);
    memcpy(card->record + CHIP_ID, chip, 32);
    memset(card->record + ACCESS_CODE, 0, 32);
    memcpy(card->record + ACCESS_CODE, card->accessCode, 20);
    int ok = encodeHeader(card->header, serial, 0x03f6, 0);
    if (!ok)
        log_error("Namco ES1: the card's NBGIC header could not be made");
    if (namcoEs1NetTrace)
        fprintf(stderr, "Namco ES1 card: chip %s, access code %s\n", chip, card->accessCode);
    return ok;
}
