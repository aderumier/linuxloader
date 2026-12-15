// The N2 Wangan titles' card reader on its serial port (/dev/ttyM2): a
// Sanwa CR-S31 family rewritable magnetic card reader with a dispenser and a
// printer, 38400 8E1.
//
// The game sends a command frame (STX, length, command, three status bytes,
// data, ETX, BCC: the XOR of everything after STX), which the reader acks
// (ACK); then it polls with ENQ, and each ENQ gets the command's answer, or
// a "busy" one ('3') while the reader works, so the game sees the cabinet's
// timings. The answer: STX, length, command, the card's position ('0' none,
// '1' in), the printer's and the job's status ('0' done), data, ETX, BCC.
//
// A card is three tracks of 69 bytes, kept as cards/<name>.bin in the game's
// directory. It goes in by itself when the game waits for one (the player
// answered YES to "do you have a card?") and cards/card.bin exists. The
// dispenser (the player buys one) makes a new card: cards/card.bin, or a
// dated name when card.bin already exists. The printer's commands (text on
// the card's face) are acknowledged, not drawn.
//
// NAMCO_CARD_TRACE set: the reader's commands on stderr.

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifndef _WIN32
#include <sys/ioctl.h>
#include <sys/syscall.h>
#else
#include <direct.h>
#define FIONREAD 0x541b // the Linux value the game passes
#endif

#include "namcoN2.h"
#include "../log/log.h"

#define STX 0x02
#define ETX 0x03
#define ENQ 0x05
#define ACK 0x06

#define TRACK_SIZE 69
#define TRACKS 3

// 38400 8E1: eleven bits a byte.
#define BYTE_MS (11.0 * 1000.0 / 38400.0)
// The reader's jobs (estimates, not measured on a cabinet).
#define INSERT_MS 1200
#define READ_MS 500
#define WRITE_MS 700
#define ERASE_MS 1500
#define PRINT_LINE_MS 250
#define EJECT_MS 800
#define DISPENSE_MS 1500
#define INIT_MS 500

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int cardFd = -1;
static int trace;

static uint8_t input[1024];
static size_t inputLen;
static uint8_t output[1024];
static double outputAt[1024]; // when each output byte has come down the line
static size_t outputLen;
static double lineFreeAt, rxDoneAt;

static uint8_t command;
static uint8_t commandData[256];
static size_t commandDataLen;
static int haveCommand;
static int jobStarted;
static double jobEnd;

static int cardInside, cardFresh, insertRequested;
static uint8_t tracks[TRACKS * TRACK_SIZE];
static char cardPath[PATH_MAX];

