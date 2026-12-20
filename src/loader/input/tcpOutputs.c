// The cabinet's outputs to the launcher (tcpOutputs.h), as the launcher's own
// game payloads send them: the same names and behavior.

#include "tcpOutputs.h"
#include "tcpInput.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <time.h>
#endif

#define MAX_OUTPUTS 256
#define MAX_NAME 64
#define MAX_LAMP_NAMES 64

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct
{
    char name[MAX_NAME];
    int value, pulsing;
} outputs[MAX_OUTPUTS];
static int outputCount;

// The entry of name (added when new: -1 when full), under the lock.
static int entry(const char *name, int *isNew)
{
    for (int i = 0; i < outputCount; i++)
        if (!strcmp(outputs[i].name, name))
        {
            *isNew = 0;
            return i;
        }
    if (outputCount == MAX_OUTPUTS)
        return -1;
    snprintf(outputs[outputCount].name, MAX_NAME, "%s", name);
    outputs[outputCount].value = 0;
    outputs[outputCount].pulsing = 0;
    *isNew = 1;
    return outputCount++;
}

void tcpOutputSet(const char *name, int value)
{
    int isNew, i, changed;
    if (!tcpInputEnabled())
        return;
    pthread_mutex_lock(&lock);
    i = entry(name, &isNew);
    changed = i >= 0 && (isNew || outputs[i].value != value);
    if (changed)
        outputs[i].value = value;
    pthread_mutex_unlock(&lock);
    if (changed)
        tcpInputNamedOutput(name, value);
}

void tcpOutputResend(void)
{
    char name[MAX_NAME];
    int value;
    for (int i = 0;; i++)
    {
        pthread_mutex_lock(&lock);
        if (i >= outputCount)
        {
            pthread_mutex_unlock(&lock);
            return;
        }
        snprintf(name, sizeof(name), "%s", outputs[i].name);
        value = outputs[i].value;
        pthread_mutex_unlock(&lock);
        tcpInputNamedOutput(name, value);
    }
}

static void sleepMs(int ms)
{
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000};
    nanosleep(&t, NULL);
#endif
}

typedef struct
{
    int index, ms;
} Pulse;

static void *pulseEnd(void *arg)
{
    Pulse p = *(Pulse *)arg;
    char name[MAX_NAME];
    free(arg);
    sleepMs(p.ms);
    pthread_mutex_lock(&lock);
    snprintf(name, sizeof(name), "%s", outputs[p.index].name);
    outputs[p.index].pulsing = 0;
    pthread_mutex_unlock(&lock);
    tcpOutputSet(name, 0);
    return NULL;
}

void tcpOutputPulse(const char *name, int ms)
{
    int isNew, i;
    pthread_t thread;
    Pulse *p;
    if (!tcpInputEnabled())
        return;
    pthread_mutex_lock(&lock);
    i = entry(name, &isNew);
    if (i < 0 || outputs[i].pulsing)
    {
        pthread_mutex_unlock(&lock);
        return;
    }
    outputs[i].pulsing = 1;
    pthread_mutex_unlock(&lock);
    tcpOutputSet(name, 1);
    p = malloc(sizeof(*p));
    if (p)
    {
        p->index = i;
        p->ms = ms;
        if (pthread_create(&thread, NULL, pulseEnd, p) == 0)
        {
            pthread_detach(thread);
            return;
        }
        free(p);
    }
    // no thread: off at once rather than stuck on
    pthread_mutex_lock(&lock);
    outputs[i].pulsing = 0;
    pthread_mutex_unlock(&lock);
    tcpOutputSet(name, 0);
}

// TCP_LAMPS: "<lamp>:<name>[+<name>...],..."
static struct
{
    int lamp;
    char name[MAX_NAME];
} lampNames[MAX_LAMP_NAMES];
static int lampNameCount = -1;

static void loadLampNames(void)
{
    const char *s = getenv("TCP_LAMPS");
    lampNameCount = 0;
    while (s && *s)
    {
        const char *end = strchr(s, ','), *colon = strchr(s, ':');
        size_t len = end ? (size_t)(end - s) : strlen(s);
        if (colon && colon < s + len)
        {
            int lamp = atoi(s);
            const char *n = colon + 1;
            while (n < s + len && lampNameCount < MAX_LAMP_NAMES)
            {
                const char *plus = memchr(n, '+', (size_t)(s + len - n));
                size_t nlen = plus ? (size_t)(plus - n) : (size_t)(s + len - n);
                while (nlen && (*n == ' '))
                    n++, nlen--;
                while (nlen && n[nlen - 1] == ' ')
                    nlen--;
                if (nlen && nlen < MAX_NAME)
                {
                    lampNames[lampNameCount].lamp = lamp;
                    memcpy(lampNames[lampNameCount].name, n, nlen);
                    lampNames[lampNameCount].name[nlen] = 0;
                    lampNameCount++;
                }
                if (!plus)
                    break;
                n = plus + 1;
            }
        }
        if (!end)
            break;
        s = end + 1;
    }
}

void tcpOutputGpo(int index, uint8_t byte)
{
    static int known[32], last[32];
    char raw[16];
    uint8_t changed;
    if (!tcpInputEnabled() || index < 0 || index >= 32)
        return;
    if (lampNameCount < 0)
        loadLampNames();
    pthread_mutex_lock(&lock);
    changed = known[index] ? (uint8_t)(last[index] ^ byte) : 0xff;
    known[index] = 1;
    last[index] = byte;
    pthread_mutex_unlock(&lock);
    if (!changed)
        return;
    if (index)
        snprintf(raw, sizeof(raw), "RawLamps%d", index);
    else
        snprintf(raw, sizeof(raw), "RawLamps");
    tcpOutputSet(raw, byte);
    for (int bit = 7; bit >= 0; bit--)
    {
        int n = index * 8 + 7 - bit, v = (byte >> bit) & 1;
        char name[16];
        if (!(changed & (1 << bit)))
            continue;
        snprintf(name, sizeof(name), "lamp%d", n);
        tcpOutputSet(name, v);
        for (int k = 0; k < lampNameCount; k++)
        {
            size_t len;
            if (lampNames[k].lamp != n)
                continue;
            tcpOutputSet(lampNames[k].name, v);
            // a gun's recoil solenoid: the custom recoil too
            len = strlen(lampNames[k].name);
            if (len > 10 && !strcmp(lampNames[k].name + len - 10, "_GunRecoil"))
            {
                char ctm[MAX_NAME + 8];
                snprintf(ctm, sizeof(ctm), "%.*s_CtmRecoil", (int)(len - 10), lampNames[k].name);
                tcpOutputSet(ctm, v);
            }
        }
    }
}

void tcpOutputGpoBytes(const uint8_t *bytes, int count)
{
    for (int i = 0; i < count; i++)
        tcpOutputGpo(i, bytes[i]);
}

void tcpOutputLamps(uint64_t bits, int count)
{
    uint8_t bytes[8] = {0};
    if (count > 64)
        count = 64;
    for (int n = 0; n < count; n++)
        if ((bits >> n) & 1)
            bytes[n / 8] |= (uint8_t)(0x80 >> (n % 8));
    tcpOutputGpoBytes(bytes, (count + 7) / 8);
}

void tcpOutputDrive(const uint8_t *bytes, int count)
{
    if (!tcpInputEnabled())
        return;
    // each byte, repeated values too: the frames are the bytes' sequence
    for (int i = 0; i < count; i++)
        tcpInputNamedOutput("RawDrive", bytes[i]);
}
