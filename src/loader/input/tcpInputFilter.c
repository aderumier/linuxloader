// TCP input (tcpInput.h): no real input reaches the game, whatever reads it.
//
// The devices (evdev, hidraw, joydev...) are refused at open
// (redirections/filesystemShared.c, tcpInputBlocksPath). The X server's
// input, which the game's window gets through Xlib (the game's own SDL 1.2,
// SDL 2 or sdl12-compat, GLUT, its own Xlib loop), is taken out here:
// - the event functions never return a key, button, motion, keymap or
//   XInput event, and drop them from the queue first (XPending never counts
//   one that XNextEvent would then hide, blocking the game);
// - XQueryPointer answers the launcher's pointer (player 1's lx, ly, b1-b3),
//   XQueryKeymap no key held.
// The libraries loading Xlib themselves (SDL's X11 driver: dlopen, dlsym)
// get these through dlsym, which hands them out for Xlib's names. Its stub
// jumps to libc's dlsym for every other call, from the caller's frame: a
// dlsym(RTLD_NEXT, ...) finds what it found before.

#ifdef __linux__

#include <dlfcn.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include <X11/Xlib.h>

#include "tcpInput.h"

#define HIDDEN __attribute__((visibility("hidden")))

// --- libc's dlsym, and Xlib's functions ---

static void *(*realDlsymFn)(void *, const char *);

HIDDEN void *tcpRealDlsym(void)
{
    if (!realDlsymFn)
    {
        *(void **)&realDlsymFn = dlvsym(RTLD_NEXT, "dlsym", "GLIBC_2.34");
        if (!realDlsymFn)
            *(void **)&realDlsymFn = dlvsym(RTLD_NEXT, "dlsym", "GLIBC_2.0");
    }
    return (void *)realDlsymFn;
}

// An Xlib function: from libX11 itself (not the loader's interposers).
static void *xlib(const char *name)
{
    static void *lib;
    if (!lib && !(lib = dlopen("libX11.so.6", RTLD_NOW | RTLD_NOLOAD)) && !(lib = dlopen("libX11.so.6", RTLD_NOW)))
        return NULL;
    tcpRealDlsym();
    return realDlsymFn ? realDlsymFn(lib, name) : NULL;
}

