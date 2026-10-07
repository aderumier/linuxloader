#pragma once

// The guns' crosshairs (gunCrosshair.c), with [CrossHairs]
// ENABLE_CROSSHAIRS, drawn right before the swap with the game's context
// current. x, y, width x height: the area drawn in, from its bottom left;
// window: into the window's own framebuffer (the Raw Thrills games: the
// window's drawable area), else into the one bound (the game's frame,
// scaled into the window after it). gameDir: where P1.png, P2.png and
// relative configured pictures are. aim: a gun's point (0..1 from the top
// left of the area; 0 when off the screen).
void gunCrosshairDraw(int x, int y, int width, int height, int window, const char *gameDir,
                      int (*aim)(int gun, float *x, float *y));
