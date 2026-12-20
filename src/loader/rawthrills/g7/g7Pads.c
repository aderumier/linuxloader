// Gamepads for the g7 games (see g7.h): read straight from the kernel's input
// devices, the first ones found going to players 1, 2, ... (by device
// number). A device is a pad if it has gamepad or joystick buttons
// (BTN_GAMEPAD, BTN_JOYSTICK); they are looked for again every few seconds
// while there are fewer than the players, so a pad can be plugged in late.
// With evdev input ([Input] INPUT_MODE 2) and an [EVDEV] that names devices
// in the device-node form (/dev/input/eventN:KEY:code, as g7Halo.c reads
// it), player n's pad is instead the first pad named among its PLAYER_n_
// inputs, looked for again every few seconds while it is missing; the players
// [EVDEV] names no pad for share the others, found as above.
// Each pad reports, held:
//   G7_PAD_UP/DOWN/LEFT/RIGHT  the d-pad (buttons or hat) or the left stick
//                              past half its travel
//   G7_PAD_BUTTON              A, B, X or Y (a joystick's first buttons)
//   G7_PAD_START, G7_PAD_SELECT
//   G7_PAD_TEST, G7_PAD_SERVICE  R3, L3: the operator's buttons
// With TCP input, a player's pad is the launcher's stick, no device read.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include "g7.h"
#include "../../config/iniParser.h"
#include "../../input/tcpInput.h"

#define BITS_PER_LONG (8 * sizeof(unsigned long))
#define TEST_BIT(bit, array) ((array[(bit) / BITS_PER_LONG] >> ((bit) % BITS_PER_LONG)) & 1)
#define RESCAN_S 3

static struct
{
    int fd;
    int number; // /dev/input/event<number>
    unsigned int held;
    // The stick's axes: their middle and half their travel.
    int axisMid[2], axisHalf[2];
    int stick, hat; // the directions they hold
} pads[G7_MAX_PADS];
static int padCount;
// The device [EVDEV] names for each player ("" if none), and whether it
// names any (-1: not read yet).
static char evdevNode[G7_MAX_PADS][128];
static int fromEvdev = -1;

static int isPad(int fd)
{
    unsigned long keys[KEY_MAX / BITS_PER_LONG + 1] = {0};
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) < 0)
        return 0;
    return TEST_BIT(BTN_GAMEPAD, keys) || TEST_BIT(BTN_JOYSTICK, keys) || TEST_BIT(BTN_TRIGGER, keys);
}

static int known(int number)
{
    for (int i = 0; i < padCount; i++)
        if (pads[i].number == number)
            return 1;
    return 0;
}

// Player p's pad from here on: the device open on fd.
static void openPad(int p, int fd, int number, const char *path)
{
    char name[128] = "";
    struct input_absinfo abs;

    memset(&pads[p], 0, sizeof(pads[p]));
    pads[p].fd = fd;
    pads[p].number = number;
    for (int a = 0; a < 2; a++)
    {
        if (ioctl(fd, EVIOCGABS(a ? ABS_Y : ABS_X), &abs) == 0 && abs.maximum > abs.minimum)
        {
            pads[p].axisMid[a] = (abs.minimum + abs.maximum) / 2;
            pads[p].axisHalf[a] = (abs.maximum - abs.minimum) / 4;
        }
    }
    ioctl(fd, EVIOCGNAME(sizeof(name)), name);
    g7Log("pad %d: %s (%s)\n", p + 1, name, path);
}

// The slot the next pad found goes to, -1 if none is left: after the others,
// or with [EVDEV] the first player's it names no pad for.
static int freeSlot(int players)
{
    if (fromEvdev <= 0)
        return padCount < G7_MAX_PADS ? padCount : -1;
    for (int p = 0; p < players && p < G7_MAX_PADS; p++)
        if (!evdevNode[p][0] && pads[p].fd < 0)
            return p;
    return -1;
}

