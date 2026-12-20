#ifndef TCP_NAMES_H
#define TCP_NAMES_H

// TCP input (tcpInput.h) for the 64-bit games' library: the launcher's
// virtual sticks under the names of [EVDEV]'s arcade inputs, which these
// games' modules already know, by TCP_MAP's actions (`b1=Trigger,lx=GunX`,
// the launcher profile's native_map). The modules reading pads take the
// stick itself (tcpInputButtons(), tcpInputAxis()).

// The mapping read, the client started (once).
void tcpNamesStart(void);
// Whether "PLAYER_n_BUTTON_1", "PLAYER_n_COIN", "TEST_BUTTON"... is held.
int tcpNameHeld(const char *name);
// ANALOGUE_<channel + 1>, 0..1: the guns' (P1 X, Y, P2 X, Y...), or, when
// TCP_MAP steers, player 1's steering, gas and brake. -1: none.
float tcpNameAnalogue(int channel);

#endif
