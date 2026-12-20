#ifndef DESKTOP_INPUT_H
#define DESKTOP_INPUT_H

// The desktop keyboard as a JVS state (1 start, 5 coin, F1 service, F2 test,
// arrows, see desktopInput.c), read from the X server's key map, and the
// mouse over the game's window as player 1's gun.
struct JVSIO;
struct JVSIO *desktopInputState(void);
// The same without the mouse: the keys (and the SDL gamepads asked for) that
// still work beside evdev input. There the mouse is the X server's pointer,
// which every mouse and light gun moves and clicks: its buttons, player 1's
// switches here, would also be pressed by player 2's gun.
struct JVSIO *desktopKeyboardState(void);

// The mouse buttons held, as last read by desktopInputState() (which also
// gives them as BUTTON_1, BUTTON_2 and BUTTON_3).
#define DESKTOP_POINTER_LEFT 1
#define DESKTOP_POINTER_RIGHT 2
#define DESKTOP_POINTER_MIDDLE 4
unsigned int desktopPointerButtons(void);
// The size of the focused window the pointer was last read over: 0 if none.
int desktopPointerWindowSize(int *width, int *height);
#ifdef _WIN32
// A screen point (0..1) to the game window's (0..1 of its client area):
// a TCP light gun's aim, which is the screen's.
int desktopScreenToWindow(float *x, float *y);
#endif
// The switch the middle button gives in desktopInputState() (BUTTON_3 unless
// a game chooses another, on PLAYER_1).
void desktopPointerMiddle(int bit);

// The first SDL gamepad in desktopInputState(), for the games that ask (Start
// starts, Back is coin 1, A BUTTON_1, the d-pad the joystick, R3 test, L3
// service), and its axes (an SDL_GamepadAxis: the sticks -32768..32767, the
// triggers 0..32767; 0 without one).
void desktopGamepadEnable(void);
#ifdef _WIN32
// LL_RAWGUN_TRACE: a line to rawguns-trace.txt (see desktopInput.c), when
// tracing.
void desktopRawGunTrace(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
// Whether player's (0, 1) aim of the last poll came from a raw input gun
// reporting absolute positions (ENABLE_RAW_GUNS), not a mouse: as an evdev
// ABS gun on Linux.
int desktopRawGunAbsolute(int player);
#endif
// Also map the second SDL gamepad to player 2 for two-player games.
void desktopGamepadEnableTwoPlayers(void);
// Also read WASD as player 2's joystick, alongside player 1's arrows.
void desktopKeyboardEnableTwoPlayers(void);
// The number pad's 1 as start, 5 and 6 as coins 1 and 2 (not by default: it is
// a control of some games).
void desktopKeyboardEnableNumberPad(void);
int desktopGamepadAxis(int axis);
// One of its buttons held (an SDL_GamepadButton): 0 without one.
int desktopGamepadButton(int button);
// The same for a player's gamepad (0 to 3; the others than the first with
// desktopGamepadEnableTwoPlayers only).
int desktopPlayerGamepadAxis(int player, int axis);
int desktopPlayerGamepadButton(int player, int button);
// The first SDL wheel's axes (Windows; desktopGamepadEnable): steering
// -32768..32767, the pedals -32768 (released) to 32767. 0 without one.
int desktopWheelAxes(int *steer, int *gas, int *brake);

// A game's own keys besides the JVS ones (X keysyms, up to 32), and those
// held: bit n for keysyms[n].
void desktopKeyboardExtraKeys(const unsigned long *keysyms, int count);
unsigned int desktopKeyboardExtra(void);
// Esc or Alt+F4 quits, while the game's window has the focus.
void desktopStartQuitWatch(void);
// A window the game draws into: the windows its X connection made count as
// the game's for the quit, those of a fullscreen SDL 1.2 among them.
void desktopNoteGameWindow(unsigned long window);

#endif // DESKTOP_INPUT_H
