#include <glad/gl.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#include <stdbool.h>
#include "loader/patching/flowControl.h"
#endif

#include "../elfLoader/glHooks.hpp"
#include "../config/config.h"
#include "border.h"
#include "crossHair.h"
#include "blitStretching.h"
#include "fpsLimiter.h"
#include "overlayMsgs.h"
#include "loader/hardware/lindbergh/touchScreen.h"
#include "sdlCalls.h"
#include "../log/log.h"
#include "../namco/namcoEs1.h"
#include "../igs/igs.h"
#include "../itech/itech.h"

#include <math.h>
#include <stdlib.h>
#include <GL/glu.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_error.h>
#include <SDL3_ttf/SDL_ttf.h>

#include "glxBridge.h"
#include "pbufferEmu.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define GLX_PBUFFER_HEIGHT 0x8040
#define GLX_PBUFFER_WIDTH 0x8041
#define GLX_LARGEST_PBUFFER 0x801C
#define GLX_PRESERVED_CONTENTS 0x801B

extern uint32_t gId;
extern int gGrp;

#ifdef _WIN32
// --------------------------------------------------------------------------
// Internal Structure Definitions
// --------------------------------------------------------------------------
struct __GLXFBConfigRec
{
    int dummy_attr;
};

// ==========================================================================
//   GLX Implementation
// ==========================================================================

void *x11BridgeVisual(void); // (x11Bridge.c)
void *x11GameCalloc(size_t size); // (x11Bridge.c): the game XFree()s it

XVisualInfo *bridgeGlxChooseVisual(Display *dpy, int screen, int *attribList)
{
    XVisualInfo *vi = (XVisualInfo *)x11GameCalloc(sizeof(XVisualInfo)); // XFree'd by the game
    if (vi)
    {
        vi->visual = x11BridgeVisual();
        vi->visualid = 1;
        vi->screen = screen;
        vi->depth = 24;
        vi->class_type = 4; // TrueColor
        vi->bits_per_rgb = 8;
        vi->red_mask = 0xFF0000;
        vi->green_mask = 0x00FF00;
        vi->blue_mask = 0x0000FF;
    }
    return vi;
}

GLXContext bridgeGlxCreateContext(Display *dpy, XVisualInfo *vis, GLXContext shareList, bool direct)
{
    log_debug("glXCreateContext(vis=%p, "
              "share=%p, direct=%d)",
              vis, shareList, direct);

    if (!getSDLWindow())
    {
        startSDL();
    }

    if (!getSDLWindow())
        return NULL;

    // If SDLCalls already manages the context, we return it.
    if (!getSDLContext())
    {
        log_error("glXCreateContext: SDL Context not available from SDLCalls.");
        return NULL;
    }

    log_info("Created OpenGL Context: %p", getSDLContext());
    return (GLXContext)getSDLContext();
}

void bridgeGlxDestroyContext(Display *dpy, GLXContext ctx)
{
    log_debug("glXDestroyContext(%p)", ctx);
    if (ctx)
        SDL_GL_DestroyContext(getSDLContext());
}

bool bridgeGlxMakeContextCurrent(Display *dpy, GLXDrawable drawable, GLXDrawable read, GLXContext ctx)
{
    if (drawable != read)
    {
        printf("Read and Draw drawables are different.\n");
    }

    SDL_Window *target_window = NULL;

    if (drawable == 0)
    { // Unbind context
        // Let go of the pbuffer while a context is still current, otherwise glXGetCurrentDrawable keeps reporting it after the game unbound.
        pbufferBindDrawable(0);

        if (makeSDLCurrent(NULL, NULL) < 0)
        {
            log_error("glXMakeContextCurrent failed to unbind context: %s\n", SDL_GetError());
            return 0;
        }
        return 1;
    }
    else if (drawable == 1)
    {
        target_window = getSDLWindow();
    }
    else if (pbufferIsPbuffer(drawable))
    {
        // If the drawable is a pbuffer, we set the target window to the SDL window.
        target_window = getSDLWindow();
    }
    else
    {
        target_window = (SDL_Window *)drawable;
    }

    if (!target_window)
    {
        log_error(" drawable %p -> NULL window\n", (void *)drawable);
        return 0;
    }

    if (!SDL_GL_MakeCurrent(target_window, (SDL_GLContext)ctx))
    {
        log_error("glXMakeCurrent failed for window %p context %p: %s\n", (void *)target_window, (void *)ctx, SDL_GetError());
        return 0;
    }

    // Needs the context that just became current, so it belongs here.
    pbufferBindDrawable(drawable);

    return 1;
}

bool bridgeGlxMakeCurrent(Display *dpy, GLXDrawable drawable, GLXContext ctx)
{
    return bridgeGlxMakeContextCurrent(NULL, drawable, drawable, ctx);
}

int bridgeGlxSwapInterval(int interval)
{
    return bridgeGlxSwapIntervalSGI(interval);
}

bool bridgeGlxQueryVersion(Display *dpy, int *major, int *minor)
{
    if (major)
        *major = 1;
    if (minor)
        *minor = 4;
    return true;
}

void *loaderBridgedSymbol(const char *name);

// The GL names' wrappers, and the glX ones the same functions the game's
// imports bind to (Jurassic Park asks for glXGetCurrentDisplay this way).
// A missing name is logged once: some games ask again each time they would
// call it, and a console line per call slowed them down.
void *bridgeGlxGetProcAddress(const char *procName)
{
    static char missing[64][64];
    static int missingCount;
    void *proc;

    if (!procName)
        return NULL;
    if (!strncmp(procName, "glX", 3) ? (proc = loaderBridgedSymbol(procName)) != NULL
                                     : (proc = GLHooks_GetProcAddress(procName)) != NULL)
        return proc;
    for (int i = 0; i < missingCount; i++)
        if (!strncmp(missing[i], procName, sizeof(missing[i]) - 1))
            return NULL;
    if (missingCount < 64)
        snprintf(missing[missingCount++], sizeof(missing[0]), "%s", procName);
    log_game("GLXBridge::GetProcAddress: Missing wrapper for '%s'", procName);
    return NULL;
}

