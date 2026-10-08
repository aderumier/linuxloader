// Superbikes 3's calibration. The game scales the RIO1's handlebar ADC by
// the range its test menu stored (preferences RIO_STEER_MIN/MAX/CENTER),
// its throttle's by RIO_GAS_MIN/MAX, and boots into the test menu while
// CALIBRATED is 0; the dumps' preferences carry no handlebar range (their
// Windows player did without the RIO). The RIO's full scale, centred, is
// written there through Mono's embedding API when the game opens the RIO1,
// before its RIO1 manager reads it (GameCtrl.MapInput); the game saves them
// with its other preferences.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include "sb3.h"

// PrefID
enum
{
    PREF_CALIBRATED = 2,
    PREF_RIO_GAS_MIN = 90,
    PREF_RIO_GAS_MAX = 91,
    PREF_RIO_STEER_MIN = 92,
    PREF_RIO_STEER_MAX = 93,
    PREF_RIO_STEER_CENTER = 94,
};

void sb3ForceCalibration(void)
{
    static const int prefs[][2] = {
        {PREF_RIO_STEER_MIN, 0},   {PREF_RIO_STEER_MAX, UNITY_ADC_MAX}, {PREF_RIO_STEER_CENTER, (UNITY_ADC_MAX + 1) / 2},
        {PREF_RIO_GAS_MIN, 0},     {PREF_RIO_GAS_MAX, UNITY_ADC_MAX},   {PREF_CALIBRATED, 1},
    };
    MonoImage *image = unityMonoGame();
    MonoMethod *get = unityMonoMethod(image, "Prefs", "Prefs:GetI(PrefID)");
    MonoMethod *set = unityMonoMethod(image, "Prefs", "Prefs:Set(PrefID,int)");
    MonoObject *exc = NULL;
    int changed = 0;

    if (!get || !set)
    {
        unityLog("calibration: the game's Prefs not found, the handlebar stays uncalibrated\n");
        return;
    }
    for (size_t i = 0; i < sizeof(prefs) / sizeof(prefs[0]); i++)
    {
        int id = prefs[i][0], value = prefs[i][1];
        void *args[2] = {&id, &value};
        MonoObject *current = unityMonoInvoke(get, NULL, args, &exc);
        if (exc || !current)
            break;
        if (unityMonoUnboxInt(current) == value)
            continue;
        unityMonoInvoke(set, NULL, args, &exc);
        if (exc)
            break;
        changed = 1;
    }
    if (exc)
        unityLog("calibration: the game threw, the handlebar stays as it is\n");
    else
        unityLog("calibration %s (0..%d)\n", changed ? "set" : "kept", UNITY_ADC_MAX);
}

// GlobalState, from GameCtrl.inst.gState.
#define GLOBAL_STATE_TEST_MENU 3
#define GLOBAL_STATE_RACE 14 // RaceCoro: racing

static int sb3GameState(void)
{
    static MonoMethod *inst, *state;
    static int looked;
    MonoObject *ctrl, *value, *exc = NULL;

    if (!looked)
    {
        MonoImage *image = unityMonoGame();
        inst = unityMonoMethod(image, "GameCtrl", "GameCtrl:get_inst()");
        state = unityMonoMethod(image, "GameCtrl", "GameCtrl:get_gState()");
        looked = 1;
        if (!inst || !state)
            unityLog("GameCtrl's state not found: the arrows ride in the test menu too, no pad rumble\n");
    }
    if (!inst || !state || !(ctrl = unityMonoInvoke(inst, NULL, NULL, &exc)) || exc)
        return -1;
    value = unityMonoInvoke(state, ctrl, NULL, &exc);
    return !exc && value ? unityMonoUnboxInt(value) : -1;
}

int sb3InTestMenu(void)
{
    return sb3GameState() == GLOBAL_STATE_TEST_MENU;
}

// What a pad rumbles with (sb3PadRumble), read from FSound.Instance while
// racing (else 0):
// - the player's engine: its rumble event's rpm parameter (1000..7700),
//   0 with its speed one at 0 (in the air, standing);
// - the hits: FSound plays its BassHit (walls, landings, crashes) and
//   CarHitCar through EventPlayCooldown, which sets their CooldownTimes
//   entry to the time plus the cooldown: a hit is a later one there.
// FMOD's parameters are Studio handles (ParameterInstance's), read with the
// game's own FMOD Studio library.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define FMOD_CALL __stdcall
#define symbol(h, name) ((void *)GetProcAddress((HMODULE)(h), name))
#define fmodStudio() ((void *)GetModuleHandleA("fmodstudio.dll"))
#else
#include <dlfcn.h>
#define FMOD_CALL
#define symbol(h, name) dlsym(h, name)
static void *fmodStudio(void)
{
    void *h = dlopen("libfmodstudio.so", RTLD_NOW | RTLD_NOLOAD);
    return h ? h : dlopen("libfmodstudio.so.10", RTLD_NOW | RTLD_NOLOAD);
}
#endif

