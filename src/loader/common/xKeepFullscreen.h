// A window the window manager keeps full screen: asked to add the state
// when it is missing (_NET_WM_STATE_FULLSCREEN, an ADD, not a toggle).
// Batocera's Openbox makes each window full screen as it maps, then a game
// toggling it (freeglut's glutFullScreen) or windowed (Unity's popup
// window) leaves it undecorated with Openbox's 1 pixel border: a light line
// along the screen's top and left edges. Xlib looked up (dlsym), for the
// libraries that do not link it.
#pragma once

#include <dlfcn.h>
#include <stddef.h>

typedef struct
{
    int type;
    unsigned long serial;
    int sendEvent;
    void *display;
    unsigned long window;
    unsigned long messageType;
    int format;
    long data[5];
    long pad[24 - 12]; // an XEvent's size
} XKeepFullscreenEvent;

// display: an Xlib Display *, window: the game's top-level window. 1 when
// it is full screen (already), 0 when asked, -1 without Xlib.
static inline int xKeepFullscreen(void *display, unsigned long window)
{
    static unsigned long (*internAtom)(void *, const char *, int);
    static int (*getProperty)(void *, unsigned long, unsigned long, long, long, int, unsigned long, unsigned long *, int *,
                              unsigned long *, unsigned long *, unsigned char **);
    static int (*sendEvent)(void *, unsigned long, int, long, void *);
    static int (*flush)(void *), (*xfree)(void *);
    static unsigned long (*defaultRoot)(void *);
    unsigned long type, count, after, *atoms = NULL;
    int format, full = 0;

    if (!internAtom)
    {
        // libX11 itself (a player may have opened it on its own, RTLD_LOCAL)
        void *x11 = dlopen("libX11.so.6", RTLD_LAZY | RTLD_NOLOAD);
        void *in = x11 ? x11 : RTLD_DEFAULT;
        *(void **)&internAtom = dlsym(in, "XInternAtom");
        *(void **)&getProperty = dlsym(in, "XGetWindowProperty");
        *(void **)&sendEvent = dlsym(in, "XSendEvent");
        *(void **)&flush = dlsym(in, "XFlush");
        *(void **)&xfree = dlsym(in, "XFree");
        *(void **)&defaultRoot = dlsym(in, "XDefaultRootWindow");
    }
    if (!display || !window || !internAtom || !getProperty || !sendEvent || !flush || !xfree || !defaultRoot)
        return -1;
    unsigned long state = internAtom(display, "_NET_WM_STATE", 0);
    unsigned long fullscreen = internAtom(display, "_NET_WM_STATE_FULLSCREEN", 0);
    if (getProperty(display, window, state, 0, 32, 0, 4 /* XA_ATOM */, &type, &format, &count, &after,
                    (unsigned char **)&atoms) == 0 &&
        atoms)
    {
        for (unsigned long i = 0; i < count; i++)
            full |= atoms[i] == fullscreen;
        xfree(atoms);
    }
    if (full)
        return 1;
    XKeepFullscreenEvent e = {0};
    e.type = 33; // ClientMessage
    e.sendEvent = 1;
    e.display = display;
    e.window = window;
    e.messageType = state;
    e.format = 32;
    e.data[0] = 1; // _NET_WM_STATE_ADD
    e.data[1] = (long)fullscreen;
    e.data[3] = 1; // from an application
    sendEvent(display, defaultRoot(display), 0, (1L << 19) | (1L << 20), &e); // SubstructureNotify|Redirect
    flush(display);
    return 0;
}