const char *bridgeGlxQueryExtensionsString(Display *dpy, int screen)
{
    return "";
}
const char *bridgeGlxQueryServerString(Display *dpy, int screen, int name)
{
    return "";
}
const char *bridgeGlxGetClientString(Display *dpy, int name)
{
    return "";
}

static char g_dummy_display_mem[1024] = {0};
Display *bridgeGlxGetCurrentDisplay()
{
    return (Display *)&g_dummy_display_mem;
}

// The calling thread's context (the game's own of several: WMMT5DX+'s
// render and loading threads), else the window's as before.
GLXContext bridgeGlxGetCurrentContext()
{
    SDL_GLContext current = SDL_GL_GetCurrentContext();
    return (GLXContext)(current ? current : getSDLContext());
}

GLXDrawable bridgeGlxGetCurrentDrawable()
{
    // If the current drawable is the pbuffer, return it, otherwise return 1 for the window.
    GLXDrawable pbuffer = pbufferGetCurrentDrawable();
    if (pbuffer != 0)
        return pbuffer;

    if (SDL_GL_GetCurrentWindow() == getSDLWindow())
        return 1;
    return (GLXDrawable)getSDLWindow();
}

int bridgeGlxIsDirect(Display *dpy, GLXContext ctx)
{
    return 1;
}

// The visual's GL attributes: the loader's window's (RGBA, double
// buffered, 8 bits a channel, 24-bit depth, 8-bit stencil). Games that pick
// their visual themselves (Puck Off's GLFW) take none answering 0 to all:
// no GL, no RGBA, no window.
int bridgeGlxGetConfig(Display *dpy, XVisualInfo *vis, int attrib, int *value)
{
    (void)dpy;
    (void)vis;
    if (!value)
        return 0;
    switch (attrib)
    {
    case 1: // GLX_USE_GL
    case 4: // GLX_RGBA
    case 5: // GLX_DOUBLEBUFFER
        *value = 1;
        break;
    case 2: // GLX_BUFFER_SIZE
        *value = 32;
        break;
    case 8: // GLX_RED_SIZE
    case 9: // GLX_GREEN_SIZE
    case 10: // GLX_BLUE_SIZE
    case 11: // GLX_ALPHA_SIZE
    case 13: // GLX_STENCIL_SIZE
        *value = 8;
        break;
    case 12: // GLX_DEPTH_SIZE
        *value = 24;
        break;
    default: // level, stereo, aux and accumulation buffers: none
        *value = 0;
        break;
    }
    return 0;
}

GLXFBConfig *bridgeGlxChooseFBConfig(Display *dpy, int screen, const int *attrib_list, int *nelements)
{
    static struct __GLXFBConfigRec dummyConfig;

    GLXFBConfig *configs = (GLXFBConfig *)x11GameCalloc(sizeof(GLXFBConfig) * 2); // XFree'd by the game
    if (configs)
    {
        configs[0] = &dummyConfig;
        configs[1] = NULL;
    }
    if (nelements)
        *nelements = 1;
    return configs;
}

// --- SGIX Extensions ---

GLXFBConfig *bridgeGlxChooseFBConfigSGIX(Display *dpy, int screen, const int *attrib_list, int *nelements)
{
    return bridgeGlxChooseFBConfig(dpy, screen, attrib_list, nelements);
}

int bridgeGlxGetFBConfigAttribSGIX(Display *dpy, GLXFBConfig config, int attribute, int *value)
{
    if (value)
        *value = 0;
    return 0;
}

XVisualInfo *bridgeGlxGetVisualFromFBConfig(Display *dpy, GLXFBConfig config)
{
    return bridgeGlxChooseVisual(dpy, 0, NULL);
}


#ifdef _WIN32
// Contexts sharing the window's, made at its making (sdlCalls.c), where the
// window's context is current on the calling thread: NVIDIA's driver shares
// neither with wglShareLists after the making (ERROR_BUSY) nor at the making
// (wglCreateContextAttribsARB, error 0xc00720dd) while the window's context is
// current on another thread, as it is when the game makes its contexts on
// its render and loading threads (WMMT4: unshared, black, GL_INVALID_
// FRAMEBUFFER_OPERATION on each draw). Wine accepted both.
#define WIN_SHARED_CONTEXTS 8
static HGLRC winSharedContexts[WIN_SHARED_CONTEXTS];
static int winSharedCount, winSharedNext;

void glxBridgeWinContextReady(void)
{
    typedef HGLRC(WINAPI * CreateAttribsFn)(HDC, HGLRC, const int *);
    HMODULE gl = GetModuleHandleA("opengl32.dll");
    PROC(WINAPI * getProc)(LPCSTR) = gl ? (PROC(WINAPI *)(LPCSTR))(void *)GetProcAddress(gl, "wglGetProcAddress") : NULL;
    HGLRC(WINAPI * current)(void) = gl ? (HGLRC(WINAPI *)(void))(void *)GetProcAddress(gl, "wglGetCurrentContext") : NULL;
    HDC(WINAPI * currentDc)(void) = gl ? (HDC(WINAPI *)(void))(void *)GetProcAddress(gl, "wglGetCurrentDC") : NULL;
    CreateAttribsFn create = getProc ? (CreateAttribsFn)(void *)getProc("wglCreateContextAttribsARB") : NULL;
    HGLRC window = current ? current() : NULL;
    HDC dc = currentDc ? currentDc() : NULL;
    static const int attribs[] = {0};

    if (!create || !window || !dc)
        return;
    while (winSharedCount < WIN_SHARED_CONTEXTS)
    {
        HGLRC rc = create(dc, window, attribs);
        if (!rc)
        {
            log_error("Shared GL contexts: only %d (error %lu)", winSharedCount, GetLastError());
            break;
        }
        winSharedContexts[winSharedCount++] = rc;
    }
}

