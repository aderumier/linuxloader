#define _CRT_SECURE_NO_WARNINGS

#include <glad/gl.h>
#include "sdlCalls.h"
#include "blitStretching.h"
#include "glxBridge.h"
#include "x11Bridge.h"
#include "../log/log.h"
#include "../config/config.h"
int isTeamplayGame(void); // (teamplay/teamplay.c)
#ifdef __linux__
#include "../teamplay/teamplay.h"
#include "../namco/namcoN2.h"
#endif

#include <stdlib.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_stdinc.h>


// Windows API
#ifdef   __linux__
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <string.h>
#include <unistd.h>
#include <GL/glx.h>
#include <dlfcn.h>
#include <X11/extensions/xf86vmode.h> 
#else 
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <malloc.h>

// What the game frees (XFree, XDestroyImage...) and what it hands over (an
// XImage's pixels, from its malloc): the game's heap, the loader's malloc
// bridge's (_aligned_malloc, MemoryManager), never the CRT's free: a
// game-made pointer given to free() wrecks the Windows heap (Gold Captain,
// Pirate Revenge... died in ntdll's list checks on real Windows).
void *x11GameCalloc(size_t size)
{
    void *p = _aligned_malloc(size ? size : 1, 16);
    if (p)
        memset(p, 0, size);
    return p;
}

void x11GameFree(void *p)
{
    _aligned_free(p);
}

int bridgeXInitThreads()
{
    return 1;
}

// The one visual (Xlib's Visual, i386): TrueColor, 8 bits a channel. SDL
// 1.2's X11 driver reads its masks from it.
static struct
{
    void *extData;
    unsigned long visualid;
    int classType;
    unsigned long redMask, greenMask, blueMask;
    int bitsPerRgb, mapEntries;
} s_dummyVisual = {NULL, 1, 4, 0xff0000, 0x00ff00, 0x0000ff, 8, 256};

void *x11BridgeVisual(void)
{
    return &s_dummyVisual;
}

static char s_dummyDisplay[4096] = {0};
static char s_commandBuffer[8192] = {0};
static char s_dummyScreens[4096] = {0};

Display *bridgeXOpenDisplay(const char *name)
{
    log_debug("XOpenDisplay(\"%s\")\n", name ? name : "NULL");
    // (SDL 1.2's X11 driver, static in the IGS games, compares the
    // server's vendor string: ServerVendor(dpy))
    *(int *)(s_dummyDisplay + 0x10) = 11;                                          // Offset 0x10: proto_major_version
    *(int *)(s_dummyDisplay + 0x14) = 0;                                           // Offset 0x14: proto_minor_version
    *(const char **)(s_dummyDisplay + 0x18) = "The X.Org Foundation";              // Offset 0x18: vendor
    *(int *)(s_dummyDisplay + 0x84) = 0;                                           // Offset 0x84: Default Screen (int)
    *(void **)(s_dummyDisplay + 0x8C) = s_dummyScreens;                            // Offset 0x8C: Screens pointer
    *(Window *)(s_dummyScreens + 0x08) = 0;                                        // Offset 0x08 : window ID
    *(int *)(s_dummyScreens + 0x0C) = getConfig()->width;                          // Offset 0x0C: Width
    *(int *)(s_dummyScreens + 0x10) = getConfig()->height;                         // Offset 0x10: Height
    *(char **)(s_dummyDisplay + 0x6C) = s_commandBuffer;                           // Offset 0x6C: Current buffer pointer??
    *(char **)(s_dummyDisplay + 0x70) = s_commandBuffer + sizeof(s_commandBuffer); // Offset 0x70: bufmax??
    return (Display *)&s_dummyDisplay;
}

int bridgeXCloseDisplay(Display *dpy)
{
    return 0;
}

Window bridgeXCreateWindow(Display *dpy, Window parent, int x, int y, unsigned int width, unsigned int height,
                           unsigned int border_width, int depth, unsigned int class_type, void *visual, unsigned long valuemask,
                           XSetWindowAttributes *attributes)
{
    log_debug("XCreateWindow: %ux%u\n", getConfig()->width, getConfig()->height);

    if (!getSDLWindow())
    {
        startSDL();
    }

    return (Window)getSDLWindow();
}

int bridgeXDestroyWindow(Display *dpy, Window win)
{
    return 1;
}

int bridgeXConfigureWindow(Display *dpy, Window w, unsigned long value_mask, int *changes)
{
    log_debug("XConfigureWindow\n");
    return 1;
}

static void mapEvent(Display *dpy, XEvent *event, int i);
static void keyQueuePush(const XEvent *event);
static int keyEventsOn;
static int pendingMapEvents;

int bridgeXMapWindow(Display *dpy, Window win)
{
    // The games reading their events from the queue (Skycurser's GameMaker
    // runner) learn the window's size from its ConfigureNotify: in full
    // screen the loader's window is not the size they asked for, and
    // without it the runner drew its picture at that size in a corner.
    if (keyEventsOn)
    {
        XEvent event;
        mapEvent(dpy, &event, 2);
        keyQueuePush(&event);
    }
    // Police Trainer 2's glut-style loop draws its first frame on the
    // window's Expose, waiting for events until then (select() on the X
    // connection, which never comes readable here): the events a window
    // just mapped gets, queued (as the IGS games' from the start).
    if (isTeamplayGame() && pendingMapEvents <= 0)
        pendingMapEvents = 4;
    return 1;
}

int bridgeXReply(Display *dpy, int *rep, int extra, int discard)
{
    if (rep)
    {
        memset(rep, 0, 32);
        ((char *)rep)[0] = 1; // type = X_Reply

        unsigned short *p = (unsigned short *)((char *)rep + 4); // offset 4 and 6 for version??
        p[0] = 2;                                                // Major
        p[1] = 2;                                                // Minor
    }
    return 1;
}

int bridgeXMoveWindow(Display *dpy, Window win, int x, int y)
{
    return 1;
}

int bridgeXResizeWindow(Display *dpy, Window win, unsigned int width, unsigned int height)
{
    return 1;
}

int bridgeXSync(Display *dpy, int discard)
{
    return 1;
}

int bridgeXFlush(Display *dpy)
{
    return 1;
}

// The display's name (SDL 1.2's X11 driver: Monopoly's built-in SDL copies it)
char *bridgeXDisplayString(Display *dpy)
{
    static char name[] = ":0.0";
    (void)dpy;
    return name;
}

// Synchronous mode: no X server here, the previous after-function (none)
void *bridgeXSynchronize(Display *dpy, int onoff)
{
    (void)dpy;
    (void)onoff;
    return NULL;
}

void bridgeXLockDisplay(Display *dpy)
{
}

void bridgeXUnlockDisplay(Display *dpy)
{
}

// Xlib returns the previous handler.
void *bridgeXSetErrorHandler(void *handler)
{
    static void *previous;
    void *old = previous;
    previous = handler;
    return old;
}

int bridgeXGetErrorText(Display *dpy, int code, char *buffer, int length)
{
    if (buffer && length > 0)
        buffer[0] = '\0';
    return 0;
}

int bridgeXDisplayWidth(void *dpy, int screen_number)
{
    return getConfig()->width;
}

int bridgeXDisplayHeight(void *dpy, int screen_number)
{
    return getConfig()->height;
}

int bridgeXDisplayWidthMM(void *dpy, int screen_number)
{
    return (int)((getConfig()->width * 25.4f) / 96.0f);
}

int bridgeXDisplayHeightMM(void *dpy, int screen_number)
{
    return (int)((getConfig()->height * 25.4f) / 96.0f);
}

Atom bridgeXInternAtom(Display *dpy, const char *atom_name, bool create_if_not_exist)
{
    return 1;
}

static int s_dummyExtCodes[2] = {0, 128};
static void *s_dummyExtData[4] = {(void *)1, (void *)1, (void *)s_dummyExtCodes, (void *)1};
void *bridgeXextFindDisplay(Display *dpy)
{
    return s_dummyExtData;
}

// Ogre 1.4's GLX window (Speed Rider) draws only once its message pump
// (XPending, XNextEvent) has told it the window is mapped and visible: the
// IGS games get the events a window just mapped would, once.
static void mapEvent(Display *dpy, XEvent *event, int i);
int isIgsGame(void);
static int pendingMapEvents = -1;

// Key events, for the games that read their keys from X (Skycurser's
// GameMaker runner): the window's keyboard (once x11KeyEventsEnable(), from
// the loader's SDL window, graphics/sdlCalls.c) and the ones the loader
// sends it (XSendEvent: byoyoyo/byoyoyoInput.c), queued in order. Keycodes
// are the loader's: each keysym asked for or typed gets one (8 to 255).
#define KEY_QUEUE 128
static XEvent keyQueue[KEY_QUEUE];
static int keyHead, keyCount;
static int keyEventsOn;
static SRWLOCK keyLock = SRWLOCK_INIT;
static unsigned long keyCodeSyms[256];

void x11KeyEventsEnable(void)
{
    keyEventsOn = 1;
}

static int keyQueueCount(void)
{
    AcquireSRWLockShared(&keyLock);
    int n = keyCount;
    ReleaseSRWLockShared(&keyLock);
    return n;
}

static void keyQueuePush(const XEvent *event)
{
    AcquireSRWLockExclusive(&keyLock);
    if (keyCount < KEY_QUEUE)
        keyQueue[(keyHead + keyCount++) % KEY_QUEUE] = *event;
    ReleaseSRWLockExclusive(&keyLock);
}

static int keyQueuePop(XEvent *event, int remove)
{
    int got = 0;
    AcquireSRWLockExclusive(&keyLock);
    if (keyCount)
    {
        *event = keyQueue[keyHead];
        if (remove)
        {
            keyHead = (keyHead + 1) % KEY_QUEUE;
            keyCount--;
        }
        got = 1;
    }
    ReleaseSRWLockExclusive(&keyLock);
    return got;
}

int bridgeXPending(Display *dpy)
{
    if (pendingMapEvents < 0)
        pendingMapEvents = isIgsGame() ? 4 : 0;
    return pendingMapEvents + keyQueueCount();
}

int bridgeXNextEvent(Display *dpy, XEvent *event_return)
{
    if (pendingMapEvents < 0)
        bridgeXPending(dpy);
    if (pendingMapEvents > 0)
    {
        mapEvent(dpy, event_return, 4 - pendingMapEvents--);
        return 0;
    }
    if (keyQueuePop(event_return, 1))
        return 0;
    return 1;
}

