#ifndef TCP_OUTPUTS_H
#define TCP_OUTPUTS_H

#include <stdint.h>

// The cabinet's outputs (lamps, gun recoil, coin counters, drive board), to
// the launcher with TCP input, by their MAME names: each sent when it
// changes. Nothing without TCP input.

// Output name at value.
void tcpOutputSet(const char *name, int value);
// Output name at 1 for ms milliseconds, then 0 (a recoil solenoid, a coin
// counter's pulse): another pulse of it ignored while one runs.
void tcpOutputPulse(const char *name, int ms);
// General purpose output byte index of a JVS board (byte 0: outputs 1 to 8
// in bits 7 to 0): RawLamps<index> (RawLamps for byte 0) and each changed
// lamp<n>, and the names the profile gives the lamps (TCP_LAMPS:
// "0:P1_LmpStart,1:P1_GunRecoil", several joined by +).
void tcpOutputGpo(int index, uint8_t byte);
// A JVS board's output bytes from byte 0 (a WRITE_GPO command's data).
void tcpOutputGpoBytes(const uint8_t *bytes, int count);
// Lamps of a board that is not a JVS one, as a JVS board's: lamp n is bit n
// of bits, count lamps.
void tcpOutputLamps(uint64_t bits, int count);
// The outputs' current values again (a new connection to the launcher).
void tcpOutputResend(void);
// Bytes sent to a Sega drive board, in order: RawDrive at each.
void tcpOutputDrive(const uint8_t *bytes, int count);

#endif