// The next made context sharing the window's: those all share one group.
static HGLRC winSharedContext(void)
{
    int i = __atomic_fetch_add(&winSharedNext, 1, __ATOMIC_SEQ_CST);
    return i < winSharedCount ? winSharedContexts[i] : NULL;
}
#endif

GLXContext bridgeGlxCreateNewContext(Display *dpy, GLXFBConfig config, int render_type, GLXContext share_list, bool direct)
{

    if (!getSDLWindow())
    {
        log_error("No window available for context creation");
        return NULL;
    }

    // The game's first context, its window's: the SDL window's own, as
    // glXCreateContext gives (the scaling's frame buffer and texture are
    // that context's: in another, the frame was blitted black, Hero of
    // Robots' Ogre). Contexts after it are new ones.
    static bool windowContextGiven;
    if (!share_list && !windowContextGiven && getSDLContext())
    {
        windowContextGiven = true;
        log_info("glXCreateNewContext: the window's context %p", getSDLContext());
        return (GLXContext)getSDLContext();
    }

#ifdef _WIN32
    // One made sharing the window's (see winSharedContexts).
    if (share_list)
    {
        HGLRC rc = winSharedContext();
        if (rc)
        {
            log_info("Created GL context: %p, sharing with %p (made with the window's)", (void *)rc,
                     (void *)share_list);
            return (GLXContext)rc;
        }
    }

    // Shared with the context the game names: SDL shares with the calling
    // thread's current one, and the game makes its contexts on threads
    // with none (WMMT5DX+: render and loading threads, sharing the
    // window's; unshared, the loaders' textures and the render thread's
    // framebuffers were each in a context of their own, the frame black).
    // SDL's context is the WGL one, shared before anything is made in it.
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 0);
#else
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, share_list != NULL ? 1 : 0);
#endif

    SDL_GLContext ctx = SDL_GL_CreateContext(getSDLWindow());
    if (!ctx)
    {
        log_error("Failed to create GL context: %s", SDL_GetError());
        return NULL;
    }
#ifdef _WIN32
    // (opengl32's, loaded by SDL: the loader is not linked with it)
    static BOOL(WINAPI * shareLists)(HGLRC, HGLRC);
    if (!shareLists)
        *(FARPROC *)&shareLists = GetProcAddress(GetModuleHandleA("opengl32.dll"), "wglShareLists");
    if (share_list && (!shareLists || !shareLists((HGLRC)share_list, (HGLRC)ctx)))
        log_error("glXCreateNewContext: context %p not shared with %p (error %lu)", ctx, (void *)share_list,
                  GetLastError());
#endif
    log_info("Created GL context: %p%s%p", ctx, share_list ? ", sharing with " : "", (void *)share_list);
    return (GLXContext)ctx;
}

GLXContext bridgeGlxCreateContextWithConfigSGIX(Display *dpy, GLXFBConfig config, int render_type, GLXContext share_list, bool direct)
{
    return bridgeGlxCreateNewContext(dpy, config, render_type, share_list, direct);
}

// --- GLX 1.3 (Hero of Robots' Ogre): the one config of
// bridgeGlxChooseFBConfig, its windows the X11 bridge's (the SDL window). ---

GLXFBConfig *bridgeGlxGetFBConfigs(Display *dpy, int screen, int *nelements)
{
    return bridgeGlxChooseFBConfig(dpy, screen, NULL, nelements);
}

// The config's attributes: 8-bit RGBA, 24-bit depth, 8-bit stencil, double
// buffered, a window or pbuffer, no caveat (GLX's attribute numbers).
int bridgeGlxGetFBConfigAttrib(Display *dpy, GLXFBConfig config, int attribute, int *value)
{
    int v;

    switch (attribute)
    {
    case 2: // GLX_BUFFER_SIZE
        v = 32;
        break;
    case 5: // GLX_DOUBLEBUFFER
    case 0x8012: // GLX_X_RENDERABLE
    case 0x800b: // GLX_VISUAL_ID
    case 0x8013: // GLX_FBCONFIG_ID
    case 0x8011: // GLX_RENDER_TYPE: GLX_RGBA_BIT
        v = 1;
        break;
    case 8: // GLX_RED_SIZE
    case 9:
    case 10:
    case 11: // GLX_ALPHA_SIZE
    case 13: // GLX_STENCIL_SIZE
        v = 8;
        break;
    case 12: // GLX_DEPTH_SIZE
        v = 24;
        break;
    case 0x20: // GLX_CONFIG_CAVEAT: GLX_NONE
    case 0x23: // GLX_TRANSPARENT_TYPE: GLX_NONE
        v = 0x8000;
        break;
    case 0x22: // GLX_X_VISUAL_TYPE: GLX_TRUE_COLOR
        v = 0x8002;
        break;
    case 0x8010: // GLX_DRAWABLE_TYPE: GLX_WINDOW_BIT | GLX_PBUFFER_BIT
        v = 1 | 4;
        break;
    case 0x8016: // GLX_MAX_PBUFFER_WIDTH, _HEIGHT
    case 0x8017:
        v = 4096;
        break;
    case 0x8018: // GLX_MAX_PBUFFER_PIXELS
        v = 4096 * 4096;
        break;
    default: // levels, aux buffers, accumulation, samples, stereo, sRGB...
        v = 0;
        break;
    }
    if (value)
        *value = v;
    return 0; // Success
}

GLXDrawable bridgeGlxCreateWindow(Display *dpy, GLXFBConfig config, Window win, const int *attrib_list)
{
    return (GLXDrawable)win;
}

void bridgeGlxDestroyWindow(Display *dpy, GLXDrawable window)
{
}

GLXDrawable bridgeGlxCreatePixmap(Display *dpy, GLXFBConfig config, unsigned long pixmap, const int *attrib_list)
{
    return 0;
}