int bridgeXSendEvent(Display *dpy, Window w, bool propagate, long event_mask, XEvent *event_send)
{
    if (event_send && (event_send->type == KeyPress || event_send->type == KeyRelease))
    {
        XEvent event = *event_send;
        event.xkey.send_event = 1;
        event.xkey.window = w;
        keyQueuePush(&event);
    }
    return 1;
}

int bridgeXKeysymToKeycode(Display *dpy, int keysym)
{
    (void)dpy;
    if (!keysym)
        return 0;
    for (int code = 8; code < 256; code++)
        if (keyCodeSyms[code] == (unsigned long)keysym)
            return code;
    for (int code = 8; code < 256; code++)
        if (!InterlockedCompareExchange((volatile LONG *)&keyCodeSyms[code], (LONG)keysym, 0))
            return code;
    return 0;
}

// The keysym of a keycode, at its level (1: shifted, the capital letters).
static unsigned long keySym(unsigned int code, int level)
{
    unsigned long sym = code < 256 ? keyCodeSyms[code] : 0;
    if (level == 1 && sym >= 'a' && sym <= 'z')
        sym -= 'a' - 'A';
    return sym;
}

unsigned long bridgeXLookupKeysym(XKeyEvent *event, int index)
{
    return event ? keySym(event->keycode, index) : 0;
}

// A key of the window's keyboard (an X keysym): queued for the game.
void x11KeyEvent(int press, unsigned long sym, unsigned int state)
{
    XEvent event;
    int code;

    if (!keyEventsOn || !sym || !(code = bridgeXKeysymToKeycode(NULL, (int)sym)))
        return;
    memset(&event, 0, sizeof(event));
    event.xkey.type = press ? KeyPress : KeyRelease;
    event.xkey.window = (Window)getSDLWindow();
    event.xkey.time = GetTickCount();
    event.xkey.state = state;
    event.xkey.keycode = (unsigned int)code;
    event.xkey.same_screen = 1;
    keyQueuePush(&event);
}

XWMHints *bridgeXAllocWMHints()
{
    return (XWMHints *)x11GameCalloc(sizeof(XWMHints));
}

int bridgeXCheckTypedEvent(Display *dpy, int type, XEvent *event_return)
{
    return 0;
}

int bridgeXSelectInput(Display *dpy, Window win, long event_mask)
{
    return 0;
}
int bridgeXSetCloseDownMode(Display *dpy, int close_mode)
{
    return 1;
}

int bridgeXSetInputFocus(Display *dpy, Window win, int revert_to, Time time)
{
    return 1;
}

int bridgeXAutoRepeatOff(Display *dpy)
{
    return 1;
}

int bridgeXTranslateCoordinates(Display *dpy, Window src_w, Window dest_w, int src_x, int src_y, int *dest_x_return, int *dest_y_return,
                                Window *child_return)
{
    SDL_Window *srcWin = getSDLWindow();
    SDL_Window *destWin = getSDLWindow();

    int srcWinX = 0;
    int srcWinY = 0;
    int destWinX = 0;
    int destWinY = 0;

    if (srcWin)
        SDL_GetWindowPosition(srcWin, &srcWinX, &srcWinY);
    if (destWin)
        SDL_GetWindowPosition(destWin, &destWinX, &destWinY);

    int globalX = src_x + srcWinX;
    int globalY = src_y + srcWinY;

    if (dest_x_return)
        *dest_x_return = globalX - destWinX;
    if (dest_y_return)
        *dest_y_return = globalY - destWinY;
    if (child_return)
        *child_return = 0;
    return 1;
}

int bridgeXQueryPointer(Display *dpy, Window win, Window *root_return, Window *child_return, int *root_x_return, int *root_y_return,
                        int *win_x_return, int *win_y_return, unsigned int *mask_return)
{
    return 0;
}

int bridgeXWarpPointer(Display *dpy, Window src_w, Window dest_w, int src_x, int src_y, unsigned int src_width, unsigned int src_height,
                        int dest_x, int dest_y)
{
    return 1;
}

// GrabSuccess (0): SDL 1.2's X11 driver retries until it gets it.
int bridgeXGrabPointer(Display *dpy, Window win, int owner_events, unsigned int event_mask, int pointer_mode, int keyboard_mode,
                       Window confine_to, Cursor cursor, Time time)
{
    return 0;
}

int bridgeXUngrabPointer(Display *dpy, Time time)
{
    return 1;
}

int bridgeXGrabKeyboard(Display *dpy, Window win, int owner_events, int pointer_mode, int keyboard_mode, Time time)
{
    return 0;
}

int bridgeXUngrabKeyboard(Display *dpy, Time time)
{
    return 0;
}

int bridgeXAutoRepeatOn(Display *dpy)
{
    return 1;
}

void (*x11WindowAttributesFilter)(unsigned long window, void *attributes);

int bridgeXGetWindowAttributes(Display *dpy, Window win, XWindowAttributes *attr)
{
    if (!attr)
        return 0;
    memset(attr, 0, sizeof(XWindowAttributes));
    attr->x = 0;
    attr->y = 0;
    attr->width = getConfig()->width;
    attr->height = getConfig()->height;
    attr->depth = 24;
    attr->visual = x11BridgeVisual();
    attr->map_state = 2;
    if (x11WindowAttributesFilter)
        x11WindowAttributesFilter(win, attr);
    return 1;
}

int bridgeXChangeWindowAttributes(Display *dpy, Window w, unsigned long valuemask, XSetWindowAttributes *attributes)
{
    return 1;
}

int bridgeXGetGeometry(Display *dpy, Drawable d, Window *root_return, int *x_return, int *y_return, unsigned int *width_return,
                       unsigned int *height_return, unsigned int *border_width_return, unsigned int *depth_return)
{
    if (root_return)
        *root_return = 0;
    if (x_return)
        *x_return = 0;
    if (y_return)
        *y_return = 0;
    if (width_return)
        *width_return = getConfig()->width;
    if (height_return)
        *height_return = getConfig()->height;
    if (depth_return)
        *depth_return = 24;
    if (border_width_return)
        *border_width_return = 0;
    return 1;
}

int bridgeXSetStandardProperties(Display *dpy, Window win, const char *window_name, const char *icon_name, Pixmap icon_pixmap, char **argv,
                                 int argc, XSetWindowAttributes *attributes)
{
    return 1;
}

int bridgeXChangeProperty(Display *dpy, Window win, Atom property, Atom type, int format, int mode, const unsigned char *data,
                          int nelements)
{
    return 1;
}

int bridgeXParseColor(Display *dpy, Colormap colormap, const char *spec, int *color_return)
{
    return 1;
}

int bridgeXMapRaised(Display *dpy, Window w)
{
    SDL_Window *sdlWin = getSDLWindow();
    if (sdlWin)
        SDL_RaiseWindow(sdlWin);
    return 1;
}

static char s_dummyScreenResources[1024] = {0};
static char s_dummyCrtcs[1024] = {0};

void *bridgeXRRGetScreenResources(Display *dpy, Window window)
{
    *(void **)(s_dummyScreenResources + 0x0C) = s_dummyCrtcs;
    return s_dummyScreenResources;
}

static char s_dummyCrtcInfo[1024] = {0};

void *bridgeXRRGetCrtcInfo(Display *dpy, int crtc)
{
    *(unsigned int *)(s_dummyCrtcInfo + 0x0C) = getConfig()->width;
    *(unsigned int *)(s_dummyCrtcInfo + 0x10) = getConfig()->height;
    return s_dummyCrtcInfo;
}

int bridgeXLookupString(XKeyEvent *key_event, char *buffer_return, int buffer_size, int *keysym_return, int *status_return)
{
    (void)status_return;
    unsigned long sym = key_event ? keySym(key_event->keycode, (key_event->state & 1 /* ShiftMask */) ? 1 : 0) : 0;
    int c = sym >= 0x20 && sym < 0x7f ? (int)sym : sym == 0xff0d ? '\r' : sym == 0xff1b ? 27 : sym == 0xff08 ? 8 : sym == 0xff09 ? 9 : 0;

    if (keysym_return)
        *keysym_return = (int)sym;
    if (c && buffer_return && buffer_size > 0)
    {
        buffer_return[0] = (char)c;
        return 1;
    }
    return 0;
}

int bridgeXStoreName(Display *dpy, Window win, const char *name)
{
    SDL_Window *sdlWin = getSDLWindow();
    if (sdlWin && name)
        SDL_SetWindowTitle(sdlWin, name);
    return 0;
}

int bridgeXSetWMProtocols(Display *dpy, Window win, Atom *protocols, int count)
{
    return 1;
}

int bridgeXSetWMProperties(Display *dpy, Window win, XTextProperty *window_name, XTextProperty *icon_name, char **argv, int argc,
                           XSizeHints *normal_hints, XWMHints *wm_hints, XClassHint *class_hints)
{
    return 1;
}

void bridgeXSetWMNormalHints(Display *dpy, Window w, XSizeHints *hints)
{
}

int bridgeXSetTransientForHint(Display *dpy, Window w, Window transient_for)
{
    return 1;
}

int bridgeXStringListToTextProperty(char **list, int count, XTextProperty *text_prop_return)
{
    if (text_prop_return && count > 0 && list && list[0])
    {
        size_t len = strlen(list[0]);
        text_prop_return->value = (unsigned char *)x11GameCalloc(len + 1);
        if (text_prop_return->value)
            strcpy((char *)text_prop_return->value, list[0]);
        text_prop_return->encoding = 31;
        text_prop_return->format = 8;
        text_prop_return->nitems = len;
        return 1;
    }
    return 0;
}

int bridgeXFree(void *data)
{
    if (data)
        x11GameFree(data);
    return 1;
}

Pixmap bridgeXCreatePixmapFromBitmapData(Display *dpy, Drawable drawable, char *data, unsigned int width, unsigned int height,
                                         unsigned long fg, unsigned long bg, unsigned int depth)
{
    return 2001;
}

Cursor bridgeXCreatePixmapCursor(Display *dpy, Pixmap source, Pixmap mask, void *foreground_color, void *background_color, unsigned int x,
                                 unsigned int y)
{
    return 1001;
}

int bridgeXFreePixmap(Display *dpy, Pixmap pixmap)
{
    return 1;
}

int bridgeXFreeCursor(Display *dpy, Cursor cursor)
{
    return 1;
}

