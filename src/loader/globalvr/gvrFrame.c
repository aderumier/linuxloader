// The picture of a Global VR game drawing at a fixed size (frameWidth x
// frameHeight) in the loader's window, which is [Display]'s size: Puck Off
// sets a 640x480 viewport once, as on its cabinet, whose X server ran at
// the monitor's resolution, and its frame was left in the window's bottom
// left corner. The window scaling (graphics/frameScale.h) draws it into an
// offscreen frame and fits that to the window at each swap, letterboxed
// with KEEP_ASPECT_RATIO.
//
// The game's own GL imports the scaling redirects go to its wrappers, and
// its glXSwapBuffers to gvrSwapBuffers. Hooked before the stack-aligning
// stubs (namcoEs1AlignImports) are put in front of the imports: the game's
// calls reach these through them, on an aligned stack.

#ifdef _WIN32
#include <glad/gl.h>
#include "../graphics/glxBridge.h"
#else
#include <GL/glx.h>
#endif
#include <SDL3/SDL_video.h>
#include <stdio.h>
#include <string.h>

#include "gvr.h"
#include "../common/importHook.h"
#include "../config/config.h"
#include "../graphics/frameScale.h"
#include "../graphics/sdlCalls.h"
#include "../log/log.h"

static void gvrSwapBuffers(Display *display, GLXDrawable drawable)
{
    EmulatorConfig *config = getConfig();
    int width = 0, height = 0;

    if (getSDLWindow() && SDL_GetWindowSizeInPixels(getSDLWindow(), &width, &height) && width > 0 && height > 0)
        frameScalePresent(0, 0, width, height, config->borderEnabled, config->whiteBorderPercentage,
                          config->blackBorderPercentage);
    // The loader's own, the Lindbergh path's swap.
#ifdef _WIN32
    bridgeGlxSwapBuffers(display, drawable);
#else
    glXSwapBuffers(display, drawable);
#endif
}

#ifdef _WIN32
// GLEW 1.3 (libGLEW.so.1.3, the loader's own on Linux:
// extraLibs/globalvr/libglew): the entry points are the game's variables
// (copy relocations), filled here with the GLX bridge's (cdecl, as a Linux
// caller wants them).
void *bridgeFindNativeSymbol(const char *symbolName);
void *loaderBridgedSymbol(const char *name);

static int glewHasExtension(const char *extensions, const char *name)
{
    size_t n = strlen(name);
    for (const char *p = extensions; p && (p = strstr(p, name)); p += n)
        if ((p == extensions || p[-1] == ' ') && (p[n] == ' ' || p[n] == '\0'))
            return 1;
    return 0;
}

__attribute__((force_align_arg_pointer)) static unsigned int gameGlewInit(void)
{
    static const char *const procs[] = {
        "ActiveTextureARB",       "AttachObjectARB",          "BindAttribLocationARB",       "ClientActiveTextureARB",
        "ColorTableEXT",          "CompileShaderARB",         "CreateProgramObjectARB",      "CreateShaderObjectARB",
        "DeleteObjectARB",        "DisableVertexAttribArrayARB", "EnableVertexAttribArrayARB", "GetAttribLocationARB",
        "GetInfoLogARB",          "GetObjectParameterivARB",  "GetUniformLocationARB",       "LinkProgramARB",
        "LockArraysEXT",          "MultiTexCoord2fv",         "ShaderSourceARB",             "UniformMatrix4fvARB",
        "UnlockArraysEXT",        "UseProgramObjectARB",      "ValidateProgramARB",          "VertexAttrib1sARB",
        "VertexAttrib3fvARB",     "VertexAttrib4fvARB",       "VertexAttrib4ivARB",          "VertexAttribPointerARB"};
    void *(*getProcAddress)(const char *) = (void *(*)(const char *))loaderBridgedSymbol("glXGetProcAddressARB");
    char name[64];

    if (!getProcAddress || !glad_glGetString)
        return 1; // GLEW_ERROR_NO_GL_VERSION
    for (size_t i = 0; i < sizeof(procs) / sizeof(procs[0]); i++)
    {
        void **slot;
        snprintf(name, sizeof(name), "__glew%s", procs[i]);
        if ((slot = bridgeFindNativeSymbol(name)))
        {
            snprintf(name, sizeof(name), "gl%s", procs[i]);
            *slot = getProcAddress(name);
        }
    }
    unsigned char *vertexShader = bridgeFindNativeSymbol("__GLEW_ARB_vertex_shader");
    if (vertexShader)
        *vertexShader = (unsigned char)glewHasExtension((const char *)glad_glGetString(GL_EXTENSIONS), "GL_ARB_vertex_shader");
    return 0; // GLEW_OK
}
#endif



void gvrFrameInstall(const GvrGame *game)
{
    static const char *const redirected[] = {"glViewport", "glDrawBuffer", "glReadBuffer", "glGetIntegerv"};

#ifdef _WIN32
    // (the driver's entry points: the game-facing glXGetProcAddressARB
    // hands out the loader's wrappers, which call the table it loads)
    extern GLADapiproc gladGlLoader(const char *);
    frameScaleInit((void *(*)(const char *))gladGlLoader, getConfig()->keepAspectRatio);
#else
    frameScaleInit((void *(*)(const char *))glXGetProcAddressARB, getConfig()->keepAspectRatio);
#endif
    frameScaleSetFrame(game->frameWidth, game->frameHeight, NULL);
    for (size_t i = 0; i < sizeof(redirected) / sizeof(redirected[0]); i++)
    {
        void *wrapper = frameScaleWrapper(redirected[i]);
        if (wrapper)
            hookExecutableImport(redirected[i], wrapper);
    }
#ifdef _WIN32
    hookExecutableImport("glewInit", (void *)gameGlewInit);
#endif
    if (!hookExecutableImport("glXSwapBuffers", (void *)gvrSwapBuffers))
        log_warn("Global VR: no glXSwapBuffers import, the picture is not scaled to the window");
    printf("Global VR: the game drawn at %dx%d, fitted to the window\n", game->frameWidth, game->frameHeight);
}