void bridgeGlxDestroyPixmap(Display *dpy, GLXDrawable pixmap)
{
}

GLXDrawable bridgeGlxGetCurrentReadDrawable(void)
{
    return bridgeGlxGetCurrentDrawable();
}

int bridgeGlxQueryContext(Display *dpy, GLXContext ctx, int attribute, int *value)
{
    if (value)
        *value = attribute == 0x8011 ? 0x8014 : attribute == 0x8013 ? 1 : 0; // GLX_RENDER_TYPE: GLX_RGBA_TYPE
    return 0;
}

void bridgeGlxWaitGL(void)
{
}

void bridgeGlxWaitX(void)
{
}

void bridgeGlxCopyContext(Display *dpy, GLXContext source, GLXContext destination, unsigned long mask)
{
    (void)dpy;
    (void)source;
    (void)destination;
    (void)mask;
}

void bridgeGlxSelectEvent(Display *dpy, GLXDrawable draw, unsigned long event_mask)
{
}

void bridgeGlxGetSelectedEvent(Display *dpy, GLXDrawable draw, unsigned long *event_mask)
{
    if (event_mask)
        *event_mask = 0;
}

bool bridgeGlxQueryExtension(Display *dpy, const char *extList)
{
    return true;
}

// ==========================================================================
//   GLU Implementation
// ==========================================================================

void bridgegluPerspective(double fovy, double aspect, double zNear, double zFar)
{
    double f = 1.0 / tan(fovy * M_PI / 360.0);
    double m[16] = {0};
    m[0] = f / aspect;
    m[5] = f;
    m[10] = (zFar + zNear) / (zNear - zFar);
    m[11] = -1.0;
    m[14] = (2.0 * zFar * zNear) / (zNear - zFar);
    glad_glMultMatrixd(m);
}

void bridgegluOrtho2D(double left, double right, double bottom, double top)
{
    glad_glOrtho(left, right, bottom, top, -1.0, 1.0);
}

void bridgegluLookAt(double eyeX, double eyeY, double eyeZ, double centerX, double centerY, double centerZ, double upX, double upY,
                     double upZ)
{
    double f[3] = {centerX - eyeX, centerY - eyeY, centerZ - eyeZ};
    double mag = sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    if (mag > 0)
    {
        f[0] /= mag;
        f[1] /= mag;
        f[2] /= mag;
    }
    double u[3] = {upX, upY, upZ};
    mag = sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
    if (mag > 0)
    {
        u[0] /= mag;
        u[1] /= mag;
        u[2] /= mag;
    }
    double s[3] = {f[1] * u[2] - f[2] * u[1], f[2] * u[0] - f[0] * u[2], f[0] * u[1] - f[1] * u[0]};
    mag = sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
    if (mag > 0)
    {
        s[0] /= mag;
        s[1] /= mag;
        s[2] /= mag;
    }
    u[0] = s[1] * f[2] - s[2] * f[1];
    u[1] = s[2] * f[0] - s[0] * f[2];
    u[2] = s[0] * f[1] - s[1] * f[0];
    double mat[16] = {s[0], u[0], -f[0], 0, s[1], u[1], -f[1], 0, s[2], u[2], -f[2], 0, 0, 0, 0, 1};
    glad_glMultMatrixd(mat);
    glad_glTranslated(-eyeX, -eyeY, -eyeZ);
}

char glubuffer[64];
const unsigned char *bridgegluErrorString(unsigned int error)
{
    switch (error)
    {
        case GLU_INVALID_ENUM:
            return (const GLubyte *)"GLU_INVALID_ENUM";
        case GLU_INVALID_VALUE:
            return (const GLubyte *)"GLU_INVALID_VALUE";
        case GLU_OUT_OF_MEMORY:
            return (const GLubyte *)"GLU_OUT_OF_MEMORY";
        default:
            sprintf(glubuffer, "Unknown GLU error: %d", error);
            return (const GLubyte *)glubuffer;
    }
}

// ELF callers use cdecl; glu32.dll exports the Windows stdcall ABI.
// Keep the adapter here so hit-test rays use the real projection matrices.
typedef int (WINAPI *GluProjectProc)(double, double, double, const double *, const double *, const int *, double *, double *, double *);
static GluProjectProc gluProjectProc(const char *name)
{
    static HMODULE module;
    if (!module)
        module = LoadLibraryA("glu32.dll");
    return module ? (GluProjectProc)(void (*)(void))GetProcAddress(module, name) : NULL;
}

int bridgegluProject(double objX, double objY, double objZ, const double *model, const double *proj, const int *view, double* winX, double* winY, double* winZ)
{
    static GluProjectProc project;
    if (!project)
        project = gluProjectProc("gluProject");
    return project ? project(objX, objY, objZ, model, proj, view, winX, winY, winZ) : GL_FALSE;
}
int bridgegluUnProject(double winX, double winY, double winZ, const double *model, const double *proj, const int *view, double* objX, double* objY, double* objZ)
{
    static GluProjectProc unproject;
    if (!unproject)
        unproject = gluProjectProc("gluUnProject");
    return unproject ? unproject(winX, winY, winZ, model, proj, view, objX, objY, objZ) : GL_FALSE;
}

#endif