int bridgeXDefineCursor(Display *dpy, Window w, Cursor c)
{
    // if (getConfig()->crc32 == QUIZ_AXA_SBMS || getConfig()->crc32 == QUIZ_AXA_SBUR_LIVE)
    return 0;
}

int bridgeXUndefineCursor(Display *dpy, Window w)
{
    return 1;
}

Cursor bridgeXCreateFontCursor(Display *dpy, int shape)
{
    return 1001;
}

Pixmap bridgeXCreateBitmapFromData(Display *dpy, Drawable drawable, char *data, unsigned int width, unsigned int height)
{
    return 2002;
}

int bridgeXF86VidModeQueryExtension(Display *dpy, int *event_base_return, int *error_base_return)
{
    if (event_base_return)
        *event_base_return = 0;
    if (error_base_return)
        *error_base_return = 0;
    return 1;
}

// The one mode there is: the configured size at 60 Hz, with totals and a dot
// clock (kHz) that make it so (Tank! Tank! Tank! divides by htotal * vtotal
// for its refresh rate).
static void fakeMode(unsigned short *h, unsigned short *v, unsigned short *htotal, unsigned short *vtotal,
                     unsigned int *dotclock)
{
    *h = (unsigned short)getConfig()->width;
    *v = (unsigned short)getConfig()->height;
    *htotal = *h + 160;
    *vtotal = *v + 45;
    *dotclock = (unsigned int)((unsigned long long)*htotal * *vtotal * 60 / 1000);
}

int bridgeXF86VidModeGetAllModeLines(Display *dpy, int screen, int *modecount_return, XF86VidModeModeInfo ***modesinfo_return)
{
    if (modecount_return)
        *modecount_return = 1;

    if (modesinfo_return)
    {
        XF86VidModeModeInfo **modes = (XF86VidModeModeInfo **)x11GameCalloc(sizeof(XF86VidModeModeInfo *));

        modes[0] = (XF86VidModeModeInfo *)x11GameCalloc(sizeof(XF86VidModeModeInfo));
        memset(modes[0], 0, sizeof(XF86VidModeModeInfo));

        fakeMode(&modes[0]->hdisplay, &modes[0]->vdisplay, &modes[0]->htotal, &modes[0]->vtotal, &modes[0]->dotclock);
        modes[0]->hsyncstart = modes[0]->hdisplay + 48;
        modes[0]->hsyncend = modes[0]->hdisplay + 80;
        modes[0]->vsyncstart = modes[0]->vdisplay + 3;
        modes[0]->vsyncend = modes[0]->vdisplay + 8;

        *modesinfo_return = modes;
    }
    return 1;
}

int bridgeXF86VidModeGetModeLine(Display *dpy, int screen, int *dotclock_return, void *modeline)
{
    // XF86VidModeModeLine: hdisplay, hsyncstart, hsyncend, htotal, hskew,
    // vdisplay, vsyncstart, vsyncend, vtotal (shorts), flags, privsize,
    // private.
    unsigned short h, v, htotal, vtotal;
    unsigned int dotclock;
    fakeMode(&h, &v, &htotal, &vtotal, &dotclock);
    if (dotclock_return)
        *dotclock_return = (int)dotclock;
    if (modeline)
    {
        unsigned short *m = (unsigned short *)modeline;
        memset(modeline, 0, 32);
        m[0] = h, m[1] = h + 48, m[2] = h + 80, m[3] = htotal;
        m[5] = v, m[6] = v + 3, m[7] = v + 8, m[8] = vtotal;
    }
    return 1;
}

int bridgeXF86VidModeSwitchToMode(Display *dpy, int screen, void *modeline)
{
    return 1;
}

int bridgeXF86VidModeSetViewPort(Display *dpy, int screen, int x, int y)
{
    return 1;
}

int bridgeXF86VidModeGetViewPort(Display *dpy, int screen, int *x_return, int *y_return)
{
    if (x_return)
        *x_return = 0;
    if (y_return)
        *y_return = 0;
    return 1;
}

int bridgeXF86VidModeLockModeSwitch(Display *dpy, int screen, int lock)
{
    return 1;
}

int bridgeXF86VidModeQueryVersion(Display *dpy, int *major_return, int *minor_return)
{
    if (major_return)
        *major_return = 0;
    if (minor_return)
        *minor_return = 0;
    return 1;
}

Atom bridgeXCreateColormap(Display *dpy, Window w, Visual *visual, int alloc)
{
    return 1;
}

int bridgeXFreeColormap(Display *dpy, Colormap colormap)
{
    return 1;
}

// ------------------------------------------------------------------
// The rest of the X11 client the g6 games (Angry Birds, The Walking
// Dead) and Pac-Man pull in: windowing, the 2D path (GC/pixmap/SHM),
// the keyboard, colours, WM hints, and the X ext/xi/im/randr protocol
// internals. Fakes, as the display above -- enough not to hit the crash
// stub; the real draw and input go through the loader's GL and desktop.

int bridgeXDefaultScreen(Display *dpy)
{
    return 0;
}

// The fake display's root window is 0 (WMMT4/5DX+ ask by screen).
Window bridgeXRootWindow(Display *dpy, int screen)
{
    (void)dpy;
    (void)screen;
    return 0;
}

char *bridgeXDisplayName(Display *dpy)
{
    static const char *n = "WIN32";
    return (char *)n;
}

// Xlib's: (display, name, major opcode, first event, first error).
int bridgeXQueryExtension(Display *dpy, const char *name, int *majorOpcode, int *firstEvent, int *firstError)
{
    (void)dpy;
    (void)name;
    if (majorOpcode)
        *majorOpcode = 128;
    if (firstEvent)
        *firstEvent = 1;
    if (firstError)
        *firstError = 128;
    return 1;
}

int bridgeXMissingExtension(Display *dpy, int *evenbase, int *errbase)
{
    return 0;
}

// Event queue: the loader feeds the game's input elsewhere, so the X
// queue is always empty.
int bridgeXEventsQueued(Display *dpy, int mode)
{
    (void)mode;
    return keyQueueCount();
}

int bridgeXPeekEvent(Display *dpy, XEvent *event_return)
{
    return keyQueuePop(event_return, 0) ? 0 : 1;
}


// Games waiting for their window's MapNotify after XMapWindow (Tokyo Cop:
// XIfEvent with a predicate): they get the events a window just mapped
// would, the first one their predicate takes (as on Linux). Xlib's i386
// layouts, in words: type, serial, send_event, display, then the event's.
static void mapEvent(Display *dpy, XEvent *event, int i)
{
    extern int blitWidth, blitHeight, gWidth, gHeight;
    const long window = (long)getSDLWindow();
    const int width = blitWidth > 0 ? blitWidth : gWidth, height = blitHeight > 0 ? blitHeight : gHeight;

    memset(event, 0, sizeof(*event));
    event->xany.display = dpy;
    switch (i)
    {
    case 0: // MapNotify: event, window
        event->type = 19;
        event->pad[4] = event->pad[5] = window;
        break;
    case 1: // Expose: window, x, y, width, height
        event->type = 12;
        event->pad[4] = window;
        event->pad[7] = width;
        event->pad[8] = height;
        break;
    case 2: // ConfigureNotify: event, window, x, y, width, height
        event->type = 22;
        event->pad[4] = event->pad[5] = window;
        event->pad[8] = width;
        event->pad[9] = height;
        break;
    default: // VisibilityNotify: window, state (unobscured)
        event->type = 15;
        event->pad[4] = window;
        break;
    }
}

int bridgeXIfEvent(Display *dpy, XEvent *event, int (*predicate)(Display *, XEvent *, char *), char *arg)
{
    for (int i = 0; i < 4; i++)
    {
        mapEvent(dpy, event, i);
        if (predicate(dpy, event, arg))
            return 0;
    }
    log_warn("XIfEvent: the game waits for an event the loader's window does not send");
    return 0;
}

// Xlib's XMaskEvent(display, mask, event) blocks for an event the mask
// selects: SDL 1.2's X11 driver (static in the IGS games) waits so for its
// window's MapNotify. The mapped window's events, in turn, those the mask
// takes (StructureNotify: MapNotify, ConfigureNotify; Exposure: Expose;
// VisibilityChange: VisibilityNotify); other masks, as no event comes, a
// pause and the next of them.
int bridgeXMaskEvent(Display *dpy, long eventMask, XEvent *event)
{
    static const long masks[4] = {0x20000, 0x8000, 0x20000, 0x10000};
    static int next;

    for (int n = 0; n < 4; n++)
    {
        int i = (next + n) % 4;
        if (eventMask & masks[i])
        {
            next = i + 1;
            mapEvent(dpy, event, i);
            return 0;
        }
    }
    Sleep(10);
    mapEvent(dpy, event, 3);
    return 0;
}

Window bridgeXCreateSimpleWindow(Display *dpy, Window parent, int x, int y, unsigned int width, unsigned int height,
                                 unsigned int border_width, unsigned long border_pixel, unsigned long background_pixel)
{
    if (!getSDLWindow())
        startSDL();
    return (Window)getSDLWindow();
}

int bridgeXRaiseWindow(Display *dpy, Window w)
{
    return 1;
}

int bridgeXIconifyWindow(Display *dpy, Window w, int level)
{
    return 1;
}

int bridgeXMoveResizeWindow(Display *dpy, Window w, int x, int y, unsigned int width, unsigned int height)
{
    return 1;
}

int bridgeXReparentWindow(Display *dpy, Window w, Window parent, int x, int y)
{
    return 1;
}

int bridgeXClearWindow(Display *dpy, Window w)
{
    return 1;
}

int bridgeXInstallColormap(Display *dpy, Colormap colormap)
{
    return 1;
}

int bridgeXSetWindowBackground(Display *dpy, Window w, unsigned long pixel)
{
    return 1;
}

int bridgeXSetWindowBackgroundPixmap(Display *dpy, Window w, Pixmap pixmap)
{
    return 1;
}

int bridgeXSetWindowColormap(Display *dpy, Window w, Colormap colormap)
{
    return 1;
}

int bridgeXResetScreenSaver(Display *dpy)
{
    return 1;
}

int bridgeXChangePointerControl(Display *dpy, int mouse_gain, int mouse_speed, int min_denom, int max_denom, int threshold)
{
    return 1;
}

// The real Xlib reports the acceleration: numerator, denominator, threshold.
int bridgeXGetPointerControl(Display *dpy, int *accel_numerator_ret, int *accel_denominator_ret, int *threshold_ret)
{
    if (accel_numerator_ret)
        *accel_numerator_ret = 1;
    if (accel_denominator_ret)
        *accel_denominator_ret = 1;
    if (threshold_ret)
        *threshold_ret = 0;
    return 1;
}

