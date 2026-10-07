// The Raw Thrills IR gun games' crosshairs, for those that opt in (their
// descriptor's frameDraw): common/gunCrosshair.h's, at each gun's aim as
// rtIo.c gives it to the game, the game's directory's pictures, over the
// window's frame.

#include "rawthrills.h"
#include "../common/gunCrosshair.h"

// x, y, width, height: the window's drawable area, from its bottom left.
void rtCrosshairFrameDraw(int x, int y, int width, int height)
{
    gunCrosshairDraw(x, y, width, height, 1, rtGameDir(), rtGunOnScreen);
}
