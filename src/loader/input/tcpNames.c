// TCP input for the 64-bit games (see tcpNames.h).

#include "tcpNames.h"
#include "tcpClient.h"
#include "tcpInput.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
    // [EVDEV]'s PLAYER_n_<name>
    T_BUTTON_1,
    T_BUTTON_8 = T_BUTTON_1 + 7,
    T_UP,
    T_DOWN,
    T_LEFT,
    T_RIGHT,
    T_START,
    T_COIN,
    T_SERVICE,
    // TEST_BUTTON, any player's
    T_TEST,
    // the axes
    T_GUN_X,
    T_GUN_Y,
    T_STEER,
    T_GAS,
    T_BRAKE,
    T_COUNT
};

static const char *const inputNames[T_GUN_X] = {
    "BUTTON_1", "BUTTON_2",    "BUTTON_3",     "BUTTON_4", "BUTTON_5", "BUTTON_6",       "BUTTON_7", "BUTTON_8",
    "BUTTON_UP", "BUTTON_DOWN", "BUTTON_LEFT", "BUTTON_RIGHT", "BUTTON_START", "COIN", "BUTTON_SERVICE", "TEST_BUTTON",
};

// The loader's actions (controls.ini's names) as those inputs.
static const struct
{
    const char *action;
    int target;
} actions[] = {
    {"Button1", T_BUTTON_1},     {"Button2", T_BUTTON_1 + 1},     {"Button3", T_BUTTON_1 + 2},
    {"Button4", T_BUTTON_1 + 3}, {"Button5", T_BUTTON_1 + 4},     {"Button6", T_BUTTON_1 + 5},
    {"Button7", T_BUTTON_1 + 6}, {"Button8", T_BUTTON_1 + 7},     {"Up", T_UP},
    {"Down", T_DOWN},            {"Left", T_LEFT},                {"Right", T_RIGHT},
    {"Start", T_START},          {"Coin", T_COIN},                {"Service", T_SERVICE},
    {"Test", T_TEST},            {"Trigger", T_BUTTON_1},         {"Reload", T_BUTTON_1 + 1},
    {"GunButton", T_BUTTON_1 + 2}, {"Boost", T_BUTTON_1},         {"ViewChange", T_BUTTON_1 + 1},
    {"MusicChange", T_BUTTON_1 + 2}, {"GearUp", T_UP},            {"GearDown", T_DOWN},
    {"GunX", T_GUN_X},           {"GunY", T_GUN_Y},               {"Steer", T_STEER},
    {"Gas", T_GAS},              {"Brake", T_BRAKE},
};

#define MAX_TARGETS 4
static struct
{
    int count, target[MAX_TARGETS];
} mapping[TCP_INPUTS];
static int steers; // an axis steers: a driving game's analogues

static void addTarget(int input, const char *action, int n)
{
    if (tcpSameName("none", action, n) || n == 0 || (n > 4 && !strncmp(action, "Key_", 4)))
        return;
    for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); i++)
        if (tcpSameName(actions[i].action, action, n))
        {
            if (mapping[input].count < MAX_TARGETS)
                mapping[input].target[mapping[input].count++] = actions[i].target;
            return;
        }
    fprintf(stderr, "TCP input: TCP_MAP: no action %.*s in the 64-bit games\n", n, action);
}

// The defaults (up ... b8, start, coin, service, test), then TCP_MAP.
static void loadMapping(void)
{
    static const char *const defaults[] = {"Up",      "Down",    "Left",    "Right",   "Button1", "Button2", "Button3", "Button4",
                                           "Button5", "Button6", "Button7", "Button8", "Start",   "Coin",    "Service", "Test"};
    const char *pair = getenv("TCP_MAP");

    for (size_t i = 0; i < sizeof(defaults) / sizeof(defaults[0]); i++)
        addTarget((int)i, defaults[i], (int)strlen(defaults[i])); // tcpInputNames' order
    while (pair && *pair)
    {
        const char *end = strchr(pair, ','), *eq = strchr(pair, '=');
        if (!end)
            end = pair + strlen(pair);
        int input = eq && eq < end ? tcpInputIndex(pair, (int)(eq - pair)) : -1;
        if (input >= 0)
        {
            mapping[input].count = 0;
            for (const char *name = eq + 1; name < end;)
            {
                const char *stop = memchr(name, '+', (size_t)(end - name));
                if (!stop)
                    stop = end;
                addTarget(input, name, (int)(stop - name));
                name = stop + 1;
            }
        }
        pair = *end ? end + 1 : end;
    }
    for (int in = 0; in < TCP_INPUTS; in++)
        for (int t = 0; t < mapping[in].count; t++)
            steers |= mapping[in].target[t] == T_STEER;
}

static void start(void)
{
    if (!tcpInputEnabled())
        return;
    loadMapping();
    tcpClientStart(NULL, NULL);
    fprintf(stderr, "TCP input: the launcher's, port %s\n", getenv("TCP_PORT"));
}

void tcpNamesStart(void)
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, start);
}

static int targetHeld(int player, int target)
{
    uint32_t buttons = tcpInputButtons(player);
    for (int in = 0; in < TCP_INPUTS; in++)
        for (int t = 0; t < mapping[in].count; t++)
        {
            int axis = in - TCP_BUTTON_INPUTS;
            if (mapping[in].target[t] != target)
                continue;
            // a pedal past half its travel, a stick past three quarters of
            // its range, as the 32-bit loader's
            if (axis < 0 ? (buttons >> in) & 1 : tcpInputAxis(player, axis) > 16383)
                return 1;
        }
    return 0;
}

int tcpNameHeld(const char *name)
{
    int player = 0;

    if (!strcmp(name, inputNames[T_TEST]))
    {
        for (int p = 0; p < TCP_PLAYERS; p++)
            if (targetHeld(p, T_TEST))
                return 1;
        return 0;
    }
    if (strncmp(name, "PLAYER_", 7) || (player = name[7] - '1') < 0 || player >= TCP_PLAYERS || name[8] != '_')
        return 0;
    for (int t = 0; t < T_TEST; t++)
        if (!strcmp(name + 9, inputNames[t]))
            return targetHeld(player, t);
    return 0;
}

float tcpNameAnalogue(int channel)
{
    int player = steers ? 0 : channel / 2, target = steers ? T_STEER + channel : T_GUN_X + channel % 2;

    if (channel < 0 || player >= TCP_PLAYERS || target >= T_COUNT)
        return -1.f;
    for (int in = TCP_BUTTON_INPUTS; in < TCP_INPUTS; in++)
        for (int t = 0; t < mapping[in].count; t++)
            if (mapping[in].target[t] == target)
            {
                int axis = in - TCP_BUTTON_INPUTS, v = tcpInputAxis(player, axis);
                if (axis == TCP_ACCEL || axis == TCP_BRAKE)
                    return v <= 0 ? 0.f : (float)v / 32767.f;
                return (float)(v + 32768) / 65535.f;
            }
    return -1.f;
}