XVisualInfo *bridgeXGetVisualInfo(Display *dpy, long valuemask, XVisualInfo *vistr, int *nitems)
{
    (void)valuemask;
    (void)vistr;
    XVisualInfo *vi = (XVisualInfo *)x11GameCalloc(sizeof(XVisualInfo));
    if (vi)
    {
        vi->visual = x11BridgeVisual();
        vi->visualid = 1;
        vi->screen = 0;
        vi->depth = 24;
        vi->class_type = 4; // TrueColor
        vi->red_mask = 0xFF0000;
        vi->green_mask = 0x00FF00;
        vi->blue_mask = 0x0000FF;
        vi->colormap_size = 256;
        vi->bits_per_rgb = 8;
    }
    if (nitems)
        *nitems = 1;
    return vi;
}

// Xlib's: (display, screen, depth, class, the visual's information); non-zero
// when one is found.
int bridgeXMatchVisualInfo(Display *dpy, int screen, int depth, int class_type, XVisualInfo *vistr)
{
    (void)screen;
    if (vistr)
    {
        vistr->visual = x11BridgeVisual();
        vistr->visualid = 1;
        vistr->screen = 0;
        vistr->depth = depth;
        vistr->class_type = class_type;
        vistr->red_mask = 0xFF0000;
        vistr->green_mask = 0x00FF00;
        vistr->blue_mask = 0x0000FF;
        vistr->colormap_size = 256;
        vistr->bits_per_rgb = 8;
    }
    return 1;
}

VisualID bridgeXVisualIDFromVisual(Visual *visual)
{
    return 1;
}

// 2D: the games render with GL; these dummies back the 2D paths they may touch.
unsigned long bridgeXCreateGC(Display *dpy, Drawable d, unsigned long valuemask, void *values)
{
    return 1;
}

int bridgeXFreeGC(Display *dpy, unsigned long gc)
{
    return 1;
}

Pixmap bridgeXCreatePixmap(Display *dpy, Drawable d, unsigned int width, unsigned int height, unsigned int depth)
{
    return 1;
}

// An XImage's functions (its f, at +0x40: XDestroyImage, XGetPixel,
// XPutPixel are macros calling them): the pixels at 8, 16 or 32 bits.
static uint8_t *ximagePixel(uint8_t *image, int x, int y)
{
    char *data = *(char **)(image + 16);
    int bytesPerLine = *(int *)(image + 40), bitsPerPixel = *(int *)(image + 44);
    return data ? (uint8_t *)data + y * bytesPerLine + x * (bitsPerPixel / 8) : NULL;
}

static int ximageDestroy(uint8_t *image)
{
    if (image)
    {
        x11GameFree(*(char **)(image + 16));
        x11GameFree(image);
    }
    return 1;
}

static unsigned long ximageGetPixel(uint8_t *image, int x, int y)
{
    uint8_t *p = ximagePixel(image, x, y);
    switch (p ? *(int *)(image + 44) : 0)
    {
    case 8:
        return *p;
    case 16:
        return *(uint16_t *)p;
    case 32:
        return *(uint32_t *)p;
    }
    return 0;
}

static int ximagePutPixel(uint8_t *image, int x, int y, unsigned long pixel)
{
    uint8_t *p = ximagePixel(image, x, y);
    switch (p ? *(int *)(image + 44) : 0)
    {
    case 8:
        *p = (uint8_t)pixel;
        break;
    case 16:
        *(uint16_t *)p = (uint16_t)pixel;
        break;
    case 32:
        *(uint32_t *)p = (uint32_t)pixel;
        break;
    }
    return 1;
}

static void *ximageSubImage(uint8_t *image, int x, int y, unsigned int width, unsigned int height)
{
    (void)image;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
    return NULL;
}

static int ximageAddPixel(uint8_t *image, long value)
{
    (void)image;
    (void)value;
    return 1;
}

// Xlib's: (display, visual, depth, format, offset, data, width, height,
// bitmap_pad, bytes_per_line); its XImage's fields (i386 offsets) as Xlib
// fills them, the pixels the caller's.
void *bridgeXCreateImage(Display *dpy, Visual *visual, unsigned int depth, int format, int offset, char *data,
                         unsigned int width, unsigned int height, int bitmapPad, int bytesPerLine)
{
    (void)dpy;
    (void)visual;
    uint8_t *image = x11GameCalloc(256);
    if (!image)
        return NULL;
    int bitsPerPixel = depth > 16 ? 32 : depth > 8 ? 16 : 8;
    if (!bytesPerLine)
        bytesPerLine = (int)((width * bitsPerPixel + bitmapPad - 1) / (bitmapPad ? bitmapPad : 32) * (bitmapPad ? bitmapPad : 32) / 8);
    *(int *)(image + 0) = (int)width;
    *(int *)(image + 4) = (int)height;
    *(int *)(image + 8) = offset;
    *(int *)(image + 12) = format;
    *(char **)(image + 16) = data;
    *(int *)(image + 24) = 32;  // bitmap_unit
    *(int *)(image + 32) = bitmapPad;
    *(int *)(image + 36) = (int)depth;
    *(int *)(image + 40) = bytesPerLine;
    *(int *)(image + 44) = bitsPerPixel;
    *(unsigned long *)(image + 48) = 0xff0000;
    *(unsigned long *)(image + 52) = 0x00ff00;
    *(unsigned long *)(image + 56) = 0x0000ff;
    void **f = (void **)(image + 0x40);
    f[0] = NULL; // create_image
    f[1] = (void *)ximageDestroy;
    f[2] = (void *)ximageGetPixel;
    f[3] = (void *)ximagePutPixel;
    f[4] = (void *)ximageSubImage;
    f[5] = (void *)ximageAddPixel;
    return image;
}

// The window's picture, for the games that draw it in software and put it
// with XPutImage (Allegro 4's X11 driver: Go Go Strike). Puts come from
// several threads (the game's, Allegro's background one for the mouse
// pointer): each one's part goes to a copy of the screen (BGRA, the fake
// visual's 32 bits), and the thread with the loader's GL context shows it
// whole through the loader's swap (scaled to its window, its input pumped).
static SRWLOCK putLock = SRWLOCK_INIT;
static uint8_t *putPixels;
static int putWidth, putHeight, putDirty;
static GLuint putTexture, putFramebuffer;
static int putTextureWidth, putTextureHeight;

static void putPresent(Display *dpy)
{
    AcquireSRWLockExclusive(&putLock);
    if (!putPixels || !putDirty)
    {
        ReleaseSRWLockExclusive(&putLock);
        return;
    }
    if (!putTexture || putTextureWidth != putWidth || putTextureHeight != putHeight)
    {
        if (!putTexture)
        {
            glad_glGenTextures(1, &putTexture);
            glad_glGenFramebuffers(1, &putFramebuffer);
        }
        putTextureWidth = putWidth;
        putTextureHeight = putHeight;
        glad_glBindTexture(GL_TEXTURE_2D, putTexture);
        glad_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, putWidth, putHeight, 0, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
        glad_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glad_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glad_glBindFramebuffer(GL_FRAMEBUFFER, putFramebuffer);
        glad_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, putTexture, 0);
        glad_glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    glad_glBindTexture(GL_TEXTURE_2D, putTexture);
    glad_glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glad_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, putWidth, putHeight, GL_BGRA, GL_UNSIGNED_BYTE, putPixels);
    glad_glBindTexture(GL_TEXTURE_2D, 0);
    putDirty = 0;
    ReleaseSRWLockExclusive(&putLock);
    // Rows top-down, as X has them: flipped into the window's frame.
    glad_glBindFramebuffer(GL_READ_FRAMEBUFFER, putFramebuffer);
    glad_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glad_glBlitFramebuffer(0, 0, putWidth, putHeight, 0, putHeight, putWidth, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glad_glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    bridgeGlxSwapBuffers(dpy, 0);
}

int bridgeXPutImage(Display *dpy, unsigned long gc, Pixmap src, void *image, int sx, int sy, int dx, int dy, unsigned int width, unsigned int height)
{
    (void)gc;
    (void)src;
    if (!image || !width || !height)
        return 1;
    const uint8_t *im = image;
    int imageWidth = *(const int *)(im + 0), imageHeight = *(const int *)(im + 4);
    const char *data = *(char *const *)(im + 16);
    int bytesPerLine = *(const int *)(im + 40), bitsPerPixel = *(const int *)(im + 44);
    int screenWidth = renderWidth ? renderWidth : getConfig()->width;
    int screenHeight = renderHeight ? renderHeight : getConfig()->height;

    if (!data || bitsPerPixel != 32 || sx < 0 || sy < 0 || dx < 0 || dy < 0 || screenWidth <= 0 || screenHeight <= 0)
        return 1;
    AcquireSRWLockExclusive(&putLock);
    if (!putPixels || putWidth != screenWidth || putHeight != screenHeight)
    {
        free(putPixels);
        putPixels = calloc((size_t)screenWidth * screenHeight, 4);
        putWidth = screenWidth;
        putHeight = screenHeight;
    }
    if (sx + (int)width > imageWidth)
        width = (unsigned int)(imageWidth - sx);
    if (sy + (int)height > imageHeight)
        height = (unsigned int)(imageHeight - sy);
    if (dx + (int)width > putWidth)
        width = (unsigned int)(putWidth - dx);
    if (dy + (int)height > putHeight)
        height = (unsigned int)(putHeight - dy);
    if (putPixels && (int)width > 0 && (int)height > 0)
    {
        for (unsigned int y = 0; y < height; y++)
            memcpy(putPixels + ((size_t)(dy + y) * putWidth + dx) * 4,
                   data + (size_t)(sy + y) * bytesPerLine + (size_t)sx * 4, (size_t)width * 4);
        putDirty = 1;
    }
    ReleaseSRWLockExclusive(&putLock);
    if (getSDLContext() && SDL_GL_GetCurrentContext() == getSDLContext())
        putPresent(dpy);
    return 1;
}

int bridgeXListPixmapFormats(Display *dpy, int *nformats_return)
{
    if (nformats_return)
        *nformats_return = 0;
    return 0;
}

// MIT-SHM: reported absent, so the games take the plain XPutImage path.
int bridgeXShmQueryExtension(Display *dpy)
{
    return 0;
}