static double nowMs(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

static void cardDir(char *buf, size_t size)
{
    snprintf(buf, size, "%s/cards", namcoN2GameDir());
}

static void cardFile(const char *name)
{
    char dir[PATH_MAX];
    cardDir(dir, sizeof(dir));
    snprintf(cardPath, sizeof(cardPath), "%s/%s", dir, name);
}

static int loadCard(void)
{
    cardFile("card.bin");
    FILE *f = fopen(cardPath, "rb");
    if (!f)
        return 0;
    memset(tracks, 0, sizeof(tracks));
    size_t n = fread(tracks, 1, sizeof(tracks), f);
    fclose(f);
    log_info("Namco N2 card: %s inserted (%u bytes)", cardPath, (unsigned)n);
    return 1;
}

static void saveCard(void)
{
    char dir[PATH_MAX];
    cardDir(dir, sizeof(dir));
    // The system call itself: the loader's mkdir() leaves paths under /home
    // alone (the Lindbergh games' /home/disk*), and the game may be there.
#ifdef _WIN32
    if (_mkdir(dir) != 0 && errno != EEXIST)
#else
    if (syscall(SYS_mkdir, dir, 0755) != 0 && errno != EEXIST)
#endif
        log_error("Namco N2 card: cannot make %s: %s", dir, strerror(errno));
    FILE *f = fopen(cardPath, "wb");
    if (!f)
    {
        log_error("Namco N2 card: cannot save %s: %s", cardPath, strerror(errno));
        return;
    }
    fwrite(tracks, 1, sizeof(tracks), f);
    fclose(f);
    if (trace)
        fprintf(stderr, "Namco N2 card: saved %s\n", cardPath);
}

// A new card from the dispenser: card.bin, or a dated name beside an
// existing card.bin (that one stays the card that goes in).
static void dispenseCard(void)
{
    struct stat st;
    cardFile("card.bin");
    if (stat(cardPath, &st) == 0)
    {
        char name[64];
        time_t now = time(NULL);
        strftime(name, sizeof(name), "card_%Y%m%d_%H%M%S.bin", localtime(&now));
        cardFile(name);
    }
    memset(tracks, 0, sizeof(tracks));
    cardInside = 1;
    log_info("Namco N2 card: a new card from the dispenser, %s", cardPath);
}

// Track selector: '0'..'2' one track, '3'..'5' two, '6' all three.
static size_t trackSpan(int id, size_t *first)
{
    static const struct
    {
        uint8_t first, count;
    } spans[] = {{0, 1}, {1, 1}, {2, 1}, {0, 2}, {0, 2}, {1, 2}, {0, 3}};
    if (id < 0 || id > 6)
        id = 6;
    *first = (size_t)spans[id].first * TRACK_SIZE;
    return (size_t)spans[id].count * TRACK_SIZE;
}

static void queue(const uint8_t *bytes, size_t len)
{
    if (outputLen + len > sizeof(output))
        outputLen = 0;
    memcpy(output + outputLen, bytes, len);
    double at = lineFreeAt > rxDoneAt ? lineFreeAt : rxDoneAt, now = nowMs();
    if (at < now)
        at = now;
    for (size_t i = 0; i < len; i++)
    {
        at += BYTE_MS;
        outputAt[outputLen + i] = at;
    }
    lineFreeAt = at;
    outputLen += len;
}

// The bytes that have come down the line by now.
static size_t outputArrived(void)
{
    double now = nowMs();
    size_t n = 0;
    while (n < outputLen && outputAt[n] <= now)
        n++;
    return n;
}

static char position(void)
{
    return cardInside ? '1' : '0';
}

static void respond(uint8_t cmd, char r, char p, char s, const uint8_t *data, size_t len)
{
    uint8_t frame[300];
    size_t at = 0;
    frame[at++] = STX;
    frame[at++] = (uint8_t)(len + 6);
    frame[at++] = cmd;
    frame[at++] = (uint8_t)r;
    frame[at++] = (uint8_t)p;
    frame[at++] = (uint8_t)s;
    if (len)
        memcpy(frame + at, data, len);
    at += len;
    frame[at++] = ETX;
    uint8_t bcc = 0;
    for (size_t i = 1; i < at; i++)
        bcc ^= frame[i];
    frame[at++] = bcc;
    queue(frame, at);
}

// The job running for ms: answered "busy" until it is over.
static int busyFor(double ms)
{
    double now = nowMs();
    if (!jobStarted)
    {
        jobStarted = 1;
        jobEnd = now + ms;
    }
    if (now < jobEnd)
    {
        respond(command, position(), '0', '3', NULL, 0);
        return 1;
    }
    return 0;
}

static int tryInsert(void)
{
    if (!cardInside && loadCard())
    {
        cardInside = 1;
        cardFresh = 1;
    }
    return cardInside;
}

static void answerEnquiry(void)
{
    if (!haveCommand)
    {
        respond(0x20, position(), '0', '0', NULL, 0);
        return;
    }

    const uint8_t *d = commandData;
    size_t n = commandDataLen;
    switch (command)
    {
    case 0x33: // read ('2': wait for a card to come in)
    {
        if (!cardInside)
        {
            if (n >= 1 && d[0] == '2')
                insertRequested = 1;
            // No card: done, none read (a busy answer would make the game's
            // insert cancel wait, and NO hang).
            if (!(insertRequested && tryInsert()))
            {
                respond(0x33, '0', '0', '0', NULL, 0);
                break;
            }
        }
        if (busyFor(cardFresh ? INSERT_MS : READ_MS))
            return;
        cardFresh = 0;
        insertRequested = 0;
        size_t first, len = trackSpan(n >= 3 ? d[2] - '0' : 6, &first);
        respond(0x33, position(), '0', '0', tracks + first, len);
        break;
    }
    case 0x53: // write
    {
        if (!cardInside || n < 3)
        {
            respond(0x53, position(), '2', '0', NULL, 0);
            break;
        }
        if (busyFor(WRITE_MS))
            return;
        size_t first, len = trackSpan(d[2] - '0', &first);
        if (n - 3 < len)
            len = n - 3;
        memcpy(tracks + first, d + 3, len);
        saveCard();
        respond(0x53, position(), '0', '0', NULL, 0);
        break;
    }
    case 0x80: // eject
        if (cardInside && busyFor(EJECT_MS))
            return;
        if (cardInside)
            log_info("Namco N2 card: ejected");
        cardInside = 0;
        respond(0x80, '0', '0', '0', NULL, 0);
        break;
    case 0xb0: // dispenser ('1': issue a card)
        if (n >= 1 && d[0] == '1')
        {
            if (busyFor(DISPENSE_MS))
                return;
            dispenseCard();
            cardFresh = 0;
        }
        respond(0xb0, position(), '0', '0', NULL, 0);
        break;
    case 0x40: // cancel: "no job", as the real reader answers
        insertRequested = 0;
        respond(0x40, position(), '0', '0', NULL, 0);
        break;
    case 0x10: // init
        if (busyFor(INIT_MS))
            return;
        respond(command, position(), '0', '0', NULL, 0);
        break;
    case 0x20: // status
    case 0xa0: // cleaning
    case 0xf5: // battery
    case 0x78: // print settings
    case 0x7a: // a user glyph for the printer
        respond(command, position(), '0', '0', NULL, 0);
        break;
    case 0x7c: // text laid out, and printed
    case 0x7d: // printed lines erased
        if (cardInside && busyFor(command == 0x7c ? PRINT_LINE_MS : ERASE_MS))
            return;
        respond(command, position(), '0', '0', NULL, 0);
        break;
    default:
        log_warn("Namco N2 card: command %02x not supported", command);
        respond(command, position(), '0', '2', NULL, 0);
        break;
    }
    haveCommand = 0;
}

static void acceptCommand(const uint8_t *frame, size_t len)
{
    command = frame[2];
    commandDataLen = len - 8; // STX LEN CMD 3 status ... ETX BCC
    memcpy(commandData, frame + 6, commandDataLen);
    haveCommand = 1;
    jobStarted = 0;
    if (trace)
        fprintf(stderr, "Namco N2 card: command %02x, %u data bytes%s\n", command, (unsigned)commandDataLen,
                cardInside ? " (card in)" : "");
    uint8_t ack = ACK;
    queue(&ack, 1);
}

static void consumeInput(void)
{
    while (inputLen)
    {
        size_t used = 1;
        if (input[0] == ENQ)
            answerEnquiry();
        else if (input[0] == STX)
        {
            if (inputLen < 2)
                return;
            size_t total = (size_t)input[1] + 2;
            if (total >= 8)
            {
                if (inputLen < total)
                    return;
                uint8_t bcc = 0;
                for (size_t i = 1; i + 1 < total; i++)
                    bcc ^= input[i];
                if (bcc == input[total - 1])
                    acceptCommand(input, total);
                else
                    log_warn("Namco N2 card: a frame with a bad BCC dropped");
                used = total;
            }
        }
        memmove(input, input + used, inputLen - used);
        inputLen -= used;
    }
}

int namcoN2CardIsPath(const char *path)
{
    const NamcoN2Game *g = namcoN2CurrentGame();
    return g && g->cardDevice && path && strcmp(path, g->cardDevice) == 0;
}

int namcoN2CardOpen(int (*realOpen)(const char *, int, ...))
{
    pthread_mutex_lock(&lock);
    trace = getenv("NAMCO_CARD_TRACE") != NULL;
    if (cardFd < 0)
#ifdef _WIN32
        cardFd = realOpen("nul", O_RDWR);
#else
        cardFd = realOpen("/dev/null", O_RDWR);
#endif
    inputLen = outputLen = 0;
    haveCommand = 0;
    pthread_mutex_unlock(&lock);
    char dir[PATH_MAX];
    cardDir(dir, sizeof(dir));
    log_info("Namco N2: the card reader (%s) is the loader's, cards in %s", namcoN2CurrentGame()->cardDevice, dir);
    return cardFd;
}

int namcoN2CardIsFd(int fd)
{
    return fd >= 0 && fd == cardFd;
}

void namcoN2CardClose(void)
{
    pthread_mutex_lock(&lock);
    inputLen = outputLen = 0;
    cardFd = -1;
    pthread_mutex_unlock(&lock);
}

ssize_t namcoN2CardWrite(const void *buf, size_t count)
{
    pthread_mutex_lock(&lock);
    if (inputLen + count > sizeof(input))
        inputLen = 0;
    if (count <= sizeof(input))
    {
        memcpy(input + inputLen, buf, count);
        inputLen += count;
    }
    double now = nowMs();
    rxDoneAt = (rxDoneAt > now ? rxDoneAt : now) + count * BYTE_MS;
    consumeInput();
    pthread_mutex_unlock(&lock);
    // The game latches any errno it did not expect.
    errno = 0;
    return count;
}

ssize_t namcoN2CardRead(void *buf, size_t count)
{
    pthread_mutex_lock(&lock);
    size_t arrived = outputArrived();
    if (arrived == 0)
    {
        pthread_mutex_unlock(&lock);
        errno = EAGAIN;
        return -1;
    }
    size_t n = count < arrived ? count : arrived;
    memcpy(buf, output, n);
    memmove(output, output + n, outputLen - n);
    memmove(outputAt, outputAt + n, (outputLen - n) * sizeof(outputAt[0]));
    outputLen -= n;
    pthread_mutex_unlock(&lock);
    errno = 0;
    return n;
}

int namcoN2CardIoctl(unsigned long request, void *arg)
{
    if (request == FIONREAD && arg)
    {
        pthread_mutex_lock(&lock);
        *(int *)arg = (int)outputArrived();
        pthread_mutex_unlock(&lock);
    }
    return 0;
}
