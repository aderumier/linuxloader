// The AMD Geode LX's graphics, in software (IQ Paradise 2008).
//
// As the GX2 games (igsGeode.c), the game draws through IGS's DirectDraw-like
// layer, here on AMD's Cimarron library (linked in, stripped): its surfaces
// in the Geode's frame buffer (byte offsets from its base, cim_fb_ptr) or in
// system memory, its blits the library's gp_* calls, which write the GP's
// commands into a buffer at the frame buffer's end. Here the game's Cimarron
// setup maps plain memory where /dev/mem's windows were (the GP, VG, DF and
// VIP registers, a 64 MiB frame buffer), the display calls keep its pitch
// and offset, the vertical blank is 60 Hz, and the engine's state setters
// and operations the game uses are done on the frame buffer, 16 or 32 bits a
// pixel (RGB 565 or ARGB 8888): ROP3s with a solid pattern, the alpha
// equations, source colour keys, colour conversion from the source formats.
// The front surface (the display offset) shown after each of the game's
// frames (its back buffer's blit there).

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include "igsWin.h"
#else
#include <sys/mman.h>
#endif
#include <time.h>

#include "igs.h"
#include "igsGame.h"
#include "../log/log.h"
#include "../patching/flowControl.h"
#include "../../minhook/include/MinHook.h"

// (IQnet's surfaces fill 64 MB: the Geode LX's memory shared with the
// system, up to 254 MB; pages touched only)
#define FB_SIZE (256u << 20)
#define FB_PHYSICAL 0x40000000u

static const IgsGame *game;
static uint8_t *fb;

// the display (vg_*'s)
static uint32_t displayPitch, displayOffset;

// the engine's state (the setters')
static int bpp = 16;              // the destination's (gp_set_bpp)
static uint8_t rop = 0xcc;
static int alphaOn, alphaOperation, alphaType, alphaChannel, alphaApply;
static uint8_t alphaValue;
static uint32_t patternColor;
static int keyOn;
static uint32_t keyColor, keyMask; // (also the mono source's colours)
static uint32_t dstStride, srcStride;
static int srcFormat = 6;         // gp_set_source_format's (5:6:5)

static inline uint8_t *fbAt(uint32_t offset)
{
    return fb + (offset % FB_SIZE);
}

// --- pixels: ARGB 8888 inside ---

static inline uint32_t expand(uint32_t v, int bits)
{
    return v * 255 / ((1u << bits) - 1);
}

static inline uint32_t argb(uint32_t a, uint32_t r, uint32_t g, uint32_t b)
{
    return a << 24 | r << 16 | g << 8 | b;
}

// a pixel of a source format (gp_set_source_format's numbers, bit 4 BGR)
static uint32_t fromFormat(const uint8_t *p, int format)
{
    uint32_t v, out;
    switch (format & 0xf)
    {
    case 0: // 3:3:2
        v = p[0];
        out = argb(255, expand(v >> 5, 3), expand((v >> 2) & 7, 3), (v & 3) * 85);
        break;
    case 4: // 4:4:4:4
        v = p[0] | p[1] << 8;
        out = argb((v >> 12) * 17, ((v >> 8) & 15) * 17, ((v >> 4) & 15) * 17, (v & 15) * 17);
        break;
    case 5: // 1:5:5:5
        v = p[0] | p[1] << 8;
        out = argb(v & 0x8000 ? 255 : 0, expand((v >> 10) & 31, 5), expand((v >> 5) & 31, 5), expand(v & 31, 5));
        break;
    case 6: // 0:5:6:5
        v = p[0] | p[1] << 8;
        out = argb(255, expand(v >> 11, 5), expand((v >> 5) & 63, 6), expand(v & 31, 5));
        break;
    case 8: // 8:8:8:8
        out = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        break;
    default: // (indexed, YUV: not used)
        out = 0xff808080;
        break;
    }
    if (format & 0x10)
        out = (out & 0xff00ff00) | (out >> 16 & 0xff) | (out & 0xff) << 16;
    return out;
}

static inline int formatBytes(int format)
{
    switch (format & 0xf)
    {
    case 0:
    case 1:
        return 1;
    case 8:
        return 4;
    default:
        return 2;
    }
}