int bridgeXShmAttach(Display *dpy, void *shmseg)
{
    return 1;
}

int bridgeXShmDetach(Display *dpy, void *shmseg)
{
    return 1;
}

void *bridgeXShmCreateImage(Display *dpy, Visual *visual, unsigned int depth, int format, char *data, void *shmseg, unsigned int width, unsigned int height)
{
    return x11GameCalloc(256);
}

int bridgeXShmPutImage(Display *dpy, unsigned long gc, Pixmap dst, void *image, int sx, int sy, int dx, int dy, unsigned int width, unsigned int height, int send_event)
{
    return 1;
}

// Keyboard: the games poll their own input; the X keymap is empty.
int bridgeXKeycodeToKeysym(Display *dpy, unsigned char keycode, int index)
{
    (void)dpy;
    return (int)keySym(keycode, index);
}

int bridgeXQueryKeymap(Display *dpy, char *key_return)
{
    if (key_return)
        memset(key_return, 0, 32);
    return 1;
}

int bridgeXRefreshKeyboardMapping(void *event)
{
    return 1;
}

void *bridgeXGetModifierMapping(Display *dpy)
{
    return x11GameCalloc(32);
}

int bridgeXFreeModifiermap(void *modmap)
{
    x11GameFree(modmap);
    return 1;
}

// Colours: dummies. The output must be a full i386 XColor (12 bytes:
// long pixel; short red, green, blue; char flags; char pad).
int bridgeXAllocColor(Display *dpy, Colormap cmap, void *color_return)
{
    if (color_return)
        memset(color_return, 0, 12);
    return 1;
}

int bridgeXFreeColors(Display *dpy, Colormap cmap, int *list, int ncolors, int deltops)
{
    return 1;
}

int bridgeXQueryColors(Display *dpy, Colormap cmap, void *color, int ncolors)
{
    return 1;
}

int bridgeXStoreColors(Display *dpy, Colormap cmap, void *color, int ncolors)
{
    return 1;
}

// The rest of Allegro 4's X11 driver's (Go Go Strike): its window is the
// loader's, no colormap or pointer of the X server's.
int bridgeXStoreColor(Display *dpy, Colormap cmap, void *color)
{
    return 1;
}

int bridgeXUninstallColormap(Display *dpy, Colormap colormap)
{
    return 1;
}

unsigned long bridgeXBlackPixel(Display *dpy, int screen)
{
    return 0;
}

Window bridgeXDefaultRootWindow(Display *dpy)
{
    return 0;
}

int bridgeXDisplayKeycodes(Display *dpy, int *min, int *max)
{
    if (min)
        *min = 8;
    if (max)
        *max = 255;
    return 1;
}

int bridgeXDrawPoint(Display *dpy, Drawable d, void *gc, int x, int y)
{
    return 1;
}

// The rest of Puck Off's (GLFW 2's X11 code).
int bridgeXSetIconName(Display *dpy, Window w, const char *name)
{
    return 1;
}

// An event back at the queue's head (a key event: the bridge's queue).
int bridgeXPutBackEvent(Display *dpy, XEvent *event)
{
    if (!event || (event->type != KeyPress && event->type != KeyRelease))
        return 1;
    AcquireSRWLockExclusive(&keyLock);
    if (keyCount < KEY_QUEUE)
    {
        keyHead = (keyHead + KEY_QUEUE - 1) % KEY_QUEUE;
        keyQueue[keyHead] = *event;
        keyCount++;
    }
    ReleaseSRWLockExclusive(&keyLock);
    return 1;
}

// Latin-1's letters' cases.
void bridgeXConvertCase(unsigned long sym, unsigned long *lower, unsigned long *upper)
{
    unsigned long l = sym, u = sym;
    if (sym >= 'A' && sym <= 'Z')
        l = sym + 32;
    else if (sym >= 'a' && sym <= 'z')
        u = sym - 32;
    if (lower)
        *lower = l;
    if (upper)
        *upper = u;
}

// Core fonts and drawing (GameMaker's runner, Skycurser: its message boxes):
// a font of 12 + 3 pixels, the drawing not shown (the picture is the GL one).
void *bridgeXLoadQueryFont(Display *dpy, const char *name)
{
    // i386 XFontStruct: ascent at 72, descent at 76.
    unsigned char *font = x11GameCalloc(96);
    if (font)
    {
        *(int *)(font + 72) = 12;
        *(int *)(font + 76) = 3;
    }
    return font;
}

int bridgeXSetFont(Display *dpy, void *gc, unsigned long font)
{
    return 1;
}

int bridgeXTextWidth(void *font, const char *string, int count)
{
    return count > 0 ? count * 7 : 0;
}

int bridgeXDrawString(Display *dpy, Drawable d, void *gc, int x, int y, const char *string, int length)
{
    return 1;
}

int bridgeXDrawLine(Display *dpy, Drawable d, void *gc, int x1, int y1, int x2, int y2)
{
    return 1;
}

int bridgeXDrawRectangle(Display *dpy, Drawable d, void *gc, int x, int y, unsigned int width, unsigned int height)
{
    return 1;
}

int bridgeXSetFillStyle(Display *dpy, void *gc, int style)
{
    return 1;
}

int bridgeXSetWMName(Display *dpy, Window w, void *name)
{
    return 1;
}

// Three buttons, in order.
int bridgeXGetPointerMapping(Display *dpy, unsigned char *map, int n)
{
    for (int i = 0; i < n && i < 3; i++)
        map[i] = (unsigned char)(i + 1);
    return 3;
}

// WM hints / properties: no-ops.
void *bridgeXAllocClassHint(void)
{
    return x11GameCalloc(16);
}

// The i386 XSizeHints (72 bytes): the game writes its window hints into it.
void *bridgeXAllocSizeHints(void)
{
    return x11GameCalloc(72);
}

int bridgeXSetClassHint(Display *dpy, Window w, void *class_hints)
{
    return 1;
}

int bridgeXSetWMHints(Display *dpy, Window w, void *wm_hints)
{
    return 1;
}

// The real Xlib allocates and returns the hints: zero flags, no hints.
// The i386 XWMHints is 36 bytes (nine longs).
void *bridgeXGetWMHints(Display *dpy, Window w)
{
    return x11GameCalloc(36);
}

int bridgeXSetTextProperty(Display *dpy, Window w, void *text_prop, Atom name)
{
    return 1;
}

int bridgeXDeleteProperty(Display *dpy, Window w, Atom property, Atom type, int format)
{
    return 1;
}

int bridgeXutf8TextListToTextProperty(char **list, int count, void *text_prop_return, int mode)
{
    return 1;
}

// Input method lookup: the shim has no IME, report "no conversion".
int bridgeXutf8LookupString(Display *dpy, XKeyEvent *key_event, char *buffer_return, int nbytes, int *keysym_return, int *status_return)
{
    (void)dpy;
    (void)key_event;
    if (buffer_return && nbytes > 0)
        buffer_return[0] = '\0';
    if (keysym_return)
        *keysym_return = 0;
    if (status_return)
        *status_return = 0; // XLookupStatusNone
    return 0;
}

int bridgeXSetIOErrorHandler(int (*IOErrorHandler)(Display *))
{
    (void)IOErrorHandler;
    return 0;
}

// Xlib's: (display, name, message, default string, buffer, its length): the
// default string.
int bridgeXGetErrorDatabaseText(Display *dpy, const char *name, const char *message, const char *defaultString,
                                char *buffer, int nbuffer)
{
    (void)dpy;
    (void)name;
    (void)message;
    if (buffer && nbuffer > 0)
        snprintf(buffer, (size_t)nbuffer, "%s", defaultString ? defaultString : "");
    return 0;
}

// X extension framework internals: the shim has no live extensions.
// libXext's: (extension info, display, name, hooks, events, data): the
// display's XExtDisplayInfo, the one XextFindDisplay gives.
void *bridgeXextAddDisplay(void *extinfo, Display *dpy, const char *name, void *hooks, int nevents, void *data)
{
    (void)extinfo;
    (void)dpy;
    (void)name;
    (void)hooks;
    (void)nevents;
    (void)data;
    return s_dummyExtData;
}

int bridgeXextCreateExtension(Display *dpy, void *info, int extension, int event_base, int error_base)
{
    return 1;
}

void bridgeXextDestroyExtension(Display *dpy, void *info)
{
}

int bridgeXextRemoveDisplay(Display *dpy, void *xext)
{
    return 1;
}

// Xlib returns the previous handler.
void *bridgeXSetExtensionErrorHandler(void *handler)
{
    static void *previous;
    void *old = previous;
    previous = handler;
    return old;
}

// XInput (XI) event translation: no-ops.
void bridgeXESetEventToWire(Display *dpy, void *event, void *xEvent)
{
}

void bridgeXESetWireToEvent(Display *dpy, void *event, void *wire)
{
}

// X11 wire-protocol internals: the shim talks to no server.
// Xlib's void _XEatData(Display *, unsigned long): the reply's extra data
// skipped (none here; SDL 1.2's X11 driver calls it after its extension
// replies).
void bridge_XEatData(Display *dpy, unsigned long n)
{
    (void)dpy;
    (void)n;
}

// Xlib's request buffer: the extension wrappers (Pac-Man Chomp Mania's
// static libXinerama, the extensions all being "present", see
// bridgeXextFindDisplay) fill the request it returns, then _XReply answers.
// A zeroed scratch request with its type and length, as Xlib makes it.
void *bridge_XGetRequest(Display *dpy, unsigned char type, size_t len)
{
    static __thread unsigned char request[4096];
    (void)dpy;
    if (len < 4)
        len = 4;
    if (len > sizeof(request))
        len = sizeof(request);
    memset(request, 0, len);
    request[0] = type;
    *(unsigned short *)(request + 2) = (unsigned short)(len >> 2);
    return request;
}

int bridge_XSend(Display *dpy, char *request, int extra, int async)
{
    return 1;
}

int bridge_XRead(Display *dpy, char *buf, int len)
{
    return 0;
}

int bridge_XReadPad(Display *dpy, char *buf, int len, int padlen)
{
    return 0;
}

int bridge_XSetLastRequestRead(Display *dpy)
{
    return 1;
}

int bridge_XFlushGCCache(Display *dpy)
{
    return 1;
}

// Input methods: the games never drive a real IM; dummies.
void *bridgeXOpenIM(Display *dpy, char **args, int nargs)
{
    return x11GameCalloc(64);
}

int bridgeXCloseIM(void *im)
{
    x11GameFree(im);
    return 1;
}

