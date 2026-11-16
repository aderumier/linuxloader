// The Byoyoyo system on Windows (linuxloader.exe): what its files take from
// the host. dlsym finds the game's symbols, else the loader's bridges (its
// X11 ones: the window is the loader's, its key events the bridge's queue,
// graphics/x11Bridge.c); the X types are the bridge's.

#ifndef BYOYOYO_WIN_H
#define BYOYOYO_WIN_H

#ifdef _WIN32

#include <stddef.h>
#include <sys/types.h>

#include "../graphics/x11types.h"

#ifndef PATH_MAX
#define PATH_MAX 260
#endif

#define RTLD_DEFAULT ((void *)0)
#define RTLD_NOW 2
#define RTLD_NOLOAD 4

void *bridgeFindNativeSymbol(const char *symbolName);
void *loaderBridgedSymbol(const char *name);
void *loaderLibrarySymbol(const char *name);

static inline void *byoyoyoWinDlsym(void *handle, const char *name)
{
    (void)handle;
    void *symbol = bridgeFindNativeSymbol(name);
    if (!symbol)
        symbol = loaderBridgedSymbol(name);
    return symbol ? symbol : loaderLibrarySymbol(name);
}
#define dlsym byoyoyoWinDlsym

static inline void *byoyoyoWinDlopen(const char *name, int flags)
{
    (void)name;
    (void)flags;
    return NULL;
}
#define dlopen byoyoyoWinDlopen

// Xlib's names the input code uses.
typedef unsigned long KeySym;
typedef unsigned char KeyCode;
typedef int Status;
typedef int Bool;
#define True 1
#define False 0
#define ShiftMask 1
#define CurrentTime 0L
#define DefaultRootWindow(display) ((Window)0)
#define XK_BackSpace 0xff08
#define XK_space 0x20
#define XK_1 0x31
#define XK_2 0x32
#define XK_5 0x35
#define XK_6 0x36
#define XK_a 0x61
#define XK_d 0x64
#define XK_f 0x66
#define XK_g 0x67
#define XK_q 0x71
#define XK_r 0x72
#define XK_s 0x73
#define XK_Left 0xff51
#define XK_Up 0xff52
#define XK_Right 0xff53
#define XK_Down 0xff54
#define XK_F2 0xffbf
#define XK_Control_L 0xffe3
#define XK_Alt_L 0xffe9
typedef XEvent XMappingEvent; // (no MappingNotify here: never read)

#endif

#endif
