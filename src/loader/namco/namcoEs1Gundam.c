// Mobile Suit Gundam: Bonds of the Battlefield (Namco ES1): what only it
// needs. Its network check resolves the shop's content router by name
// (tenporouter.loc, from the router's own DNS): the router of its eth0
// network here (see namcoEs1Games.c). Its sockets are bound to its eth0
// address, which the host does not have (EADDRNOTAVAIL): bound to any address
// instead, reusable (it binds each port on the broadcast address too).
//
// GKE_SHOT=<directory> (debugging): its frames saved there as PPM, one every
// GKE_SHOT_PERIOD milliseconds (default 500), the first 600.

#include <math.h>
#ifdef _WIN32
#include "namcoWin.h"
#else
#include <dlfcn.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <sys/mman.h>
#include <sys/socket.h>
#endif
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <SDL3/SDL_gamepad.h>
#ifdef _WIN32
#include <glad/gl.h>
#include "namcoWinX11.h"
#else
#include <GL/gl.h>
#include <GL/glx.h>
#include <X11/Xutil.h>
#endif

#include "namcoEs1Game.h"
#include "namcoEs1Card.h"
#include "namcoEs1GundamServer.h"
#include "../common/desktopInput.h"
#include "../config/config.h"
#include "../common/importHook.h"
#include "../../minhook/include/MinHook.h"

#define CABINET_ADDRESS "192.168.92.11"
// Where its sockets bound to the broadcast address are (see gameBind, gameSendto).
#define BROADCAST_LOOPBACK "127.0.0.2"

static struct hostent *(*realGethostbyname)(const char *name);
static int (*realBind)(int fd, const struct sockaddr *address, socklen_t length);
static int (*realConnect)(int fd, const struct sockaddr *address, socklen_t length);
static ssize_t (*realSendto)(int fd, const void *buf, size_t n, int flags, const struct sockaddr *to, socklen_t length);
static ssize_t (*realRecvfrom)(int fd, void *buf, size_t n, int flags, struct sockaddr *from, socklen_t *length);
static int (*realAccept)(int fd, struct sockaddr *address, socklen_t *length);
static int (*realGetsockname)(int fd, struct sockaddr *address, socklen_t *length);
static void (*realSwapBuffers)(Display *dpy, GLXDrawable drawable);
static const char *shotDir;
static long shotPeriod = 500;

__attribute__((force_align_arg_pointer)) static struct hostent *gameGethostbyname(const char *name)
{
    return realGethostbyname(name && !strcmp(name, "tenporouter.loc") ? "192.168.92.1" : name);
}

__attribute__((force_align_arg_pointer)) static int gameBind(int fd, const struct sockaddr *address, socklen_t length)
{
    if (address && address->sa_family == AF_INET && length >= (socklen_t)sizeof(struct sockaddr_in))
    {
        struct sockaddr_in local = *(const struct sockaddr_in *)address;
        int on = 1;
        if (local.sin_addr.s_addr == inet_addr(CABINET_ADDRESS))
            local.sin_addr.s_addr = htonl(INADDR_ANY);
        else if (local.sin_addr.s_addr == INADDR_BROADCAST) // its broadcasts' receiver
            local.sin_addr.s_addr = inet_addr(BROADCAST_LOOPBACK);
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&on, sizeof(on));
        return realBind(fd, (struct sockaddr *)&local, sizeof(local));
    }
    return realBind(fd, address, length);
}

// Its own address (its servers, the relay server's) is this machine's: sent
// to the loopback; what comes from this machine (the loopback, the host's
// addresses) comes from its address. Its broadcasts (how the PODs and the
// local server find each other) stay on this machine: a host does not always
// deliver its own, and the shop's LAN is not there. They go to its sockets
// bound to the broadcast address (on BROADCAST_LOOPBACK here) and to its
// sockets bound to any address, as a broadcast would.
static int hostAddress(in_addr_t address)
{
    static in_addr_t own[16];
    static int count = -1;
    if (count < 0)
    {
        struct ifaddrs *list, *i;
        count = 0;
        if (getifaddrs(&list) == 0)
        {
            for (i = list; i && count < 16; i = i->ifa_next)
                if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET)
                    own[count++] = ((struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr;
            freeifaddrs(list);
        }
    }
    if ((ntohl(address) >> 24) == 127)
        return 1;
    for (int i = 0; i < count; i++)
        if (own[i] == address)
            return 1;
    return 0;
}

static const struct sockaddr *toHost(const struct sockaddr *address, socklen_t length, struct sockaddr_in *buf)
{
    in_addr_t to = address && address->sa_family == AF_INET && length >= (socklen_t)sizeof(struct sockaddr_in)
                       ? ((const struct sockaddr_in *)address)->sin_addr.s_addr
                       : 0;
    if (to && to == inet_addr(CABINET_ADDRESS))
    {
        *buf = *(const struct sockaddr_in *)address;
        buf->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        return (struct sockaddr *)buf;
    }
    return address;
}

static void fromHost(struct sockaddr *address, const socklen_t *length)
{
    if (address && length && *length >= (socklen_t)sizeof(struct sockaddr_in) && address->sa_family == AF_INET &&
        hostAddress(((struct sockaddr_in *)address)->sin_addr.s_addr))
        ((struct sockaddr_in *)address)->sin_addr.s_addr = inet_addr(CABINET_ADDRESS);
}

__attribute__((force_align_arg_pointer)) static int gameConnect(int fd, const struct sockaddr *address,
                                                                socklen_t length)
{
    struct sockaddr_in buf;
    // Its online servers but the HTTP(S) ones (matching, accepter): the
    // loader's (namcoEs1GundamServer.c).
    if (address && address->sa_family == AF_INET && length >= (socklen_t)sizeof(struct sockaddr_in) &&
        ((const struct sockaddr_in *)address)->sin_addr.s_addr == inet_addr(NAMCO_ES1_NET_ADDRESS))
    {
        uint16_t port = ntohs(((const struct sockaddr_in *)address)->sin_port);
        // (32637, its "accepter", is its database server: HTTPS)
        if (port != 80 && port != 443 && port != 9002 && port != 10042 && port != 32637)
        {
            uint16_t local = gundamOnlinePort(port);
            if (local)
            {
                buf = *(const struct sockaddr_in *)address;
                buf.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                buf.sin_port = htons(local);
                return realConnect(fd, (struct sockaddr *)&buf, sizeof(buf));
            }
        }
    }
    return realConnect(fd, toHost(address, length, &buf), length);
}

__attribute__((force_align_arg_pointer)) static ssize_t gameSendto(int fd, const void *data, size_t n, int flags,
                                                                   const struct sockaddr *to, socklen_t length)
{
    struct sockaddr_in buf;
    if (to && to->sa_family == AF_INET && length >= (socklen_t)sizeof(struct sockaddr_in) &&
        (((const struct sockaddr_in *)to)->sin_addr.s_addr == INADDR_BROADCAST ||
         ((const struct sockaddr_in *)to)->sin_addr.s_addr == inet_addr("192.168.92.255")))
    {
        buf = *(const struct sockaddr_in *)to;
        buf.sin_addr.s_addr = inet_addr(BROADCAST_LOOPBACK);
        ssize_t r = realSendto(fd, data, n, flags, (struct sockaddr *)&buf, sizeof(buf));
        buf.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        realSendto(fd, data, n, flags, (struct sockaddr *)&buf, sizeof(buf));
        return r;
    }
    return realSendto(fd, data, n, flags, toHost(to, length, &buf), length);
}

__attribute__((force_align_arg_pointer)) static ssize_t gameRecvfrom(int fd, void *data, size_t n, int flags,
                                                                     struct sockaddr *from, socklen_t *length)
{
    ssize_t r = realRecvfrom(fd, data, n, flags, from, length);
    if (r >= 0)
        fromHost(from, length);
    return r;
}

__attribute__((force_align_arg_pointer)) static int gameAccept(int fd, struct sockaddr *address, socklen_t *length)
{
    int r = realAccept(fd, address, length);
    if (r >= 0)
        fromHost(address, length);
    return r;
}

__attribute__((force_align_arg_pointer)) static int gameGetsockname(int fd, struct sockaddr *address,
                                                                    socklen_t *length)
{
    int r = realGetsockname(fd, address, length);
    if (r == 0)
        fromHost(address, length);
    return r;
}

static int currentFbo;
static void (*realBindFramebuffer)(GLenum target, GLuint fbo);
static void (*realBindTexture)(GLenum target, GLuint texture);

// ---------------------------------------------------------------------------
// The dome. The game draws its 3D picture in a framebuffer object as two
// halves side by side, each its camera's (87.5 degrees wide, turned 43.75
// degrees left and right, 739x1358 at (285, 345) and (1024, 345) of a
// 2048x2048 texture), then the window from them through a lookup texture
// (a 1024x1024 LUMINANCE16_ALPHA16 one: for each pixel of the window's
// 1024x768, the halves' texture coordinates it shows; ARB program "TEX
// R0.xw, ..., texture[1]; TEX R0, R0.xwxx, texture[0]"), made for the
// dome's projector. As for Mach Storm (windowsarcadeloader), the lookup gets
// a flat screen map instead: a cylinder, 160 degrees wide (the pixel's
// angle across it follows x), its height as a plane's, the same scale as
// across at its centre for the 4:3 window, the horizon high as on the dome
// (its HUD at the bottom shown); each pixel's direction projected by the
// camera of the half it is in, so the 3D halves join without a bend (the 2D
// panels across the middle are drawn folded there, as on the cabinet).
//
// The 2D screens alone (notices, the test menu) are drawn at (0, 1280),
// 1024x768, of the same texture, and the boot's screens whole in an object
// of their own (1024x768, then reduced in another, last): without the 3D
// halves in a frame, the last object drawn to before the window is copied
// over it at the swap, its aspect kept. GKE_DOME=1 keeps the cabinet's
// warped picture.

#define MAP_SIZE 1024
static int flatten = 1;
static GLuint lookupTexture;
static uint16_t *flatMap;
static void (*realTexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
static void (*realTexSubImage2D)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *);

static void makeFlatMap(void)
{
    const double halfWide = 87.5 * M_PI / 180, across = 80 * M_PI / 180;
    const double tanHalf = tan(halfWide / 2), tanHigh = tanHalf * 1358 / 739;
    const double height = 0.75 * across; // a plane's height at the cylinder's 4:3 scale
    const int horizon = 320;              // the window's row of the horizon (the cabinet's 314)

    flatMap = calloc((size_t)MAP_SIZE * MAP_SIZE * 2, sizeof(uint16_t));
    for (int y = 0; y < 768; y++) // row 0 at the top of the window
        for (int x = 0; x < 1024; x++)
        {
            double nx = (x + 0.5) / 512 - 1, ny = (horizon - (y + 0.5)) / 384;
            double angle = nx * across, up = ny * height;
            int right = angle >= 0;
            double local = angle - (right ? halfWide / 2 : -halfWide / 2);
            // The direction (sin, up, cos) in the half's camera.
            double tx = tan(local) / tanHalf, ty = up / cos(local) / tanHigh;
            double u = ((right ? 1024 : 285) + 739 * (tx + 1) / 2) / 2048;
            double v = (345 + 1358 * (ty + 1) / 2) / 2048;
            uint16_t *texel = flatMap + ((size_t)y * MAP_SIZE + x) * 2;
            texel[0] = (uint16_t)(fmin(fmax(u, 0), 1) * 65535);
            texel[1] = (uint16_t)(fmin(fmax(v, 0), 1) * 65535);
        }
}

// After each upload to the lookup texture: the flat screen map over it.
static void flatLookup(GLenum target)
{
    GLint bound = 0;
    if (!flatten || target != GL_TEXTURE_2D || !lookupTexture)
        return;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
    if ((GLuint)bound != lookupTexture)
        return;
    if (!flatMap)
        makeFlatMap();
    realTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, MAP_SIZE, MAP_SIZE, GL_LUMINANCE_ALPHA, GL_UNSIGNED_SHORT, flatMap);
}

