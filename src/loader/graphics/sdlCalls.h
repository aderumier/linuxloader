#pragma once

#include <GL/gl.h>
#include <SDL3/SDL_video.h>

int initSDL();
void startSDL();
SDL_DisplayID getTargetDisplayID();
SDL_Window* getSDLWindow();
// Windows: whether the calling thread owns the game's window (always on
// Linux). See sdlCalls.c.
bool sdlOnWindowThread(void);
// The window's client area resized to width x height, from any thread.
void sdlResizeWindow(int width, int height);
SDL_GLContext getSDLContext();
int makeSDLCurrent(SDL_Window *win, SDL_GLContext ctx);
void sdlQuit();
void pollEvents();
void refreshResizedDrawable();
