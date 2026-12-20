// TCP input (INPUT_MODE = 3), the 32-bit loader's: the launcher's frames
// (tcpClient.c) as the loader's actions, then the JVS state (see tcpInput.h).

#include "tcpInput.h"
#include "tcpClient.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../config/config.h"
#include "../hardware/lindbergh/jvs.h"
#include "../log/log.h"
#include "sdlInput.h"

extern ActionState gActionStates[MAX_ENTITIES][NUM_LOGICAL_ACTIONS];
extern JVSActionMapping gJvsMap[MAX_ENTITIES][NUM_LOGICAL_ACTIONS];
extern LogicalActionProperties gActionProperties[MAX_ENTITIES][NUM_LOGICAL_ACTIONS];
extern int gGrp;
void processChangedActions(void);
void updateGunShake(void);

#define BUTTON_INPUTS TCP_BUTTON_INPUTS
#define INPUTS TCP_INPUTS

// Pseudo actions: the cabinet's pedals (Too Spicy: player 1's PedalLeft for
// player 1, PedalRight for player 2) and the card reader (the game type's
// CardInsert, else Card1Insert / Card2Insert by player).
#define ACTION_PEDAL (NUM_LOGICAL_ACTIONS + 1)
#define ACTION_CARD (NUM_LOGICAL_ACTIONS + 2)
// ExtraN: the game's own key n (desktopKeyboardExtraKeys: IGS's drum bars...)
#define ACTION_EXTRA (NUM_LOGICAL_ACTIONS + 16)
#define EXTRA_KEYS 32
#define MAX_TARGETS 4

static struct
{
    int count;
    int action[MAX_TARGETS];
} mapping[INPUTS];

// (under the client's lock: the frame hook; the desktop state's own)
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int started, boardPath;
static const uint32_t *buttons;
static const int16_t (*axes)[TCP_AXES];
static unsigned int extraKeys;
// TCP_INPUT_TRACE=1: each action changed, each new desktop state read (log).
static int trace;
// The desktop systems' state (tcpInputDesktopState).
static JVSIO desktop;
// The toggled actions' sources held at the last frame (card readers).
static unsigned char toggleHeld[MAX_ENTITIES][NUM_LOGICAL_ACTIONS];

// --- The mapping ---

#define sameName tcpSameName
#define inputIndex tcpInputIndex

static int actionIndex(const char *name)
{
    if (sameName("Pedal", name, -1))
        return ACTION_PEDAL;
    if (sameName("Card", name, -1))
        return ACTION_CARD;
    if (!strncmp(name, "Extra", 5) && name[5] >= '0' && name[5] <= '9' && atoi(name + 5) < EXTRA_KEYS)
        return ACTION_EXTRA + atoi(name + 5);
    return actionByName(name);
}

static void addTarget(int input, int action)
{
    if (mapping[input].count < MAX_TARGETS)
        mapping[input].action[mapping[input].count++] = action;
}

// The defaults, then TCP_MAP: `<input>=<action>[+<action>...]` separated by
// commas, `none` for nothing.
static void loadMapping(void)
{
    static const struct
    {
        const char *input;
        LogicalAction action;
    } defaults[] = {
        {"up", LA_Up},           {"down", LA_Down},       {"left", LA_Left},       {"right", LA_Right},
        {"b1", LA_Button1},      {"b2", LA_Button2},      {"b3", LA_Button3},      {"b4", LA_Button4},
        {"b5", LA_Button5},      {"b6", LA_Button6},      {"b7", LA_Button7},      {"b8", LA_Button8},
        {"start", LA_Start},     {"coin", LA_Coin},       {"service", LA_Service}, {"test", LA_Test},
    };
    for (size_t i = 0; i < sizeof(defaults) / sizeof(defaults[0]); i++)
        addTarget(inputIndex(defaults[i].input, -1), defaults[i].action);

    const char *map = getenv("TCP_MAP");
    for (const char *pair = map; pair && *pair;)
    {
        const char *end = strchr(pair, ','), *eq = strchr(pair, '=');
        if (!end)
            end = pair + strlen(pair);
        if (eq && eq < end)
        {
            int input = inputIndex(pair, (int)(eq - pair));
            if (input < 0)
                log_warn("TCP input: TCP_MAP: unknown input %.*s", (int)(eq - pair), pair);
            else
            {
                mapping[input].count = 0;
                // the actions, `+` between them
                for (const char *name = eq + 1; name < end;)
                {
                    const char *stop = memchr(name, '+', end - name);
                    char one[64];
                    int n = (int)((stop ? stop : end) - name);
                    snprintf(one, sizeof(one), "%.*s", n, name);
                    // (the X keys, Key_..., are tcpClient.c's)
                    if (!sameName("none", one, -1) && *one && strncmp(one, "Key_", 4))
                    {
                        int action = actionIndex(one);
                        if (action == LA_INVALID)
                            log_warn("TCP input: TCP_MAP: unknown action %s", one);
                        else
                            addTarget(input, action);
                    }
                    name += n + 1;
                }
            }
        }
        pair = *end ? end + 1 : end;
    }
}

