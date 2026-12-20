#ifndef IGS_ONLINE_H
#define IGS_ONLINE_H

// The IGS online games' servers (IGS's, gone), answered in the loader:
// igsOnline.c the link (KoTCP), the ciphers and the storage, the game's
// servers igsOnlineWedo.c (We Dancing Online 2) and igsOnlinePm3.c
// (Percussion Master 3). They listen on 127.0.0.1 at the game's own ports;
// the game's connections out of the machine go there and its server's name
// resolves there. A second loader on the same machine finds the ports taken
// and its game uses the first one's server (versus between the two).

#include <stddef.h>
#include <stdint.h>

#include "igsGame.h"

enum
{
    IGS_ONLINE_NONE,
    IGS_ONLINE_WEDO, // We Dancing Online 2 (KoNet, port 10000)
    IGS_ONLINE_PM3,  // Percussion Master 3 (port 9999, its patch client 9998)
};

// IgsGame.onlineApi: the game's functions and data the server uses.
// We Dancing Online 2: its Lua 5.1 and SQLite (linked in), the lucky bag
// script and the market's database read with them.
enum
{
    WEDO_LUA_NEWSTATE,
    WEDO_LUA_OPENLIBS,
    WEDO_LUA_LOADBUFFER,
    WEDO_LUA_PCALL,
    WEDO_LUA_GETFIELD,
    WEDO_LUA_RAWGETI,
    WEDO_LUA_TONUMBER,
    WEDO_LUA_TOLSTRING,
    WEDO_LUA_OBJLEN,
    WEDO_LUA_SETTOP,
    WEDO_LUA_TYPE,
    WEDO_LUA_CLOSE,
    WEDO_SQL_OPEN,
    WEDO_SQL_PREPARE,
    WEDO_SQL_STEP,
    WEDO_SQL_TEXT,
    WEDO_SQL_INT,
    WEDO_SQL_FINALIZE,
    WEDO_SQL_CLOSE,
    WEDO_API_COUNT
};

// Percussion Master 3: IGS's sample event boards and tickers in the game
// (BoardInfo::SetFakeData, RunWordInfo::SetFakeData), the server's texts.
enum
{
    PM3_BOARD_KINDS,     // u8[19]
    PM3_BOARD_TEXTS,     // char[19][256], Big5
    PM3_CONTEST_TEXT_11, // char[256] each: boards 11, 12, 13, 14, 22
    PM3_CONTEST_TEXT_12,
    PM3_CONTEST_TEXT_13,
    PM3_CONTEST_TEXT_14,
    PM3_CONTEST_TEXT_22,
    PM3_BOARD_SONGS_24,  // u32[5] each: boards 24, 21, 19
    PM3_BOARD_SONGS_21,
    PM3_BOARD_SONGS_19,
    PM3_TICKERS,         // char[128] per kind + 2
    PM3_API_COUNT
};

// From igsInit, in the game's directory, before the game runs (its own
// thread: the game's Lua and SQLite are called there).
void igsOnlineInstall(const IgsGame *game, const char *gameDir);
// The game's connections out of the machine: to the loader's servers.
int igsOnlineActive(void);

// ---------------------------------------------------------------------------
// For the game servers.

typedef struct
{
    uint8_t *data;
    size_t length, capacity;
} IgsBuf;

void bufU8(IgsBuf *b, uint32_t v);
void bufU16(IgsBuf *b, uint32_t v);
void bufU32(IgsBuf *b, uint32_t v);
void bufU64(IgsBuf *b, uint64_t v);
void bufRaw(IgsBuf *b, const void *data, size_t n);
void bufStr(IgsBuf *b, const void *s, size_t sLength, size_t n); // fixed n bytes, zero-padded
void bufZero(IgsBuf *b, size_t n);
void bufFree(IgsBuf *b);

typedef struct
{
    const uint8_t *data;
    size_t length, at;
    int bad; // read past the end
} IgsRd;

uint32_t rdU8(IgsRd *r);
uint32_t rdU16(IgsRd *r);
uint32_t rdU32(IgsRd *r);
uint64_t rdU64(IgsRd *r);
const uint8_t *rdRaw(IgsRd *r, size_t n);
size_t rdLeft(const IgsRd *r);

uint16_t igsCrc16(const uint8_t *data, size_t n); // CRC-16/ARC
void igsAesEcb(const uint8_t *key, int keyBytes, uint8_t *data, size_t n, int decrypt);
void igsHmacMd5(const uint8_t *key, size_t keyLength, const uint8_t *data, size_t n, uint8_t out[16]);
void igsRandom(void *out, size_t n);
// zlib's compress / uncompress, the game's (it imports zlib); 0 on success
int igsCompress(uint8_t *out, unsigned long *outLength, const uint8_t *in, unsigned long n);
int igsUncompress(uint8_t *out, unsigned long *outLength, const uint8_t *in, unsigned long n);

// The link: KoTCP frames (u16 length, the bytes; 0x4bff a ping, 0x4fff
// its answer, both answered here).
typedef struct IgsLink IgsLink;
int igsLinkRecv(IgsLink *link, uint8_t *frame, size_t max); // its length, < 0: closed
int igsLinkSend(IgsLink *link, const uint8_t *frame, size_t n);
const char *igsLinkName(const IgsLink *link);

// A game server: one thread per link, the server's lock held while a
// frame is handled (igsOnlineLock).
typedef struct
{
    const char *name;
    uint16_t port;
    size_t maxFrame;
    void *(*open)(IgsLink *link);             // a link's state
    int (*frame)(void *state, const uint8_t *frame, size_t n); // 0: close the link
    void (*close)(void *state);
} IgsServer;

void igsOnlineServe(const IgsServer *server);
void igsOnlineLock(void);
void igsOnlineUnlock(void);
#ifdef _WIN32
void igsOnlineLog(const char *format, ...) __attribute__((format(gnu_printf, 1, 2)));
#else
void igsOnlineLog(const char *format, ...) __attribute__((format(printf, 1, 2)));
#endif
extern int igsOnlineVerbose; // IGS_ONLINE_LOG=1: every message

// The server's files: <game>/online/<name>
const char *igsOnlinePath(const char *name);
int igsOnlineSave(const char *name, const void *data, size_t n); // whole file, replaced atomically
uint8_t *igsOnlineLoad(const char *name, size_t *n);            // malloc'd, NULL: none
void igsOnlineAppend(const char *name, const void *data, size_t n);

// Key=value records (one per line, values decimal or hex for bytes).
typedef struct
{
    char **keys, **values;
    size_t count;
} IgsKv;
void kvParse(IgsKv *kv, const char *text);
const char *kvGet(const IgsKv *kv, const char *key);
int64_t kvInt(const IgsKv *kv, const char *key, int64_t fallback);
size_t kvHex(const IgsKv *kv, const char *key, uint8_t *out, size_t max);
void kvFree(IgsKv *kv);
void kvPutInt(IgsBuf *b, const char *key, int64_t v);
void kvPutHex(IgsBuf *b, const char *key, const uint8_t *data, size_t n);
void kvPutText(IgsBuf *b, const char *key, const char *text); // no newlines in text

int64_t igsNow(void);

void igsOnlineWedoStart(const IgsGame *game, const char *gameDir);
void igsOnlinePm3Start(const IgsGame *game, const char *gameDir);

#endif