__attribute__((force_align_arg_pointer)) static void gameTexImage2D(GLenum target, GLint level, GLint internal,
                                                                    GLsizei w, GLsizei h, GLint border, GLenum format,
                                                                    GLenum type, const void *pixels)
{
    realTexImage2D(target, level, internal, w, h, border, format, type, pixels);
    if (target == GL_TEXTURE_2D && level == 0 && internal == 0x8048 /* LUMINANCE16_ALPHA16 */ && w == MAP_SIZE &&
        h == MAP_SIZE)
    {
        GLint bound = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
        lookupTexture = bound;
    }
    if (level == 0)
        flatLookup(target);
}

__attribute__((force_align_arg_pointer)) static void gameTexSubImage2D(GLenum target, GLint level, GLint x, GLint y,
                                                                       GLsizei w, GLsizei h, GLenum format,
                                                                       GLenum type, const void *pixels)
{
    realTexSubImage2D(target, level, x, y, w, h, format, type, pixels);
    if (level == 0)
        flatLookup(target);
}

static int sceneFbo, halvesDrawn, screenDrawn, bootFbo;
static void (*realViewport)(GLint x, GLint y, GLsizei w, GLsizei h);

__attribute__((force_align_arg_pointer)) static void gameViewport(GLint x, GLint y, GLsizei w, GLsizei h)
{
    if (w == 739 && h == 1358)
        halvesDrawn = 1;
    else if (x == 0 && y == 1280 && w == 1024 && h == 768)
        screenDrawn = 1;
    else if (x == 0 && y == 0 && w == 1024 && h == 768 && currentFbo > 0)
        bootFbo = currentFbo;
    realViewport(x, y, w, h);
}

static void (*blitFramebuffer)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);

__attribute__((force_align_arg_pointer)) static void gameBindFramebuffer(GLenum target, GLuint fbo)
{
    if (fbo == 0 && currentFbo > 0)
        sceneFbo = currentFbo;
    currentFbo = fbo;
    realBindFramebuffer(target, fbo);
}

// The picture's rectangle in a framebuffer object (its color texture's size,
// cached).
static int pictureRect(GLint fbo, GLint rect[4])
{
    static GLint sizes[64][2];
    static void (*getAttachment)(GLenum, GLenum, GLenum, GLint *);
    if (fbo <= 0 || fbo >= 64)
        return 0;
    if (!sizes[fbo][0])
    {
        GLint texture = 0, saved = 0;
        if (!getAttachment)
            *(void **)&getAttachment = dlsym(RTLD_DEFAULT, "glGetFramebufferAttachmentParameterivEXT");
        if (!getAttachment)
            return 0;
        getAttachment(0x8CA8 /* READ_FRAMEBUFFER */, 0x8CE0 /* COLOR_ATTACHMENT0 */, 0x8CD1 /* OBJECT_NAME */,
                      &texture);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &saved);
        realBindTexture(GL_TEXTURE_2D, texture);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &sizes[fbo][0]);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &sizes[fbo][1]);
        realBindTexture(GL_TEXTURE_2D, saved);
        if (sizes[fbo][0] <= 0 || sizes[fbo][1] <= 0)
        {
            sizes[fbo][0] = 0;
            return 0;
        }
    }
    if (sizes[fbo][0] == 2048 && sizes[fbo][1] == 2048 && halvesDrawn)
    {
        rect[0] = 285, rect[1] = 345, rect[2] = 2 * 739, rect[3] = 1358;
        return 1;
    }
    if (sizes[fbo][0] == 2048 && sizes[fbo][1] == 2048 && screenDrawn)
    {
        rect[0] = 0, rect[1] = 1280, rect[2] = 1024, rect[3] = 768;
        return 1;
    }
    rect[0] = rect[1] = 0, rect[2] = sizes[fbo][0], rect[3] = sizes[fbo][1];
    return 1;
}

// The flat picture's own pass draws the window's 1024x768 (its "xga") in its
// corner: copied to a framebuffer object of that size (a multisampled window
// resolved), from which it is scaled as the other pictures.
static GLuint cornerFbo(void)
{
    static GLuint fbo, buffer;
    static int failed;
    void (*genFramebuffers)(GLsizei, GLuint *);
    void (*genRenderbuffers)(GLsizei, GLuint *);
    void (*bindRenderbuffer)(GLenum, GLuint);
    void (*renderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei);
    void (*framebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint);
    GLenum (*checkFramebuffer)(GLenum);

    if (fbo || failed)
        return fbo;
    *(void **)&genFramebuffers = dlsym(RTLD_DEFAULT, "glGenFramebuffersEXT");
    *(void **)&genRenderbuffers = dlsym(RTLD_DEFAULT, "glGenRenderbuffersEXT");
    *(void **)&bindRenderbuffer = dlsym(RTLD_DEFAULT, "glBindRenderbufferEXT");
    *(void **)&renderbufferStorage = dlsym(RTLD_DEFAULT, "glRenderbufferStorageEXT");
    *(void **)&framebufferRenderbuffer = dlsym(RTLD_DEFAULT, "glFramebufferRenderbufferEXT");
    *(void **)&checkFramebuffer = dlsym(RTLD_DEFAULT, "glCheckFramebufferStatusEXT");
    failed = 1;
    if (!genFramebuffers || !genRenderbuffers || !bindRenderbuffer || !renderbufferStorage ||
        !framebufferRenderbuffer || !checkFramebuffer)
        return 0;
    GLint savedBuffer = 0;
    glGetIntegerv(0x8CA7 /* RENDERBUFFER_BINDING */, &savedBuffer);
    genRenderbuffers(1, &buffer);
    bindRenderbuffer(0x8D41 /* RENDERBUFFER */, buffer);
    renderbufferStorage(0x8D41, GL_RGBA8, 1024, 768);
    bindRenderbuffer(0x8D41, savedBuffer);
    genFramebuffers(1, &fbo);
    realBindFramebuffer(0x8CA9 /* DRAW_FRAMEBUFFER */, fbo);
    framebufferRenderbuffer(0x8CA9, 0x8CE0 /* COLOR_ATTACHMENT0 */, 0x8D41, buffer);
    if (checkFramebuffer(0x8CA9) != 0x8CD5 /* FRAMEBUFFER_COMPLETE */)
    {
        fprintf(stderr, "Gundam: no framebuffer object to scale the picture\n");
        fbo = 0;
        return 0;
    }
    failed = 0;
    return fbo;
}