#define REAL(type, name)                                                                                               \
    static __typeof__(type) real_##name;                                                                               \
    if (!real_##name)                                                                                                  \
        *(void **)&real_##name = xlib(#name)

typedef Bool (*Predicate)(Display *, XEvent *, XPointer);

// --- Which events are input ---

#define INPUT_MASKS                                                                                                    \
    (KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | PointerMotionHintMask | \
     Button1MotionMask | Button2MotionMask | Button3MotionMask | Button4MotionMask | Button5MotionMask |               \
     ButtonMotionMask | KeymapStateMask)

// The XInput extension's opcode (its XI2 events) and first event (its XI1
// device events), on the display last asked.
static void inputExtension(Display *display, int *opcode, int *firstEvent)
{
    static Display *known;
    static int op, event;
    if (display != known)
    {
        REAL(Bool (*)(Display *, const char *, int *, int *, int *), XQueryExtension);
        int error;
        op = event = -1;
        if (!real_XQueryExtension || !real_XQueryExtension(display, "XInputExtension", &op, &event, &error))
            op = event = -1;
        known = display;
    }
    *opcode = op;
    *firstEvent = event;
}

static int isInput(Display *display, const XEvent *event)
{
    int opcode, firstEvent;
    switch (event->type)
    {
    case KeyPress:
    case KeyRelease:
    case ButtonPress:
    case ButtonRelease:
    case MotionNotify:
    case KeymapNotify:
        return 1;
    }
    inputExtension(display, &opcode, &firstEvent);
    if (event->type == GenericEvent)
        return opcode >= 0 && event->xcookie.extension == opcode;
    // XI1: DeviceKeyPress ... DeviceButtonStateNotify, among its first 20
    return firstEvent > 0 && event->type >= firstEvent && event->type < firstEvent + 20;
}

static Bool inputPredicate(Display *display, XEvent *event, XPointer arg)
{
    (void)arg;
    return isInput(display, event);
}

// The input events out of the queue, without blocking.
static void purge(Display *display)
{
    REAL(Bool (*)(Display *, XEvent *, Predicate, XPointer), XCheckIfEvent);
    XEvent event;
    if (real_XCheckIfEvent)
        while (real_XCheckIfEvent(display, &event, inputPredicate, NULL))
            ;
}

static void sleepForever(void)
{
    for (;;)
    {
        struct timespec t = {3600, 0};
        nanosleep(&t, NULL);
    }
}

// --- The event functions ---

int tcpFilterXPending(Display *display)
{
    REAL(int (*)(Display *), XPending);
    REAL(int (*)(Display *, int), XEventsQueued);
    int n = real_XPending(display);
    if (!tcpInputEnabled() || n == 0)
        return n;
    purge(display);
    return real_XEventsQueued(display, QueuedAlready);
}

int tcpFilterXEventsQueued(Display *display, int mode)
{
    REAL(int (*)(Display *, int), XEventsQueued);
    int n = real_XEventsQueued(display, mode);
    if (!tcpInputEnabled() || n == 0)
        return n;
    purge(display);
    return real_XEventsQueued(display, QueuedAlready);
}

int tcpFilterXNextEvent(Display *display, XEvent *event)
{
    REAL(int (*)(Display *, XEvent *), XNextEvent);
    if (!tcpInputEnabled())
        return real_XNextEvent(display, event);
    purge(display);
    for (;;)
    {
        int r = real_XNextEvent(display, event);
        if (!isInput(display, event))
            return r;
    }
}

int tcpFilterXPeekEvent(Display *display, XEvent *event)
{
    REAL(int (*)(Display *, XEvent *), XPeekEvent);
    REAL(int (*)(Display *, XEvent *), XNextEvent);
    if (!tcpInputEnabled())
        return real_XPeekEvent(display, event);
    purge(display);
    for (;;)
    {
        int r = real_XPeekEvent(display, event);
        if (!isInput(display, event))
            return r;
        XEvent dropped;
        real_XNextEvent(display, &dropped);
    }
}

// The game's predicate, never given an input event.
typedef struct
{
    Predicate predicate;
    XPointer arg;
} GamePredicate;

static Bool notInput(Display *display, XEvent *event, XPointer arg)
{
    const GamePredicate *game = (const GamePredicate *)arg;
    return !isInput(display, event) && game->predicate(display, event, game->arg);
}

int tcpFilterXIfEvent(Display *display, XEvent *event, Predicate predicate, XPointer arg)
{
    REAL(int (*)(Display *, XEvent *, Predicate, XPointer), XIfEvent);
    GamePredicate game = {predicate, arg};
    if (!tcpInputEnabled())
        return real_XIfEvent(display, event, predicate, arg);
    purge(display);
    return real_XIfEvent(display, event, notInput, (XPointer)&game);
}

static Bool filterXCheckIfEvent(Display *display, XEvent *event, Predicate predicate, XPointer arg)
{
    REAL(Bool (*)(Display *, XEvent *, Predicate, XPointer), XCheckIfEvent);
    GamePredicate game = {predicate, arg};
    if (!tcpInputEnabled())
        return real_XCheckIfEvent(display, event, predicate, arg);
    purge(display);
    return real_XCheckIfEvent(display, event, notInput, (XPointer)&game);
}

static int filterXPeekIfEvent(Display *display, XEvent *event, Predicate predicate, XPointer arg)
{
    REAL(int (*)(Display *, XEvent *, Predicate, XPointer), XPeekIfEvent);
    GamePredicate game = {predicate, arg};
    if (!tcpInputEnabled())
        return real_XPeekIfEvent(display, event, predicate, arg);
    purge(display);
    return real_XPeekIfEvent(display, event, notInput, (XPointer)&game);
}

static int filterXWindowEvent(Display *display, Window window, long mask, XEvent *event)
{
    REAL(int (*)(Display *, Window, long, XEvent *), XWindowEvent);
    if (!tcpInputEnabled())
        return real_XWindowEvent(display, window, mask, event);
    purge(display);
    if (!(mask & ~INPUT_MASKS))
        sleepForever(); // waiting for input only: none comes
    return real_XWindowEvent(display, window, mask & ~INPUT_MASKS, event);
}

static Bool filterXCheckWindowEvent(Display *display, Window window, long mask, XEvent *event)
{
    REAL(Bool (*)(Display *, Window, long, XEvent *), XCheckWindowEvent);
    if (!tcpInputEnabled())
        return real_XCheckWindowEvent(display, window, mask, event);
    purge(display);
    return (mask & ~INPUT_MASKS) && real_XCheckWindowEvent(display, window, mask & ~INPUT_MASKS, event);
}

static int filterXMaskEvent(Display *display, long mask, XEvent *event)
{
    REAL(int (*)(Display *, long, XEvent *), XMaskEvent);
    if (!tcpInputEnabled())
        return real_XMaskEvent(display, mask, event);
    purge(display);
    if (!(mask & ~INPUT_MASKS))
        sleepForever();
    return real_XMaskEvent(display, mask & ~INPUT_MASKS, event);
}

static Bool filterXCheckMaskEvent(Display *display, long mask, XEvent *event)
{
    REAL(Bool (*)(Display *, long, XEvent *), XCheckMaskEvent);
    if (!tcpInputEnabled())
        return real_XCheckMaskEvent(display, mask, event);
    purge(display);
    return (mask & ~INPUT_MASKS) && real_XCheckMaskEvent(display, mask & ~INPUT_MASKS, event);
}

static Bool filterXCheckTypedEvent(Display *display, int type, XEvent *event)
{
    REAL(Bool (*)(Display *, int, XEvent *), XCheckTypedEvent);
    XEvent probe;
    if (!tcpInputEnabled())
        return real_XCheckTypedEvent(display, type, event);
    probe.type = type;
    probe.xcookie.extension = -1;
    purge(display);
    return !isInput(display, &probe) && real_XCheckTypedEvent(display, type, event);
}

static Bool filterXCheckTypedWindowEvent(Display *display, Window window, int type, XEvent *event)
{
    REAL(Bool (*)(Display *, Window, int, XEvent *), XCheckTypedWindowEvent);
    XEvent probe;
    if (!tcpInputEnabled())
        return real_XCheckTypedWindowEvent(display, window, type, event);
    probe.type = type;
    probe.xcookie.extension = -1;
    purge(display);
    return !isInput(display, &probe) && real_XCheckTypedWindowEvent(display, window, type, event);
}

// --- The pointer and the keyboard state ---

Bool tcpFilterXQueryPointer(Display *display, Window window, Window *root, Window *child, int *rootX, int *rootY,
                            int *winX, int *winY, unsigned int *mask)
{
    REAL(Bool (*)(Display *, Window, Window *, Window *, int *, int *, int *, int *, unsigned int *), XQueryPointer);
    REAL(Status (*)(Display *, Window, XWindowAttributes *), XGetWindowAttributes);
    Bool r = real_XQueryPointer(display, window, root, child, rootX, rootY, winX, winY, mask);
    if (!tcpInputEnabled())
        return r;
    // the launcher's pointer over the window asked (the screen for the root)
    float x, y;
    unsigned int pressed = 0;
    XWindowAttributes a;
    if (!tcpInputPointer(&x, &y, &pressed))
        x = y = 0.5f;
    if (real_XGetWindowAttributes && real_XGetWindowAttributes(display, window, &a) && a.width > 1 && a.height > 1)
    {
        int dx = *rootX - *winX, dy = *rootY - *winY; // the window's position
        *winX = (int)(x * (a.width - 1));
        *winY = (int)(y * (a.height - 1));
        *rootX = *winX + dx;
        *rootY = *winY + dy;
    }
    *mask = (pressed & 1 ? Button1Mask : 0) | (pressed & 2 ? Button3Mask : 0) | (pressed & 4 ? Button2Mask : 0);
    return r;
}

static int filterXQueryKeymap(Display *display, char keys[32])
{
    REAL(int (*)(Display *, char[32]), XQueryKeymap);
    int r = real_XQueryKeymap(display, keys);
    if (tcpInputEnabled())
        memset(keys, 0, 32);
    return r;
}

// The functions the game's own calls reach (its imports bind to the
// loader's first), realigning the stack as x11StackAlign.c's do (the games
// that keep it 4-byte aligned). XPending, XNextEvent and XIfEvent are
// x11Bridge.c's, XEventsQueued, XPeekEvent and XQueryPointer
// x11StackAlign.c's: they call the filtered ones.
#define REALIGN __attribute__((force_align_arg_pointer))

REALIGN Bool XCheckIfEvent(Display *display, XEvent *event, Predicate predicate, XPointer arg)
{
    return filterXCheckIfEvent(display, event, predicate, arg);
}

REALIGN int XPeekIfEvent(Display *display, XEvent *event, Predicate predicate, XPointer arg)
{
    return filterXPeekIfEvent(display, event, predicate, arg);
}

REALIGN int XWindowEvent(Display *display, Window window, long mask, XEvent *event)
{
    return filterXWindowEvent(display, window, mask, event);
}

REALIGN Bool XCheckWindowEvent(Display *display, Window window, long mask, XEvent *event)
{
    return filterXCheckWindowEvent(display, window, mask, event);
}

REALIGN int XMaskEvent(Display *display, long mask, XEvent *event)
{
    return filterXMaskEvent(display, mask, event);
}

REALIGN Bool XCheckMaskEvent(Display *display, long mask, XEvent *event)
{
    return filterXCheckMaskEvent(display, mask, event);
}

REALIGN Bool XCheckTypedEvent(Display *display, int type, XEvent *event)
{
    return filterXCheckTypedEvent(display, type, event);
}

REALIGN Bool XCheckTypedWindowEvent(Display *display, Window window, int type, XEvent *event)
{
    return filterXCheckTypedWindowEvent(display, window, type, event);
}

REALIGN int XQueryKeymap(Display *display, char keys[32])
{
    return filterXQueryKeymap(display, keys);
}

// --- dlsym ---

static const struct
{
    const char *name;
    void *filtered;
} filtered[] = {
    {"XPending", (void *)tcpFilterXPending},
    {"XEventsQueued", (void *)tcpFilterXEventsQueued},
    {"XNextEvent", (void *)tcpFilterXNextEvent},
    {"XPeekEvent", (void *)tcpFilterXPeekEvent},
    {"XIfEvent", (void *)tcpFilterXIfEvent},
    {"XCheckIfEvent", (void *)filterXCheckIfEvent},
    {"XPeekIfEvent", (void *)filterXPeekIfEvent},
    {"XWindowEvent", (void *)filterXWindowEvent},
    {"XCheckWindowEvent", (void *)filterXCheckWindowEvent},
    {"XMaskEvent", (void *)filterXMaskEvent},
    {"XCheckMaskEvent", (void *)filterXCheckMaskEvent},
    {"XCheckTypedEvent", (void *)filterXCheckTypedEvent},
    {"XCheckTypedWindowEvent", (void *)filterXCheckTypedWindowEvent},
    {"XQueryPointer", (void *)tcpFilterXQueryPointer},
    {"XQueryKeymap", (void *)filterXQueryKeymap},
};

// What dlsym hands out instead: an Xlib input function's filtered one (the
// object asked for has it: libX11), NULL for libc's own answer.
// The loader's own object: its exports (x11Bridge.c's XIfEvent, XNextEvent,
// XPending: the map events of the window standing in for the game's) call
// the filtered ones themselves. The imports bound to it (importHook.c's
// stack-aligned ones: Ring Riders' XIfEvent) get them, not the filter alone.
static int loaderObject(void *handle)
{
    static void *self;
    Dl_info info;
    if (!self && dladdr((void *)loaderObject, &info) && info.dli_fname &&
        (self = dlopen(info.dli_fname, RTLD_NOW | RTLD_NOLOAD)))
        dlclose(self); // (dlopen's reference: the loader stays, preloaded)
    return self && handle == self;
}

HIDDEN void *tcpFilterDlsym(void *handle, const char *name)
{
    if (!name || name[0] != 'X' || handle == RTLD_NEXT || !tcpInputEnabled() || loaderObject(handle))
        return NULL;
    for (size_t i = 0; i < sizeof(filtered) / sizeof(filtered[0]); i++)
        if (!strcmp(name, filtered[i].name))
            return tcpRealDlsym() && realDlsymFn(handle, name) ? filtered[i].filtered : NULL;
    return NULL;
}

// dlsym(handle, name): the filtered function, else a jump to libc's, the
// caller's return address untouched.
__asm__(".text\n"
        ".globl dlsym\n"
        ".type dlsym, @function\n"
        "dlsym:\n"
        "    pushl 8(%esp)\n"
        "    pushl 8(%esp)\n"
        "    call tcpFilterDlsym\n"
        "    addl $8, %esp\n"
        "    testl %eax, %eax\n"
        "    jz 1f\n"
        "    ret\n"
        "1:\n"
        "    call tcpRealDlsym\n"
        "    jmp *%eax\n"
        ".size dlsym, .-dlsym\n");

#endif
