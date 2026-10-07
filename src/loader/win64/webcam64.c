// The webcams of the 64-bit games on Windows, which has no /dev/video (as
// ../common/webcamWin.c for the 32-bit ones): SDL's cameras (Media
// Foundation) are /dev/video0.., listed by "ls -1 /dev/video*", and their
// V4L2 streaming calls (the x86-64 structures), mmap, select and poll are
// answered from them. As Nitro Trucks' player photos ask: YUYV, mmap'd
// buffers, select() then VIDIOC_DQBUF. Only for the games whose descriptor
// says so (lxCamEnabled); the others see no webcam.
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>
#include "ll64.h"

int lxCamEnabled;
static int camUsed; // a camera was opened: see lxCamShutdown

#define VIDEO_PREFIX "/dev/video"
#define CAM_FD_BASE 940 // below FD_SETSIZE: the games select() on them
#define MAX_HANDLES 16
#define MAX_BUFFERS 16
#define BUFFER_ALIGN 4096
#define CAMERA_RATE 30

// The x86-64 V4L2 requests and structures.
#define VIDIOC_QUERYCAP 0x80685600u
#define VIDIOC_G_FMT 0xc0d05604u
#define VIDIOC_S_FMT 0xc0d05605u
#define VIDIOC_TRY_FMT 0xc0d05640u
#define VIDIOC_REQBUFS 0xc0145608u
#define VIDIOC_QUERYBUF 0xc0585609u
#define VIDIOC_QBUF 0xc058560fu
#define VIDIOC_DQBUF 0xc0585611u
#define VIDIOC_STREAMON 0x40045612u
#define VIDIOC_STREAMOFF 0x40045613u

#define CAP_VIDEO_CAPTURE 0x00000001u
#define CAP_READWRITE 0x01000000u
#define CAP_STREAMING 0x04000000u
#define CAP_DEVICE_CAPS 0x80000000u
#define BUF_TYPE_VIDEO_CAPTURE 1u
#define MEMORY_MMAP 1u
#define FIELD_NONE 1u
#define PIX_FMT_YUYV 0x56595559u
#define COLORSPACE_SRGB 8u
#define BUF_FLAG_MAPPED 0x1u
#define BUF_FLAG_QUEUED 0x2u
#define BUF_FLAG_DONE 0x4u

// Linux's errno numbers.
#define L_ENOENT 2
#define L_EIO 5
#define L_EBADF 9
#define L_EAGAIN 11
#define L_ENOMEM 12
#define L_EINVAL 22
#define L_EMFILE 24

typedef struct
{
    char driver[16], card[32], busInfo[32];
    uint32_t version, capabilities, deviceCaps, reserved[3];
} V4l2Capability;

typedef struct
{
    uint32_t type, pad;
    uint32_t width, height, pixelFormat, field, bytesPerLine, sizeImage, colorspace;
    uint8_t rest[200 - 28];
} V4l2Format;

typedef struct
{
    uint32_t count, type, memory, capabilities, flags;
} V4l2RequestBuffers;

typedef struct
{
    uint32_t index, type, bytesUsed, flags, field, pad;
    int64_t seconds, microseconds;
    uint32_t timecode[4];
    uint32_t sequence, memory;
    uint64_t offset; // union m: .offset in its low half
    uint32_t length, reserved2, reserved, pad2;
} V4l2Buffer;

_Static_assert(sizeof(V4l2Capability) == 104 && sizeof(V4l2Format) == 208 && sizeof(V4l2RequestBuffers) == 20 &&
                   sizeof(V4l2Buffer) == 88,
               "the x86-64 V4L2 structures");

typedef struct
{
    int used;
    SDL_CameraID camera;
    uint32_t width, height, bytesPerLine, sizeImage;
    uint32_t bufferCount, sequence;
    uint8_t *buffers[MAX_BUFFERS];
    int queued[MAX_BUFFERS];
    SDL_Camera *stream;
    SDL_Surface *pending; // a frame acquired by select/poll, for DQBUF
    Uint64 pendingTime;
} Handle;

static Handle handles[MAX_HANDLES];
static SRWLOCK lock = SRWLOCK_INIT;

static void enter(void) { AcquireSRWLockExclusive(&lock); }
static void leave(void) { ReleaseSRWLockExclusive(&lock); }

static int fail(int error)
{
    lxSetErrno(error);
    return -1;
}

// SDL's cameras without the light guns' (a Sinden's camera is a webcam too,
// one that sees the screen): compacted in place, the new count returned.
static int withoutGunCameras(SDL_CameraID *ids, int n)
{
    int kept = 0;
    for (int i = 0; ids && i < n; i++)
    {
        const char *name = SDL_GetCameraName(ids[i]);
        if (!name || !SDL_strcasestr(name, "sinden"))
            ids[kept++] = ids[i];
    }
    return kept;
}