#ifdef _WIN32
// LL_SHOT=<dir>: the current GL window's back buffer, as about to be shown,
// saved as <dir>/shot_NNNN.ppm every LL_SHOT_PERIOD seconds (4; first after
// LL_SHOT_FROM): the frame on a remote machine without a desktop capture.
// Called before each swap (here, and at the SDL 1.2 games' own swap).
void llShotFrame(void)
{
    typedef void(WINAPI * GetIntegervFn)(GLenum, GLint *);
    typedef void(WINAPI * ReadPixelsFn)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);
    typedef void(WINAPI * EnumFn)(GLenum);
    typedef void(WINAPI * PixelStoreiFn)(GLenum, GLint);
    typedef GLenum(WINAPI * GetErrorFn)(void);
    typedef void(APIENTRY * BindFramebufferFn)(GLenum, GLuint);
    static const char *dir;
    static int checked, count;
    static ULONGLONG next;
    static GetIntegervFn getIntegerv;
    static ReadPixelsFn readPixels;
    static EnumFn readBuffer;
    static PixelStoreiFn pixelStorei;
    static GetErrorFn getError;
    static HDC(WINAPI * currentDc)(void);
    static PROC(WINAPI * getProc)(LPCSTR);
    RECT rect;

    if (!checked)
    {
        HMODULE gl = GetModuleHandleA("opengl32.dll");
        checked = 1;
        dir = getenv("LL_SHOT");
        next = GetTickCount64() + (ULONGLONG)(1000 * (getenv("LL_SHOT_FROM") ? atof(getenv("LL_SHOT_FROM")) : 4));
        if (gl)
        {
            getIntegerv = (GetIntegervFn)(void *)GetProcAddress(gl, "glGetIntegerv");
            readPixels = (ReadPixelsFn)(void *)GetProcAddress(gl, "glReadPixels");
            readBuffer = (EnumFn)(void *)GetProcAddress(gl, "glReadBuffer");
            pixelStorei = (PixelStoreiFn)(void *)GetProcAddress(gl, "glPixelStorei");
            getError = (GetErrorFn)(void *)GetProcAddress(gl, "glGetError");
            currentDc = (HDC(WINAPI *)(void))(void *)GetProcAddress(gl, "wglGetCurrentDC");
            getProc = (PROC(WINAPI *)(LPCSTR))(void *)GetProcAddress(gl, "wglGetProcAddress");
        }
    }
    if (!dir || GetTickCount64() < next || !readPixels || !currentDc || !getIntegerv)
        return;
    next = GetTickCount64() + (ULONGLONG)(1000 * (getenv("LL_SHOT_PERIOD") ? atof(getenv("LL_SHOT_PERIOD")) : 4));
    HWND hwnd = currentDc() ? WindowFromDC(currentDc()) : NULL;
    if (!hwnd || !GetClientRect(hwnd, &rect))
        return;
    int width = rect.right - rect.left, height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0)
        return;
    unsigned char *pixels = malloc((size_t)width * height * 3);
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\shot_%04d.ppm", dir, count++);
    FILE *f = pixels ? fopen(path, "wb") : NULL;
    if (f)
    {
        BindFramebufferFn bind = getProc ? (BindFramebufferFn)(void *)getProc("glBindFramebufferEXT") : NULL;
        GLint readFbo = 0, pack = 4, readMode = GL_BACK;
        getIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFbo);
        getIntegerv(GL_PACK_ALIGNMENT, &pack);
        getIntegerv(GL_READ_BUFFER, &readMode);
        if (readFbo && bind)
            bind(GL_READ_FRAMEBUFFER, 0);
        readBuffer(GL_BACK);
        pixelStorei(GL_PACK_ALIGNMENT, 1);
        readPixels(0, 0, width, height, GL_RGB, GL_UNSIGNED_BYTE, pixels);
        pixelStorei(GL_PACK_ALIGNMENT, pack);
        if (readFbo && bind)
            bind(GL_READ_FRAMEBUFFER, readFbo);
        readBuffer(readMode);
        fprintf(f, "P6\n%d %d\n255\n", width, height);
        for (int y = height - 1; y >= 0; y--)
            fwrite(pixels + (size_t)y * width * 3, 1, (size_t)width * 3, f);
        fclose(f);
        log_info("LL_SHOT: %s (%dx%d, GL error %#x)", path, width, height, getError ? getError() : 0);
    }
    free(pixels);
}
#endif

void bridgeGlxSwapBuffers(Display *dpy, GLXDrawable drawable)
{
    EmulatorConfig *config = getConfig();
    // A game drawing at a size of its own (Police Trainer 2's 640x480, in
    // the window's bottom left corner) gets its border once its frame is
    // scaled into the window, around the picture: drawn before, at the
    // window's size, it fell partly outside the frame and covered the rest.
    bool ownSize = blitWidth != config->width || blitHeight != config->height;

#ifdef _WIN32
    // If drawable is pbuffer, we do not swap.
    if (pbufferIsPbuffer(drawable))
        return;
    // An IGS game's loading screen (a frame after each step): shown 15
    // times a second at most, the frames between not presented (Hero of
    // Robots' loading took 37 s on Windows, each presented frame ~5 ms)
    if (isIgsGame() && igsLoading())
    {
        static LARGE_INTEGER frequency, last;
        LARGE_INTEGER now;
        if (!frequency.QuadPart)
            QueryPerformanceFrequency(&frequency);
        QueryPerformanceCounter(&now);
        if (last.QuadPart && (now.QuadPart - last.QuadPart) * 15 < frequency.QuadPart)
            return;
        last = now;
    }
    // IGS's Ogre games: their frame stretched to the window, their card
    // binder (see igs/igs.c), as on Linux at the game's own swap.
    if (isIgsGame())
        igsBeforeSwap();
    // IT's (Orange County Choppers Pinball): its frame turned upright into
    // the portrait window.
    itechBeforeSwap();
    // The windowX11 games (the Namco ES1's, with their own X window) draw
    // into the loader's frame: scaled into the window here (a no-op for
    // the other games).
    namcoEs1BeforeSwap(dpy, drawable);
#endif

    if (config->borderEnabled && !ownSize)
        drawGameBorder(renderWidth ? renderWidth : config->width, renderHeight ? renderHeight : config->height,
                       config->whiteBorderPercentage, config->blackBorderPercentage);

    if (p1CrossHairInitialized || p2CrossHairInitialized)
        renderCrosshairs();

    blitStretch();
    if (config->borderEnabled && ownSize)
    {
        GLint scissorBox[4];
        GLboolean scissor = glad_glIsEnabled(GL_SCISSOR_TEST);
        glad_glGetIntegerv(GL_SCISSOR_BOX, scissorBox);
        drawGameBorderAt(dest.X, dest.Y, dest.W, dest.H, config->whiteBorderPercentage, config->blackBorderPercentage);
        glad_glScissor(scissorBox[0], scissorBox[1], scissorBox[2], scissorBox[3]);
        if (scissor)
            glad_glEnable(GL_SCISSOR_TEST);
    }
    overlayInit();
    overlayRender();

    pollEvents();

#ifdef _WIN32
    llShotFrame();
#endif
    SDL_GL_SwapWindow(getSDLWindow());

    /* Runs after the swap so the buffers it clears are the ones the new size got. */
    refreshResizedDrawable();

    // (not over an IGS game's loading screen: a frame after each step, the
    // loading a minute long at 60 of them a second)
    if (config->fpsLimiter && !(isIgsGame() && igsLoading()))
        frameTiming();

    static double localFps = 0.0;
    static char windowTitle[256] = {0};
    localFps = calculateFps();
    sprintf(windowTitle, "%s - FPS: %.2f", getGameName(), localFps);
    // (by the window's thread only: see sdlOnWindowThread)
    if (sdlOnWindowThread())
        SDL_SetWindowTitle(getSDLWindow(), windowTitle);
    fpsOverlayUpdateFps(localFps);

    if (gId == QUIZ_AXA_SBMS || gId == QUIZ_AXA_SBUR_LIVE)
        eloTouchHolding();
}