static inline uint32_t dstRead(const uint8_t *p)
{
    return bpp == 32 ? fromFormat(p, 8) : fromFormat(p, 6);
}

// a destination pixel's value (its own format) from ARGB 8888
static inline uint32_t dstValue(uint32_t c)
{
    if (bpp == 32)
        return c;
    return (c >> 8 & 0xf800) | (c >> 5 & 0x07e0) | (c >> 3 & 0x001f);
}

static inline uint32_t rawRead(const uint8_t *p)
{
    return bpp == 32 ? *(const uint32_t *)p : *(const uint16_t *)p;
}

static inline void rawWrite(uint8_t *p, uint32_t v)
{
    if (bpp == 32)
        *(uint32_t *)p = v;
    else
        *(uint16_t *)p = (uint16_t)v;
}

static inline uint32_t rop3(uint8_t r, uint32_t p, uint32_t s, uint32_t d)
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
        return 0xffffffff;
    }
    uint32_t out = 0;
    for (int i = 0; i < 8; i++)
        if (r & (1 << i))
            out |= (i & 4 ? p : ~p) & (i & 2 ? s : ~s) & (i & 1 ? d : ~d);
    return out;
}

static inline uint32_t mix(uint32_t x, unsigned a)
{
    return (x * a + 127) / 255;
}

// Cimarron's alpha equations (gp_set_alpha_operation): channel A the source
// (or, channel 1, the destination), B the other.
static uint32_t blend(uint32_t s, uint32_t d)
{
    uint32_t A = alphaChannel ? d : s, B = alphaChannel ? s : d;
    unsigned a;
    switch (alphaType)
    {
    case 0:
        a = A >> 24;
        break;
    case 1:
        a = B >> 24;
        break;
    case 2:
        a = alphaValue;
        break;
    case 3:
        a = 255;
        break;
    case 6:
        a = s >> 24;
        break;
    default: // (per colour components: their mean)
    {
        uint32_t c = alphaType == 4 ? A : B;
        a = ((c >> 16 & 255) + (c >> 8 & 255) + (c & 255)) / 3;
        break;
    }
    }
    uint32_t out = 0;
    for (int shift = 0; shift < 32; shift += 8)
    {
        uint32_t x = A >> shift & 255, y = B >> shift & 255, v;
        switch (alphaOperation)
        {
        case 0:
            v = mix(x, a);
            break;
        case 1:
            v = mix(y, 255 - a);
            break;
        case 2:
            v = x + mix(y, 255 - a);
            break;
        default:
            v = mix(x, a) + mix(y, 255 - a);
            break;
        }
        if (v > 255)
            v = 255;
        // (apply 1: the colours alone, the alpha A's; 2: the alpha alone)
        int isAlpha = shift == 24;
        if ((alphaApply == 1 && isAlpha) || (alphaApply == 2 && !isAlpha))
            v = x;
        out |= v << shift;
    }
    return out;
}

// One pixel written: s the source's colour (ARGB 8888), raw its value in
// its own format (for the colour key).
static inline void plot(uint8_t *dst, uint32_t s, uint32_t raw)
{
    if (keyOn && (raw & keyMask) == (keyColor & keyMask))
        return;
    if (alphaOn)
        rawWrite(dst, dstValue(blend(s, dstRead(dst))));
    else
        rawWrite(dst, rop3(rop, patternColor, dstValue(s), rawRead(dst)));
}

// --- the setters ---

__attribute__((force_align_arg_pointer)) static void setBpp(int b)
{
    bpp = b == 24 || b == 32 ? 32 : 16;
}

__attribute__((force_align_arg_pointer)) static void declareBlt(unsigned long flags)
{
    (void)flags;
}

__attribute__((force_align_arg_pointer)) static void writeParameters(void)
{
}

__attribute__((force_align_arg_pointer)) static void setRasterOperation(unsigned char r)
{
    rop = r;
    alphaOn = 0;
    keyOn = 0;
}

