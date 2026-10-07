#ifndef NAMCO_ES1_GUNDAM_SERVER_H
#define NAMCO_ES1_GUNDAM_SERVER_H

#include <stddef.h>
#include <stdint.h>

#include "namcoEs1Net.h"

// Gundam: Bonds of the Battlefield's own online servers, answered by the
// loader through the Namco ES1 network layer (namcoEs1Net.h):
// namcoEs1GundamServer.c.

// Its v403 database server (protobuf over HTTPS): the card's pilots.
void gundamServerHandle(const char *host, const char *path, const uint8_t *body, size_t length,
                        NamcoEs1Response *response);
// Its matching servers' ports (TCP): the loader's port answering one.
uint16_t gundamOnlinePort(uint16_t gamePort);
// Its game configuration's time set to now (namcoEs1Gundam.c).
void gundamConfigFetched(void);

#endif // NAMCO_ES1_GUNDAM_SERVER_H