int bridgeGlxGetVideoSyncSGI(unsigned int *count)
{
    static unsigned int frameCount = 0;
    *count = (frameCount++) / 2;
    return 0;
}

int bridgeGlxGetRefreshRateSGI(unsigned int *rate)
{
    *rate = 60;
    return 0;
}

int bridgeGlxSwapIntervalSGI(int interval)
{
    return 0;
}

#ifdef __linux__

extern Display *x11Display;

void glXSwapBuffers(Display *dpy, GLXDrawable drawable)
{
    if (!getSDLWindow())
    {
        // windowX11 games (e.g. Namco ES1 with their own X window) manage their
        // own GLX context and swap; pass straight through to the real GLX.
        void (*_glXSwapBuffers)(Display *, GLXDrawable) = dlsym(RTLD_NEXT, "glXSwapBuffers");
        namcoEs1BeforeSwap(dpy, drawable);
        igsBeforeSwap();
        itechBeforeSwap();
        if (_glXSwapBuffers)
            _glXSwapBuffers(dpy, drawable);
        return;
    }
    bridgeGlxSwapBuffers(dpy, drawable);
}

// A visual of the cabinet's NVIDIA driver (WMMT4: 4 aux buffers, 16-bit
// accumulation buffers, 4x multisampling) that Mesa does not offer: without
// one the game makes no context and draws nothing. Asked again without the
// aux and accumulation buffers, then without multisampling.
XVisualInfo *glXChooseVisual(Display *dpy, int screen, int *attribList)
{
    XVisualInfo *(*_glXChooseVisual)(Display *, int, int *) = dlsym(RTLD_NEXT, "glXChooseVisual");
    XVisualInfo *visual = _glXChooseVisual(dpy, screen, attribList);
    int reduced[128];

    for (int pass = 0; !visual && attribList && pass < 2; pass++)
    {
        int n = 0;
        for (int i = 0; attribList[i] != None && n < 126; i++)
        {
            int name = attribList[i];
            // Booleans: no value follows.
            int boolean = name == GLX_USE_GL || name == GLX_RGBA || name == GLX_DOUBLEBUFFER || name == GLX_STEREO;
            int drop = name == GLX_AUX_BUFFERS || (name >= GLX_ACCUM_RED_SIZE && name <= GLX_ACCUM_ALPHA_SIZE) ||
                       (pass == 1 && (name == GLX_SAMPLE_BUFFERS || name == GLX_SAMPLES));
            if (!drop)
            {
                reduced[n++] = name;
                if (!boolean)
                    reduced[n++] = attribList[i + 1];
            }
            if (!boolean)
                i++;
        }
        reduced[n] = None;
        visual = _glXChooseVisual(dpy, screen, reduced);
        if (visual)
            log_warn("glXChooseVisual: no such visual here; using one without aux/accumulation buffers%s",
                     pass == 1 ? " nor multisampling" : "");
    }
    return visual;
}

GLXContext glXCreateContext(Display *dpy, XVisualInfo *vis, GLXContext shareList, int direct)
{
    GLXContext (*_glXCreateContext)(Display *dpy, XVisualInfo *vis, GLXContext shareList, int direct) =
        dlsym(RTLD_NEXT, "glXCreateContext");

    GLXContext ctx = NULL;
    static int ctxCnt = 0;
    if (ctxCnt == 0)
        ctx = (GLXContext)getSDLContext();
    if (!ctx)
        // No SDL-managed context: windowX11 games create their own X window and
        // GLX context, so use the real GLX implementation instead.
        ctx = _glXCreateContext(dpy, vis, shareList, direct);

    ctxCnt++;
    return ctx;
}

// windowX11 games manage their own window and context: the loader's GL
// wrappers (glEnable, glBindTexture, ...) call through glad's entry points,
// which need loading once the game's context is current (normally done after
// the SDL window).
static void ownContextCurrent(void)
{
    static int glLoaded;
    // (an SDL window of the loader's loads them with it; a Unity player's
    // own window and context need them all the same)
    if (glLoaded || (getSDLWindow() && glad_glGetString))
        return;
    GLADloadfunc getProcAddress = (GLADloadfunc)dlsym(RTLD_DEFAULT, "glXGetProcAddressARB");
    static int failures;
    if (getProcAddress && gladLoadGL(getProcAddress))
        glLoaded = 1;
    else if (failures++ == 3)
        log_error("windowX11: cannot load the GL entry points");
}