// FSound.Cooldown
enum
{
    COOLDOWN_CAR_TO_CAR = 2,
    COOLDOWN_BASS_HIT = 12,
};

int sb3RumbleState(float *rpm, int *hit)
{
    static int (FMOD_CALL *paramValue)(void *, float *);
    static void *(*arrayAddr)(void *, int, uintptr_t);
    static int looked;
    static double last[2];
    static const int cooldowns[2] = {COOLDOWN_BASS_HIT, COOLDOWN_CAR_TO_CAR};
    MonoObject *sound, *times = NULL;
    void *rpmParam = NULL, *speedParam = NULL;
    float speed = 0.f;

    *rpm = 0.f;
    *hit = 0;
    // Mono loaded (unityMonoHandle) by the first call.
    if (sb3GameState() != GLOBAL_STATE_RACE)
    {
        last[0] = last[1] = 0.;
        return 0;
    }
    if (!looked)
    {
        void *studio = fmodStudio();
        looked = 1;
        *(void **)&paramValue = studio ? symbol(studio, "FMOD_Studio_ParameterInstance_GetValue") : NULL;
        *(void **)&arrayAddr = unityMonoHandle ? symbol(unityMonoHandle, "mono_array_addr_with_size") : NULL;
        if (!paramValue || !arrayAddr)
            unityLog("FMOD's parameters or Mono's arrays not found: no pad rumble\n");
    }
    if (!paramValue || !arrayAddr || !(sound = unityMonoStaticProperty(unityMonoGame(), "", "FSound", "Instance")))
        return 0;
    if (unityMonoGetField(sound, "PlayerEngineRumbleParam_RPM", &rpmParam) && rpmParam &&
        unityMonoGetField(sound, "PlayerEngineRumbleParam_Speed", &speedParam) && speedParam &&
        !paramValue(speedParam, &speed) && speed > 0.f)
        paramValue(rpmParam, rpm);
    if (unityMonoGetField(sound, "CooldownTimes", &times) && times)
        for (int i = 0; i < 2; i++)
        {
            double t = *(double *)arrayAddr(times, sizeof(double), (uintptr_t)cooldowns[i]);
            if (last[i] && t > last[i])
                *hit |= 1 << i;
            last[i] = t;
        }
    return 1;
}

// The handlebar on the RIO1. The game maps it in two steps: the RIO1's
// ADC1 input, which it leaves at its raw value, then the Steer input,
// which it gives the calibrated range but overwrites with 0..1 -> -1..1
// whenever its preferences change (PrefVals.CheckDirty, from the first
// frame on): the RIO2 it was made for gives 0..1 there, the RIO1 a raw
// 0..4095, which reads full right. ADC1 is given the calibrated range to
// 0..1 here (centred as GameInputManager.SetSteeringRange does), and the
// game's own step does the rest.
void sb3SteerRange(void)
{
    static MonoMethod *inst, *input, *getI, *setRange;
    static int looked;
    MonoObject *ctrl, *manager, *exc = NULL, *v;
    int prefs[3] = {PREF_RIO_STEER_MIN, PREF_RIO_STEER_MAX, PREF_RIO_STEER_CENTER}, value[3], adc1 = 0;
    float rawMin, rawMax, outMin = 0.f, outMax = 1.f;

    if (!looked)
    {
        MonoImage *image = unityMonoGame();
        inst = unityMonoMethod(image, "GameCtrl", "GameCtrl:get_inst()");
        input = unityMonoMethod(image, "GameCtrl", "GameCtrl:get_input()");
        getI = unityMonoMethod(image, "Prefs", "Prefs:GetI(PrefID)");
        setRange = unityMonoMethod(image, "GameInputManager",
                                  "GameInputManager:SetRange(AnalogRIOInput,single,single,single,single)");
        looked = 1;
        if (!inst || !input || !getI || !setRange)
            unityLog("the game's input not found: the handlebar is not centred\n");
    }
    if (!inst || !input || !getI || !setRange || !(ctrl = unityMonoInvoke(inst, NULL, NULL, &exc)) || exc ||
        !(manager = unityMonoInvoke(input, ctrl, NULL, &exc)) || exc)
        return;
    for (int i = 0; i < 3; i++)
    {
        void *args[1] = {&prefs[i]};
        if (!(v = unityMonoInvoke(getI, NULL, args, &exc)) || exc)
            return;
        value[i] = unityMonoUnboxInt(v);
    }
    {
        float toMin = (float)(value[0] - value[2]), toMax = (float)(value[1] - value[2]);
        float span = fabsf(toMax) > fabsf(toMin) ? -toMin : toMax;
        rawMin = (float)value[2] - span;
        rawMax = (float)value[2] + span;
    }
    if (fabsf(rawMax - rawMin) < 1.f) // no calibration: leave it be
        return;
    void *args[5] = {&adc1, &rawMin, &rawMax, &outMin, &outMax};
    unityMonoInvoke(setRange, manager, args, &exc);
}
