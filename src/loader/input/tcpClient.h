#ifndef TCP_CLIENT_H
#define TCP_CLIENT_H

// TCP input's connection to the launcher (tcpInput.h), shared by the 32-bit
// loader (tcpInput.c maps its frames to the JVS state) and the 64-bit games'
// library (their modules read the frame, the X key map and pointer it
// fills: tcpInputFilter.c).

#include <stdint.h>

// A frame of the launcher's (the virtual sticks: TCP_* buttons and axes, see
// tcpInput.h), handed under the client's lock.
typedef void (*TcpFrameHook)(const uint32_t buttons[4], const int16_t axes[4][6]);
// The fingers on the touch surface: count, the first one's position 0..1.
typedef void (*TcpTouchHook)(int count, float x, float y);

// Connects (once; again whenever the launcher closes), the hooks told each
// frame and touch. 0 when started (or TCP input is off).
int tcpClientStart(TcpFrameHook frame, TcpTouchHook touch);

// TCP_MAP's X keys held now: `<input>=Key_<keysym>` (player 1's), or
// `Key_<p1>/Key_<p2>/...` one per player; their keysym names (XStringToKeysym's),
// count returned, at most max.
int tcpClientKeys(const char **names, int max);

// The virtual stick's inputs as TCP_MAP names them: its buttons (bit n),
// then its axes; the index of a name (its first n characters, n < 0: all,
// case aside), -1 if none.
#define TCP_BUTTON_INPUTS 27
#define TCP_INPUTS (TCP_BUTTON_INPUTS + 6)
extern const char *const tcpInputNames[TCP_INPUTS];
int tcpInputIndex(const char *name, int n);
// a and b the same, case aside (b's first n characters, n < 0: all).
int tcpSameName(const char *a, const char *b, int n);

#endif
