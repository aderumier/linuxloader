#ifndef TCP_INPUT_H
#define TCP_INPUT_H

// TCP input (INPUT_MODE = 3): the input of the Windows Arcade Loader
// launcher, which sets TCP_PORT: the launcher reads every device (pads, wheels,
// guns, keyboards, touch surfaces) and sends each player's virtual arcade
// stick over TCP (127.0.0.1:TCP_PORT); the loader opens no device of its own
// and lets none reach the game (input/tcpInputFilter.c). Force feedback and
// lamps go back to the launcher.
//
// The sticks become the loader's actions by TCP_MAP (`b1=Trigger,lx=GunX`,
// the launcher profile's native_map; see docs/tcp-input.md), then the JVS
// inputs as the SDL input's actions do (gJvsMap): the board of the Lindbergh
// path through processChangedActions, the desktop systems' state
// (desktopInputState) otherwise.

#include <stdint.h>

struct JVSIO;

// The virtual stick's buttons (the launcher's protocol, crates/protocol).
#define TCP_UP (1u << 0)
#define TCP_DOWN (1u << 1)
#define TCP_LEFT (1u << 2)
#define TCP_RIGHT (1u << 3)
#define TCP_B1 (1u << 4)
#define TCP_B2 (1u << 5)
#define TCP_B3 (1u << 6)
#define TCP_B4 (1u << 7)
#define TCP_B5 (1u << 8)
#define TCP_B6 (1u << 9)
#define TCP_B7 (1u << 10)
#define TCP_B8 (1u << 11)
#define TCP_START (1u << 12)
#define TCP_COIN (1u << 13)
#define TCP_SERVICE (1u << 14)
#define TCP_TEST (1u << 15)
#define TCP_CARD (1u << 16)
#define TCP_KP0 (1u << 17)

// Its axes: sticks -32768..32767 (+y down), pedals 0..32767.
enum
{
    TCP_LX,
    TCP_LY,
    TCP_RX,
    TCP_RY,
    TCP_ACCEL,
    TCP_BRAKE,
    TCP_AXES
};

#define TCP_PLAYERS 4

// The launcher's input is on (TCP_PORT set): no device is read.
int tcpInputEnabled(void);
// The input devices no one opens with TCP input (evdev, hidraw, joydev,
// hiddev, uinput): the game's own SDL or readers find none.
int tcpInputBlocksPath(const char *path);

// The loader feeds the game's controls from the JVS state (getJVSIO): with
// evdev input (INPUT_MODE = 2), and with TCP input, which fills it as evdev
// does; else the game reads the desktop keys itself. The modules choosing
// between the two ask this.
int inputFromBoard(void);
// TCP input: a JVS analogue channel (ANALOGUE_1...) the launcher's sticks
// drive (TCP_MAP), as evdevAxisController() tells evdev's.
int tcpInputFeedsAnalogue(int channel);
// Whether a JVS analogue channel ("ANALOGUE_1"...) has a source: evdev's
// controllers, TCP input's map.
int inputAxisMapped(const char *channel);

// Starts it (once): the mappings, the connection. board: the game reads the
// JVS board (the Lindbergh path), not desktopInputState().
int tcpInputStart(int board);

// The latest frame: a player's (0..3) buttons and axes.
uint32_t tcpInputButtons(int player);
int tcpInputAxis(int player, int axis);

// The desktop systems' input state (desktopInputState(), with
// desktopKeyboardState()): a copy, the caller may change it.
struct JVSIO *tcpInputDesktopState(void);

// The pointer of the games reading it (a mouse, a gun): player 1's lx/ly
// on 0..1 of the picture, its b1, b2, b3 as the left, right and middle
// buttons (DESKTOP_POINTER_*). 0 when there is no frame yet.
int tcpInputPointer(float *x, float *y, unsigned int *buttons);

// The first finger on the touch surface, 0..1 of the screen: 0 when none.
int tcpInputTouch(float *x, float *y);

// The game's own keys held (desktopKeyboardExtra): bit n for TCP_MAP's
// ExtraN.
unsigned int tcpInputExtraKeys(void);

// The stick as an SDL gamepad (desktopGamepadAxis / Button, SDL3's axis
// and button numbers): A b1, B b2, X b3, Y b4, the shoulders b5 and b6,
// Back coin, Start start, L3 service, R3 test, the d-pad up, down, left,
// right; the triggers the brake and accel pedals (b8, b7 full); the sticks
// lx, ly and rx, ry. And player 1's as a wheel (desktopWheelAxes): lx, the
// pedals -32768 (released) to 32767.
int tcpInputGamepadAxis(int player, int axis);
int tcpInputGamepadButton(int player, int button);
int tcpInputWheel(int *steer, int *gas, int *brake);

// Outputs to the launcher: force feedback (TCP_FFB_*, -10000..10000), by
// player (0..3).
#define TCP_FFB_CONSTANT 1
#define TCP_FFB_SPRING 2
#define TCP_FFB_VIBRATION 3
#define TCP_FFB_DAMPER 4
void tcpInputOutput(int player, int id, int value);
// A vibration (0..1) for ms milliseconds, player 1's.
void tcpInputRumble(float strength, int ms);
// A cabinet output by its MAME name (lamp0, P1_GunRecoil...).
void tcpInputNamedOutput(const char *name, int value);

#endif