// The 3D picture flattened at the window's own size and aspect: a shader
// reading the two halves straight from the scene's texture (no 1024x768
// step), through a Panini projection (GKE_FLAT_D, default 1; 0 is a plain
// perspective): vertical lines stay vertical and lines through the centre
// straight, shapes kept along the horizon across nearly the dome's whole
// width. Its height shows from GKE_FLAT_TOP degrees above the horizon (41)
// to GKE_FLAT_BOTTOM below (51), as the dome (the HUD at its bottom); its
// width follows the window's aspect (a 16:9 screen about 170 degrees), at
// most the halves' 175 (pillarboxed beyond). GKE_FLAT=0: the game's own pass
// through the flat map, scaled (4:3).
static int panorama = 1;
static double flatD = 1, flatTop = 41, flatBottom = 51;

static GLuint panoramaProgram(void)
{
    static GLuint program;
    static int failed;
    GLuint (*createShader)(GLenum);
    void (*shaderSource)(GLuint, GLsizei, const char *const *, const GLint *);
    void (*compileShader)(GLuint);
    void (*getShaderiv)(GLuint, GLenum, GLint *);
    void (*getShaderInfoLog)(GLuint, GLsizei, GLsizei *, char *);
    GLuint (*createProgram)(void);
    void (*attachShader)(GLuint, GLuint);
    void (*linkProgram)(GLuint);
    void (*getProgramiv)(GLuint, GLenum, GLint *);
    static const char *vertex = "#version 120\n"
                                "varying vec2 p;\n"
                                "void main() { p = gl_Vertex.xy; gl_Position = gl_Vertex; }\n";
    // p: the window's position (-1..1); halfSize: its half width and height
    // in the projection's plane, centre: the plane's height at its middle.
    static const char *fragment =
        "#version 120\n"
        "uniform sampler2D scene;\n"
        "uniform vec2 halfSize;\n"
        "uniform float centre, d;\n"
        "varying vec2 p;\n"
        "const float halfWide = 0.763581548, tanHalf = 0.957237, tanHigh = 1.759001;\n"
        "void main()\n"
        "{\n"
        "    float X = p.x * halfSize.x, Y = p.y * halfSize.y + centre;\n"
        // The longitude of the plane's column (Panini's inverse).
        "    float k = X * X / ((d + 1.0) * (d + 1.0));\n"
        "    float c = (-k * d + sqrt(max(k * k * d * d - (k + 1.0) * (k * d * d - 1.0), 0.0))) / (k + 1.0);\n"
        "    float phi = sign(X) * acos(clamp(c, -1.0, 1.0));\n"
        "    float up = Y * (d + c) / (d + 1.0);\n" // the height on the unit cylinder
        "    bool right = phi >= 0.0;\n"
        "    float local = phi - (right ? halfWide : -halfWide);\n"
        "    float tx = tan(local) / tanHalf, ty = up / cos(local) / tanHigh;\n"
        "    if (abs(tx) > 1.0 || abs(ty) > 1.0 || abs(local) > 1.5) { gl_FragColor = vec4(0.0, 0.0, 0.0, 1.0); return; }\n"
        "    vec2 uv = vec2(((right ? 1024.0 : 285.0) + 739.0 * (tx + 1.0) * 0.5) / 2048.0,\n"
        "                   (345.0 + 1358.0 * (ty + 1.0) * 0.5) / 2048.0);\n"
        "    gl_FragColor = vec4(texture2D(scene, uv).rgb, 1.0);\n"
        "}\n";

    if (program || failed)
        return program;
    failed = 1;
    *(void **)&createShader = dlsym(RTLD_DEFAULT, "glCreateShader");
    *(void **)&shaderSource = dlsym(RTLD_DEFAULT, "glShaderSource");
    *(void **)&compileShader = dlsym(RTLD_DEFAULT, "glCompileShader");
    *(void **)&getShaderiv = dlsym(RTLD_DEFAULT, "glGetShaderiv");
    *(void **)&getShaderInfoLog = dlsym(RTLD_DEFAULT, "glGetShaderInfoLog");
    *(void **)&createProgram = dlsym(RTLD_DEFAULT, "glCreateProgram");
    *(void **)&attachShader = dlsym(RTLD_DEFAULT, "glAttachShader");
    *(void **)&linkProgram = dlsym(RTLD_DEFAULT, "glLinkProgram");
    *(void **)&getProgramiv = dlsym(RTLD_DEFAULT, "glGetProgramiv");
    if (!createShader || !shaderSource || !compileShader || !getShaderiv || !getShaderInfoLog || !createProgram ||
        !attachShader || !linkProgram || !getProgramiv)
        return 0;
    const char *sources[2] = {vertex, fragment};
    GLenum types[2] = {0x8B31 /* VERTEX_SHADER */, 0x8B30 /* FRAGMENT_SHADER */};
    GLuint made = createProgram();
    for (int i = 0; i < 2; i++)
    {
        GLint ok = 0;
        GLuint shader = createShader(types[i]);
        shaderSource(shader, 1, &sources[i], NULL);
        compileShader(shader);
        getShaderiv(shader, 0x8B81 /* COMPILE_STATUS */, &ok);
        if (!ok)
        {
            char log[1024] = "";
            getShaderInfoLog(shader, sizeof(log), NULL, log);
            fprintf(stderr, "Gundam: flat picture shader: %s\n", log);
            return 0;
        }
        attachShader(made, shader);
    }
    GLint linked = 0;
    linkProgram(made);
    getProgramiv(made, 0x8B82 /* LINK_STATUS */, &linked);
    if (!linked)
    {
        fprintf(stderr, "Gundam: flat picture shader not linked\n");
        return 0;
    }
    failed = 0;
    program = made;
    return program;
}

// The halves (the scene's texture) flattened onto the window; 0 if not
// possible (no shader, no texture).
static int panoramaPass(unsigned width, unsigned height)
{
    static void (*useProgram)(GLuint);
    static GLint (*uniformLocation)(GLuint, const char *);
    static void (*uniform1f)(GLint, GLfloat);
    static void (*uniform2f)(GLint, GLfloat, GLfloat);
    static void (*uniform1i)(GLint, GLint);
    static void (*activeTexture)(GLenum);
    static void (*getAttachment)(GLenum, GLenum, GLenum, GLint *);

    GLuint program = panoramaProgram();
    if (!program)
        return 0;
    if (!useProgram)
    {
        *(void **)&useProgram = dlsym(RTLD_DEFAULT, "glUseProgram");
        *(void **)&uniformLocation = dlsym(RTLD_DEFAULT, "glGetUniformLocation");
        *(void **)&uniform1f = dlsym(RTLD_DEFAULT, "glUniform1f");
        *(void **)&uniform2f = dlsym(RTLD_DEFAULT, "glUniform2f");
        *(void **)&uniform1i = dlsym(RTLD_DEFAULT, "glUniform1i");
        *(void **)&activeTexture = dlsym(RTLD_DEFAULT, "glActiveTexture");
        *(void **)&getAttachment = dlsym(RTLD_DEFAULT, "glGetFramebufferAttachmentParameterivEXT");
    }
    if (!useProgram || !uniformLocation || !uniform1f || !uniform2f || !uniform1i || !activeTexture || !getAttachment)
        return 0;

    // The scene's texture: the 3D halves' object's color attachment.
    GLint texture = 0;
    realBindFramebuffer(0x8CA8 /* READ_FRAMEBUFFER */, sceneFbo);
    getAttachment(0x8CA8, 0x8CE0 /* COLOR_ATTACHMENT0 */, 0x8CD1 /* OBJECT_NAME */, &texture);
    if (!texture)
        return 0;

    // The plane's extent: the height as the dome's, the width the window's
    // aspect, at most the halves' (175 degrees).
    const double toRadian = M_PI / 180, d = flatD;
    double top = tan(flatTop * toRadian), bottom = tan(flatBottom * toRadian);
    double halfHeight = (top + bottom) / 2, centre = (top - bottom) / 2;
    double edge = 87.5 * toRadian, maxX = (d + 1) * sin(edge) / (d + cos(edge));
    double halfWidth = halfHeight * width / height;
    unsigned w = width;
    if (halfWidth > maxX)
    {
        w = (unsigned)(width * maxX / halfWidth);
        halfWidth = maxX;
    }

    GLint program0 = 0, active = 0, bound = 0, minFilter = 0, magFilter = 0;
    glGetIntegerv(0x8B8D /* CURRENT_PROGRAM */, &program0);
    glGetIntegerv(0x84E0 /* ACTIVE_TEXTURE */, &active);
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    activeTexture(0x84C0 /* TEXTURE0 */);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
    realBindTexture(GL_TEXTURE_2D, texture);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &minFilter);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &magFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    realBindFramebuffer(0x8CA9 /* DRAW_FRAMEBUFFER */, 0);
    glDisable(0x8804 /* FRAGMENT_PROGRAM_ARB */);
    glDisable(0x8620 /* VERTEX_PROGRAM_ARB */);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_ALPHA_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    realViewport(0, 0, width, height);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    realViewport((GLint)(width - w) / 2, 0, w, height);
    useProgram(program);
    uniform1i(uniformLocation(program, "scene"), 0);
    uniform2f(uniformLocation(program, "halfSize"), (GLfloat)halfWidth, (GLfloat)halfHeight);
    uniform1f(uniformLocation(program, "centre"), (GLfloat)centre);
    uniform1f(uniformLocation(program, "d"), (GLfloat)d);
    glBegin(GL_QUADS);
    glVertex2f(-1, -1);
    glVertex2f(1, -1);
    glVertex2f(1, 1);
    glVertex2f(-1, 1);
    glEnd();

    useProgram((GLuint)program0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, magFilter);
    realBindTexture(GL_TEXTURE_2D, bound);
    glPopAttrib();
    activeTexture((GLenum)active);
    return 1;
}

