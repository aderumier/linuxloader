// The AMD Geode GX2's 2D engine, in software (Percussion Master Kids).
//
// The game draws through a DirectDraw-like layer on AMD's Durango library
// (linked in, its symbols kept): its surfaces in the Geode's frame buffer
// (offsets from its base, gfx_virt_fbptr) or in system memory, its blits
// the library's gfx2_* calls, which program the engine's registers. Here
// GX2Init maps plain memory where /dev/mem's windows were (registers and
// a 64 MiB frame buffer), the display mode calls do nothing, the engine's
// state setters and its four operations (pattern fill, screen to screen,
// colour bitmap to screen, text) are done on the frame buffer, 16 bits per
// pixel (RGB 565); GraphRefresh's front surface (lpDDPrimary) shown in an
// SDL 1.2 window each frame.

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "igs.h"
#include "igsGame.h"
#include "../graphics/fpsLimiter.h"
#include "../config/config.h"
#include "../log/log.h"
#include "../patching/flowControl.h"
#include "../../minhook/include/MinHook.h"

#define FB_SIZE (64u << 20)

static const IgsGame *game;
static uint8_t *fb;

// the engine's state (the setters')
static uint8_t rop = 0xcc;
static uint16_t patternColor, monoFg, monoBg;
static int monoTransparent;
static uint32_t srcPitch, dstPitch;
static uint32_t keyColor, keyMask;
static int keyActive;
static int alphaMode, alphaActive;
static uint8_t alphaValue;

static void *fbAt(uint32_t offset)
{
    return fb + (offset % FB_SIZE);
}

// ROP3: each result bit from the pattern, source and destination bits
static inline uint16_t rop3(uint8_t r, uint16_t p, uint16_t s, uint16_t d)
{
    switch (r)
    {
    case 0xcc:
        return s;
    case 0xf0:
        return p;
    case 0xaa:
        return d;
    case 0x00:
        return 0;
    case 0xff:
        return 0xffff;
    }
    uint16_t out = 0;
    for (int i = 0; i < 8; i++)
        if (r & (1 << i))
            out |= (uint16_t)((i & 4 ? p : ~p) & (i & 2 ? s : ~s) & (i & 1 ? d : ~d));
    return out;
}

static inline uint16_t blend565(uint16_t s, uint16_t d, unsigned a)
{
    unsigned sr = s >> 11, sg = (s >> 5) & 63, sb = s & 31;
    unsigned dr = d >> 11, dg = (d >> 5) & 63, db = d & 31;
    unsigned r = (sr * a + dr * (255 - a)) / 255, g = (sg * a + dg * (255 - a)) / 255,
             b = (sb * a + db * (255 - a)) / 255;
    return (uint16_t)(r << 11 | g << 5 | b);
}

static inline void plot(uint16_t *dst, uint16_t s)
{
    uint16_t v = rop3(rop, patternColor, s, *dst);
    if (alphaActive)
    {
        if (alphaValue == 0)
            return;
        if (alphaValue != 0xff)
            v = blend565(v, *dst, alphaValue);
    }
    *dst = v;
}

static inline int keyed(uint16_t s)
{
    return keyActive && (s & keyMask) == (keyColor & keyMask);
}

// --- the setters ---

__attribute__((force_align_arg_pointer)) static void setRasterOperation(unsigned char r)
{
    rop = r;
    alphaActive = 0;
}

__attribute__((force_align_arg_pointer)) static void setSolidPattern(unsigned long color)
{
    patternColor = (uint16_t)color;
    keyActive = 0;
}

__attribute__((force_align_arg_pointer)) static void setMonoSource(unsigned long bg, unsigned long fg, unsigned short transparent)
{
    monoBg = (uint16_t)bg;
    monoFg = (uint16_t)fg;
    monoTransparent = transparent != 0;
}

__attribute__((force_align_arg_pointer)) static void setSourceStride(unsigned short stride)
{
    srcPitch = stride;
}

__attribute__((force_align_arg_pointer)) static void setDestinationStride(unsigned short stride)
{
    dstPitch = stride;
}