static int mapped(int player, int action)
{
    return player >= 0 && player < MAX_ENTITIES && gJvsMap[player][action].call_type != JVS_CALL_NONE;
}

static int isAnalogAction(int action)
{
    switch (action)
    {
    case LA_Steer:
    case LA_Gas:
    case LA_Brake:
    case LA_GunX:
    case LA_GunY:
    case LA_Flying_X:
    case LA_Flying_Y:
    case LA_Throttle:
        return 1;
    }
    return 0;
}

// Where an action of virtual player p (0..3) goes: its JVS player, else the
// only player the game type maps it for (the driving games' gears and boost
// are player 2's switches, the mahjong panel's keys split over both). 0: none.
static int resolve(int p, int target, int *action)
{
    int own = PLAYER_1 + p;

    if (target == ACTION_PEDAL)
    {
        *action = p == 0 ? LA_PedalLeft : LA_PedalRight;
        return p <= 1 && mapped(PLAYER_1, *action) ? PLAYER_1 : -1;
    }
    if (target == ACTION_CARD)
    {
        int any = 0;
        for (int q = PLAYER_1; q <= MAX_PLAYERS; q++)
            any |= mapped(q, LA_CardInsert);
        if (any)
            target = LA_CardInsert;
        else if (p <= 1)
            target = p == 0 ? LA_Card1Insert : LA_Card2Insert;
        else
            return -1;
    }
    *action = target;
    if (target == LA_Test)
        return SYSTEM;
    if (mapped(own, target))
        return own;
    // an axis is its player's own: another's resting stick would hold it
    if (isAnalogAction(target))
        return -1;
    int found = -1;
    for (int q = PLAYER_1; q <= MAX_PLAYERS; q++)
        if (mapped(q, target))
        {
            if (found >= 0)
                return -1;
            found = q;
        }
    return found;
}

// --- The desktop systems' state ---

// The analogue value processChangedActions gives an action's state, 0..1.
static float analogueOf(int action, const ActionState *state)
{
    switch (action)
    {
    case LA_Gas_Digital:
    case LA_Brake_Digital:
        return state->isActive ? 1.0f : 0.0f;
    case LA_Steer_Left:
    case LA_Flying_Left:
    case LA_Flying_Up:
    case LA_Throttle_Slowdown:
        return state->isActive ? 0.0f : 0.5f;
    case LA_Steer_Right:
    case LA_Flying_Right:
    case LA_Flying_Down:
    case LA_Throttle_Accelerate:
        return state->isActive ? 1.0f : 0.5f;
    }
    return state->analogValue;
}

