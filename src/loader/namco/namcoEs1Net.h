#ifndef NAMCO_ES1_NET_H
#define NAMCO_ES1_NET_H

#include <stddef.h>
#include <stdint.h>

// The Namco ES1 games' online services, answered by the loader: ALL.Net,
// Mucha and each game's own server (namcoEs1NetServer.c), reached through
// namcoEs1Net.c (names, connections, curl, TLS on the game's OpenSSL).

// The services' address: the shop's router on the cabinet's LAN, whose
// connections are the loader's server.
#define NAMCO_ES1_NET_ADDRESS "192.168.92.254"

typedef struct
{
    int status;              // HTTP status
    const char *contentType; // static
    uint8_t *body;           // malloc'd (or NULL)
    size_t length;
} NamcoEs1Response;

// One request to a game's server: the host it was sent to, its path and
// body.
typedef void (*NamcoEs1Handler)(const char *host, const char *path, const uint8_t *body, size_t length,
                                NamcoEs1Response *response);

// What is a game's own.
typedef struct
{
    // Its services' names (NULL-terminated, or NULL), beside ALL.Net's
    // (naominet.jp), Mucha's and the shop's routers (*.loc).
    const char *const *names;
    // ALL.Net's "host" answer (NULL: the address, port 9002; Gundam names
    // its services after it, <service>.<host>).
    const char *allnetHost;
    // Its requests other than ALL.Net's and Mucha's (NULL: none, 404).
    NamcoEs1Handler handle;
    // Another address (network order) and port of its servers, or NULL
    // (5DX+'s terminal proxy).
    int (*ownServer)(uint32_t address, uint16_t port);
} NamcoEs1NetGame;

// The redirections to the loader's server, the server itself, for game
// (kept: static).
void namcoEs1NetInstall(const NamcoEs1NetGame *game);
#ifdef _WIN32
// No libcurl on Windows: the game's curl calls answered (namcoEs1Net.c).
void namcoEs1WinCurl(void);
#endif

// The game installed (namcoEs1NetServer.c's dispatch).
const NamcoEs1NetGame *namcoEs1NetGame(void);
// One request (namcoEs1NetServer.c): ALL.Net, Mucha or the game's.
void namcoEs1NetHandle(const char *host, const char *path, const uint8_t *body, size_t length,
                       NamcoEs1Response *response);

// A TLS service of a game's own (its own protocol over TLS, the loader's
// certificate): a listener on 127.0.0.1, its port (0 on failure); each
// connection's stream given to serve (in a thread of its own).
typedef struct NamcoEs1Stream NamcoEs1Stream;
typedef void (*NamcoEs1StreamServe)(NamcoEs1Stream *stream, void *arg);
uint16_t namcoEs1TlsService(NamcoEs1StreamServe serve, void *arg);
int namcoEs1StreamRead(NamcoEs1Stream *stream, void *buffer, int size);
int namcoEs1StreamWrite(NamcoEs1Stream *stream, const void *buffer, int size);

// NAMCO_NET_TRACE (or WMMT4_SERVER_TRACE) set: the requests and answers on
// stderr.
extern int namcoEs1NetTrace;

#endif // NAMCO_ES1_NET_H