// SDL's cameras, read again once a second at most.
static SDL_CameraID *cameras(int *count)
{
    static SDL_CameraID *ids;
    static int n, started;
    static ULONGLONG lastRead;
    ULONGLONG now = GetTickCount64();
    if (!started)
    {
        started = SDL_InitSubSystem(SDL_INIT_CAMERA) ? 1 : -1;
        if (started < 0)
            lxLog("webcam: no SDL cameras: %s\n", SDL_GetError());
        else
            lxLog("webcam: SDL camera driver %s\n", SDL_GetCurrentCameraDriver());
    }
    if (started < 0)
    {
        *count = 0;
        return NULL;
    }
    if (!lastRead || now - lastRead >= 1000)
    {
        SDL_free(ids);
        ids = SDL_GetCameras(&n);
        lastRead = now;
        n = ids ? withoutGunCameras(ids, n) : 0;
    }
    *count = n;
    return ids;
}

int lxCamList(char *buf, size_t size)
{
    int count, used = 0;
    SDL_CameraID *ids;
    buf[0] = 0;
    if (!lxCamEnabled)
        return 0;
    enter();
    ids = cameras(&count);
    for (int i = 0; ids && i < count && used + 16 < (int)size; i++)
        used += snprintf(buf + used, size - used, VIDEO_PREFIX "%d\n", i);
    leave();
    lxLog("webcam: %d camera(s)\n", count);
    return used;
}

int lxCamIsPath(const char *path)
{
    const char *n;
    if (!lxCamEnabled || !path || strncmp(path, VIDEO_PREFIX, sizeof(VIDEO_PREFIX) - 1))
        return 0;
    n = path + sizeof(VIDEO_PREFIX) - 1;
    if (!*n)
        return 0;
    for (; *n; n++)
        if (*n < '0' || *n > '9')
            return 0;
    return 1;
}

int lxCamOpen(const char *path)
{
    int count, n = atoi(path + sizeof(VIDEO_PREFIX) - 1), fd = -1;
    SDL_CameraID *ids;
    enter();
    ids = cameras(&count);
    if (!ids || n >= count)
        fd = fail(L_ENOENT);
    else
    {
        for (int i = 0; i < MAX_HANDLES; i++)
            if (!handles[i].used)
            {
                memset(&handles[i], 0, sizeof(handles[i]));
                handles[i].used = 1;
                handles[i].camera = ids[n];
                fd = CAM_FD_BASE + i;
                camUsed = 1;
                break;
            }
        if (fd < 0)
            fail(L_EMFILE);
    }
    leave();
    return fd;
}

static Handle *handleOf(int fd)
{
    int i = fd - CAM_FD_BASE;
    return i >= 0 && i < MAX_HANDLES && handles[i].used ? &handles[i] : NULL;
}

int lxCamIsFd(int fd)
{
    return fd >= CAM_FD_BASE && fd < CAM_FD_BASE + MAX_HANDLES && handles[fd - CAM_FD_BASE].used;
}

static void stopStream(Handle *h)
{
    if (h->pending)
        SDL_ReleaseCameraFrame(h->stream, h->pending);
    h->pending = NULL;
    if (h->stream)
    {
        SDL_CloseCamera(h->stream);
        h->stream = NULL;
        lxLog("webcam: stream stopped\n");
    }
    memset(h->queued, 0, sizeof(h->queued));
}

static void freeBuffers(Handle *h)
{
    for (int i = 0; i < MAX_BUFFERS; i++)
        if (h->buffers[i])
        {
            VirtualFree(h->buffers[i], 0, MEM_RELEASE);
            h->buffers[i] = NULL;
        }
    h->bufferCount = 0;
}

int lxCamClose(int fd)
{
    enter();
    Handle *h = handleOf(fd);
    if (h)
    {
        stopStream(h);
        freeBuffers(h);
        h->used = 0;
    }
    leave();
    return h ? 0 : fail(L_EBADF);
}

static uint32_t bufferStride(const Handle *h)
{
    return (h->sizeImage + BUFFER_ALIGN - 1) & ~(uint32_t)(BUFFER_ALIGN - 1);
}

void *lxCamMmap(int fd, int64_t offset)
{
    void *mapped = NULL;
    enter();
    Handle *h = handleOf(fd);
    if (h && h->sizeImage && offset >= 0 && (uint64_t)offset / bufferStride(h) < h->bufferCount)
        mapped = h->buffers[(uint64_t)offset / bufferStride(h)];
    leave();
    return mapped;
}

