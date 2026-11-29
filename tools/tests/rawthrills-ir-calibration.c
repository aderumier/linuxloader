// Regression: an uncalibrated P2 must aim normally, including while firing.
// gcc -O2 -ffunction-sections -fdata-sections -Isrc -Isrc/SDL3
//   -Isrc/minhook/include tools/tests/rawthrills-ir-calibration.c
//   -Wl,--gc-sections -lm -ldl -o /tmp/rt-ir-check
#include <assert.h>
#include <math.h>
#include "../../src/loader/rawthrills/rtIo.c"
#include "../../src/loader/rawthrills/rtGames.c"
static JVSIO input = {.analogueMax = 65535};
static EmulatorConfig config;
static float slots[4][11];
JVSIO *getJVSIO(void)
{
    return &input;
}
EmulatorConfig *getConfig(void)
{
    return &config;
}
int frameScaleWindowToGame(float *x, float *y)
{
    return 1;
}
int logGeneric(int l, const char *f, int n, const char *m, ...)
{
    return 0;
}
static void *analog(int slot)
{
    assert(slot >= IR_GUN_SLOT && slot < IR_GUN_SLOT + 4);
    return slots[slot - IR_GUN_SLOT];
}
static int range(int slot, float min, float max)
{
    float *s = slots[slot - IR_GUN_SLOT];
    s[5] = min;
    s[6] = max;
    s[7] = max - min;
    return 0;
}
int main(void)
{
    currentGame = rtGetGame(ALIENS_ARMAGEDDON_RT);
    ioFromDesktop = 0;
    evdevInput = 1;
    ioGetInputAnalog = analog;
    ioSetInputRawRange = range;
    int registered = 0;
    for (const RtSymbol *s = currentGame->symbols; s->name; s++)
        if (!strcmp(s->name, "io_set_input_raw_range"))
            registered = 1;
    assert(registered);
    input.state.analogueChannel[ANALOGUE_3] = 49151;
    input.state.analogueChannel[ANALOGUE_4] = 32768;
    float x, y;
    irGunAim(1, &x, &y);
    assert(slots[2][7] == IR_CAMERA_WIDTH && slots[3][7] == IR_CAMERA_HEIGHT);
    assert(fabsf(x - IR_CAMERA_WIDTH * .75f) < .05f && fabsf(y - IR_CAMERA_HEIGHT * .5f) < .05f);
    input.state.inputSwitch[PLAYER_2] = BUTTON_1;
    input.state.analogueChannel[ANALOGUE_3] = 32768;
    irGunAim(1, &x, &y);
    assert(fabsf(x - IR_CAMERA_WIDTH * .5f) < .05f);
    puts("PASS: Aliens P2 collapsed calibration repaired, aim follows while firing");
}
JVSIO *desktopInputState(void)
{
    assert(0);
    return NULL;
}
