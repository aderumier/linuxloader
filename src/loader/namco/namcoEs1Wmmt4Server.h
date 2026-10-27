#ifndef NAMCO_ES1_WMMT4_SERVER_H
#define NAMCO_ES1_WMMT4_SERVER_H

#include <stddef.h>
#include <stdint.h>

#include "namcoEs1Net.h"

// Wangan Midnight Maximum Tune 4's own online server, answered by the
// loader through the Namco ES1 network layer (namcoEs1Net.h): its protobuf
// RPCs, for the cards' users, cars and progress.

// The game server's RPCs and resources (namcoEs1Wmmt4Rpc.c).
void wmmt4RpcHandle(const char *path, const uint8_t *body, size_t length, NamcoEs1Response *response);

// The Banapassport card reader (namcoEs1Wmmt4Card.c).
void namcoEs1Wmmt4CardInstall(void);

#endif // NAMCO_ES1_WMMT4_SERVER_H