void *bridgeXCreateIC(void *im)
{
    return x11GameCalloc(64);
}

int bridgeXDestroyIC(void *ic)
{
    x11GameFree(ic);
    return 1;
}

int bridgeXGetICValues(void *ic)
{
    return 0;
}

int bridgeXSetICFocus(void *ic, Window w)
{
    return 1;
}

int bridgeXUnsetICFocus(void *ic)
{
    return 1;
}

Display *bridgeXDisplayOfIM(void *im)
{
    return (Display *)&s_dummyDisplay;
}

// The previous modifiers (a string, as Xlib: SDL 1.2 copies the one it reads
// with NULL; Monopoly's strlen of the former 1 faulted)
char *bridgeXSetLocaleModifiers(const char *mod)
{
    static char none[] = "";
    (void)mod;
    return none;
}

int bridgeXFilterEvent(Display *dpy, XEvent *event, int num_vars, void *vars)
{
    return 0;
}

// Xrandr (Pac-Man's mode-switching): reported as a working 1.2, no-ops.
int bridgeXRRQueryVersion(Display *dpy, int *maj, int *min)
{
    if (maj)
        *maj = 1;
    if (min)
        *min = 2;
    return 1;
}

void *bridgeXRRGetScreenInfo(Display *dpy, Window w)
{
    return x11GameCalloc(128);
}

void bridgeXRRFreeScreenConfigInfo(void *info)
{
    x11GameFree(info);
}

int bridgeXRRSetScreenConfig(void *dpy, void *rcs, Time t, Window root, int x, int y, unsigned int w, unsigned int h, int r, int mask)
{
    return 1;
}

// The screen's configuration as XRandR has it (Hero of Robots' Ogre lists
// its modes so): one size, the configured one, the current; one rate.
unsigned short bridgeXRRConfigCurrentConfiguration(void *config, unsigned short *rotation)
{
    if (rotation)
        *rotation = 1; // RR_Rotate_0
    return 0;
}

typedef struct
{
    int width, height, mwidth, mheight;
} BridgeXRRScreenSize;

void *bridgeXRRConfigSizes(void *config, int *nsizes)
{
    static BridgeXRRScreenSize size;
    size.width = getConfig()->width > 0 ? getConfig()->width : 1280;
    size.height = getConfig()->height > 0 ? getConfig()->height : 720;
    size.mwidth = size.width / 4;
    size.mheight = size.height / 4;
    if (nsizes)
        *nsizes = 1;
    return &size;
}

short bridgeXRRConfigCurrentRate(void *config)
{
    return 60;
}

short *bridgeXRRConfigRates(void *config, int sizeId, int *nrates)
{
    static short rate = 60;
    if (nrates)
        *nrates = 1;
    return &rate;
}

int bridgeXRRSetScreenConfigAndRate(void *dpy, void *config, Window draw, int sizeId, unsigned short rotation, short rate,
                                    Time timestamp)
{
    return 0; // RRSetConfigSuccess
}

// A window's events: those of its mapping, once each, as the mask takes
// them (Power Truck's Ogre pumps StructureNotify | VisibilityChange and
// draws nothing until its window is mapped and visible); then none. No
// children, no keyboard settings.
int bridgeXCheckWindowEvent(Display *dpy, Window w, long mask, XEvent *event)
{
    static const long masks[4] = {0x20000, 0x8000, 0x20000, 0x10000};
    static int sent[4];

    for (int i = 0; i < 4; i++)
        if (!sent[i] && (mask & masks[i]))
        {
            sent[i] = 1;
            mapEvent(dpy, event, i);
            event->pad[4] = (long)w; // (the asking window's: Ogre checks it)
            if (i == 0 || i == 2)
                event->pad[5] = (long)w;
            return 1;
        }
    return 0;
}

int bridgeXCheckTypedWindowEvent(Display *dpy, Window w, int type, XEvent *event)
{
    return 0;
}

int bridgeXQueryTree(Display *dpy, Window w, Window *root, Window *parent, Window **children, unsigned int *nchildren)
{
    if (root)
        *root = 0;
    if (parent)
        *parent = 0;
    if (children)
        *children = NULL;
    if (nchildren)
        *nchildren = 0;
    return 1;
}

// The Namco ES1 games' (Tank! Tank! Tank!, Dead Heat, Maximum Heat 3D, Dead
// Heat Riders): drawing on their window before the GL does (nothing to do,
// the GL draws all of it), hiding it, the screen saver and DPMS (the
// cabinet's screen kept on: none to turn off here).
int bridgeXFillRectangle(Display *dpy, unsigned long drawable, void *gc, int x, int y, unsigned int w, unsigned int h)
{
    return 1;
}

int bridgeXSetForeground(Display *dpy, void *gc, unsigned long pixel)
{
    return 1;
}

int bridgeXUnmapWindow(Display *dpy, Window w)
{
    return 1;
}

// The keysym of a key's name: a letter or digit is its character; the few
// named keys the games bind, Xlib's values; else NoSymbol.
unsigned long bridgeXStringToKeysym(const char *name)
{
    static const struct
    {
        const char *name;
        unsigned long keysym;
    } keys[] = {{"space", 0x20},     {"Escape", 0xff1b}, {"Return", 0xff0d}, {"Tab", 0xff09},     {"BackSpace", 0xff08},
                {"Left", 0xff51},    {"Up", 0xff52},     {"Right", 0xff53},  {"Down", 0xff54},    {"Shift_L", 0xffe1},
                {"Shift_R", 0xffe2}, {"Control_L", 0xffe3}, {"Control_R", 0xffe4}, {"Alt_L", 0xffe9}, {"Alt_R", 0xffea},
                {"F1", 0xffbe},      {"F2", 0xffbf},     {"F3", 0xffc0},     {"F4", 0xffc1},      {"F5", 0xffc2},
                {"F6", 0xffc3},      {"F7", 0xffc4},     {"F8", 0xffc5},     {"F9", 0xffc6},      {"F10", 0xffc7},
                {"F11", 0xffc8},     {"F12", 0xffc9}};
    if (!name || !*name)
        return 0;
    if (!name[1] && (unsigned char)name[0] >= 0x20 && (unsigned char)name[0] < 0x7f)
        return (unsigned char)name[0];
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
        if (!strcmp(keys[i].name, name))
            return keys[i].keysym;
    return 0;
}

int bridgeXGetScreenSaver(Display *dpy, int *timeout, int *interval, int *blanking, int *exposures)
{
    if (timeout)
        *timeout = 0;
    if (interval)
        *interval = 0;
    if (blanking)
        *blanking = 0;
    if (exposures)
        *exposures = 0;
    return 1;
}

int bridgeXSetScreenSaver(Display *dpy, int timeout, int interval, int blanking, int exposures)
{
    return 1;
}

int bridgeDPMSQueryExtension(Display *dpy, int *event, int *error)
{
    return 0;
}

int bridgeDPMSDisable(Display *dpy)
{
    return 1;
}

int bridgeDPMSEnable(Display *dpy)
{
    return 1;
}

int bridgeXGetKeyboardControl(Display *dpy, void *values)
{
    if (values)
        memset(values, 0, 52); // XKeyboardState
    return 1;
}

const char *bridgeXKeysymToString(unsigned long keysym)
{
    return NULL;
}

int bridgeXAllocNamedColor(Display *dpy, unsigned long colormap, const char *name, void *screenDef, void *exactDef)
{
    return 0;
}
#endif

//////////////////////////////////////////////////////////////////////

#ifdef __linux__
extern Display *x11Display;
extern Window x11Window;
extern bool gettingGPUVendor;
extern bool creatingWindow;
extern int gWidth;
extern int gHeight;

Window window;

/**
 * Stop the house of the dead games turning keyboard repeating off.
 */
int XAutoRepeatOff(Display *display)
{
    return 0;
}

Display *XOpenDisplay(const char *display_name)
{
    Display *(*_XOpenDisplay)(const char *display_name) = dlsym(RTLD_NEXT, "XOpenDisplay");

    // Counter Strike NEO opens its window with SDL 1.2's own X11 driver: it
    // needs the real X server connection, not the loader's.
    if (gettingGPUVendor || creatingWindow || (isNamcoN2Game() && namcoN2CurrentGame()->crc32 == CSNEO_N2))
    {
        return _XOpenDisplay(display_name);
    }
    else
    {
        startSDL();
        return x11Display;
    }
}

Window XCreateWindow(Display *display, Window parent, int x, int y, unsigned int width, unsigned int height, unsigned int border_width,
                     int depth, unsigned int class, Visual *visual, unsigned long valueMask, XSetWindowAttributes *attributes)
{
    Window (*_XCreateWindow)(Display *display, Window parent, int x, int y, unsigned int width, unsigned int height,
                             unsigned int border_width, int depth, unsigned int class, Visual *visual, unsigned long valueMask,
                             XSetWindowAttributes *attributes) = dlsym(RTLD_NEXT, "XCreateWindow");

    if ((gettingGPUVendor || creatingWindow))
    {
        window = _XCreateWindow(display, parent, x, y, width, height, border_width, depth, class, visual, valueMask, attributes);
        // The window is this process's (_NET_WM_PID), as SDL marks its own:
        // the quit watch (Esc, Alt+F4) only acts on a window so marked, and
        // the games making their own X11 window (Dead Heat Riders, Maximum
        // Heat 3D, Tank! Tank! Tank!) did not mark theirs.
        if (window)
        {
            long pid = getpid();
            XChangeProperty(display, window, XInternAtom(display, "_NET_WM_PID", False), XA_CARDINAL, 32,
                            PropModeReplace, (unsigned char *)&pid, 1);
        }
    }
    else
        window = x11Window;

    return window;
}

// Here we prevent the games to change the window properties
void XSetWMProperties(Display *display, Window w, XTextProperty *window_name, XTextProperty *icon_name, char **argv, int argc,
                      XSizeHints *normal_hints, XWMHints *wm_hints, XClassHint *class_hints)
{
    return;
}

// The calls below are kept from the game while the loader's SDL window stands
// in for its own. A game the loader gives no SDL window (the Namco ES1 games
// with their own X11/GLX window: gettingGPUVendor stays set, see init.c) gets
// the real ones, as XOpenDisplay and XCreateWindow above.
static bool ownXWindow(void)
{
    return gettingGPUVendor || creatingWindow;
}