static void desktopApply(int player, int action, const ActionState *state, int wasActive)
{
    const JVSActionMapping *map = &gJvsMap[player][action];

    switch (map->call_type)
    {
    case JVS_CALL_SWITCH:
        if (state->isActive)
            desktop.state.inputSwitch[player] |= map->jvsInput;
        else
            desktop.state.inputSwitch[player] &= ~map->jvsInput;
        break;
    case JVS_CALL_ANALOGUE:
    {
        float v = analogueOf(action, state);
        // A gun's aim: 1..max-1 on the picture, as the desktop pointer's
        // (0 is off the screen).
        if (action == LA_GunX || action == LA_GunY)
            desktop.state.analogueChannel[map->jvsInput] = v < 0 ? 0 : 1 + (int)(v * (desktop.analogueMax - 2));
        else
            desktop.state.analogueChannel[map->jvsInput] = (int)(v * desktop.analogueMax);
        break;
    }
    case JVS_CALL_COIN:
        if (state->isActive && !wasActive && player >= PLAYER_1 && player <= PLAYER_2)
            desktop.state.coinCount[player - 1]++;
        break;
    case JVS_CALL_NONE:
        break;
    }
}

JVSIO *tcpInputDesktopState(void)
{
    static JVSIO copy;
    static int last[4];
    pthread_mutex_lock(&lock);
    copy = desktop;
    pthread_mutex_unlock(&lock);
    if (trace && (copy.state.inputSwitch[0] != last[0] || copy.state.inputSwitch[1] != last[1] ||
                  copy.state.coinCount[0] != last[2] || copy.state.analogueChannel[0] != last[3]))
    {
        fprintf(stderr, "TCP input: desktop state read: system %x, P1 %x, P2 %x, coins %d %d, analogue %d %d %d\n",
                 copy.state.inputSwitch[0], copy.state.inputSwitch[1], copy.state.inputSwitch[2], copy.state.coinCount[0],
                 copy.state.coinCount[1], copy.state.analogueChannel[0], copy.state.analogueChannel[1],
                 copy.state.analogueChannel[2]);
        last[0] = copy.state.inputSwitch[0];
        last[1] = copy.state.inputSwitch[1];
        last[2] = copy.state.coinCount[0];
        last[3] = copy.state.analogueChannel[0];
    }
    return &copy;
}

// --- A frame ---

static float axisValue(int axis, int v)
{
    if (axis == TCP_ACCEL || axis == TCP_BRAKE)
        return v <= 0 ? 0.0f : v / 32767.0f;
    return (v + 32768) / 65535.0f;
}

// The frame's state of each action reached, then the changes applied.
static void applyFrame(const uint32_t frameButtons[4], const int16_t frameAxes[4][6])
{
    buttons = frameButtons;
    axes = frameAxes;
    pthread_mutex_lock(&lock);
    static unsigned char reached[MAX_ENTITIES][NUM_LOGICAL_ACTIONS], held[MAX_ENTITIES][NUM_LOGICAL_ACTIONS];
    static float value[MAX_ENTITIES][NUM_LOGICAL_ACTIONS];
    int changed = 0;

    memset(reached, 0, sizeof(reached));
    memset(held, 0, sizeof(held));
    extraKeys = 0;
    for (int p = 0; p < TCP_PLAYERS; p++)
        for (int in = 0; in < INPUTS; in++)
            for (int t = 0; t < mapping[in].count; t++)
            {
                int target = mapping[in].action[t];
                if (target >= ACTION_EXTRA)
                {
                    int down = in >= BUTTON_INPUTS ? abs(axes[p][in - BUTTON_INPUTS]) > 16384 : (buttons[p] >> in) & 1;
                    if (down)
                        extraKeys |= 1u << (target - ACTION_EXTRA);
                    continue;
                }
                int action, player = resolve(p, target, &action);
                if (player < 0)
                    continue;
                int isAxis = in >= BUTTON_INPUTS;
                float v = isAxis ? axisValue(in - BUTTON_INPUTS, axes[p][in - BUTTON_INPUTS])
                                 : ((buttons[p] >> in) & 1 ? 1.0f : 0.0f);
                reached[player][action] = 1;
                if (isAnalogAction(action))
                {
                    // the axis that moves it (an analogue action on a button: pressed or not)
                    if (isAxis || v > 0)
                        value[player][action] = v;
                    else if (!held[player][action])
                        value[player][action] = gActionProperties[player][action].isCentering ? 0.5f : 0.0f;
                    held[player][action] |= isAxis || v > 0;
                }
                else
                    held[player][action] |= isAxis ? v > (in - BUTTON_INPUTS >= TCP_ACCEL ? 0.5f : 0.75f) : v > 0;
            }

    for (int player = 0; player < MAX_ENTITIES; player++)
        for (int action = 0; action < NUM_LOGICAL_ACTIONS; action++)
        {
            if (!reached[player][action])
                continue;
            ActionState *state = &gActionStates[player][action];
            int wasActive = state->isActive;
            if (isAnalogAction(action))
            {
                if (fabsf(state->analogValue - value[player][action]) < 0.0001f)
                    continue;
                state->analogValue = value[player][action];
            }
            else if (gActionProperties[player][action].isToggle)
            {
                // a card: in or out at each press
                int press = held[player][action] && !toggleHeld[player][action];
                toggleHeld[player][action] = held[player][action];
                if (!press)
                    continue;
                state->isActive = !state->isActive;
            }
            else
            {
                if ((state->isActive != 0) == (held[player][action] != 0))
                    continue;
                state->isActive = held[player][action];
            }
            if (trace)
            {
                fprintf(stderr, "TCP input: player %d action %d -> %d / %.3f\n", player, action, state->isActive,
                        state->analogValue);
            }
            // the JVS board (the game's or, as evdev's, the state the I/O
            // hooks read), and the desktop state
            addActionToDirtyList((JVSPlayer)player, (LogicalAction)action);
            desktopApply(player, action, state, wasActive);
            changed = 1;
        }
    if (changed)
        processChangedActions();
    if (gGrp == GROUP_HOD4 || gGrp == GROUP_HOD4_TEST)
        updateGunShake();
    pthread_mutex_unlock(&lock);
}