__attribute__((force_align_arg_pointer)) static void setAlphaOperation(int operation, int type, int channel, int apply,
                                                                       unsigned char alpha)
{
    alphaOn = 1;
    alphaOperation = operation;
    alphaType = type;
    alphaChannel = channel;
    alphaApply = apply;
    alphaValue = alpha;
    keyOn = 0;
}

__attribute__((force_align_arg_pointer)) static void setSolidPattern(unsigned long color)
{
    patternColor = (uint32_t)color;
}

__attribute__((force_align_arg_pointer)) static void setSourceTransparency(unsigned long color, unsigned long mask)
{
    keyOn = 1;
    keyColor = (uint32_t)color;
    keyMask = (uint32_t)mask;
}

__attribute__((force_align_arg_pointer)) static void setStrides(unsigned long dst, unsigned long src)
{
    dstStride = (uint32_t)dst;
    srcStride = (uint32_t)src;
}

__attribute__((force_align_arg_pointer)) static void setSourceFormat(int format)
{
    srcFormat = format;
}

// --- the operations ---

__attribute__((force_align_arg_pointer)) static void patternFill(unsigned long dstOffset, unsigned long width,
                                                                 unsigned long height)
{
    int bytes = bpp / 8;
    for (unsigned long y = 0; y < height; y++)
    {
        uint8_t *d = fbAt((uint32_t)(dstOffset + y * dstStride));
        for (unsigned long x = 0; x < width; x++)
        {
            uint8_t *p = d + x * bytes;
            rawWrite(p, rop3(rop, patternColor, 0, rawRead(p)));
        }
    }
}

// a rectangle of source rows (format, bytes a pixel, their stride) onto the
// destination; rows read whole first, in the order overlapping copies need
static void blit(unsigned long dstOffset, const uint8_t *src, long pitch, int format, unsigned long width,
                 unsigned long height, int bottomUp)
{
    static uint8_t row[4096 * 4];
    int sb = formatBytes(format), db = bpp / 8;
    if (width > sizeof(row) / 4)
        width = sizeof(row) / 4;
    for (unsigned long i = 0; i < height; i++)
    {
        unsigned long y = bottomUp ? height - 1 - i : i;
        memcpy(row, src + (long)y * pitch, width * sb);
        uint8_t *d = fbAt((uint32_t)(dstOffset + y * dstStride));
        for (unsigned long x = 0; x < width; x++)
        {
            const uint8_t *s = row + x * sb;
            uint32_t raw = sb == 4 ? *(const uint32_t *)s : sb == 2 ? *(const uint16_t *)s : *s;
            plot(d + x * db, fromFormat(s, format), raw);
        }
    }
}

static int dstFormat(void)
{
    return bpp == 32 ? 8 : 6;
}

__attribute__((force_align_arg_pointer)) static void screenToScreen(unsigned long dstOffset, unsigned long srcOffset,
                                                                    unsigned long width, unsigned long height,
                                                                    int flags)
{
    // (flags: 1 right to left, 2 bottom up; each row read whole before it
    // is written, the rows in the order given)
    blit(dstOffset, fbAt((uint32_t)srcOffset), srcStride, dstFormat(), width, height, (flags & 2) != 0);
}

__attribute__((force_align_arg_pointer)) static void screenToScreenConvert(unsigned long dstOffset,
                                                                           unsigned long srcOffset, unsigned long width,
                                                                           unsigned long height, int nibble)
{
    (void)nibble;
    blit(dstOffset, fbAt((uint32_t)srcOffset), srcStride, srcFormat, width, height, 0);
}

__attribute__((force_align_arg_pointer)) static void colorBitmapToScreen(unsigned long dstOffset, unsigned long srcX,
                                                                         unsigned long width, unsigned long height,
                                                                         const uint8_t *data, long pitch)
{
    blit(dstOffset, data + srcX * (bpp / 8), pitch, dstFormat(), width, height, 0);
}

__attribute__((force_align_arg_pointer)) static void colorConvert(unsigned long dstOffset, unsigned long srcX,
                                                                  unsigned long width, unsigned long height,
                                                                  const uint8_t *data, long pitch)
{
    blit(dstOffset, data + srcX * formatBytes(srcFormat), pitch, srcFormat, width, height, 0);
}