static void flatPicture(Display *dpy, GLXDrawable drawable)
{
    unsigned width = 0, height = 0;
    GLint v[4], read, draw, scissor = glIsEnabled(GL_SCISSOR_TEST);
    GLfloat clear[4];

    if (!blitFramebuffer || !sceneFbo)
        return;
    int found = 0;
    glGetIntegerv(0x8CAA /* READ_FRAMEBUFFER_BINDING */, &read);
    glGetIntegerv(0x8CA6 /* DRAW_FRAMEBUFFER_BINDING */, &draw);
    glXQueryDrawable(dpy, drawable, GLX_WIDTH, &width);
    glXQueryDrawable(dpy, drawable, GLX_HEIGHT, &height);
    if (!width || !height)
        return;
    static unsigned shownWidth, shownHeight;
    if (width != shownWidth || height != shownHeight)
    {
        fprintf(stderr, "Gundam: window %ux%u\n", width, height);
        shownWidth = width, shownHeight = height;
    }
    glDisable(GL_SCISSOR_TEST);
    GLint source = sceneFbo;
    if (halvesDrawn && lookupTexture)
    {
        // Through the flat screen map (the game's own pass), in the window's
        // corner: scaled unless the window is its size.
        halvesDrawn = screenDrawn = bootFbo = 0;
        if (panorama && panoramaPass(width, height))
            goto restore;
        if ((width == 1024 && height == 768) || !(source = cornerFbo()))
            goto restore;
        realBindFramebuffer(0x8CA8 /* READ_FRAMEBUFFER */, 0);
        realBindFramebuffer(0x8CA9 /* DRAW_FRAMEBUFFER */, source);
        blitFramebuffer(0, 0, 1024, 768, 0, 0, 1024, 768, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        v[0] = v[1] = 0, v[2] = 1024, v[3] = 768;
        realBindFramebuffer(0x8CA8, source);
    }
    else
    {
        if (!halvesDrawn && !screenDrawn && bootFbo)
            source = bootFbo;
        realBindFramebuffer(0x8CA8 /* READ_FRAMEBUFFER */, source);
        found = pictureRect(source, v);
        halvesDrawn = screenDrawn = bootFbo = 0;
        if (!found)
            goto restore;
    }
    // The picture's aspect kept, centred.
    unsigned w = width, h = (unsigned)((double)width * v[3] / v[2]);
    if (h > height)
        h = height, w = (unsigned)((double)height * v[2] / v[3]);
    GLint x = (width - w) / 2, y = (height - h) / 2;

    glGetFloatv(GL_COLOR_CLEAR_VALUE, clear);
    realBindFramebuffer(0x8CA9 /* DRAW_FRAMEBUFFER */, 0);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    blitFramebuffer(v[0], v[1], v[0] + v[2], v[1] + v[3], x, y, x + w, y + h, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glClearColor(clear[0], clear[1], clear[2], clear[3]);
restore:
    realBindFramebuffer(0x8CA8, read);
    realBindFramebuffer(0x8CA9, draw);
    if (scissor)
        glEnable(GL_SCISSOR_TEST);
}

// Its timing follows the projector's 60 Hz swaps; without vertical sync (or
// on a faster screen) it runs too fast: 60 frames a second, whatever the
// display does.
static void limitFrameRate(void)
{
    static struct timespec deadline;
    struct timespec now;
    const long frame = 1000000000L / 60;

    clock_gettime(CLOCK_MONOTONIC, &now);
    // GKE_FPS (debugging): the frames a second, every 5 seconds.
    static int fpsTrace = -1, frames;
    static struct timespec fpsStart;
    if (fpsTrace < 0)
    {
        fpsTrace = getenv("GKE_FPS") != NULL;
        fpsStart = now;
    }
    if (fpsTrace && ++frames && now.tv_sec - fpsStart.tv_sec >= 5)
    {
        double s = (now.tv_sec - fpsStart.tv_sec) + (now.tv_nsec - fpsStart.tv_nsec) / 1e9;
        fprintf(stderr, "GKE_FPS: %.1f\n", frames / s);
        frames = 0;
        fpsStart = now;
    }
    deadline.tv_nsec += frame;
    if (deadline.tv_nsec >= 1000000000L)
    {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }
    // Late by more than a frame (or the first frame): from now on.
    long late = (now.tv_sec - deadline.tv_sec) * 1000000000L + (now.tv_nsec - deadline.tv_nsec);
    if (late > frame)
    {
        deadline = now;
        return;
    }
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &deadline, NULL);
}



// Its game time is the projector's vertical blank count (glXGetVideoSyncSGI,
// read each frame, the difference added to its clock, 0xe4f51b0): the host's
// (Mesa's, a window not synced to it) did not count 60 a second, everything
// ran slowed down (about 0.56 of its speed). Counted here at 60 Hz instead,
// the projector's rate, from the monotonic clock.
__attribute__((force_align_arg_pointer)) static int gameGetVideoSync(unsigned int *count)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (count)
        *count = (unsigned int)(now.tv_sec * 60ULL + now.tv_nsec * 60ULL / 1000000000ULL);
    return 0;
}

__attribute__((force_align_arg_pointer)) static void gameSwapBuffers(Display *dpy, GLXDrawable drawable)
{
    static void (*readPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);
    static long next;
    static int count;
    struct timespec ts;

    if (flatten)
        flatPicture(dpy, drawable);
    clock_gettime(CLOCK_MONOTONIC, &ts);
    long now = ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    if (!readPixels)
        *(void **)&readPixels = dlsym(RTLD_DEFAULT, "glReadPixels");
    if (shotDir && readPixels && count < 600 && now >= next)
    {
        // The window's picture (its drawable is a GLX one: XGetGeometry
        // fails; GLX gives its size), else its "xga" 1024x768.
        unsigned width = 0, height = 0;
        glXQueryDrawable(dpy, drawable, GLX_WIDTH, &width);
        glXQueryDrawable(dpy, drawable, GLX_HEIGHT, &height);
        if (!width || !height)
            width = 1024, height = 768;
        static int shotFbo = -1;
        GLint savedRead = 0, texture = 0, savedTexture = 0, w = 0, h = 0;
        static void (*getAttachment)(GLenum, GLenum, GLenum, GLint *);
        if (shotFbo < 0)
        {
            shotFbo = getenv("GKE_SHOT_FBO") ? atoi(getenv("GKE_SHOT_FBO")) : 0;
            *(void **)&getAttachment = dlsym(RTLD_DEFAULT, "glGetFramebufferAttachmentParameterivEXT");
        }
        if (shotFbo && realBindFramebuffer && getAttachment)
        {
            glGetIntegerv(0x8CAA /* READ_FRAMEBUFFER_BINDING */, &savedRead);
            realBindFramebuffer(0x8CA8 /* READ_FRAMEBUFFER */, shotFbo);
            getAttachment(0x8CA8, 0x8CE0, 0x8CD1 /* OBJECT_NAME */, &texture);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &savedTexture);
            realBindTexture(GL_TEXTURE_2D, texture);
            glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
            glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
            realBindTexture(GL_TEXTURE_2D, savedTexture);
            if (w > 0 && h > 0)
                width = w, height = h;
            if (count == 0)
                fprintf(stderr, "GKE_SHOT: fbo %d texture %d %ux%u\n", shotFbo, texture, width, height);
        }
        next = now + shotPeriod;
        unsigned char *pixels = malloc((size_t)width * height * 3);
        char path[512];
        snprintf(path, sizeof(path), "%s/frame%04d.ppm", shotDir, count++);
        FILE *f = fopen(path, "wb");
        if (pixels && f)
        {
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            if (!shotFbo)
                glReadBuffer(GL_BACK);
            readPixels(0, 0, width, height, GL_RGB, GL_UNSIGNED_BYTE, pixels);
            fprintf(f, "P6\n%u %u\n255\n", width, height);
            for (unsigned row = height; row-- > 0;)
                fwrite(pixels + (size_t)row * width * 3, 1, (size_t)width * 3, f);
        }
        if (f)
            fclose(f);
        free(pixels);
        if (shotFbo && realBindFramebuffer)
            realBindFramebuffer(0x8CA8, savedRead);
    }
    realSwapBuffers(dpy, drawable);
    limitFrameRate();
}

