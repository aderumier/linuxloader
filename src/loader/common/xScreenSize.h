// The X screen's size (DISPLAY's default screen: a scaled screen's own
// size, not its monitor's mode), libX11 opened at run time for the programs
// that do not link it (the starter, linuxloader64).
#pragma once

#include <dlfcn.h>
#include <stddef.h>

static inline int xScreenSize(int *width, int *height)
{
    void *x11 = dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);
    void *(*openDisplay)(const char *);
    int (*closeDisplay)(void *), (*defaultScreen)(void *), (*displayWidth)(void *, int), (*displayHeight)(void *, int);
    void *dpy;
    int ok = 0;

    if (!x11)
        return 0;
    *(void **)&openDisplay = dlsym(x11, "XOpenDisplay");
    *(void **)&closeDisplay = dlsym(x11, "XCloseDisplay");
    *(void **)&defaultScreen = dlsym(x11, "XDefaultScreen");
    *(void **)&displayWidth = dlsym(x11, "XDisplayWidth");
    *(void **)&displayHeight = dlsym(x11, "XDisplayHeight");
    if (openDisplay && closeDisplay && defaultScreen && displayWidth && displayHeight && (dpy = openDisplay(NULL)))
    {
        int screen = defaultScreen(dpy);
        *width = displayWidth(dpy, screen);
        *height = displayHeight(dpy, screen);
        ok = *width > 0 && *height > 0;
        closeDisplay(dpy);
    }
    dlclose(x11);
    return ok;
}