int XMapWindow(Display *display, Window window)
{
    if (ownXWindow())
    {
        int (*_XMapWindow)(Display *, Window) = dlsym(RTLD_NEXT, "XMapWindow");
        return _XMapWindow(display, window);
    }
    return 0;
}

// The events a window just mapped gets, as the SDL window standing in for
// the game's would have sent them (it was mapped before the game asked).
static const int mapEventTypes[] = {MapNotify, Expose, ConfigureNotify, VisibilityNotify};
#define MAP_EVENT_COUNT ((int)(sizeof(mapEventTypes) / sizeof(mapEventTypes[0])))

// The size they give is the frame the game draws into (blitStretching.c):
// the window's, unless the game draws at a size of its own (Police Trainer
// 2's 640x480), which its reshape on ConfigureNotify must get, not the
// window's.
extern int blitWidth, blitHeight;

static void mapEvent(Display *display, int type, XEvent *event)
{
    int width = blitWidth > 0 ? blitWidth : gWidth, height = blitHeight > 0 ? blitHeight : gHeight;

    memset(event, 0, sizeof(*event));
    event->type = type;
    event->xany.display = display;
    event->xany.window = x11Window;
    // xany.window is the event's window for Expose, but the parent
    // ("event") for the structure events: theirs is set too.
    if (type == MapNotify)
        event->xmap.window = x11Window;
    else if (type == Expose)
    {
        event->xexpose.width = width;
        event->xexpose.height = height;
    }
    else if (type == ConfigureNotify)
    {
        event->xconfigure.window = x11Window;
        event->xconfigure.width = width;
        event->xconfigure.height = height;
    }
}

// Games that draw only once their window says it is mapped (Police Trainer
// 2's main loop waits for an X event while it has nothing to draw) get the
// map events once, through XPending and XNextEvent. The Teamplay games only:
// the others never had them.
static int mapEventsSent = MAP_EVENT_COUNT;

static bool sendsMapEvents(void)
{
    static bool init;

    if (!init)
    {
        init = true;
        if (isTeamplayGame())
            mapEventsSent = 0;
    }
    return mapEventsSent < MAP_EVENT_COUNT;
}

// (TCP input: the X server's input taken out, input/tcpInputFilter.c)
int tcpFilterXPending(Display *display);
int tcpFilterXNextEvent(Display *display, XEvent *event);
int tcpFilterXIfEvent(Display *display, XEvent *event, Bool (*predicate)(Display *, XEvent *, XPointer), XPointer arg);

int XPending(Display *display)
{
    if (ownXWindow())
        return tcpFilterXPending(display);
    return sendsMapEvents() ? MAP_EVENT_COUNT - mapEventsSent : 0;
}

int XNextEvent(Display *display, XEvent *event)
{
    if (!ownXWindow() && sendsMapEvents())
    {
        mapEvent(display, mapEventTypes[mapEventsSent++], event);
        return 0;
    }
    return tcpFilterXNextEvent(display, event);
}

// Games waiting for an event of their window after mapping it (Puck Off:
// XMapWindow, then XIfEvent until its MapNotify): the SDL window standing in
// for theirs is already mapped, and sends them nothing. They get the events
// a window just mapped would: the first one their predicate takes.
int XIfEvent(Display *display, XEvent *event, Bool (*predicate)(Display *, XEvent *, XPointer), XPointer arg)
{
    if (!ownXWindow())
    {
        for (int i = 0; i < MAP_EVENT_COUNT; i++)
        {
            mapEvent(display, mapEventTypes[i], event);
            if (predicate(display, event, arg))
                return 0;
        }
        log_warn("XIfEvent: the game waits for an event the loader's window does not send");
    }
    return tcpFilterXIfEvent(display, event, predicate, arg);
}

int XGrabPointer(Display *display, Window grab_window, Bool owner_events, unsigned int event_mask, int pointer_mode, int keyboard_mode,
                 Window confine_to, Cursor cursor, Time time)
{
    return 0;
}

int XSetInputFocus(Display *display, Window window, int revert_to_window, Time time)
{
    return 0;
}

Bool XTranslateCoordinates(Display *display, Window src_w, Window dest_w, int src_x, int src_y, int *dest_x_return, int *dest_y_return,
                           Window *child_return)
{
    return true;
}

int XMoveWindow(Display * display, Window w, int x, int y)
{
    return 0;
}

// The window's size is the loader's (FULLSCREEN, WIDTH, HEIGHT): a game
// resizing the SDL window standing in for its own (Police Trainer 2 makes
// it the screen's size, its fullscreen) would leave SDL with the old size,
// and the frame drawn unscaled in a corner. Its own window keeps the calls.
int XResizeWindow(Display *display, Window w, unsigned int width, unsigned int height)
{
    int (*_XResizeWindow)(Display *, Window, unsigned int, unsigned int) = dlsym(RTLD_NEXT, "XResizeWindow");

    return ownXWindow() ? _XResizeWindow(display, w, width, height) : 0;
}

void (*x11WindowAttributesFilter)(unsigned long window, void *attributes);

// The real attributes, as a system's filter has them (IGS: the size its
// Ogre games draw at, see igsX11.c).
Status XGetWindowAttributes(Display *display, Window w, XWindowAttributes *attributes)
{
    static Status (*_XGetWindowAttributes)(Display *, Window, XWindowAttributes *);
    Status status;

    if (!_XGetWindowAttributes)
        *(void **)&_XGetWindowAttributes = dlsym(RTLD_NEXT, "XGetWindowAttributes");
    status = _XGetWindowAttributes(display, w, attributes);
    if (status && x11WindowAttributesFilter)
        x11WindowAttributesFilter(w, attributes);
    return status;
}

int XConfigureWindow(Display *display, Window w, unsigned int valueMask, XWindowChanges *values)
{
    int (*_XConfigureWindow)(Display *, Window, unsigned int, XWindowChanges *) = dlsym(RTLD_NEXT, "XConfigureWindow");

    return ownXWindow() ? _XConfigureWindow(display, w, valueMask, values) : 0;
}

Bool XF86VidModeSwitchToMode(Display *display, int screen, XF86VidModeModeInfo *modesinfo)
{
    return 0;
}

// The screen's mode left as it is (Ogre's GL renderer switches it to the
// game's for full screen, and back only when the game exits cleanly: a game
// killed from the frontend left Batocera's screen at the game's size). The
// window covers the screen and the loader scales the game's frame to it.
int XRRSetScreenConfigAndRate(Display *display, void *config, Drawable draw, int sizeIndex, int rotation,
                              short rate, Time timestamp)
{
    log_info("XRRSetScreenConfigAndRate(size %d, rate %d): the screen's mode kept\n", sizeIndex, rate);
    return 0; // RRSetConfigSuccess
}

int XRRSetScreenConfig(Display *display, void *config, Drawable draw, int sizeIndex, int rotation, Time timestamp)
{
    log_info("XRRSetScreenConfig(size %d): the screen's mode kept\n", sizeIndex);
    return 0;
}

Bool XF86VidModeGetViewPort(Display *display, int screen, int *x_return, int *y_return)
{
    return 0;
}

// A game with its own window (Tank! Tank! Tank!) paces its frames on the
// refresh rate it reads from the mode line: the real one.
Bool XF86VidModeGetModeLine(Display *display, int screen, int *dotclock_return, XF86VidModeModeLine *modeline)
{
    if (ownXWindow())
    {
        Bool (*real)(Display *, int, int *, XF86VidModeModeLine *) = dlsym(RTLD_NEXT, "XF86VidModeGetModeLine");
        if (real && real(display, screen, dotclock_return, modeline))
            return 1;
    }
    return 0;
}

int XF86VidModeGetAllModeLines(Display *display, int screen, int *modecount_return, XF86VidModeModeInfo ***modesinfo)
{
    int (*_XF86VidModeGetAllModeLines)(Display *display, int screen, int *modecount_return, XF86VidModeModeInfo ***modesinfo) =
        dlsym(RTLD_NEXT, "XF86VidModeGetAllModeLines");

    if (_XF86VidModeGetAllModeLines(display, screen, modecount_return, modesinfo) != 1)
    {
        printf("Error: Could not get list of screen modes.\n");
        exit(1);
    }
    else
    {
        XF86VidModeModeInfo **modes = *modesinfo;
        modes[0]->hdisplay = getConfig()->width;
        modes[0]->vdisplay = getConfig()->height;
    }
    return true;
}

// (glad, included for the Windows bridge, names these after its pointers)
#undef glGenFencesNV
#undef glDeleteFencesNV
void glGenFencesNV(int n, uint32_t *fences)
{
    static unsigned int curf = 1;
    while (n--)
    {
        *fences++ = curf++;
    }
    return;
}

void glDeleteFencesNV(int a, const uint32_t *b)
{
    return;
}


#endif

