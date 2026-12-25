// Kung Fu Panda: Dojo Mojo (PlayMechanix g6 engine, v02.08).
//
// Its data/prod files are dongle-encrypted, as Barrel of Monkeys' (rtBom.c):
// the game folder carries them as plain files (tools/rt-kfp-data.py,
// docs/kung-fu-panda.md) and the three file openers read them so.
//
// The cabinet has six pads around the screen, three for each hand: top and
// bottom of a side, and the bottom edge's half.
#include "rtGame.h"

#include <stdint.h>

#include <SDL3/SDL_gamepad.h>

#include "rawthrills.h"
#include "../common/desktopInput.h"
#include "../hardware/lindbergh/jvs.h"

#define PAD_AXIS_HELD 16000

void rtKfpInstall(const RtGame *game)
{
    (void)game;
    desktopKeyboardEnableNumberPad();
    // W, A and S.
    desktopKeyboardEnableTwoPlayers();
    rtPlainFiles("Kung Fu Panda", 0x08093f56, 0x0809401a, 0x08095a92);
    rtPmFreeplay("Kung Fu Panda");
}

// The pads from the desktop: W, A, S for the left hand's (side top, side
// bottom, bottom edge) and Up, Right, Down for the right's; on a gamepad, up,
// left, down of the d-pad and Y, B, A, L1 and R1 the side tops too. From
// evdev, as kfpIoInputs says. The gamepad's right stick is the volume
// switches, which move through the operator menu.
int rtKfpIoSwitch(uint16_t io, int held)
{
    static const struct
    {
        uint16_t io;
        int player, key;
        int button, other;
    } pads[] = {
        {KFP_IO_LEFT_TOP, PLAYER_2, BUTTON_UP, SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER},
        {KFP_IO_LEFT_BOTTOM, PLAYER_2, BUTTON_LEFT, SDL_GAMEPAD_BUTTON_DPAD_LEFT, -1},
        {KFP_IO_BOTTOM_LEFT, PLAYER_2, BUTTON_DOWN, SDL_GAMEPAD_BUTTON_DPAD_DOWN, -1},
        {KFP_IO_BOTTOM_RIGHT, PLAYER_1, BUTTON_DOWN, SDL_GAMEPAD_BUTTON_SOUTH, -1},
        {KFP_IO_RIGHT_BOTTOM, PLAYER_1, BUTTON_RIGHT, SDL_GAMEPAD_BUTTON_EAST, -1},
        {KFP_IO_RIGHT_TOP, PLAYER_1, BUTTON_UP, SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
    };

    if (!rtIoFromDesktop())
    {
        // A controller through evdev: the left hand's keys too.
        for (size_t i = 0; i < 3; i++)
            if (pads[i].io == io)
                held |= !!(desktopKeyboardState()->state.inputSwitch[PLAYER_2] & pads[i].key);
        return held;
    }
    if (io == KFP_IO_VOL_UP)
        return held || desktopGamepadAxis(SDL_GAMEPAD_AXIS_RIGHTY) < -PAD_AXIS_HELD;
    if (io == KFP_IO_VOL_DOWN)
        return held || desktopGamepadAxis(SDL_GAMEPAD_AXIS_RIGHTY) > PAD_AXIS_HELD;
    for (size_t i = 0; i < sizeof(pads) / sizeof(pads[0]); i++)
    {
        if (pads[i].io != io)
            continue;
        int key = !!(desktopKeyboardState()->state.inputSwitch[pads[i].player] & pads[i].key);
        // The d-pad comes as the arrows too: a key only without it.
        if (pads[i].player == PLAYER_1 &&
            ((pads[i].key == BUTTON_UP && desktopGamepadButton(SDL_GAMEPAD_BUTTON_DPAD_UP)) ||
             (pads[i].key == BUTTON_DOWN && desktopGamepadButton(SDL_GAMEPAD_BUTTON_DPAD_DOWN))))
            key = 0;
        return key || desktopGamepadButton(pads[i].button) ||
               (pads[i].other >= 0 && desktopGamepadButton(pads[i].other));
    }
    return held;
}