// 1 bit a pixel, the first the top bit, from bit srcX of each row: the mono
// source's foreground (the colour gp_set_source_transparency set) where set,
// the background (its mask) elsewhere unless transparent
__attribute__((force_align_arg_pointer)) static void monoBitmapToScreen(unsigned long dstOffset, unsigned long srcX,
                                                                        unsigned long width, unsigned long height,
                                                                        const uint8_t *data, long pitch)
{
    int db = bpp / 8, transparent = keyOn;
    for (unsigned long y = 0; y < height; y++)
    {
        uint8_t *d = fbAt((uint32_t)(dstOffset + y * dstStride));
        for (unsigned long x = 0; x < width; x++)
        {
            unsigned long bit = srcX + x;
            int on = data[(long)y * pitch + bit / 8] & (0x80 >> (bit & 7));
            if (!on && transparent)
                continue;
            uint32_t v = on ? keyColor : keyMask;
            rawWrite(d + x * db, alphaOn ? v : rop3(rop, patternColor, v, rawRead(d + x * db)));
        }
    }
}

// --- the hardware's setup and the display ---

static void **global(int index)
{
    return (void **)(uintptr_t)game->cimarron[index];
}

__attribute__((force_align_arg_pointer)) static void cimarronInit(void)
{
    static const int registers[] = {IGS_CIM_GP_PTR, IGS_CIM_VG_PTR, IGS_CIM_VID_PTR, IGS_CIM_VIP_PTR};
    fb = mmap(NULL, FB_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (fb == MAP_FAILED)
    {
        log_error("IGS Cimarron: cannot map its frame buffer");
        exit(1);
    }
    for (size_t i = 0; i < sizeof(registers) / sizeof(registers[0]); i++)
    {
        void *r = mmap(NULL, 0x4000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (r == MAP_FAILED)
        {
            log_error("IGS Cimarron: cannot map its registers");
            exit(1);
        }
        *global(registers[i]) = r;
    }
    // (the GP's BLT status, GP3_BLT_STATUS: never busy, its command buffer
    // empty, for IQnet's gp_wait_until_idle)
    ((volatile uint32_t *)*global(IGS_CIM_GP_PTR))[0x44 / 4] = 0x18;
    *global(IGS_CIM_FB_PTR) = fb;
    *global(IGS_CIM_CMD_BASE_PTR) = fb + FB_SIZE - (2u << 20);
    // (INIT_BASE_ADDRESSES: the frame buffer's, the GP's, VG's, DF's, VIP's
    // physical addresses, the frame buffer's size)
    uint32_t *bases = (uint32_t *)(uintptr_t)game->cimarron[IGS_CIM_BASES];
    bases[0] = FB_PHYSICAL;
    bases[1] = FB_PHYSICAL + FB_SIZE;
    bases[2] = FB_PHYSICAL + FB_SIZE + 0x4000;
    bases[3] = FB_PHYSICAL + FB_SIZE + 0x8000;
    bases[4] = FB_PHYSICAL + FB_SIZE + 0xc000;
    bases[5] = FB_SIZE;
    *(uint32_t *)(uintptr_t)game->cimarron[IGS_CIM_VMM_SIZE] = FB_SIZE - (2u << 20);
    printf("IGS Cimarron: the Geode LX in software, frame buffer %p\n", (void *)fb);
}

__attribute__((force_align_arg_pointer)) static int setCustomMode(unsigned long srcWidth, unsigned long srcHeight,
                                                                  unsigned long width, unsigned long height, int b,
                                                                  int hz, unsigned long flags)
{
    (void)srcWidth, (void)srcHeight, (void)flags;
    printf("IGS Cimarron: display mode %lux%lu, %d bits, %d Hz\n", width, height, b, hz);
    return 0;
}

__attribute__((force_align_arg_pointer)) static int setDisplayPitch(unsigned long pitch)
{
    displayPitch = (uint32_t)pitch;
    return 0;
}

__attribute__((force_align_arg_pointer)) static unsigned long getDisplayPitch(void)
{
    return displayPitch;
}

__attribute__((force_align_arg_pointer)) static int setDisplayOffset(unsigned long offset)
{
    displayOffset = (uint32_t)offset;
    return 0;
}

// The frame shown: the display's (DirectDraw's mode, its offset and pitch)
static int refreshSeen;
static void presentFrame(void)
{
    const uint8_t *dd = *(const uint8_t **)(uintptr_t)game->cimarron[IGS_CIM_DD];
    if (!fb || !dd)
        return;
    unsigned w = *(const uint16_t *)(dd + 0x10), h = *(const uint16_t *)(dd + 0x12);
    unsigned pitch = displayPitch ? displayPitch : w * (unsigned)(bpp / 8);
    if (displayOffset + (uint64_t)pitch * h > FB_SIZE)
        return;
    igsGeodePresent(fb + displayOffset, w, h, pitch, bpp, 0);
}

// 60 Hz, from the last one; the frame shown there by a game whose own frame
// function (refresh) is not called (IQnet's)
__attribute__((force_align_arg_pointer)) static int waitVerticalBlank(void)
{
    if (!refreshSeen)
        presentFrame();
    static struct timespec next;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (!next.tv_sec || now.tv_sec > next.tv_sec + 1)
        next = now;
    next.tv_nsec += 16666667;
    if (next.tv_nsec >= 1000000000)
    {
        next.tv_sec++;
        next.tv_nsec -= 1000000000;
    }
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
    return 0;
}

static void (*realRefresh)(void);

__attribute__((force_align_arg_pointer)) static void refresh(void)
{
    realRefresh();
    refreshSeen = 1;
    presentFrame();
}

void igsCimarronInstall(const IgsGame *g)
{
    static const struct
    {
        int index;
        void *function;
    } replaced[] = {
        {IGS_CIM_INIT, (void *)cimarronInit},
        {IGS_CIM_SET_MODE, (void *)setCustomMode},
        {IGS_CIM_SET_PITCH, (void *)setDisplayPitch},
        {IGS_CIM_GET_PITCH, (void *)getDisplayPitch},
        {IGS_CIM_SET_OFFSET, (void *)setDisplayOffset},
        {IGS_CIM_WAIT_VBLANK, (void *)waitVerticalBlank},
        {IGS_CIM_SET_BPP, (void *)setBpp},
        {IGS_CIM_DECLARE_BLT, (void *)declareBlt},
        {IGS_CIM_WRITE_PARAMETERS, (void *)writeParameters},
        {IGS_CIM_SET_RASTER_OPERATION, (void *)setRasterOperation},
        {IGS_CIM_SET_ALPHA_OPERATION, (void *)setAlphaOperation},
        {IGS_CIM_SET_SOLID_PATTERN, (void *)setSolidPattern},
        {IGS_CIM_SET_SOURCE_TRANSPARENCY, (void *)setSourceTransparency},
        {IGS_CIM_SET_STRIDES, (void *)setStrides},
        {IGS_CIM_SET_SOURCE_FORMAT, (void *)setSourceFormat},
        {IGS_CIM_PATTERN_FILL, (void *)patternFill},
        {IGS_CIM_SCREEN_TO_SCREEN, (void *)screenToScreen},
        {IGS_CIM_SCREEN_TO_SCREEN_CONVERT, (void *)screenToScreenConvert},
        {IGS_CIM_COLOR_BITMAP_TO_SCREEN, (void *)colorBitmapToScreen},
        {IGS_CIM_COLOR_CONVERT, (void *)colorConvert},
        {IGS_CIM_MONO_BITMAP_TO_SCREEN, (void *)monoBitmapToScreen},
    };
    game = g;
    for (size_t i = 0; i < sizeof(replaced) / sizeof(replaced[0]); i++)
        if (g->cimarron[replaced[i].index])
            detourFunction(g->cimarron[replaced[i].index], replaced[i].function);
    if (MH_CreateHook((void *)(uintptr_t)g->cimarron[IGS_CIM_REFRESH], (void *)refresh, (void **)&realRefresh) != MH_OK)
        log_error("IGS Cimarron: cannot hook the game's frame");
}