static void applyTouch(int count, float x, float y)
{
    static int was;
    if (boardPath && (count || was))
        sdlInputTouch(count > 0, x, y);
    was = count;
}

int tcpInputStart(int board)
{
    if (!tcpInputEnabled() || started)
        return 0;
    started = 1;
    boardPath = board;
    trace = getenv("TCP_INPUT_TRACE") && atoi(getenv("TCP_INPUT_TRACE")) > 0;
    if (trace)
        fprintf(stderr, "TCP input: port %s, map %s, %s\n", getenv("TCP_PORT"), getenv("TCP_MAP") ? getenv("TCP_MAP") : "",
                board ? "JVS board" : "desktop state");
    initSdlInputMappings();
    loadMapping();
    desktop = *getJVSIO();
    desktop.analogueMax = 0xffff;
    memset(&desktop.state, 0, sizeof(desktop.state));
    return tcpClientStart(applyFrame, applyTouch);
}

int inputFromBoard(void)
{
    return getConfig()->inputMode == 2 || tcpInputEnabled();
}

int tcpInputFeedsAnalogue(int channel)
{
    for (int p = 0; p < TCP_PLAYERS; p++)
        for (int in = 0; in < INPUTS; in++)
            for (int t = 0; t < mapping[in].count; t++)
            {
                int action, player = mapping[in].action[t] >= ACTION_EXTRA ? -1 : resolve(p, mapping[in].action[t], &action);
                if (player >= 0 && gJvsMap[player][action].call_type == JVS_CALL_ANALOGUE &&
                    (int)gJvsMap[player][action].jvsInput == channel)
                    return 1;
            }
    return 0;
}

#ifdef __linux__
#include "evdevInput.h"
extern Controllers controllers;
#endif

int inputAxisMapped(const char *channel)
{
    if (tcpInputEnabled())
        return !strncmp(channel, "ANALOGUE_", 9) && tcpInputFeedsAnalogue(ANALOGUE_1 + atoi(channel + 9) - 1);
#ifdef __linux__
    return getConfig()->inputMode == 2 && evdevAxisController(&controllers, channel) != NULL;
#else
    return 0;
#endif
}

unsigned int tcpInputExtraKeys(void)
{
    unsigned int keys;
    pthread_mutex_lock(&lock);
    keys = extraKeys;
    pthread_mutex_unlock(&lock);
    return keys;
}
