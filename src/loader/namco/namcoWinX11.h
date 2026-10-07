// WMMT4/5DX+ and Gundam's X11 and GLX calls on Windows (linuxloader.exe):
// the loader's fake display and GLX (graphics/x11Bridge.c, glxBridge.c),
// which the games' own imports reach too.

#ifndef NAMCO_WIN_X11_H
#define NAMCO_WIN_X11_H

#ifdef _WIN32

#include <stdbool.h>

#include "../graphics/x11Bridge.h"
#include "../graphics/glxBridge.h"

typedef int Bool;
typedef int Status;
#ifndef True
#define True 1
#define False 0
#endif
#ifndef None
#define None 0L
#endif

// The fake display's root window and screen (graphics/x11Bridge.c).
#define DefaultRootWindow(dpy) ((Window)0)
#define DefaultScreen(dpy) 0
#define RootWindow(dpy, screen) ((Window)0)

#define XA_CARDINAL ((Atom)6)
#define PropModeReplace 0
#define CWOverrideRedirect (1L << 9)
#define InputHint (1L << 0)

#define GLX_USE_GL 1
#define GLX_BUFFER_SIZE 2
#define GLX_RGBA 4
#define GLX_DOUBLEBUFFER 5
#define GLX_STEREO 6
#define GLX_RED_SIZE 8
#define GLX_GREEN_SIZE 9
#define GLX_BLUE_SIZE 10
#define GLX_ALPHA_SIZE 11
#define GLX_DEPTH_SIZE 12
#define GLX_STENCIL_SIZE 13
#define GLX_SAMPLE_BUFFERS 100000
#define GLX_SAMPLES 100001
#define GLX_DRAWABLE_TYPE 0x8010
#define GLX_RENDER_TYPE 0x8011
#define GLX_RGBA_TYPE 0x8014
#define GLX_RGBA_BIT 0x00000001
#define GLX_WINDOW_BIT 0x00000001
#define GLX_PBUFFER_BIT 0x00000004
#define GLX_PBUFFER_WIDTH 0x8041
#define GLX_PBUFFER_HEIGHT 0x8040
#define GLX_WIDTH 0x801D
#define GLX_HEIGHT 0x801E

#define DisplayWidth bridgeXDisplayWidth
#define DisplayHeight bridgeXDisplayHeight
#define XOpenDisplay bridgeXOpenDisplay
#define XCloseDisplay bridgeXCloseDisplay
#define XCreateWindow bridgeXCreateWindow
#define XMapWindow bridgeXMapWindow
#define XResizeWindow bridgeXResizeWindow
#define XMoveResizeWindow bridgeXMoveResizeWindow
#define XGetGeometry bridgeXGetGeometry
#define XGetWindowAttributes bridgeXGetWindowAttributes
#define XChangeProperty bridgeXChangeProperty
#define XInternAtom bridgeXInternAtom
#define XStoreName bridgeXStoreName
#define XSetWMHints bridgeXSetWMHints
#define XFree bridgeXFree
#define XInitThreads bridgeXInitThreads

#define glXChooseVisual bridgeGlxChooseVisual
#define glXChooseFBConfig bridgeGlxChooseFBConfig
#define glXGetFBConfigAttrib bridgeGlxGetFBConfigAttrib
#define glXCreateNewContext bridgeGlxCreateNewContext
#define glXDestroyContext bridgeGlxDestroyContext
#define glXCreatePbuffer bridgeGlxCreatePbuffer
#define glXDestroyPbuffer bridgeGlxDestroyPbuffer
#define glXMakeContextCurrent bridgeGlxMakeContextCurrent
#define glXGetCurrentContext bridgeGlxGetCurrentContext
#define glXGetProcAddressARB bridgeGlxGetProcAddress
#define glXQueryDrawable(dpy, drawable, attribute, value) \
    bridgeGlxQueryDrawable(dpy, drawable, attribute, (unsigned int *)(value))
#define glXSwapBuffers bridgeGlxSwapBuffers

#endif

#endif