static void scan(int players)
{
    int numbers[64], n = 0;
    DIR *d = opendir("/dev/input");
    struct dirent *e;

    if (!d)
        return;
    while ((e = readdir(d)) && n < 64)
        if (!strncmp(e->d_name, "event", 5))
            numbers[n++] = atoi(e->d_name + 5);
    closedir(d);
    // By device number: the order they were found in.
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && numbers[j - 1] > numbers[j]; j--)
        {
            int t = numbers[j];
            numbers[j] = numbers[j - 1];
            numbers[j - 1] = t;
        }
    for (int i = 0; i < n; i++)
    {
        char path[64];
        int fd, slot = freeSlot(players);

        if (slot < 0)
            break;
        if (known(numbers[i]))
            continue;
        snprintf(path, sizeof(path), "/dev/input/event%d", numbers[i]);
        if ((fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC)) < 0)
            continue;
        if (!isPad(fd))
        {
            close(fd);
            continue;
        }
        openPad(slot, fd, numbers[i], path);
        if (slot == padCount)
            padCount++;
    }
}

// Whether a device is there and is no pad (a keyboard, a mouse).
static int notPad(const char *path)
{
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC), other;

    if (fd < 0)
        return 0;
    other = !isPad(fd);
    close(fd);
    return other;
}

// [EVDEV]'s pads, read once: how many players it names one for. One that is
// not there yet counts: it may be plugged in later.
static int readEvdev(void)
{
    IniSection *section = g7Config.inputMode == 2 && g7Ini() ? iniGetSection(g7Ini(), "EVDEV") : NULL;
    int count = 0;

    for (int i = 0; section && i < section->numPairs; i++)
    {
        const char *value = section->pairs[i].value, *end;
        int player;

        if (sscanf(section->pairs[i].key, "PLAYER_%d_", &player) != 1 || player < 1 || player > G7_MAX_PADS ||
            evdevNode[player - 1][0] || !value || strncmp(value, "/dev/input/", 11) || !(end = strchr(value, ':')) ||
            (size_t)(end - value) >= sizeof(evdevNode[0]))
            continue;
        memcpy(evdevNode[player - 1], value, (size_t)(end - value));
        evdevNode[player - 1][end - value] = 0;
        if (notPad(evdevNode[player - 1]))
        {
            evdevNode[player - 1][0] = 0;
            continue;
        }
        g7Log("player %d's pad: %s ([EVDEV] %s)\n", player, evdevNode[player - 1], section->pairs[i].key);
        count++;
    }
    return count;
}

// Whether a player has no pad open.
static int padMissing(int players)
{
    if (fromEvdev <= 0)
        return padCount < players;
    for (int p = 0; p < players && p < G7_MAX_PADS; p++)
        if (pads[p].fd < 0)
            return 1;
    return 0;
}

// The pads [EVDEV] names, all of them: scan() gives none of these to another
// player.
static void evdevScan(void)
{
    for (int p = 0; p < G7_MAX_PADS; p++)
    {
        char real[PATH_MAX];
        int fd, number = -1;

        if (!evdevNode[p][0] || pads[p].fd >= 0 || (fd = open(evdevNode[p], O_RDONLY | O_NONBLOCK | O_CLOEXEC)) < 0)
            continue;
        if (!isPad(fd))
        {
            close(fd);
            continue;
        }
        // The name may be a link (/dev/input/by-id/...).
        if (realpath(evdevNode[p], real))
            sscanf(real, "/dev/input/event%d", &number);
        openPad(p, fd, number, evdevNode[p]);
    }
}

static unsigned int keyBit(int code)
{
    switch (code)
    {
    case BTN_SOUTH: case BTN_EAST: case BTN_NORTH: case BTN_WEST:
    case BTN_TRIGGER: case BTN_THUMB: case BTN_THUMB2: case BTN_TOP:
        return G7_PAD_BUTTON;
    case BTN_START: case BTN_BASE4:
        return G7_PAD_START;
    case BTN_SELECT: case BTN_BASE3:
        return G7_PAD_SELECT;
    case BTN_THUMBR:
        return G7_PAD_TEST;
    case BTN_THUMBL:
        return G7_PAD_SERVICE;
    case BTN_DPAD_UP: return G7_PAD_UP;
    case BTN_DPAD_DOWN: return G7_PAD_DOWN;
    case BTN_DPAD_LEFT: return G7_PAD_LEFT;
    case BTN_DPAD_RIGHT: return G7_PAD_RIGHT;
    default: return 0;
    }
}