/*
#ifdef __cplusplus
extern "C"
{
#endif

int XInitThreads()
{
    return bridgeXInitThreads();  
}

Display *XOpenDisplay(const char *name)
{
    return bridgeXOpenDisplay(name);    
}

int XCloseDisplay(Display *dpy)
{
    return bridgeXCloseDisplay(dpy);
}

Window XCreateWindow(Display *dpy, Window parent, int x, int y, unsigned int width, unsigned int height,
                   unsigned int border_width, int depth, unsigned int class_type, void *visual, unsigned long valuemask,
                   XSetWindowAttributes *attributes)
{
    return bridgeXCreateWindow(dpy, parent, x, y, width, height, border_width, depth, class_type, visual, valuemask, attributes);
}

int XDestroyWindow(Display *dpy, Window win)
{
    return bridgeXDestroyWindow(dpy, win);
}

void XMapWindow(Display *dpy, Window win)
{
    bridgeXMapWindow(dpy, win);
}

int _XReply(Display *dpy, int *rep, int extra, int discard)
{
    return bridgeXReply(dpy, rep, extra, discard);
}

int XMoveWindow(Display *dpy, Window win, int x, int y)
{
    return bridgeXMoveWindow(dpy, win, x, y);
}

int XResizeWindow(Display *dpy, Window win, unsigned int width, unsigned int height)
{
    return bridgeXResizeWindow(dpy, win, width, height);
}

int XSync(Display *dpy, int discard)
{
    return bridgeXSync(dpy, discard);
}

int XFlush(Display *dpy)
{
    return bridgeXFlush(dpy);
}

    void XLockDisplay(Display *dpy)
{
    bridgeXLockDisplay(dpy);
}

void XUnlockDisplay(Display *dpy)
{
    bridgeXUnlockDisplay(dpy);
}

void XSetErrorHandler(void *handler)
{
    bridgeXSetErrorHandler(handler);
}

int XGetErrorText(Display *dpy, int code, char *buffer, int length)
{
    return bridgeXGetErrorText(dpy, code, buffer, length);    
}

int XDisplayWidth(void *dpy, int screen_number)
{
    return bridgeXDisplayWidth(dpy, screen_number);
}

int XDisplayHeight(void *dpy, int screen_number)
{
    return bridgeXDisplayHeight(dpy, screen_number);
}

int XDisplayWidthMM(void *dpy, int screen_number)
{
    return bridgeXDisplayWidthMM(dpy, screen_number);
}

int XDisplayHeightMM(void *dpy, int screen_number)
{
    return bridgeXDisplayHeightMM(dpy, screen_number);
}

Atom XInternAtom(Display *dpy, const char *atom_name, bool create_if_not_exist)
{
    return bridgeXInternAtom(dpy, atom_name, create_if_not_exist);
}

void *XextFindDisplay(Display *dpy)
{
    return bridgeXextFindDisplay(dpy);
}

int XPending(Display *dpy)
{
    return bridgeXPending(dpy);
}

void XNextEvent(Display *dpy, XEvent *event_return)
{
    bridgeXNextEvent(dpy, event_return);
}

void XSendEvent(Display *dpy, Window w, bool propagate, long event_mask, XEvent *event_send)
{
    bridgeXSendEvent(dpy, w, propagate, event_mask, event_send);
}

int XCheckTypedEvent(Display *dpy, int type, XEvent *event_return)
{
    return bridgeXCheckTypedEvent(dpy, type, event_return);
}

int XSelectInput(Display *dpy, Window win, long event_mask)
{
    return bridgeXSelectInput(dpy, win, event_mask);
}

int XSetCloseDownMode(Display *dpy, int close_mode)
{
    return bridgeXSetCloseDownMode(dpy, close_mode);
}

int XSetInputFocus(Display *dpy, Window win, int revert_to, Time time)
{
    return bridgeXSetInputFocus(dpy, win, revert_to, time);
}

int XAutoRepeatOff(Display *dpy)
{
    return bridgeXAutoRepeatOff(dpy);
}

int XKeysymToKeycode(Display *dpy, int keysym)
{
    return bridgeXKeysymToKeycode(dpy, keysym);
}

int XTranslateCoordinates(Display *dpy, Window src_w, Window dest_w, int src_x, int src_y, int *dest_x_return, int *dest_y_return,
                                Window *child_return)
{
    return bridgeXTranslateCoordinates(dpy, src_w, dest_w, src_x, src_y, dest_x_return, dest_y_return, child_return);
}

int XQueryPointer(Display *dpy, Window win, Window *root_return, Window *child_return, int *root_x_return, int *root_y_return,
                        int *win_x_return, int *win_y_return, unsigned int *mask_return)
{
    return bridgeXQueryPointer(dpy, win, root_return, child_return, root_x_return, root_y_return, win_x_return, win_y_return, mask_return);
}

void XWarpPointer(Display *dpy, Window src_w, Window dest_w, int src_x, int src_y, unsigned int src_width, unsigned int src_height,
                        int dest_x, int dest_y)
{
    bridgeXWarpPointer(dpy, src_w, dest_w, src_x, src_y, src_width, src_height, dest_x, dest_y);
}

void XGrabPointer(Display *dpy, Window win, int owner_events, unsigned int event_mask, int pointer_mode, int keyboard_mode,
                        Window confine_to, Cursor cursor, Time time)
{
    bridgeXGrabPointer(dpy, win, owner_events, event_mask, pointer_mode, keyboard_mode, confine_to, cursor, time);
}

void XUngrabPointer(Display *dpy, Time time)
{
    bridgeXUngrabPointer(dpy, time);
}

int XGrabKeyboard(Display *dpy, Window win, int owner_events, int pointer_mode, int keyboard_mode, Time time)
{
    return bridgeXGrabKeyboard(dpy, win, owner_events, pointer_mode, keyboard_mode, time);
}

int XUngrabKeyboard(Display *dpy, Time time)
{
    return bridgeXUngrabKeyboard(dpy, time);
}

int XAutoRepeatOn(Display *dpy)
{
    return bridgeXAutoRepeatOn(dpy);
}

int XGetWindowAttributes(Display *dpy, Window win, XWindowAttributes *attr)
{
    return bridgeXGetWindowAttributes(dpy, win, attr);
}

int XGetGeometry(Display *dpy, Drawable d, Window *root_return, int *x_return, int *y_return, unsigned int *width_return,
                       unsigned int *height_return, unsigned int *border_width_return, unsigned int *depth_return)
{
    return bridgeXGetGeometry(dpy, d, root_return, x_return, y_return, width_return, height_return, border_width_return, depth_return);
}

int XSetStandardProperties(Display *dpy, Window win, const char *window_name, const char *icon_name, Pixmap icon_pixmap, char **argv,
                                 int argc, XSetWindowAttributes *attributes)
{
    return bridgeXSetStandardProperties(dpy, win, window_name, icon_name, icon_pixmap, argv, argc, attributes);
}

int XChangeProperty(Display *dpy, Window win, Atom property, Atom type, int format, int mode, const unsigned char *data,
                          int nelements)
{
    return bridgeXChangeProperty(dpy, win, property, type, format, mode, data, nelements);
}

int XParseColor(Display *dpy, Colormap colormap, const char *spec, int *color_return)
{
    return bridgeXParseColor(dpy, colormap, spec, color_return);
}

void XMapRaised(Display *dpy, Window w)
{
    bridgeXMapRaised(dpy, w);
}

void *XRRGetScreenResources(Display *dpy, Window window)
{
    return bridgeXRRGetScreenResources(dpy, window);
}


void *XRRGetCrtcInfo(Display *dpy, int crtc)
{
    return bridgeXRRGetCrtcInfo(dpy, crtc);
}

int XLookupString(XKeyEvent *key_event, char *buffer_return, int buffer_size, int *keysym_return, int *status_return)
{
    return bridgeXLookupString(key_event, buffer_return, buffer_size, keysym_return, status_return);
}

int XStoreName(Display *dpy, Window win, const char *name)
{
    return bridgeXStoreName(dpy, win, name);
}

int XSetWMProtocols(Display *dpy, Window win, Atom *protocols, int count)
{
    return bridgeXSetWMProtocols(dpy, win, protocols, count);
}

int XSetWMProperties(Display *dpy, Window win, XTextProperty *window_name, XTextProperty *icon_name, char **argv, int argc,
                           XSizeHints *normal_hints, XWMHints *wm_hints, XClassHint *class_hints)
{
    return bridgeXSetWMProperties(dpy, win, window_name, icon_name, argv, argc, normal_hints, wm_hints, class_hints);
}

void XSetWMNormalHints(Display *dpy, Window w, XSizeHints *hints)
{
    bridgeXSetWMNormalHints(dpy, w, hints);
}

void XSetTransientForHint(Display *dpy, Window w, Window transient_for)
{
    bridgeXSetTransientForHint(dpy, w, transient_for);
}

int XStringListToTextProperty(char **list, int count, XTextProperty *text_prop_return)
{
    return bridgeXStringListToTextProperty(list, count, text_prop_return);
}

void XFree(void *data)
{
    bridgeXFree(data);
}

Pixmap XCreatePixmapFromBitmapData(Display *dpy, Drawable drawable, char *data, unsigned int width, unsigned int height,
                                         unsigned long fg, unsigned long bg, unsigned int depth)
{
    return bridgeXCreatePixmapFromBitmapData(dpy, drawable, data, width, height, fg, bg, depth);
}

Cursor XCreatePixmapCursor(Display *dpy, Pixmap source, Pixmap mask, void *foreground_color, void *background_color, unsigned int x,
                                 unsigned int y)
{
    return bridgeXCreatePixmapCursor(dpy, source, mask, foreground_color, background_color, x, y);
}

int XFreePixmap(Display *dpy, Pixmap pixmap)
{
    return bridgeXFreePixmap(dpy, pixmap);
}

int XFreeCursor(Display *dpy, Cursor cursor)
{
    return bridgeXFreeCursor(dpy, cursor);
}

int XDefineCursor(Display *dpy, Window w, Cursor c)
{
    return bridgeXDefineCursor(dpy, w, c);
}

Cursor XCreateFontCursor(Display *dpy, int shape)
{
    return bridgeXCreateFontCursor(dpy, shape);
}

Pixmap XCreateBitmapFromData(Display *dpy, Drawable drawable, char *data, unsigned int width, unsigned int height)
{
    return bridgeXCreateBitmapFromData(dpy, drawable, data, width, height);
}

int XF86VidModeQueryExtension(Display *dpy, int *event_base_return, int *error_base_return)
{
    return bridgeXF86VidModeQueryExtension(dpy, event_base_return, error_base_return);
}

int XF86VidModeGetAllModeLines(Display *dpy, int screen, int *modecount_return, XF86VidModeModeInfo ***modesinfo_return)
{
    return bridgeXF86VidModeGetAllModeLines(dpy, screen, modecount_return, modesinfo_return);
}

int XF86VidModeGetModeLine(Display *dpy, int screen, int *dotclock_return, void *modeline)
{
    return bridgeXF86VidModeGetModeLine(dpy, screen, dotclock_return, modeline);
}

int XF86VidModeSwitchToMode(Display *dpy, int screen, void *modeline)
{
    return bridgeXF86VidModeSwitchToMode(dpy, screen, modeline);
}

int XF86VidModeSetViewPort(Display *dpy, int screen, int x, int y)
{
    return bridgeXF86VidModeSetViewPort(dpy, screen, x, y);
}

int XF86VidModeGetViewPort(Display *dpy, int screen, int *x_return, int *y_return)
{
    return bridgeXF86VidModeGetViewPort(dpy, screen, x_return, y_return);
}

int XF86VidModeLockModeSwitch(Display *dpy, int screen, int lock)
{
    return bridgeXF86VidModeLockModeSwitch(dpy, screen, lock);
}

int XF86VidModeQueryVersion(Display *dpy, int *major_return, int *minor_return)
{
    return bridgeXF86VidModeQueryVersion(dpy, major_return, minor_return);
}

Atom XCreateColormap(Display *dpy, Window w, Visual *visual, int alloc)
{
    return bridgeXCreateColormap(dpy, w, visual, alloc);
}

#ifdef __cplusplus
}
#endif

*/