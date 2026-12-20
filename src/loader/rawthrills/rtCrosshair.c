// The Raw Thrills gun games' crosshairs, for those that opt in (their
// descriptor's frameDraw): common/gunCrosshair.h's, at each gun's aim as
// rtIo.c (IR guns) or rtJamma.c (JAMMA guns) gives it to the game, the
// game's directory's pictures, over the window's frame.

#include "rawthrills.h"
#include "../common/gunCrosshair.h"
#include "../graphics/frameScale.h"

// x, y, width, height: the window's drawable area, from its bottom left.
void rtCrosshairFrameDraw(int x, int y, int width, int height)
{
    gunCrosshairDraw(x, y, width, height, 1, rtGameDir(), rtGunOnScreen);
}

// The JAMMA gun games' (Big Buck Hunter Pro, Big Buck Safari): into their
// frame before it is scaled, at the aim the game takes.
void rtJammaCrosshairFrameDraw(int x, int y, int width, int height)
{
    int frameX, frameWidth, frameHeight, boxX, boxWidth;
    // Scaled: into the game's offscreen frame, which the present copies over
    // the window (a crosshair in the window would be under it).
    if (frameScaleFrameSize(&frameX, &frameWidth, &frameHeight))
    {
        gunCrosshairDraw(frameX, 0, frameWidth, frameHeight, 0, rtGameDir(), rtJammaGunOnScreen);
        return;
    }
    // A 4:3 picture in the middle of a wide window: its box.
    if (frameScaleBorderBox(width, &boxX, &boxWidth))
    {
        x += boxX;
        width = boxWidth;
    }
    gunCrosshairDraw(x, y, width, height, 1, rtGameDir(), rtJammaGunOnScreen);
}