// Replace n bytes of code at address, if they are the expected ones.
static void patchCode(uint32_t address, const uint8_t *expected, const uint8_t *replacement, size_t n)
{
    uintptr_t page = address & ~(uintptr_t)0xfff;

    if (memcmp((void *)(uintptr_t)address, expected, n) != 0 ||
        mprotect((void *)page, 0x2000, PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
    {
        fprintf(stderr, "Gundam: unexpected code at %#x, not patched\n", address);
        return;
    }
    memcpy((void *)(uintptr_t)address, replacement, n);
}

// ---------------------------------------------------------------------------
// The noise cancel board, on the I/O board's lines: the boot's check (E[21-01],
// "NOISE CANCEL PC board error") raises a general purpose output (bit 6 of
// its first byte) and waits for the board's answer on player 1 button 6, low
// before, high after. The answer follows the output.

static volatile uint8_t gpo[2];

static void gundamGpo(unsigned char index, unsigned char data)
{
    if (index < sizeof(gpo))
        gpo[index] = data;
}

// The POD's own switches are its board's player 1 switches 17 to 32 (its
// input table, 0x8cc46e0, reads the player's second word: game bits 3, 1
// and 11 the chat panel's up, down, start, then the levers' buttons 4 6 5 7 and 12 14 0 2), the levers'
// buttons active low on this (Japanese) wiring: the board reports 32
// switches a player (the loader's 16 left them unread, the buttons held). In
// the loader's state those are player 1's bits 31..16 (jvs.c). From the
// loader's player 1: start (1) is the POD's (chat) start, space z x c the left
// lever's buttons, v Page Up Page Down the right lever's (see the panel below).

#define POD(mask) ((mask) << 16)

static int pod(int in, int bit)
{
    return (in & bit) != 0;
}

static int gkeAnalogue[8] = {-1, -1, -1, -1, -1, -1, -1, -1};

// GKE_PRESS (debugging, headless runs): scripted inputs, a comma separated
// list of name[=value]@from[-to] (seconds from the first I/O poll; a press
// lasts 0.2 s without "to"). Names: the loader's player 1 switches start
// b1..b8 left right up down service, test, p2start, coin (one coin), a0..a7 (an
// analogue channel at value, 0..0xffff).
struct gkePress
{
    char name[12];
    unsigned value;
    double from, to;
    int done;
};
static struct gkePress gkePresses[64];
static int gkePressCount = -1;

static double gkeNow(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static void gkeScript(JVSIO *io)
{
    static double start;
    if (gkePressCount < 0)
    {
        const char *env = getenv("GKE_PRESS");
        gkePressCount = 0;
        start = gkeNow();
        for (const char *p = env; p && *p && gkePressCount < 64;)
        {
            struct gkePress *e = &gkePresses[gkePressCount];
            int n = 0;
            if (sscanf(p, "%11[^=@,]%n", e->name, &n) != 1)
                break;
            p += n;
            if (*p == '=')
                e->value = strtoul(p + 1, (char **)&p, 0);
            if (*p != '@')
                break;
            e->from = strtod(p + 1, (char **)&p);
            e->to = *p == '-' ? strtod(p + 1, (char **)&p) : e->from + 0.2;
            gkePressCount++;
            if (*p == ',')
                p++;
        }
    }
    static const struct
    {
        const char *name;
        int bit;
    } names[] = {{"start", BUTTON_START}, {"b1", BUTTON_1}, {"b2", BUTTON_2},       {"b3", BUTTON_3},
                 {"b4", BUTTON_4},        {"b5", BUTTON_5}, {"b6", BUTTON_6},       {"b7", BUTTON_7},
                 {"b8", BUTTON_8},        {"left", BUTTON_LEFT}, {"right", BUTTON_RIGHT}, {"up", BUTTON_UP},
                 {"down", BUTTON_DOWN},   {"service", BUTTON_SERVICE}};
    double t = gkeNow() - start;
    for (int i = 0; i < gkePressCount; i++)
    {
        struct gkePress *e = &gkePresses[i];
        if (t < e->from || t >= e->to)
            continue;
        if (!strcmp(e->name, "coin"))
        {
            if (!e->done++)
                io->state.coinCount[0]++;
            continue;
        }
        if (!strcmp(e->name, "test"))
            io->state.inputSwitch[0] |= BUTTON_TEST;
        if (!strcmp(e->name, "p2start"))
            io->state.inputSwitch[PLAYER_2] |= BUTTON_START;
        if (e->name[0] == 'a' && e->name[1] >= '0' && e->name[1] <= '7' && !e->name[2])
            gkeAnalogue[e->name[1] - '0'] = (int)e->value;
        for (size_t j = 0; j < sizeof(names) / sizeof(names[0]); j++)
            if (!strcmp(e->name, names[j].name))
                io->state.inputSwitch[PLAYER_1] |= names[j].bit;
    }
}

// The I/O board's analog channels (the game's I/O object, 0x0e507c40, reads
// eight): 2 and 3 the left lever's X and Y, 0 and 1 the right lever's, 5 and
// 4 the left and right pedals (6, 7 unused). Each has a calibration from the
// test menu (four raw points, below the first full one way, between the
// second and third at rest, above the fourth full the other way). The
// dump's levers carry a calibration without a rest (a cabinet's pots, raw
// points out of order: any value read full one way or the other, the Gundam
// walked and the menus' cursor ran by itself); the levers' are put back to a
// straight one, centred at 0x8000 (the pedals' saved one is kept: 0 is
// released).
#define GKE_IO 0x0e507c40u
#define LEVER_LX 2
#define LEVER_LY 3
#define LEVER_RX 0
#define LEVER_RY 1
#define PEDAL_L 5
#define PEDAL_R 4

static void gkeLeverCalibration(void)
{
    static const uint32_t blocks[] = {0x30, 0x6c, 0xa8, 0xe4}; // the levers' channels
    static const float points[] = {0.02f, 0.46f, 0.54f, 0.98f};
    for (size_t i = 0; i < sizeof(blocks) / sizeof(blocks[0]); i++)
        memcpy((void *)(uintptr_t)(GKE_IO + blocks[i]), points, sizeof(points));
}

// An axis from two keys (they win) or a stick (-32768..32767).
static int gkeAxis(int negative, int positive, int stick)
{
    if (negative != positive)
        return negative ? 0x0800 : 0xf800;
    int v = 0x8000 + stick;
    return v < 0 ? 0 : v > 0xffff ? 0xffff : v;
}

// The game's own keys (desktop input): b the right lever's fourth button,
// Home and End the chat panel's up and down, F4 the card put on the reader
// (the key of the other card games).
static const unsigned long gkeExtraKeys[] = {0x62, 0xff50, 0xff57, 0xffc1};
#define GKE_KEY_RIGHT_BUTTON 1u
#define GKE_KEY_CHAT_UP 2u
#define GKE_KEY_CHAT_DOWN 4u
#define GKE_KEY_CARD 8u
// F4 held (namcoEs1GundamPanel, the I/O thread: the keys are read there),
// for the card reader (bngIsCmdExec, the game's thread).
static volatile int cardKey;

void namcoEs1GundamPanel(JVSIO *io)
{
    static int gpoHooked;
    for (int i = 0; i < 8; i++)
        gkeAnalogue[i] = -1;
    gkeScript(io);
    if (!gpoHooked)
    {
        setJVSGpoHandler(gundamGpo);
        io->capabilities.switches = 32;
        gpoHooked = 1;
    }
    gkeLeverCalibration();
    gundamConfigFetched();

    // Player 1: the left lever (arrows, space z x c), the right lever's
    // trigger and buttons (v, Page Up, Page Down, b), START. Player 2's
    // directions (WASD): the right lever; its buttons 1 and 2 (f, g): the
    // pedals. A gamepad: the sticks the levers, the triggers the pedals, A
    // and RB the levers' triggers, X Y B LB their second and third buttons.
    int in = io->state.inputSwitch[PLAYER_1], in2 = io->state.inputSwitch[PLAYER_2];
    unsigned extra = desktopKeyboardExtra();
    cardKey = (extra & GKE_KEY_CARD) != 0;
    int padLeft = desktopGamepadButton(SDL_GAMEPAD_BUTTON_SOUTH), padRight = desktopGamepadButton(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    int p1 = in & 0xffff & ~(BUTTON_6 | BUTTON_7 | BUTTON_8 | BUTTON_9 | BUTTON_10);
    // The chat panel's switches: up, down and start (game bits 3, 1 and 11;
    // the attract's "PRESS START BUTTON" reads bit 11).
    if (extra & GKE_KEY_CHAT_UP)
        p1 |= POD(0x8000);
    if (extra & GKE_KEY_CHAT_DOWN)
        p1 |= POD(0x4000);
    if (pod(in, BUTTON_START))
        p1 |= POD(0x2000);
    // The levers' buttons, active low: released reads high.
    if (!pod(in, BUTTON_1) && !padLeft)
        p1 |= POD(0x0800);
    if (!pod(in, BUTTON_2) && !desktopGamepadButton(SDL_GAMEPAD_BUTTON_WEST))
        p1 |= POD(0x0400);
    if (!pod(in, BUTTON_3) && !desktopGamepadButton(SDL_GAMEPAD_BUTTON_EAST))
        p1 |= POD(0x0200);
    if (!pod(in, BUTTON_4))
        p1 |= POD(0x0100);
    if (!pod(in, BUTTON_5) && !padRight)
        p1 |= BUTTON_7;
    if (!pod(in, BUTTON_7) && !desktopGamepadButton(SDL_GAMEPAD_BUTTON_NORTH))
        p1 |= BUTTON_8;
    if (!pod(in, BUTTON_8) && !desktopGamepadButton(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER))
        p1 |= BUTTON_9;
    if (!(extra & GKE_KEY_RIGHT_BUTTON))
        p1 |= BUTTON_10;
    p1 &= ~(BUTTON_LEFT | BUTTON_RIGHT);
    if ((gpo[0] | gpo[1]) & 0x40)
        p1 |= BUTTON_6;
    io->state.inputSwitch[PLAYER_1] = p1;
    io->state.inputSwitch[PLAYER_2] &= ~(BUTTON_UP | BUTTON_DOWN | BUTTON_LEFT | BUTTON_RIGHT | BUTTON_1 | BUTTON_2);

    int ch[8];
    ch[LEVER_LX] = gkeAxis(pod(in, BUTTON_LEFT), pod(in, BUTTON_RIGHT), desktopGamepadAxis(SDL_GAMEPAD_AXIS_LEFTX));
    // The levers' Y: forward (up) is the high value (a stick's up is its
    // negative).
    ch[LEVER_LY] = gkeAxis(pod(in, BUTTON_DOWN), pod(in, BUTTON_UP), -desktopGamepadAxis(SDL_GAMEPAD_AXIS_LEFTY));
    ch[LEVER_RX] = gkeAxis(pod(in2, BUTTON_LEFT), pod(in2, BUTTON_RIGHT), desktopGamepadAxis(SDL_GAMEPAD_AXIS_RIGHTX));
    ch[LEVER_RY] = gkeAxis(pod(in2, BUTTON_DOWN), pod(in2, BUTTON_UP), -desktopGamepadAxis(SDL_GAMEPAD_AXIS_RIGHTY));
    int lt = desktopGamepadAxis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER) * 2, rt = desktopGamepadAxis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) * 2;
    ch[PEDAL_L] = pod(in2, BUTTON_1) ? 0xffff : lt > 0xffff ? 0xffff : lt;
    ch[PEDAL_R] = pod(in2, BUTTON_2) ? 0xffff : rt > 0xffff ? 0xffff : rt;
    ch[6] = ch[7] = 0;
    for (int i = 0; i < 8; i++)
        io->state.analogueChannel[i] = gkeAnalogue[i] >= 0 ? gkeAnalogue[i] : ch[i];
}

// ---------------------------------------------------------------------------
// The Banapassport card reader (Card R/W, /dev/ttyS1): driven through the
// BngRw library, linked in (stripped; the entry points found by their
// arguments). Its calls are answered here,
// completion callbacks called at once (status 0: done). No card is put on the
// reader: a touch wait stays running (bngTouchWait).

#define BNG_OK 1
#define BNG_BAD_DEVICE (-100)
#define BNG_NO_CARD (-102)
#define BNG_CANCELLED 3

typedef void (*BngDone)(int device, int status, void *user);
typedef void (*BngTouched)(int device, int status, void *record, void *user);

static int bngBadDevice(int device)
{
    return device < 0 || device > 1;
}

static int bngComplete(int device, BngDone done, void *user)
{
    if (bngBadDevice(device))
        return BNG_BAD_DEVICE;
    if (done)
        done(device, 0, user);
    return BNG_OK;
}

// A touch wait in progress on a reader: no card comes, it stays running until
// cancelled (the START button's guest play cancels it). Reported done, the game took it for a touched card (its card
// manager, 0x84cd71c, reads "not running" as finished) and went to the
// card's online authentication at each attract cycle ("connecting to the
// server", then "offline"), never to the guest play's credit and start.
static volatile int bngTouchWait[2];
static BngTouched bngTouched[2];
static void *bngTouchUser[2];

// The player's card (the loader's Banapassport, online play: the pilot kept
// by the loader's database server, namcoEs1GundamServer.c): a FeliCa chip
// id and an NBGIC serial (namcoEs1Card.c), made once, kept in
// server/gundam_card.ini. Its reader record is a real card's, its type 0x100
// (a Banapassport, kind 0 in the game's card manager: authenticated by its
// access code and chip id).
#define CARD_FILE "server/gundam_card.ini"
#define CARD_RECORD_SIZE 168
static uint8_t cardRecord[CARD_RECORD_SIZE];
static int cardMade, cardAuto = 1;

static void cardMake(void)
{
    NamcoEs1Card card;
    namcoEs1CardLoad(&card, CARD_FILE,
                     "; The Banapassport card the loader's reader holds (Gundam): its FeliCa chip id\n"
                     "; and its NBGIC serial (hex). Its pilot is kept by the loader's server beside\n"
                     "; it (server/gundam_<BAID>.pilots): keep this file with them.\n");
    memcpy(cardRecord, card.record, CARD_RECORD_SIZE);
    cardRecord[0x68] = 0x00; // type 0x100: a Banapassport
    cardRecord[0x69] = 0x01;
    cardRecord[0x6a] = cardRecord[0x6b] = 0;
    cardMade = 1;
}

// Credits for a play (the game's own check, 0x80ea7a4).
static int creditsForPlay(void)
{
    return ((int (*)(void))0x080ea7a4)() & 0xff;
}

// BngRwIsCmdExec: 1 while a touch wait runs, otherwise no command running.
// The card comes on the reader while one runs: at F4, or by itself with
// credits for a play (GKE_CARD=0: F4 only).
__attribute__((force_align_arg_pointer)) static int bngIsCmdExec(int device)
{
    if (bngBadDevice(device))
        return -1;
    if (bngTouchWait[device] && bngTouched[device] && (cardKey || (cardAuto && creditsForPlay())))
    {
        BngTouched touched = bngTouched[device];
        if (!cardMade)
            cardMake();
        bngTouchWait[device] = 0;
        bngTouched[device] = NULL;
        if (namcoEs1NetTrace)
            fprintf(stderr, "GUNDAM card: on reader %d\n", device);
        touched(device, 0, cardRecord, bngTouchUser[device]);
        return 0;
    }
    return bngTouchWait[device] ? 1 : 0;
}

__attribute__((force_align_arg_pointer)) static int bngAttach(int device, const char *port, int a, int b, BngDone done,
                                                              void *user)
{
    (void)port;
    (void)a;
    (void)b;
    return bngComplete(device, done, user);
}

__attribute__((force_align_arg_pointer)) static int bngReset(int device, BngDone done, void *user)
{
    if (!bngBadDevice(device))
        bngTouchWait[device] = 0;
    return bngComplete(device, done, user);
}

// LED and beep requests.
__attribute__((force_align_arg_pointer)) static int bngRequest(int device, int value, BngDone done, void *user)
{
    (void)value;
    return bngComplete(device, done, user);
}

__attribute__((force_align_arg_pointer)) static int bngCancel(int device)
{
    if (bngBadDevice(device))
        return BNG_BAD_DEVICE;
    // As the library's worker does: the cancelled wait ends through its
    // callback, status BNG_CANCELLED, no card. The card manager (0x84cd770)
    // makes it "no card" (-2 at the entrance, 0x80780ac): with START pressed,
    // the guest play (the card question screen's phase 2, 0x85e492a).
    // Without it the reader read as done with its last, empty, result: a
    // touched card, authenticated online, failing offline.
    if (bngTouchWait[device])
    {
        static uint8_t record[0x800];
        BngTouched touched = bngTouched[device];
        bngTouchWait[device] = 0;
        bngTouched[device] = NULL;
        memset(record, 0, sizeof(record));
        if (touched)
            touched(device, BNG_CANCELLED, record, bngTouchUser[device]);
    }
    return BNG_OK;
}

__attribute__((force_align_arg_pointer)) static int bngWaitTouch(int device, int a, int b, BngTouched touched,
                                                                 void *user)
{
    (void)a;
    (void)b;
    if (bngBadDevice(device))
        return BNG_BAD_DEVICE;
    bngTouched[device] = touched;
    bngTouchUser[device] = user;
    bngTouchWait[device] = 1;
    return BNG_OK;
}

__attribute__((force_align_arg_pointer)) static int bngAuth(int device, int a, int b, const void *version,
                                                            const char *request, const char *extra, BngDone done,
                                                            void *user)
{
    (void)a;
    (void)b;
    (void)version;
    (void)request;
    (void)extra;
    (void)done;
    (void)user;
    if (namcoEs1NetTrace)
        fprintf(stderr, "GUNDAM card: auth request on reader %d (%d %d)\n", device, a, b);
    return bngBadDevice(device) ? BNG_BAD_DEVICE : BNG_NO_CARD;
}

static void detour(uint32_t address, void *replacement)
{
    void *original;
    if (*(const uint8_t *)(uintptr_t)address != 0x55 || // push %ebp
        MH_CreateHook((void *)(uintptr_t)address, replacement, &original) != MH_OK ||
        MH_EnableHook((void *)(uintptr_t)address) != MH_OK)
        fprintf(stderr, "Gundam: cannot hook %#x\n", address);
}

// ---------------------------------------------------------------------------
// Its ALL.Net library deflates its PowerOn request with zlib's allocation
// hooks on a fixed pool of its own, sized for the zlib 1.2.3 it was built
// with: the host's (1.3, zlib-ng) asks for more, deflateInit_ failed with
// Z_MEM_ERROR, the request was never made ("Auth Busy", then
// ATD_ERR_SYSTEM: offline). Its streams get the library's own allocation
// (zalloc, zfree and opaque, a 32-bit z_stream's words 8 to 10, cleared).

typedef int (*ZlibInit)(void *stream, int level, const char *version, int size);
typedef int (*ZlibInit2)(void *stream, int level, int method, int bits, int memLevel, int strategy,
                         const char *version, int size);
typedef int (*ZlibInflateInit)(void *stream, const char *version, int size);
typedef int (*ZlibInflateInit2)(void *stream, int bits, const char *version, int size);
static ZlibInit realDeflateInit;
static ZlibInit2 realDeflateInit2;
static ZlibInflateInit realInflateInit;
static ZlibInflateInit2 realInflateInit2;

static void zlibOwnAllocation(void *stream)
{
    if (stream)
        memset((uint8_t *)stream + 32, 0, 12);
}

__attribute__((force_align_arg_pointer)) static int gameDeflateInit(void *stream, int level, const char *version,
                                                                    int size)
{
    zlibOwnAllocation(stream);
    return realDeflateInit(stream, level, version, size);
}

__attribute__((force_align_arg_pointer)) static int gameDeflateInit2(void *stream, int level, int method, int bits,
                                                                     int memLevel, int strategy, const char *version,
                                                                     int size)
{
    zlibOwnAllocation(stream);
    return realDeflateInit2(stream, level, method, bits, memLevel, strategy, version, size);
}

__attribute__((force_align_arg_pointer)) static int gameInflateInit(void *stream, const char *version, int size)
{
    zlibOwnAllocation(stream);
    return realInflateInit(stream, version, size);
}

__attribute__((force_align_arg_pointer)) static int gameInflateInit2(void *stream, int bits, const char *version,
                                                                     int size)
{
    zlibOwnAllocation(stream);
    return realInflateInit2(stream, bits, version, size);
}

// GKE_ASSERT_TRACE (debug): a failed assertion prints the game's frame
// chain (its code keeps frame pointers) before aborting.
static void gameAssertFail(const char *assertion, const char *file, unsigned line, const char *function)
{
    fprintf(stderr, "GUNDAM assert %s:%u %s: %s\n", file, line, function, assertion);
    uintptr_t *frame = __builtin_frame_address(0);
    for (int i = 0; i < 24 && frame && (uintptr_t)frame > 0x10000; i++)
    {
        fprintf(stderr, "GUNDAM   #%d %#lx\n", i, (unsigned long)frame[1]);
        uintptr_t *next = (uintptr_t *)frame[0];
        if (next <= frame)
            break;
        frame = next;
    }
    abort();
}

// ---------------------------------------------------------------------------
// Its TLS clients (the matching servers', its database's) check the server's
// certificate after the handshake (SSL_get_verify_result): the loader's
// server is self-signed (their verification itself is off,
// namcoEs1Net.c), the result is "verified".

__attribute__((force_align_arg_pointer)) static long gameSslGetVerifyResult(const void *ssl)
{
    (void)ssl;
    return 0; // X509_V_OK
}

// ---------------------------------------------------------------------------
// This POD runs the shop's main terminal's servers (see the flag patch
// below): online, its net parameters' server (skSyncNetParamServer) reads a
// flag of the replay log client (0x832ff6c), which only the terminal's
// program makes (CNetReplayLog::Create is not called in the station's):
// none, the flag reads 0 (it crashed, NULL).

__attribute__((force_align_arg_pointer)) static int gameReplayFlag(const uint8_t *replayLog)
{
    if (((int (*)(void))0x08347a90)() != 1 || !replayLog) // online
        return 0;
    return replayLog[0x302e3c];
}

// ---------------------------------------------------------------------------
// A card is only played with the game configuration fetched from the
// database within 2 hours (its time, 0x18d52344: else "offline"); the
// loader's server's configuration is its defaults, always current: its
// time is kept now (at each I/O poll: the card's check reads it in the net
// parameters' sync before the card's look-up).

void gundamConfigFetched(void)
{
    *(volatile int32_t *)(uintptr_t)0x18d52344 = (int32_t)time(NULL);
}

// ---------------------------------------------------------------------------
// GKE_NETLOG (debugging): its network log ("NET": ALL.Net, the database
// server...), off on the cabinet (0x83565fc), on stderr.

__attribute__((force_align_arg_pointer)) static void gameNetLog(int level, const char *tag, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    fprintf(stderr, "GKE NET %d %s: ", level & 0xff, tag ? tag : "-");
    vfprintf(stderr, format, args);
    fputc('\n', stderr);
    va_end(args);
}

// ---------------------------------------------------------------------------
// The voice letter unit (AmiVoice voice recognition, on /dev/ttyS3): its
// module's status is answered (E[22-01], "VOICE LETTER PC board error",
// without the unit). The boot's check waits for "ready" (0), starts the unit
// and waits for "running" (1); its serial traffic is not run.

static volatile int voiceStarted;

__attribute__((force_align_arg_pointer)) static int voiceStatus(void)
{
    return voiceStarted ? 1 : 0;
}

__attribute__((force_align_arg_pointer)) static void voiceStart(void)
{
    voiceStarted = 1;
}

__attribute__((force_align_arg_pointer)) static void voiceNothing(void)
{
}

// ---------------------------------------------------------------------------
// Its local relay server (the shop's match server, run by the main terminal
// POD: "./n_gun_relay_server ./localserver_release.conf &") asks for the
// cabinet's dynamic linker: run through the host's, without the loader. It
// is stopped by name ("killall n_gun_relay_server"), which is ld-linux.so.2's
// now: by its command line instead.

__attribute__((force_align_arg_pointer)) static int gameSystem(const char *command)
{
    char buf[512];
    if (command && !strncmp(command, "./n_gun_relay_server ", 21))
    {
        // Stopped with the game too: it would outlive it (killed by the
        // frontend, its own process group's), holding its files, the rom's
        // mount with them.
        // Its own trailing "&" dropped (not the one of its "2>&1").
        const char *amp = strrchr(command, '&');
        size_t n = amp && amp[1 + strspn(amp + 1, " ")] == 0 ? (size_t)(amp - command) : strlen(command);
        snprintf(buf, sizeof(buf),
                 "(env -u LD_PRELOAD /lib/ld-linux.so.2 %.*s& r=$!; "
                 "while kill -0 %d 2>/dev/null && kill -0 $r 2>/dev/null; do sleep 1; done; kill $r 2>/dev/null) &",
                 (int)n, command, (int)getpid());
        command = buf;
    }
    else if (command && !strncmp(command, "killall n_gun_relay_server", 26))
    {
        snprintf(buf, sizeof(buf), "pkill -f '^/lib/ld-linux.so.2 ./n_gun_relay_server'%s", command + 26);
        command = buf;
    }
    return system(command); // the loader's
}

// ---------------------------------------------------------------------------
// Its window carries no WM hints: a window manager that follows the input
// hint (GNOME's) never gives it the keyboard, and the loader's keys (read
// from the X server's key map, Xwayland's only for a focused window) stay
// up. It accepts input.

static int (*realMapWindow)(Display *dpy, Window window);

// It opens its display by number (":0.0", from its settings): the loader's
// $DISPLAY instead, where its keyboard is read (on a test run's own X
// server, the game came out on the desktop's, its keys not seen).
__attribute__((force_align_arg_pointer)) static Display *gameOpenDisplay(const char *name)
{
    return XOpenDisplay(getenv("DISPLAY") ? NULL : name); // the loader's
}

// Its window is its "xga" 1024x768; full screen ([Display] FULLSCREEN), the
// X screen's size instead (the flat picture then drawn at that size, see
// panoramaPass); GKE_WINDOW=<width>x<height> a size of its own (tests).
static Window (*realCreateWindow)(Display *, Window, int, int, unsigned, unsigned, unsigned, int, unsigned, Visual *,
                                  unsigned long, XSetWindowAttributes *);

__attribute__((force_align_arg_pointer)) static Window gameCreateWindow(Display *dpy, Window parent, int x, int y,
                                                                        unsigned width, unsigned height,
                                                                        unsigned border, int depth, unsigned cls,
                                                                        Visual *visual, unsigned long mask,
                                                                        XSetWindowAttributes *attributes)
{
    if (parent == DefaultRootWindow(dpy) && width == 1024 && height == 768)
    {
        unsigned w = 0, h = 0;
        const char *size = getenv("GKE_WINDOW");
        if (size && sscanf(size, "%ux%u", &w, &h) == 2 && w && h)
            width = w, height = h;
        else if (getConfig()->fullscreen)
        {
            width = (unsigned)DisplayWidth(dpy, DefaultScreen(dpy));
            height = (unsigned)DisplayHeight(dpy, DefaultScreen(dpy));
            x = y = 0;
        }
    }
    return realCreateWindow(dpy, parent, x, y, width, height, border, depth, cls, visual, mask, attributes);
}

__attribute__((force_align_arg_pointer)) static int gameMapWindow(Display *dpy, Window window)
{
    XWMHints hints = {.flags = InputHint, .input = True};
    XSetWMHints(dpy, window, &hints);
    return realMapWindow(dpy, window);
}

// Its own services beside ALL.Net and Mucha: Mucha's v403 front, its
// database server (gundamServerHandle); ALL.Net's host a domain its services
// are named under (haikui-matching.kizuna.loc...).
static const char *const gundamNames[] = {"v403-front.mucha-prd.nbgi-amnet.jp", NULL};
static const NamcoEs1NetGame gundamNet = {
    .names = gundamNames, .allnetHost = "kizuna.loc", .handle = gundamServerHandle};

void namcoEs1GundamInstall(void)
{
    cardAuto = !(getenv("GKE_CARD") && !atoi(getenv("GKE_CARD")));
    // Its levers and pedals (namcoEs1GundamPanel): WASD and f g as player 2's
    // keys, its own keys, a gamepad's sticks and triggers.
    desktopKeyboardEnableTwoPlayers();
    desktopKeyboardExtraKeys(gkeExtraKeys, sizeof(gkeExtraKeys) / sizeof(gkeExtraKeys[0]));
    desktopGamepadEnable();
    MH_Initialize(); // already done is fine
    detour(0x087c47e0, (void *)bngIsCmdExec);
    detour(0x087c486c, (void *)bngAttach);
    detour(0x087c4350, (void *)bngReset);
    detour(0x087c4114, (void *)bngRequest);
    detour(0x087c3ff4, (void *)bngRequest);
    detour(0x087c3b22, (void *)bngCancel);
    detour(0x087c421e, (void *)bngWaitTouch);
    detour(0x087c4476, (void *)bngAuth);
    detour(0x084bb6cc, (void *)voiceStatus);
    detour(0x084bb7f0, (void *)voiceStart);
    detour(0x084bb0e4, (void *)voiceNothing); // its serial exchange
    detour(0x084bb6e4, (void *)voiceNothing); // its port reopened after an error

    // This POD is the shop's main terminal: it runs the local (relay) server
    // the PODs connect to, found by itself (E[04-01], "cannot confirm the main
    // terminal", after a 3 minute search without one). The network setup's
    // flag for it (0x18d5c304, nothing else sets it): "movl $0,0x4(%ebx)"
    // made "movl $1,0x4(%ebx)".
    static const uint8_t flag0[] = {0xc7, 0x43, 0x04, 0x00, 0x00, 0x00, 0x00};
    static const uint8_t flag1[] = {0xc7, 0x43, 0x04, 0x01, 0x00, 0x00, 0x00};
    patchCode(0x08054198, flag0, flag1, sizeof(flag1));
    // Its online services (ALL.Net, Mucha, its v403 database server: the
    // card's pilot), the loader's (namcoEs1GundamServer.c); its own name and
    // connection hooks chained in front.
    namcoEs1NetInstall(&gundamNet);
    *(void **)&realGethostbyname = hookExecutableImportChained("gethostbyname", (void *)gameGethostbyname);
    *(void **)&realBind = hookExecutableImport("bind", (void *)gameBind);
    hookExecutableImport("system", (void *)gameSystem);
    if (getenv("GKE_ASSERT_TRACE"))
        hookExecutableImport("__assert_fail", (void *)gameAssertFail);
    *(void **)&realConnect = hookExecutableImportChained("connect", (void *)gameConnect);
    *(void **)&realSendto = hookExecutableImport("sendto", (void *)gameSendto);
    *(void **)&realRecvfrom = hookExecutableImport("recvfrom", (void *)gameRecvfrom);
    *(void **)&realAccept = hookExecutableImport("accept", (void *)gameAccept);
    *(void **)&realGetsockname = hookExecutableImport("getsockname", (void *)gameGetsockname);
    flatten = !(getenv("GKE_DOME") && atoi(getenv("GKE_DOME")));
    panorama = !(getenv("GKE_FLAT") && !atoi(getenv("GKE_FLAT")));
    if (getenv("GKE_FLAT_D"))
        flatD = atof(getenv("GKE_FLAT_D"));
    if (getenv("GKE_FLAT_TOP"))
        flatTop = atof(getenv("GKE_FLAT_TOP"));
    if (getenv("GKE_FLAT_BOTTOM"))
        flatBottom = atof(getenv("GKE_FLAT_BOTTOM"));
    hookExecutableImport("XOpenDisplay", (void *)gameOpenDisplay);
    *(void **)&realCreateWindow = hookExecutableImport("XCreateWindow", (void *)gameCreateWindow);
    hookExecutableImport("glXGetVideoSyncSGI", (void *)gameGetVideoSync);
    *(void **)&realMapWindow = hookExecutableImport("XMapWindow", (void *)gameMapWindow);
    *(void **)&realBindFramebuffer = hookExecutableImport("glBindFramebufferEXT", (void *)gameBindFramebuffer);
    *(void **)&realViewport = hookExecutableImport("glViewport", (void *)gameViewport);
    *(void **)&realTexImage2D = hookExecutableImport("glTexImage2D", (void *)gameTexImage2D);
    *(void **)&realTexSubImage2D = hookExecutableImport("glTexSubImage2D", (void *)gameTexSubImage2D);
    *(void **)&realBindTexture = dlsym(RTLD_DEFAULT, "glBindTexture");
    if (!(*(void **)&blitFramebuffer = dlsym(RTLD_DEFAULT, "glBlitFramebuffer")))
        *(void **)&blitFramebuffer = dlsym(RTLD_DEFAULT, "glBlitFramebufferEXT");
    if ((shotDir = getenv("GKE_SHOT")) && getenv("GKE_SHOT_PERIOD"))
        shotPeriod = atol(getenv("GKE_SHOT_PERIOD"));
    *(void **)&realSwapBuffers = hookExecutableImport("glXSwapBuffers", (void *)gameSwapBuffers);
    // (its online services' hooks: before its own, see above)
    *(void **)&realDeflateInit = hookExecutableImport("deflateInit_", (void *)gameDeflateInit);
    *(void **)&realDeflateInit2 = hookExecutableImport("deflateInit2_", (void *)gameDeflateInit2);
    *(void **)&realInflateInit = hookExecutableImport("inflateInit_", (void *)gameInflateInit);
    *(void **)&realInflateInit2 = hookExecutableImport("inflateInit2_", (void *)gameInflateInit2);
    hookExecutableImport("SSL_get_verify_result", (void *)gameSslGetVerifyResult);
    detour(0x0832ff6c, (void *)gameReplayFlag);
    if (getenv("GKE_NETLOG"))
        detour(0x083565fc, (void *)gameNetLog);
}