int lxCamIsMapped(const void *addr)
{
    int mapped = 0;
    enter();
    for (int i = 0; i < MAX_HANDLES && !mapped; i++)
        for (int b = 0; handles[i].used && b < MAX_BUFFERS; b++)
            mapped |= addr && handles[i].buffers[b] == addr;
    leave();
    return mapped;
}

static void setFormat(Handle *h, V4l2Format *format, int store)
{
    // Even widths: YUYV pairs its pixels.
    uint32_t width = format->width ? format->width & ~1u : 640, height = format->height ? format->height : 480;
    format->width = width;
    format->height = height;
    format->pixelFormat = PIX_FMT_YUYV;
    format->field = FIELD_NONE;
    format->bytesPerLine = width * 2;
    format->sizeImage = width * height * 2;
    format->colorspace = COLORSPACE_SRGB;
    if (store)
    {
        h->width = width;
        h->height = height;
        h->bytesPerLine = format->bytesPerLine;
        h->sizeImage = format->sizeImage;
    }
}

static int copyFrame(Handle *h, SDL_Surface *frame, uint8_t *dst)
{
    SDL_Surface *converted = NULL;
    if (frame->format != SDL_PIXELFORMAT_YUY2)
    {
        if (!(converted = SDL_ConvertSurface(frame, SDL_PIXELFORMAT_YUY2)))
            return 0;
        frame = converted;
    }
    uint32_t bytes = (uint32_t)frame->w * 2 < h->bytesPerLine ? (uint32_t)frame->w * 2 : h->bytesPerLine;
    uint32_t lines = (uint32_t)frame->h < h->height ? (uint32_t)frame->h : h->height;
    for (uint32_t y = 0; y < lines; y++)
        memcpy(dst + y * h->bytesPerLine, (const uint8_t *)frame->pixels + y * (uint32_t)frame->pitch, bytes);
    if (converted)
        SDL_DestroySurface(converted);
    return 1;
}

// A frame is there (kept for DQBUF): 1.
static int frameReady(Handle *h)
{
    if (!h->stream)
        return 0;
    if (!h->pending)
        h->pending = SDL_AcquireCameraFrame(h->stream, &h->pendingTime);
    return h->pending != NULL;
}

