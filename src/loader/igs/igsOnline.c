// The IGS online games' servers in the loader (see igsOnline.h): the link
// (KoTCP over TCP on 127.0.0.1), the ciphers the games use (AES-128/256
// ECB, HMAC-MD5, CRC-16/ARC), zlib through the game's own, the server's
// files in the game's directory (online/).

#ifdef _WIN32
#ifdef _WIN32
#define __USE_MINGW_ANSI_STDIO 1 // %zu, %lld
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#include "igsWin.h"
typedef int socklen_t;
#define closeSocket closesocket
#else
#include <arpa/inet.h>
#include <dlfcn.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#define closeSocket close
#endif

#include "igsOnline.h"
#include "../common/importHook.h"
#include "../log/log.h"

int igsOnlineVerbose;
static int active;
static char dataDir[1024];
static pthread_mutex_t serverLock = PTHREAD_MUTEX_INITIALIZER;

int igsOnlineActive(void)
{
    return active;
}

void igsOnlineLock(void)
{
    pthread_mutex_lock(&serverLock);
}

void igsOnlineUnlock(void)
{
    pthread_mutex_unlock(&serverLock);
}

void igsOnlineLog(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    printf("IGS online: ");
    vprintf(format, args);
    printf("\n");
    fflush(stdout);
    va_end(args);
}

int64_t igsNow(void)
{
    return (int64_t)time(NULL);
}

// ---------------------------------------------------------------------------
// Buffers.

static void bufGrow(IgsBuf *b, size_t n)
{
    if (b->length + n <= b->capacity)
        return;
    size_t capacity = b->capacity ? b->capacity * 2 : 256;
    while (capacity < b->length + n)
        capacity *= 2;
    b->data = realloc(b->data, capacity);
    b->capacity = capacity;
}

void bufRaw(IgsBuf *b, const void *data, size_t n)
{
    bufGrow(b, n);
    if (data)
        memcpy(b->data + b->length, data, n);
    else
        memset(b->data + b->length, 0, n);
    b->length += n;
}

void bufZero(IgsBuf *b, size_t n)
{
    bufRaw(b, NULL, n);
}

void bufU8(IgsBuf *b, uint32_t v)
{
    uint8_t x = (uint8_t)v;
    bufRaw(b, &x, 1);
}

