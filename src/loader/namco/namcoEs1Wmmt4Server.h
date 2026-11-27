#ifndef NAMCO_ES1_WMMT4_SERVER_H
#define NAMCO_ES1_WMMT4_SERVER_H

#include <stddef.h>
#include <stdint.h>

#include "namcoEs1Net.h"

// Wangan Midnight Maximum Tune 4's own online server, answered by the
// loader through the Namco ES1 network layer (namcoEs1Net.h): its protobuf
// RPCs, for the cards' users, cars and progress.

// The game server's RPCs and resources (namcoEs1Wmmt4Rpc.c; 5DX+'s:
// namcoEs1Wmmt5Rpc.c).
void wmmt4RpcHandle(const char *path, const uint8_t *body, size_t length, NamcoEs1Response *response);
void wmmt5RpcHandle(const char *path, const uint8_t *body, size_t length, NamcoEs1Response *response);

// The Banapassport card reader (namcoEs1Wmmt4Card.c), and its card's
// 168-byte record for 5DX+'s reader.
void namcoEs1Wmmt4CardInstall(void);
const uint8_t *namcoEs1Wmmt4CardRecord(void);

#endif // NAMCO_ES1_WMMT4_SERVER_H