static int ioctlLocked(Handle *h, uint32_t request, void *arg)
{
    switch (request)
    {
    case VIDIOC_QUERYCAP:
    {
        V4l2Capability *cap = arg;
        const char *name = SDL_GetCameraName(h->camera);
        memset(cap, 0, sizeof(*cap));
        snprintf(cap->driver, sizeof(cap->driver), "uvcvideo");
        snprintf(cap->card, sizeof(cap->card), "%s", name ? name : "Webcam");
        snprintf(cap->busInfo, sizeof(cap->busInfo), "usb");
        cap->version = 0x00050000;
        cap->deviceCaps = CAP_VIDEO_CAPTURE | CAP_STREAMING;
        cap->capabilities = cap->deviceCaps | CAP_DEVICE_CAPS;
        return 0;
    }
    case VIDIOC_G_FMT:
    case VIDIOC_S_FMT:
    case VIDIOC_TRY_FMT:
    {
        V4l2Format *format = arg;
        if (format->type != BUF_TYPE_VIDEO_CAPTURE)
            return fail(L_EINVAL);
        if (request == VIDIOC_G_FMT)
        {
            format->width = h->width;
            format->height = h->height;
        }
        setFormat(h, format, request == VIDIOC_S_FMT);
        return 0;
    }
    case VIDIOC_REQBUFS:
    {
        V4l2RequestBuffers *req = arg;
        if (req->type != BUF_TYPE_VIDEO_CAPTURE || req->memory != MEMORY_MMAP || !h->sizeImage)
            return fail(L_EINVAL);
        stopStream(h);
        freeBuffers(h);
        if (req->count > MAX_BUFFERS)
            req->count = MAX_BUFFERS;
        for (uint32_t i = 0; i < req->count; i++)
            if (!(h->buffers[i] = VirtualAlloc(NULL, bufferStride(h), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)))
            {
                freeBuffers(h);
                return fail(L_ENOMEM);
            }
        h->bufferCount = req->count;
        req->capabilities = 1; // V4L2_BUF_CAP_SUPPORTS_MMAP
        return 0;
    }
    case VIDIOC_QUERYBUF:
    {
        V4l2Buffer *buffer = arg;
        if (buffer->type != BUF_TYPE_VIDEO_CAPTURE || buffer->index >= h->bufferCount)
            return fail(L_EINVAL);
        buffer->memory = MEMORY_MMAP;
        buffer->offset = (uint64_t)buffer->index * bufferStride(h);
        buffer->length = h->sizeImage;
        buffer->field = FIELD_NONE;
        buffer->bytesUsed = 0;
        buffer->flags = BUF_FLAG_MAPPED | (h->queued[buffer->index] ? BUF_FLAG_QUEUED : 0);
        return 0;
    }
    case VIDIOC_QBUF:
    {
        V4l2Buffer *buffer = arg;
        if (buffer->type != BUF_TYPE_VIDEO_CAPTURE || buffer->index >= h->bufferCount)
            return fail(L_EINVAL);
        h->queued[buffer->index] = 1;
        buffer->flags = BUF_FLAG_MAPPED | BUF_FLAG_QUEUED;
        return 0;
    }
    case VIDIOC_STREAMON:
    {
        SDL_CameraSpec spec;
        if (h->stream)
            return 0;
        if (!h->sizeImage || !h->bufferCount)
            return fail(L_EINVAL);
        memset(&spec, 0, sizeof(spec));
        spec.format = SDL_PIXELFORMAT_YUY2;
        spec.colorspace = SDL_COLORSPACE_UNKNOWN;
        spec.width = (int)h->width;
        spec.height = (int)h->height;
        spec.framerate_numerator = CAMERA_RATE;
        spec.framerate_denominator = 1;
        if (!(h->stream = SDL_OpenCamera(h->camera, &spec)))
        {
            lxLog("webcam: cannot open %s: %s\n", SDL_GetCameraName(h->camera), SDL_GetError());
            return fail(L_EIO);
        }
        h->sequence = 0;
        lxLog("webcam: streaming %s at %ux%u\n", SDL_GetCameraName(h->camera), h->width, h->height);
        return 0;
    }
    case VIDIOC_STREAMOFF:
        stopStream(h);
        return 0;
    case VIDIOC_DQBUF:
    {
        V4l2Buffer *buffer = arg;
        uint32_t index = 0;
        if (!h->stream)
            return fail(L_EINVAL);
        while (index < h->bufferCount && !h->queued[index])
            index++;
        if (index == h->bufferCount || !frameReady(h))
            return fail(L_EAGAIN);
        int copied = copyFrame(h, h->pending, h->buffers[index]);
        Uint64 timestamp = h->pendingTime;
        SDL_ReleaseCameraFrame(h->stream, h->pending);
        h->pending = NULL;
        if (!copied)
            return fail(L_EAGAIN);
        h->queued[index] = 0;
        memset(buffer, 0, sizeof(*buffer));
        buffer->index = index;
        buffer->type = BUF_TYPE_VIDEO_CAPTURE;
        buffer->bytesUsed = h->sizeImage;
        buffer->flags = BUF_FLAG_MAPPED | BUF_FLAG_DONE;
        buffer->field = FIELD_NONE;
        buffer->seconds = (int64_t)(timestamp / 1000000000u);
        buffer->microseconds = (int64_t)(timestamp % 1000000000u / 1000u);
        buffer->sequence = h->sequence++;
        buffer->memory = MEMORY_MMAP;
        buffer->offset = (uint64_t)index * bufferStride(h);
        buffer->length = h->sizeImage;
        return 0;
    }
    default:
        lxTraceLog("webcam: ioctl %#x refused\n", request);
        return fail(L_EINVAL);
    }
}

int lxCamIoctl(int fd, unsigned long request, void *arg)
{
    enter();
    Handle *h = handleOf(fd);
    int r = h ? ioctlLocked(h, (uint32_t)request, arg) : fail(L_EBADF);
    leave();
    return r;
}

// Whether a camera fd has a frame, waiting up to ms for one (-1: no limit).
int lxCamWait(int fd, int ms)
{
    ULONGLONG until = ms < 0 ? ~0ull : GetTickCount64() + (ULONGLONG)ms;
    for (;;)
    {
        enter();
        Handle *h = handleOf(fd);
        int ready = h && frameReady(h), streaming = h && h->stream;
        leave();
        if (ready || !streaming || GetTickCount64() >= until)
            return ready;
        Sleep(2);
    }
}

// At exit: the streams stopped and the cameras closed, while the threads
// still run (ExitProcess kills them first, and Media Foundation's cleanup
// then waits for its own: the process lingers with the camera on). 1 when a
// camera was ever opened: the caller then ends the process without the DLLs'
// cleanup.
int lxCamShutdown(void)
{
    if (!camUsed)
        return 0;
    enter();
    for (int i = 0; i < MAX_HANDLES; i++)
        if (handles[i].used)
            stopStream(&handles[i]);
    leave();
    lxLog("webcam: closed at exit\n");
    return 1;
}
