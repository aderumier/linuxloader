#ifndef IGS_H
#define IGS_H

#include <stddef.h>
#include <sys/types.h>

#include "igsGame.h"

// IGS games (Gold Captain): see igsGame.h. They keep their own window (a
// static SDL 1.2 on X11): none of the Lindbergh path. Their input is the
// loader's (the desktop keyboard, or evdev's JVS state), through the
// IGS036 emulated here.

// Game descriptor of the running game, or NULL if it is not an IGS game.
const IgsGame *igsCurrentGame(void);
int isIgsGame(void);

// Called from initMain(), in place of the Lindbergh set-up.
int igsInit(void);

// The cabinet's paths (rootPath, dataDirs, its devices) mapped to the
// game's directory: path, or buf holding the mapped one.
const char *igsRedirectPath(const char *path, char *buf, size_t size);

// Paletted textures, expanded to RGBA (igsPalette.c).
void igsPaletteInstall(void);

// A display's Xlib locks taken away (igsX11.c).
void igsUnlockDisplay(void *display);
// The X screen's size: 0 when there is no display.
int igsScreenSize(int *width, int *height);
// The game's window, larger than width x height, seen at that size by the
// game (XGetWindowAttributes), and its real size (0: as the game sees it).
void igsWindowAttributesInstall(int width, int height);
int igsWindowSize(int *width, int *height);

// The frames the game has shown (its buffer swaps).
unsigned int igsFrames(void);
// Ogre owns SD3's GLX window; capture its frames through the GLX bridge.
void igsBeforeSwap(void);
// Whether the game is still loading, its swaps unsynced (Hero of Robots: the
// loader's frame limiter left out then, as on Linux).
int igsLoading(void);

// The PLX card and the IGS036 behind it (igsIo.c): their functions
// replaced.
void igsIoInstall(const IgsGame *game);

// The A27 board and /dev/pccard0 (igsA27.c), for a game with an a27Rom.
void igsA27Install(const IgsGame *game, const char *gameDir);
void igsWedoInstall(const IgsGame *game, const char *gameDir);
// Go Go Ball 2 DX's A27 board, answered at its mailbox (igsGgb.c).
void igsGgbInstall(const IgsGame *game, const char *gameDir);
// Before the swap, into the game's frame (width x height): the guns'
// crosshairs, with [CrossHairs] ENABLE_CROSSHAIRS.
void igsGgbFrameDraw(int width, int height);
// The A36 board and /dev/pccard0 (igsA36.c), for a game with an a36Rom.
void igsA36Install(const IgsGame *game, const char *gameDir);
// A word of the board's external SRAM (0x50000000 on), 0 before the board runs.
uint32_t igsA36ExtSram(uint32_t address);
// Hero of Robots' card reader (igsCard.c): a reader with no card.
void igsCardInstall(const IgsGame *game);
// Percussion Master 3's camera (igsCamera.c): stood in for without a webcam.
void igsCameraInstall(const IgsGame *game);
// A robot card held to the QR scanner (its code); the cards the dispenser gave.
void igsCardScan(const char *code);
#ifdef _WIN32
// The card devices' ports, the game's end (Windows: in memory, igsCard.c).
int igsCardIsFd(int fd);
ssize_t igsCardRead(int fd, void *buffer, size_t size);
ssize_t igsCardWrite(int fd, const void *data, size_t size);
int igsCardClose(int fd);
#endif
int igsCardsDispensed(void);
void igsSd3InputInstall(const IgsGame *game);
void igsSd2Install(const IgsGame *game, const char *gameDir);
void igsSr1Install(const IgsGame *game, const char *gameDir);
// The E2200's HASP HL API, for a game with haspApi (igsHasp.c).
void igsHaspInstall(const IgsGame *game);
// The dongle's API in a dlopen'd library (igsA36.c's, for a36Library).
void igsHaspLibrary(void *handle);
// Speed Driver 3's vp40/fp40 programs on hosts without NVIDIA's program
// extensions (igsNvProgram.c).
void igsNvProgramInstall(void);

void igsGeodeInstall(const IgsGame *game);
// The mouse in the Geode games' picture (its pixels), its left button held:
// as of the last frame shown.
void igsGeodeMouse(int *x, int *y, int *held);
// A frame in the Geode games' SDL 1.2 window (pixels RGB 565, or XRGB 8888
// at bpp 32), the FPS limiter after it when timed (igsGeode.c).
void igsGeodePresent(const void *pixels, unsigned w, unsigned h, unsigned pitch, int bpp, int timed);
// IQ Paradise 2008's board services (igsIq2008.c)
void igsA27Iq2008Inputs(uint32_t *mask, int *coins);
void igsIq2008Game(uint8_t id);
void igsIq2008Request(const uint32_t *request, size_t size, uint8_t *reply, size_t replySize);
// The AMD Geode LX's graphics in software (igsCimarron.c, IQ Paradise 2008).
void igsCimarronInstall(const IgsGame *game);
#endif // IGS_H