static void readPad(int p)
{
    struct input_event ev;

    errno = 0;
    while (read(pads[p].fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev))
    {
        if (ev.type == EV_KEY)
        {
            unsigned int bit = keyBit(ev.code);
            if (ev.value)
                pads[p].held |= bit;
            else
                pads[p].held &= ~bit;
        }
        else if (ev.type == EV_ABS && (ev.code == ABS_HAT0X || ev.code == ABS_HAT0Y))
        {
            unsigned int lo = ev.code == ABS_HAT0X ? G7_PAD_LEFT : G7_PAD_UP;
            unsigned int hi = ev.code == ABS_HAT0X ? G7_PAD_RIGHT : G7_PAD_DOWN;
            pads[p].hat = (pads[p].hat & ~(lo | hi)) | (ev.value < 0 ? lo : ev.value > 0 ? hi : 0);
        }
        else if (ev.type == EV_ABS && (ev.code == ABS_X || ev.code == ABS_Y) && pads[p].axisHalf[ev.code])
        {
            int a = ev.code, offset = ev.value - pads[p].axisMid[a];
            unsigned int lo = a ? G7_PAD_UP : G7_PAD_LEFT, hi = a ? G7_PAD_DOWN : G7_PAD_RIGHT;
            pads[p].stick = (pads[p].stick & ~(lo | hi)) |
                            (offset < -pads[p].axisHalf[a] ? lo : offset > pads[p].axisHalf[a] ? hi : 0);
        }
    }
    if (errno == ENODEV)
    {
        // Unplugged: the pads after it move up a player, unless [EVDEV]
        // names players' pads (then its slot waits for one).
        g7Log("pad %d unplugged\n", p + 1);
        close(pads[p].fd);
        if (fromEvdev > 0)
        {
            memset(&pads[p], 0, sizeof(pads[p]));
            pads[p].fd = pads[p].number = -1;
            return;
        }
        memmove(&pads[p], &pads[p + 1], (size_t)(padCount - p - 1) * sizeof(pads[0]));
        padCount--;
    }
}

// The launcher's stick as a pad: any of its eight buttons the pad's.
static unsigned int tcpHeld(int player)
{
    uint32_t b = tcpInputButtons(player);
    return (b & TCP_UP ? G7_PAD_UP : 0) | (b & TCP_DOWN ? G7_PAD_DOWN : 0) | (b & TCP_LEFT ? G7_PAD_LEFT : 0) |
           (b & TCP_RIGHT ? G7_PAD_RIGHT : 0) |
           (b & (TCP_B1 | TCP_B2 | TCP_B3 | TCP_B4 | TCP_B5 | TCP_B6 | TCP_B7 | TCP_B8) ? G7_PAD_BUTTON : 0) |
           (b & TCP_START ? G7_PAD_START : 0) | (b & TCP_COIN ? G7_PAD_SELECT : 0) | (b & TCP_TEST ? G7_PAD_TEST : 0) |
           (b & TCP_SERVICE ? G7_PAD_SERVICE : 0);
}

unsigned int g7PadHeld(int player)
{
    if (tcpInputEnabled())
        return tcpHeld(player);
    return player >= 0 && player < padCount ? pads[player].held | pads[player].stick | pads[player].hat : 0;
}

void g7PadsPoll(int players)
{
    static struct timespec lastScan;
    struct timespec now;

    if (tcpInputEnabled())
        return;
    if (fromEvdev < 0)
    {
        fromEvdev = readEvdev() > 0;
        // One slot a player, empty until its device opens.
        for (int p = 0; fromEvdev && p < G7_MAX_PADS; p++)
            pads[p].fd = pads[p].number = -1;
        if (fromEvdev)
            padCount = G7_MAX_PADS;
    }
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (padMissing(players) && (!lastScan.tv_sec || now.tv_sec - lastScan.tv_sec >= RESCAN_S))
    {
        lastScan = now;
        if (fromEvdev)
            evdevScan();
        scan(players);
    }
    for (int p = padCount - 1; p >= 0; p--)
        if (pads[p].fd >= 0)
            readPad(p);
}