__attribute__((force_align_arg_pointer)) static void setSourceTransparency(unsigned long color, unsigned long mask)
{
    keyColor = (uint32_t)color;
    keyMask = (uint32_t)mask;
    keyActive = color != 0 || mask != 0;
}

__attribute__((force_align_arg_pointer)) static void setAlphaMode(int mode)
{
    alphaMode = mode;
}

__attribute__((force_align_arg_pointer)) static void setAlphaValue(unsigned char value)
{
    alphaValue = value;
    // (mode 0: a constant blend; the others, per pixel alpha, unused at 16
    // bits per pixel)
    alphaActive = alphaMode == 0;
}

// --- the operations ---

__attribute__((force_align_arg_pointer)) static void patternFill(unsigned long dstOffset, unsigned short width, unsigned short height)
{
    for (unsigned y = 0; y < height; y++)
    {
        uint16_t *d = fbAt((uint32_t)dstOffset + y * dstPitch);
        for (unsigned x = 0; x < width; x++)
            plot(d + x, 0);
    }
}

__attribute__((force_align_arg_pointer)) static void screenToScreen(unsigned long srcOffset, unsigned long dstOffset,
                                                                    unsigned short width, unsigned short height,
                                                                    int flags)
{
    static uint16_t row[4096];
    (void)flags; // (overlap: each row read whole before it is written)
    if (width > sizeof(row) / sizeof(row[0]))
        width = sizeof(row) / sizeof(row[0]);
    // rows in the order that keeps overlapping copies right
    int up = dstOffset > srcOffset;
    for (unsigned i = 0; i < height; i++)
    {
        unsigned y = up ? height - 1 - i : i;
        memcpy(row, fbAt((uint32_t)srcOffset + y * srcPitch), width * 2u);
        uint16_t *d = fbAt((uint32_t)dstOffset + y * dstPitch);
        for (unsigned x = 0; x < width; x++)
            if (!keyed(row[x]))
                plot(d + x, row[x]);
    }
}

__attribute__((force_align_arg_pointer)) static void colorBitmapToScreen(unsigned short srcX, unsigned short srcY,
                                                                         unsigned long dstOffset, unsigned short width,
                                                                         unsigned short height, const uint8_t *data,
                                                                         short pitch)
{
    for (unsigned y = 0; y < height; y++)
    {
        const uint16_t *s = (const uint16_t *)(data + (srcY + y) * pitch + srcX * 2);
        uint16_t *d = fbAt((uint32_t)dstOffset + y * dstPitch);
        for (unsigned x = 0; x < width; x++)
            if (!keyed(s[x]))
                plot(d + x, s[x]);
    }
}

__attribute__((force_align_arg_pointer)) static void textBlt(unsigned long dstOffset, unsigned short width,
                                                             unsigned short height, const uint8_t *data)
{
    unsigned bytes = (width + 7u) / 8u;
    for (unsigned y = 0; y < height; y++)
    {
        uint16_t *d = fbAt((uint32_t)dstOffset + y * dstPitch);
        for (unsigned x = 0; x < width; x++)
        {
            int on = data[y * bytes + x / 8] & (0x80 >> (x & 7));
            if (!on && monoTransparent)
                continue;
            plot(d + x, on ? monoFg : monoBg);
        }
    }
}

// --- the hardware's setup ---

