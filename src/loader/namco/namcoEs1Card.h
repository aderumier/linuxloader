#ifndef NAMCO_ES1_CARD_H
#define NAMCO_ES1_CARD_H

#include <stdint.h>

// The Banapassport card of the Namco ES1 games' readers (namcoEs1Card.c).

#define NAMCO_ES1_CARD_RECORD_SIZE 168

typedef struct
{
    char chipId[33];     // IDm then PMm, hex
    uint32_t serial;     // NBGIC
    char accessCode[21]; // "307" and 17 digits
    // The reader's record of it: a real card's, its IDm at 0x1c, PMm at
    // 0x24, chip id at 0x2c, access code at 0x50.
    uint8_t record[NAMCO_ES1_CARD_RECORD_SIZE];
    uint8_t header[16]; // its NBGIC header (the auth request's)
} NamcoEs1Card;

// The card kept in path (ini: ChipId, Serial), made the first time (path's
// directories too, comment, "; " lines, at its top). 0 if its NBGIC header
// could not be made (no libcrypto.so.0.9.8 loaded); the rest is filled.
int namcoEs1CardLoad(NamcoEs1Card *card, const char *path, const char *comment);

// The access code ("307" and 17 digits) from an NBGIC serial.
void namcoEs1CardAccessCode(uint32_t serial, char code[21]);

#endif // NAMCO_ES1_CARD_H