int glXMakeCurrent(Display *dpy, GLXDrawable drawable, GLXContext ctx)
{
    int (*_glXMakeCurrent)(Display *, GLXDrawable, GLXContext) =
        dlsym(RTLD_NEXT, "glXMakeCurrent");
    int result = _glXMakeCurrent(dpy, drawable, ctx);

    if (result && ctx) // (not a release: a Unity player's first)
        ownContextCurrent();
    return result;
}

// The GLX 1.3 way (Tank! Tank! Tank!).
Bool glXMakeContextCurrent(Display *dpy, GLXDrawable draw, GLXDrawable read, GLXContext ctx)
{
    Bool (*_glXMakeContextCurrent)(Display *, GLXDrawable, GLXDrawable, GLXContext) =
        dlsym(RTLD_NEXT, "glXMakeContextCurrent");
    Bool result = _glXMakeContextCurrent(dpy, draw, read, ctx);

    if (result)
        ownContextCurrent();
    return result;
}

GLXFBConfig *glXChooseFBConfig(Display *dpy, int screen, const int *attrib_list, int *nelements)
{
    GLXFBConfig *(*_glXChooseFBConfig)(Display *dpy, int screen, const int *attrib_list, int *nelements) =
        dlsym(RTLD_NEXT, "glXChooseFBConfig");

    char *__GLX_VENDOR_LIBRARY_NAME = getenv("__GLX_VENDOR_LIBRARY_NAME");
    char *__NV_PRIME_RENDER_OFFLOAD = getenv("__NV_PRIME_RENDER_OFFLOAD");
    if (__GLX_VENDOR_LIBRARY_NAME == NULL)
        __GLX_VENDOR_LIBRARY_NAME = " ";
    if (__NV_PRIME_RENDER_OFFLOAD == NULL)
        __NV_PRIME_RENDER_OFFLOAD = " ";

    if (gGrp == GROUP_HOD4 || gGrp == GROUP_HOD4_SP || gId == THE_HOUSE_OF_THE_DEAD_EX_SBRC || gId == TOO_SPICY_SBMV ||
        gId == QUIZ_AXA_SBMS || gId == QUIZ_AXA_SBUR_LIVE)
    {
        if (strcmp(__GLX_VENDOR_LIBRARY_NAME, "nvidia") == 0 && strcmp(__NV_PRIME_RENDER_OFFLOAD, "1") == 0)
        {
            for (int i = 0; attrib_list[i] != None; i += 2)
            {
                if (attrib_list[i] == GLX_DOUBLEBUFFER || attrib_list[i] == GLX_DRAWABLE_TYPE)
                {
                    int *ptr = (int *)&attrib_list[i + 1];
                    patchMemoryFromString((size_t)ptr, "01");
                }
            }
        }
    }
    return _glXChooseFBConfig(dpy, screen, attrib_list, nelements);
}

GLXPbuffer glXCreateGLXPbufferSGIX(Display *dpy, GLXFBConfigSGIX config, unsigned int width, unsigned int height, int *attrib_list)
{
    int pbufferAttribs[] = {
        GLX_PBUFFER_WIDTH, width, GLX_PBUFFER_HEIGHT, height, GLX_PRESERVED_CONTENTS, true, GLX_LARGEST_PBUFFER, true, None};
    return glXCreatePbuffer(dpy, config, pbufferAttribs);
}

void glXDestroyGLXPbufferSGIX(Display *dpy, GLXPbufferSGIX pbuf)
{
    glXDestroyPbuffer(dpy, pbuf);
}

GLXFBConfigSGIX *glXChooseFBConfigSGIX(Display *dpy, int screen, int *attrib_list, int *nelements)
{
    char *__GLX_VENDOR_LIBRARY_NAME = getenv("__GLX_VENDOR_LIBRARY_NAME");
    char *__NV_PRIME_RENDER_OFFLOAD = getenv("__NV_PRIME_RENDER_OFFLOAD");
    if (__GLX_VENDOR_LIBRARY_NAME == NULL)
        __GLX_VENDOR_LIBRARY_NAME = " ";
    if (__NV_PRIME_RENDER_OFFLOAD == NULL)
        __NV_PRIME_RENDER_OFFLOAD = " ";

    if (gGrp == GROUP_ID4_EXP || gGrp == GROUP_ID4_JAP)
    {
        if (strcmp(__GLX_VENDOR_LIBRARY_NAME, "nvidia") == 0 && strcmp(__NV_PRIME_RENDER_OFFLOAD, "1") == 0)
        {
            for (int i = 0; attrib_list[i] != None; i += 2)
            {
                if (attrib_list[i] == GLX_DOUBLEBUFFER)
                {
                    int *ptr = (int *)&attrib_list[i + 1];
                    patchMemoryFromString((size_t)ptr, "01");
                }
            }
        }
    }
    return glXChooseFBConfig(dpy, screen, attrib_list, nelements);
}

int glXGetFBConfigAttribSGIX(Display *dpy, GLXFBConfigSGIX config, int attribute, int *value)
{
    return glXGetFBConfigAttrib(dpy, config, attribute, value);
}

GLXContext glXCreateContextWithConfigSGIX(Display *dpy, GLXFBConfigSGIX config, int render_type, GLXContext share_list, Bool direct)
{
    return glXCreateNewContext(dpy, config, render_type, share_list, direct);
}

Display *glXGetCurrentDisplay(void)
{
    if (!getSDLWindow())
    {
        Display *(*real)(void) = dlsym(RTLD_NEXT, "glXGetCurrentDisplay");
        return real ? real() : NULL;
    }
    return x11Display;
}

int glXGetVideoSyncSGI(unsigned int *count)
{
    return bridgeGlxGetVideoSyncSGI(count);
}

int glXGetRefreshRateSGI(unsigned int *rate)
{
    return bridgeGlxGetRefreshRateSGI(rate);
}

int glXSwapIntervalSGI(int interval)
{
    return bridgeGlxSwapIntervalSGI(interval);
}

#endif