__attribute__((force_align_arg_pointer)) static void gx2Init(void)
{
    void *regs = mmap(NULL, 0x4000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    void *gp = mmap(NULL, 0x4000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    void *vid = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    fb = mmap(NULL, FB_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (regs == MAP_FAILED || gp == MAP_FAILED || vid == MAP_FAILED || fb == MAP_FAILED)
    {
        log_error("IGS Geode: cannot map its memory");
        exit(1);
    }
    *(void **)(uintptr_t)game->geode[IGS_GEODE_VIRT_REGPTR] = regs;
    *(void **)(uintptr_t)game->geode[IGS_GEODE_VIRT_SPPTR] = regs;
    *(void **)(uintptr_t)game->geode[IGS_GEODE_VIRT_GPPTR] = gp;
    *(void **)(uintptr_t)game->geode[IGS_GEODE_VIRT_VIDPTR] = vid;
    *(void **)(uintptr_t)game->geode[IGS_GEODE_VIRT_FBPTR] = fb;
    printf("IGS Geode: the GX2 in software, frame buffer %p\n", (void *)fb);
}

__attribute__((force_align_arg_pointer)) static int nothing(void)
{
    return 0;
}

__attribute__((force_align_arg_pointer)) static int setDisplayMode(int width, int height, int bpp, int hz)
{
    printf("IGS Geode: display mode %dx%d, %d bits, %d Hz\n", width, height, bpp, hz);
    return 0;
}

// the game's DirectDraw layer's messages (its errors), shown
__attribute__((force_align_arg_pointer)) static void ddMessage(const char *message)
{
    printf("IGS Geode: DirectDraw: %s\n", message ? message : "?");
}

__attribute__((force_align_arg_pointer)) static void delayMilliseconds(unsigned long ms)
{
    usleep((useconds_t)ms * 1000);
}

// --- the picture ---

typedef struct
{
    uint32_t flags;
    int w, h;
    uint16_t pitch;
    uint16_t pad;
    void *pixels;
} Surface12Head; // (SDL 1.2's SDL_Surface: flags, format, w, h, pitch, pixels)

static void (*realGraphRefresh)(void);
static int mouseX, mouseY, mouseHeld;

void igsGeodeMouse(int *x, int *y, int *held)
{
    *x = __atomic_load_n(&mouseX, __ATOMIC_RELAXED);
    *y = __atomic_load_n(&mouseY, __ATOMIC_RELAXED);
    *held = __atomic_load_n(&mouseHeld, __ATOMIC_RELAXED);
}
static void (*realVideoMemoryInit)(void);

// (its video memory, to the frame buffer's base + 14 MiB on the cabinet,
// short of its surfaces here: to the end of this one's 64 MiB)
__attribute__((force_align_arg_pointer)) static void videoMemoryInit(void)
{
    realVideoMemoryInit();
    *(uint8_t **)(uintptr_t)game->geode[IGS_GEODE_VMM_END] = fb + FB_SIZE - 1;
}

static void present(void)
{
    static void *(*setVideoMode)(int, int, int, uint32_t);
    static int (*lockSurface)(void *), (*flip)(void *);
    static void (*unlockSurface)(void *), (*pumpEvents)(void);
    static void *screen;
    static int failed;

    const uint8_t *primary = *(const uint8_t **)(uintptr_t)game->geode[IGS_GEODE_PRIMARY];
    if (!primary || failed)
        return;
    const uint16_t *pixels = *(const uint16_t **)(primary + 0x18);
    unsigned pitch = *(const uint16_t *)(primary + 0x14), w = *(const uint16_t *)(primary + 0xe),
             h = *(const uint16_t *)(primary + 0x10);
    if (!pixels || !w || !h)
        return;
    if (!screen)
    {
        int (*initSubSystem)(uint32_t) = dlsym(RTLD_DEFAULT, "SDL_InitSubSystem");
        setVideoMode = dlsym(RTLD_DEFAULT, "SDL_SetVideoMode");
        lockSurface = dlsym(RTLD_DEFAULT, "SDL_LockSurface");
        unlockSurface = dlsym(RTLD_DEFAULT, "SDL_UnlockSurface");
        flip = dlsym(RTLD_DEFAULT, "SDL_Flip");
        pumpEvents = dlsym(RTLD_DEFAULT, "SDL_PumpEvents");
        if (!initSubSystem || !setVideoMode || !lockSurface || !unlockSurface || !flip ||
            initSubSystem(0x20 /* SDL_INIT_VIDEO */) != 0 ||
            !(screen = setVideoMode((int)w, (int)h, 16, getConfig()->fullscreen ? 0x80000000u : 0)))
        {
            log_error("IGS Geode: no SDL 1.2 window");
            failed = 1;
            return;
        }
    }
    if (lockSurface(screen) == 0)
    {
        const int *head = (const int *)screen; // flags, format, w, h, pitch (u16), pixels
        uint16_t spitch = *(const uint16_t *)(head + 4);
        uint8_t *out = *(uint8_t **)((const uint8_t *)screen + 20);
        for (unsigned y = 0; y < h; y++)
            memcpy(out + y * spitch, (const uint8_t *)pixels + y * pitch, w * 2u);
        unlockSurface(screen);
        flip(screen);
    }
    if (pumpEvents)
        pumpEvents();
    // (the mouse, for EZ Touch's touch screen)
    static uint8_t (*getMouseState)(int *, int *);
    if (!getMouseState)
        getMouseState = dlsym(RTLD_DEFAULT, "SDL_GetMouseState");
    if (getMouseState)
    {
        int mx = 0, my = 0;
        uint8_t buttons = getMouseState(&mx, &my);
        __atomic_store_n(&mouseX, mx, __ATOMIC_RELAXED);
        __atomic_store_n(&mouseY, my, __ATOMIC_RELAXED);
        __atomic_store_n(&mouseHeld, (buttons & 1) != 0, __ATOMIC_RELAXED);
    }
    if (getConfig()->fpsLimiter)
        frameTiming();
}

__attribute__((force_align_arg_pointer)) static void graphRefresh(void)
{
    realGraphRefresh();
    present();
}

void igsGeodeInstall(const IgsGame *g)
{
    static const struct
    {
        int index;
        void *function;
    } replaced[] = {
        {IGS_GEODE_GX2INIT, (void *)gx2Init},
        {IGS_GEODE_SET_DISPLAY_MODE, (void *)setDisplayMode},
        {IGS_GEODE_SET_CRT_ENABLE, (void *)nothing},
        {IGS_GEODE_SET_DISPLAY_PITCH, (void *)nothing},
        {IGS_GEODE_DELAY, (void *)delayMilliseconds},
        {IGS_GEODE_SET_RASTER_OPERATION, (void *)setRasterOperation},
        {IGS_GEODE_SET_SOLID_PATTERN, (void *)setSolidPattern},
        {IGS_GEODE_SET_MONO_SOURCE, (void *)setMonoSource},
        {IGS_GEODE_SET_SOURCE_STRIDE, (void *)setSourceStride},
        {IGS_GEODE_SET_DESTINATION_STRIDE, (void *)setDestinationStride},
        {IGS_GEODE_SET_SOURCE_TRANSPARENCY, (void *)setSourceTransparency},
        {IGS_GEODE_SET_ALPHA_MODE, (void *)setAlphaMode},
        {IGS_GEODE_SET_ALPHA_VALUE, (void *)setAlphaValue},
        {IGS_GEODE_PATTERN_FILL, (void *)patternFill},
        {IGS_GEODE_SCREEN_TO_SCREEN, (void *)screenToScreen},
        {IGS_GEODE_COLOR_BITMAP_TO_SCREEN, (void *)colorBitmapToScreen},
        {IGS_GEODE_TEXT_BLT, (void *)textBlt},
    };
    game = g;
    if (g->geode[IGS_GEODE_DD_MESSAGE])
        detourFunction(g->geode[IGS_GEODE_DD_MESSAGE], (void *)ddMessage);
    for (size_t i = 0; i < sizeof(replaced) / sizeof(replaced[0]); i++)
        if (g->geode[replaced[i].index]) // (EZ Touch: no CRT enable)
            detourFunction(g->geode[replaced[i].index], replaced[i].function);
    if (g->geode[IGS_GEODE_VIDEO_MEMORY_INIT] &&
        MH_CreateHook((void *)(uintptr_t)g->geode[IGS_GEODE_VIDEO_MEMORY_INIT], (void *)videoMemoryInit,
                      (void **)&realVideoMemoryInit) != MH_OK)
        log_error("IGS Geode: cannot hook VideoMemoryInit");
    if (MH_CreateHook((void *)(uintptr_t)g->geode[IGS_GEODE_GRAPH_REFRESH], (void *)graphRefresh,
                      (void **)&realGraphRefresh) != MH_OK)
        log_error("IGS Geode: cannot hook GraphRefresh");
}