void bufU16(IgsBuf *b, uint32_t v)
{
    uint8_t x[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
    bufRaw(b, x, 2);
}

void bufU32(IgsBuf *b, uint32_t v)
{
    uint8_t x[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    bufRaw(b, x, 4);
}

void bufU64(IgsBuf *b, uint64_t v)
{
    bufU32(b, (uint32_t)v);
    bufU32(b, (uint32_t)(v >> 32));
}

void bufStr(IgsBuf *b, const void *s, size_t sLength, size_t n)
{
    size_t k = sLength < n ? sLength : n;
    bufRaw(b, s, k);
    bufZero(b, n - k);
}

void bufFree(IgsBuf *b)
{
    free(b->data);
    memset(b, 0, sizeof(*b));
}

const uint8_t *rdRaw(IgsRd *r, size_t n)
{
    static const uint8_t zeros[64];
    if (r->at + n > r->length)
    {
        r->bad = 1;
        r->at = r->length;
        return n <= sizeof(zeros) ? zeros : NULL;
    }
    const uint8_t *p = r->data + r->at;
    r->at += n;
    return p;
}

uint32_t rdU8(IgsRd *r)
{
    return rdRaw(r, 1)[0];
}

uint32_t rdU16(IgsRd *r)
{
    const uint8_t *p = rdRaw(r, 2);
    return (uint32_t)(p[0] | p[1] << 8);
}

uint32_t rdU32(IgsRd *r)
{
    const uint8_t *p = rdRaw(r, 4);
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

uint64_t rdU64(IgsRd *r)
{
    uint64_t lo = rdU32(r);
    return lo | (uint64_t)rdU32(r) << 32;
}

size_t rdLeft(const IgsRd *r)
{
    return r->length - r->at;
}

// ---------------------------------------------------------------------------
// CRC-16/ARC (the Ko library's hash_CRC16: poly 0xa001 reflected, 0 first).

uint16_t igsCrc16(const uint8_t *data, size_t n)
{
    uint16_t crc = 0;
    for (size_t i = 0; i < n; i++)
    {
        crc ^= data[i];
        for (int k = 0; k < 8; k++)
            crc = (uint16_t)(crc & 1 ? (crc >> 1) ^ 0xa001 : crc >> 1);
    }
    return crc;
}

// ---------------------------------------------------------------------------
// AES (FIPS-197), ECB, 128- or 256-bit keys.

static uint8_t sbox[256], inverse[256];

static uint8_t xtime(uint8_t x)
{
    return (uint8_t)(x << 1 ^ (x & 0x80 ? 0x1b : 0));
}

static uint8_t gmul(uint8_t a, uint8_t b)
{
    uint8_t p = 0;
    for (int i = 0; i < 8; i++, b >>= 1, a = xtime(a))
        if (b & 1)
            p ^= a;
    return p;
}

static void aesTables(void)
{
    // the S-box from the multiplicative inverse and the affine map
    uint8_t p = 1, q = 1;
    do
    {
        p = p ^ (uint8_t)(p << 1) ^ (p & 0x80 ? 0x1b : 0);
        q ^= (uint8_t)(q << 1);
        q ^= (uint8_t)(q << 2);
        q ^= (uint8_t)(q << 4);
        if (q & 0x80)
            q ^= 0x09;
        uint8_t x = q ^ (uint8_t)(q << 1 | q >> 7) ^ (uint8_t)(q << 2 | q >> 6) ^ (uint8_t)(q << 3 | q >> 5) ^
                    (uint8_t)(q << 4 | q >> 4);
        sbox[p] = x ^ 0x63;
    } while (p != 1);
    sbox[0] = 0x63;
    for (int i = 0; i < 256; i++)
        inverse[sbox[i]] = (uint8_t)i;
}

static int aesExpand(const uint8_t *key, int keyBytes, uint8_t *round)
{
    int nk = keyBytes / 4, rounds = nk + 6;
    uint8_t rcon = 1;
    memcpy(round, key, (size_t)keyBytes);
    for (int i = nk; i < 4 * (rounds + 1); i++)
    {
        uint8_t t[4];
        memcpy(t, round + 4 * (i - 1), 4);
        if (i % nk == 0)
        {
            uint8_t u = t[0];
            t[0] = sbox[t[1]] ^ rcon;
            t[1] = sbox[t[2]];
            t[2] = sbox[t[3]];
            t[3] = sbox[u];
            rcon = xtime(rcon);
        }
        else if (nk > 6 && i % nk == 4)
            for (int k = 0; k < 4; k++)
                t[k] = sbox[t[k]];
        for (int k = 0; k < 4; k++)
            round[4 * i + k] = round[4 * (i - nk) + k] ^ t[k];
    }
    return rounds;
}

static void aesBlock(const uint8_t *round, int rounds, uint8_t *s, int decrypt)
{
    uint8_t t[16];
    if (!decrypt)
    {
        for (int k = 0; k < 16; k++)
            s[k] ^= round[k];
        for (int r = 1; r <= rounds; r++)
        {
            for (int k = 0; k < 16; k++)
                t[k] = sbox[s[(k + 4 * (k % 4)) % 16]]; // SubBytes, ShiftRows
            if (r < rounds)
                for (int c = 0; c < 4; c++)
                {
                    uint8_t *x = t + 4 * c, a = x[0], b = x[1], d = x[2], e = x[3], all = a ^ b ^ d ^ e;
                    x[0] ^= all ^ xtime(a ^ b);
                    x[1] ^= all ^ xtime(b ^ d);
                    x[2] ^= all ^ xtime(d ^ e);
                    x[3] ^= all ^ xtime(e ^ a);
                }
            for (int k = 0; k < 16; k++)
                s[k] = t[k] ^ round[16 * r + k];
        }
        return;
    }
    for (int k = 0; k < 16; k++)
        s[k] ^= round[16 * rounds + k];
    for (int r = rounds - 1; r >= 0; r--)
    {
        for (int k = 0; k < 16; k++)
            t[(k + 4 * (k % 4)) % 16] = inverse[s[k]]; // InvShiftRows, InvSubBytes
        for (int k = 0; k < 16; k++)
            s[k] = t[k] ^ round[16 * r + k];
        if (r > 0)
            for (int c = 0; c < 4; c++)
            {
                uint8_t *x = s + 4 * c, a = x[0], b = x[1], d = x[2], e = x[3];
                x[0] = gmul(a, 14) ^ gmul(b, 11) ^ gmul(d, 13) ^ gmul(e, 9);
                x[1] = gmul(a, 9) ^ gmul(b, 14) ^ gmul(d, 11) ^ gmul(e, 13);
                x[2] = gmul(a, 13) ^ gmul(b, 9) ^ gmul(d, 14) ^ gmul(e, 11);
                x[3] = gmul(a, 11) ^ gmul(b, 13) ^ gmul(d, 9) ^ gmul(e, 14);
            }
    }
}

void igsAesEcb(const uint8_t *key, int keyBytes, uint8_t *data, size_t n, int decrypt)
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    uint8_t round[240];
    pthread_once(&once, aesTables);
    int rounds = aesExpand(key, keyBytes, round);
    for (size_t at = 0; at + 16 <= n; at += 16)
        aesBlock(round, rounds, data + at, decrypt);
}

// ---------------------------------------------------------------------------
// MD5 (RFC 1321), HMAC-MD5 (RFC 2104).

typedef struct
{
    uint32_t h[4];
    uint64_t length;
    uint8_t block[64];
    size_t used;
} Md5;

static void md5Block(Md5 *m, const uint8_t *p)
{
    static const uint32_t k[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static const uint8_t r[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                                  5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                                  4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                  6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
    uint32_t w[16], a = m->h[0], b = m->h[1], c = m->h[2], d = m->h[3];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4 * i] | (uint32_t)p[4 * i + 1] << 8 | (uint32_t)p[4 * i + 2] << 16 |
               (uint32_t)p[4 * i + 3] << 24;
    for (int i = 0; i < 64; i++)
    {
        uint32_t f;
        int g;
        if (i < 16)
            f = (b & c) | (~b & d), g = i;
        else if (i < 32)
            f = (d & b) | (~d & c), g = (5 * i + 1) % 16;
        else if (i < 48)
            f = b ^ c ^ d, g = (3 * i + 5) % 16;
        else
            f = c ^ (b | ~d), g = 7 * i % 16;
        uint32_t t = d;
        d = c;
        c = b;
        uint32_t x = a + f + k[i] + w[g];
        b += x << r[i] | x >> (32 - r[i]);
        a = t;
    }
    m->h[0] += a;
    m->h[1] += b;
    m->h[2] += c;
    m->h[3] += d;
}

static void md5Init(Md5 *m)
{
    memset(m, 0, sizeof(*m));
    m->h[0] = 0x67452301;
    m->h[1] = 0xefcdab89;
    m->h[2] = 0x98badcfe;
    m->h[3] = 0x10325476;
}

static void md5Add(Md5 *m, const uint8_t *p, size_t n)
{
    m->length += n;
    while (n)
    {
        size_t k = 64 - m->used < n ? 64 - m->used : n;
        memcpy(m->block + m->used, p, k);
        m->used += k;
        p += k;
        n -= k;
        if (m->used == 64)
        {
            md5Block(m, m->block);
            m->used = 0;
        }
    }
}

static void md5End(Md5 *m, uint8_t out[16])
{
    uint64_t bits = m->length * 8;
    uint8_t pad = 0x80, zero = 0, len[8];
    md5Add(m, &pad, 1);
    while (m->used != 56)
        md5Add(m, &zero, 1);
    for (int i = 0; i < 8; i++)
        len[i] = (uint8_t)(bits >> 8 * i);
    md5Add(m, len, 8);
    for (int i = 0; i < 16; i++)
        out[i] = (uint8_t)(m->h[i / 4] >> 8 * (i % 4));
}

void igsHmacMd5(const uint8_t *key, size_t keyLength, const uint8_t *data, size_t n, uint8_t out[16])
{
    uint8_t k[64] = {0}, pad[64], inner[16];
    Md5 m;
    if (keyLength > 64)
    {
        md5Init(&m);
        md5Add(&m, key, keyLength);
        md5End(&m, k);
    }
    else
        memcpy(k, key, keyLength);
    for (int i = 0; i < 64; i++)
        pad[i] = k[i] ^ 0x36;
    md5Init(&m);
    md5Add(&m, pad, 64);
    md5Add(&m, data, n);
    md5End(&m, inner);
    for (int i = 0; i < 64; i++)
        pad[i] = k[i] ^ 0x5c;
    md5Init(&m);
    md5Add(&m, pad, 64);
    md5Add(&m, inner, 16);
    md5End(&m, out);
}

void igsRandom(void *out, size_t n)
{
    static int seeded;
    if (!seeded)
    {
        srand((unsigned)time(NULL) ^ (unsigned)(uintptr_t)&seeded);
        seeded = 1;
    }
    for (size_t i = 0; i < n; i++)
        ((uint8_t *)out)[i] = (uint8_t)(rand() >> 7);
}

// ---------------------------------------------------------------------------
// zlib: the game's (We Dancing imports it).

static void *gameSymbol(const char *name)
{
#ifdef _WIN32
    return igsWinSymbol(name);
#else
    return dlsym(RTLD_DEFAULT, name);
#endif
}

int igsCompress(uint8_t *out, unsigned long *outLength, const uint8_t *in, unsigned long n)
{
    static int (*compressData)(uint8_t *, unsigned long *, const uint8_t *, unsigned long);
    if (!compressData)
        *(void **)&compressData = gameSymbol("compress");
    return compressData ? compressData(out, outLength, in, n) : -1;
}

int igsUncompress(uint8_t *out, unsigned long *outLength, const uint8_t *in, unsigned long n)
{
    static int (*uncompressData)(uint8_t *, unsigned long *, const uint8_t *, unsigned long);
    if (!uncompressData)
        *(void **)&uncompressData = gameSymbol("uncompress");
    return uncompressData ? uncompressData(out, outLength, in, n) : -1;
}

// ---------------------------------------------------------------------------
// Files.

const char *igsOnlinePath(const char *name)
{
    static __thread char path[1200];
    snprintf(path, sizeof(path), "%s/%s", dataDir, name);
    return path;
}

static void makeDirs(const char *path)
{
    char p[1200];
    snprintf(p, sizeof(p), "%s", path);
    for (char *s = p + 1; *s; s++)
        if (*s == '/')
        {
            *s = 0;
            mkdir(p, 0755);
            *s = '/';
        }
}

int igsOnlineSave(const char *name, const void *data, size_t n)
{
    char path[1200], temporary[1210];
    snprintf(path, sizeof(path), "%s", igsOnlinePath(name));
    snprintf(temporary, sizeof(temporary), "%s.new", path);
    makeDirs(path);
    FILE *f = fopen(temporary, "wb");
    if (!f)
    {
        log_error("IGS online: cannot write %s: %s", temporary, strerror(errno));
        return -1;
    }
    int ok = fwrite(data, 1, n, f) == n;
    ok &= fclose(f) == 0;
#ifdef _WIN32
    remove(path);
#endif
    if (!ok || rename(temporary, path) != 0)
    {
        log_error("IGS online: cannot write %s", path);
        return -1;
    }
    return 0;
}

uint8_t *igsOnlineLoad(const char *name, size_t *n)
{
    FILE *f = fopen(igsOnlinePath(name), "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long length = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *data = malloc((size_t)(length > 0 ? length : 0) + 1);
    size_t got = length > 0 ? fread(data, 1, (size_t)length, f) : 0;
    fclose(f);
    data[got] = 0;
    if (n)
        *n = got;
    return data;
}

void igsOnlineAppend(const char *name, const void *data, size_t n)
{
    const char *path = igsOnlinePath(name);
    makeDirs(path);
    FILE *f = fopen(path, "ab");
    if (!f)
        return;
    fwrite(data, 1, n, f);
    fclose(f);
}

// ---------------------------------------------------------------------------
// Key=value records.

void kvParse(IgsKv *kv, const char *text)
{
    memset(kv, 0, sizeof(*kv));
    while (text && *text)
    {
        const char *end = strchr(text, '\n'), *eq;
        size_t n = end ? (size_t)(end - text) : strlen(text);
        eq = memchr(text, '=', n);
        if (eq)
        {
            kv->keys = realloc(kv->keys, (kv->count + 1) * sizeof(char *));
            kv->values = realloc(kv->values, (kv->count + 1) * sizeof(char *));
            size_t kl = (size_t)(eq - text), vl = n - kl - 1;
            if (vl && eq[vl] == '\r')
                vl--;
            kv->keys[kv->count] = malloc(kl + 1);
            memcpy(kv->keys[kv->count], text, kl);
            kv->keys[kv->count][kl] = 0;
            kv->values[kv->count] = malloc(vl + 1);
            memcpy(kv->values[kv->count], eq + 1, vl);
            kv->values[kv->count][vl] = 0;
            kv->count++;
        }
        text = end ? end + 1 : NULL;
    }
}

const char *kvGet(const IgsKv *kv, const char *key)
{
    for (size_t i = 0; i < kv->count; i++)
        if (!strcmp(kv->keys[i], key))
            return kv->values[i];
    return NULL;
}

int64_t kvInt(const IgsKv *kv, const char *key, int64_t fallback)
{
    const char *v = kvGet(kv, key);
    return v && *v ? strtoll(v, NULL, 0) : fallback;
}

size_t kvHex(const IgsKv *kv, const char *key, uint8_t *out, size_t max)
{
    const char *v = kvGet(kv, key);
    size_t n = 0;
    while (v && v[0] && v[1] && n < max)
    {
        unsigned x;
        if (sscanf(v, "%2x", &x) != 1)
            break;
        out[n++] = (uint8_t)x;
        v += 2;
    }
    return n;
}

void kvFree(IgsKv *kv)
{
    for (size_t i = 0; i < kv->count; i++)
    {
        free(kv->keys[i]);
        free(kv->values[i]);
    }
    free(kv->keys);
    free(kv->values);
    memset(kv, 0, sizeof(*kv));
}

void kvPutInt(IgsBuf *b, const char *key, int64_t v)
{
    char line[160];
    int n = snprintf(line, sizeof(line), "%s=%lld\n", key, (long long)v);
    bufRaw(b, line, (size_t)n);
}

void kvPutHex(IgsBuf *b, const char *key, const uint8_t *data, size_t n)
{
    bufRaw(b, key, strlen(key));
    bufU8(b, '=');
    for (size_t i = 0; i < n; i++)
    {
        char x[3];
        snprintf(x, sizeof(x), "%02x", data[i]);
        bufRaw(b, x, 2);
    }
    bufU8(b, '\n');
}

void kvPutText(IgsBuf *b, const char *key, const char *text)
{
    bufRaw(b, key, strlen(key));
    bufU8(b, '=');
    bufRaw(b, text, strlen(text));
    bufU8(b, '\n');
}

// ---------------------------------------------------------------------------
// The link.

struct IgsLink
{
    int fd;
    char name[32];
    pthread_mutex_t sendLock;
};

const char *igsLinkName(const IgsLink *link)
{
    return link->name;
}

static int readAll(int fd, uint8_t *p, size_t n)
{
    while (n)
    {
        int got = (int)recv(fd, (char *)p, (int)n, 0);
        if (got <= 0)
            return -1;
        p += got;
        n -= (size_t)got;
    }
    return 0;
}

int igsLinkSend(IgsLink *link, const uint8_t *frame, size_t n)
{
    uint8_t head[2] = {(uint8_t)n, (uint8_t)(n >> 8)};
    int ok = 1;
    pthread_mutex_lock(&link->sendLock);
    ok &= send(link->fd, (const char *)head, 2, 0) == 2;
    for (size_t at = 0; ok && at < n;)
    {
        int sent = (int)send(link->fd, (const char *)frame + at, (int)(n - at), 0);
        if (sent <= 0)
            ok = 0;
        else
            at += (size_t)sent;
    }
    pthread_mutex_unlock(&link->sendLock);
    return ok ? 0 : -1;
}

int igsLinkRecv(IgsLink *link, uint8_t *frame, size_t max)
{
    for (;;)
    {
        uint8_t head[2];
        if (readAll(link->fd, head, 2) != 0)
            return -1;
        size_t n = (size_t)(head[0] | head[1] << 8);
        if (n == 0x4bff)
        {
            uint8_t pong[2] = {0xff, 0x4f};
            pthread_mutex_lock(&link->sendLock);
            send(link->fd, (const char *)pong, 2, 0);
            pthread_mutex_unlock(&link->sendLock);
            continue;
        }
        if (n == 0x4fff)
            continue;
        if (n == 0 || n > max)
        {
            igsOnlineLog("%s: bad frame length %#zx", link->name, n);
            return -1;
        }
        if (readAll(link->fd, frame, n) != 0)
            return -1;
        return (int)n;
    }
}

typedef struct
{
    const IgsServer *server;
    int fd;
} Accepted;

static void *linkThread(void *arg)
{
    Accepted a = *(Accepted *)arg;
    free(arg);
    IgsLink *link = calloc(1, sizeof(*link));
    struct sockaddr_in peer;
    socklen_t length = sizeof(peer);
    link->fd = a.fd;
    pthread_mutex_init(&link->sendLock, NULL);
    getpeername(a.fd, (struct sockaddr *)&peer, &length);
    snprintf(link->name, sizeof(link->name), "%s link %u", a.server->name, ntohs(peer.sin_port));
    // the games drop a link after 60 s without data and ping after 10 s
#ifdef _WIN32
    DWORD timeout = 90000;
#else
    struct timeval timeout = {90, 0};
#endif
    setsockopt(a.fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
    int on = 1;
    setsockopt(a.fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&on, sizeof(on));
    uint8_t *frame = malloc(a.server->maxFrame);
    igsOnlineLock();
    void *state = a.server->open(link);
    igsOnlineUnlock();
    for (;;)
    {
        int n = igsLinkRecv(link, frame, a.server->maxFrame);
        if (n < 0)
            break;
        igsOnlineLock();
        int keep = a.server->frame(state, frame, (size_t)n);
        igsOnlineUnlock();
        if (!keep)
            break;
    }
    igsOnlineLock();
    a.server->close(state);
    igsOnlineUnlock();
    free(frame);
    // (other links may still send through this one under its lock: the
    // server's close took it out of their reach first)
    closeSocket(link->fd);
    pthread_mutex_destroy(&link->sendLock);
    free(link);
    return NULL;
}

static void *listenThread(void *arg)
{
    const IgsServer *server = arg;
    int listener = (int)socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in address = {0};
    address.sin_family = AF_INET;
    address.sin_port = htons(server->port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
#ifndef _WIN32
    int on = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, (const char *)&on, sizeof(on));
#endif
    if (listener < 0 || bind(listener, (struct sockaddr *)&address, sizeof(address)) != 0 || listen(listener, 8) != 0)
    {
        // another loader's on this machine: its server answers this game
        igsOnlineLog("%s: 127.0.0.1:%u taken (another loader's server: its game shares it)", server->name,
                     server->port);
        if (listener >= 0)
            closeSocket(listener);
        return NULL;
    }
    igsOnlineLog("%s server on 127.0.0.1:%u", server->name, server->port);
    for (;;)
    {
        int fd = (int)accept(listener, NULL, NULL);
        if (fd < 0)
            continue;
        Accepted *a = malloc(sizeof(*a));
        a->server = server;
        a->fd = fd;
        pthread_t thread;
        if (pthread_create(&thread, NULL, linkThread, a) != 0)
        {
            closeSocket(fd);
            free(a);
            continue;
        }
        pthread_detach(thread);
    }
    return NULL;
}

void igsOnlineServe(const IgsServer *server)
{
    pthread_t thread;
    if (pthread_create(&thread, NULL, listenThread, (void *)server) == 0)
        pthread_detach(thread);
}

void igsOnlineInstall(const IgsGame *game, const char *gameDir)
{
    if (!game->online)
        return;
    // IGS_ONLINE=0: the game stays offline (its connections refused)
    const char *on = getenv("IGS_ONLINE");
    if (on && !strcmp(on, "0"))
        return;
    igsOnlineVerbose = getenv("IGS_ONLINE_LOG") ? atoi(getenv("IGS_ONLINE_LOG")) : 0;
    // relative to the game's directory, the working one: the loader maps the
    // game's absolute paths into it (its file calls, the server's too)
    snprintf(dataDir, sizeof(dataDir), "online");
    mkdir(dataDir, 0755);
    igsOnlineLog("its files in %s/%s", gameDir, dataDir);
    active = 1;
    if (game->online == IGS_ONLINE_WEDO)
        igsOnlineWedoStart(game, gameDir);
    else if (game->online == IGS_ONLINE_PM3)
        igsOnlinePm3Start(game, gameDir);
}