/*
#ifdef __cplusplus
extern "C"
{
#endif

    // GLX & GLU Wrappers
    XVisualInfo *glXChooseVisual(Display *dpy, int screen, int *attribList)
    {
        return bridgeGlxChooseVisual(dpy, screen, attribList);
    }

    GLXContext glXCreateContext(Display *dpy, XVisualInfo *vis, GLXContext shareList, bool direct)
    {
        return bridgeGlxCreateContext(dpy, vis, shareList, direct);
    }

    void glXDestroyContext(Display *dpy, GLXContext ctx)
    {
        bridgeGlxDestroyContext(dpy, ctx);
    }

    bool glXMakeContextCurrent(Display *dpy, GLXDrawable drawable, GLXDrawable read, GLXContext ctx)
    {
        return bridgeGlxMakeContextCurrent(dpy, drawable, read, ctx);
    }

    bool glXMakeCurrent(Display *dpy, GLXDrawable drawable, GLXContext ctx)
    {
        return bridgeGlxMakeCurrent(dpy, drawable, ctx);
    }

    void glXSwapBuffers(Display *dpy, GLXDrawable drawable)
    {
        // (The Namco ES1 frame is scaled in bridgeGlxSwapBuffers.)
        bridgeGlxSwapBuffers(dpy, drawable);
    }

    int glXSwapInterval(int interval)
    {
        return bridgeGlxSwapInterval(interval);
    }

    bool glXQueryVersion(Display *dpy, int *major, int *minor)
    {
        return bridgeGlxQueryVersion(dpy, major, minor);
    }

    void *glXGetProcAddress(const char *procName)
    {
        return bridgeGlxGetProcAddress(procName);
    }

    const char *glXQueryExtensionsString(Display *dpy, int screen)
    {
        return bridgeGlxQueryExtensionsString(dpy, screen);
    }

    const char *glXQueryServerString(Display *dpy, int screen, int name)
    {
        return bridgeGlxQueryServerString(dpy, screen, name);
    }

    const char *glXGetClientString(Display *dpy, int name)
    {
        return bridgeGlxGetClientString(dpy, name);
    }

    Display *glXGetCurrentDisplay()
    {
        return bridgeGlxGetCurrentDisplay();
    }

    GLXContext glXGetCurrentContext()
    {
        return bridgeGlxGetCurrentContext();
    }

    GLXDrawable glXGetCurrentDrawable()
    {
        return bridgeGlxGetCurrentDrawable();
    }

    int glXIsDirect(Display *dpy, GLXContext ctx)
    {
        return bridgeGlxIsDirect(dpy, ctx);
    }

    int glXGetConfig(Display *dpy, XVisualInfo *vis, int attrib, int *value)
    {
        return bridgeGlxGetConfig(dpy, vis, attrib, value);
    }

    GLXFBConfig *glXChooseFBConfig(Display *dpy, int screen, int *attrib_list, int *nelements)
    {
        return bridgeGlxChooseFBConfig(dpy, screen, attrib_list, nelements);
    }

    GLXFBConfig *glXChooseFBConfigSGIX(Display *dpy, int screen, int *attrib_list, int *nelements)
    {
        return bridgeGlxChooseFBConfigSGIX(dpy, screen, attrib_list, nelements);
    }

    int glXGetFBConfigAttribSGIX(Display *dpy, GLXFBConfig config, int attribute, int *value)
    {
        return bridgeGlxGetFBConfigAttribSGIX(dpy, config, attribute, value);
    }

    XVisualInfo *glXGetVisualFromFBConfig(Display *dpy, GLXFBConfig config)
    {
        return bridgeGlxGetVisualFromFBConfig(dpy, config);
    }

    GLXPbuffer glXCreatePbuffer(Display *dpy, GLXFBConfig config, const int *attrib_list)
    {
        return bridgeGlxCreatePbuffer(dpy, config, attrib_list);
    }

    void glXDestroyPbuffer(Display *dpy, GLXPbuffer pbuf)
    {
        bridgeGlxDestroyPbuffer(dpy, pbuf);
    }

    void glXDestroyGLXPbufferSGIX(Display *dpy, GLXPbuffer pbuf)
    {
        bridgeGlxDestroyGLXPbufferSGIX(dpy, pbuf);
    }

    GLXPbuffer glXCreateGLXPbufferSGIX(Display *dpy, GLXFBConfig config, int width, int height, int *attrib_list)
    {
        return bridgeGlxCreateGLXPbufferSGIX(dpy, config, width, height, attrib_list);
    }

    GLXContext glXCreateNewContext(Display *dpy, GLXFBConfig config, int render_type, GLXContext share_list, bool direct)
    {
        return bridgeGlxCreateNewContext(dpy, config, render_type, share_list, direct);
    }

    GLXContext glXCreateContextWithConfigSGIX(Display *dpy, GLXFBConfig config, int render_type, GLXContext share_list, bool direct)
    {
        return bridgeGlxCreateContextWithConfigSGIX(dpy, config, render_type, share_list, direct);
    }

    bool glXQueryExtension(Display *dpy, const char *extList)
    {
        return bridgeGlxQueryExtension(dpy, extList);
    }

#ifdef __linux__
    void gluPerspective(double fovy, double aspect, double zNear, double zFar)
    {
        bridgegluPerspective(fovy, aspect, zNear, zFar);
    }

    void gluOrtho2D(double left, double right, double bottom, double top)
    {
        bridgegluOrtho2D(left, right, bottom, top);
    }

    void gluLookAt(double eyeX, double eyeY, double eyeZ, double centerX, double centerY, double centerZ, double upX, double upY,
                   double upZ)
    {
        bridgegluLookAt(eyeX, eyeY, eyeZ, centerX, centerY, centerZ, upX, upY, upZ);
    }

    const GLubyte *gluErrorString(unsigned int error)
    {
        return bridgegluErrorString(error);
    }
#endif

#ifdef __cplusplus
}
#endif
*/
