// Percussion Master 3's camera (its players' photos, luvcview's V4L2 code
// linked in: grab_iInit, a thread grabbing frames, uvcGrab): a host without
// a webcam (Batocera's) has no /dev/video*, init_videoIn fails and the game
// stops on "Camera error!! ... 1-6. Camera test". A camera stood in for
// there, a grey 640x480 YUYV picture at 30 frames a second; a webcam the
// host has is still the game's.
//
// The game's struct vdIn (calloc'd by grab_iInit): +0 the fd, +4 the device
// name, +0x144 the last buffer's bytesused, +0x174 the mmap'd buffers'
// length, +0x194 their 4 addresses, +0x1a8 the frame (YUYV), +0x1b0 the grab
// method, +0x1b4 width, +0x1b8 height, +0x1bc fps, +0x1c0 the format,
// +0x1c4 framesizeIn, +0x1c8 isstreaming (the grab thread runs while set).

#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#include "igs.h"
#include "../log/log.h"
#include "../../minhook/include/MinHook.h"

#define VD_FD 0x000
#define VD_DEVICE 0x004
#define VD_BYTESUSED 0x144
#define VD_LENGTH 0x174
#define VD_FRAME 0x1a8
#define VD_WIDTH 0x1b4
#define VD_HEIGHT 0x1b8
#define VD_FPS 0x1bc
#define VD_FORMAT 0x1c0
#define VD_FRAMESIZE 0x1c4
#define VD_STREAMING 0x1c8

#define FIELD(vd, offset) (*(uint32_t *)((uint8_t *)(vd) + (offset)))
#define POINTER(vd, offset) (*(void **)((uint8_t *)(vd) + (offset)))

static int (*realInitVideoIn)(void *, int, int, int, int, int);
static int (*realUvcGrab)(void *);
static int (*realCloseV4l2)(void *);
static void *standIn; // the vdIn whose camera is ours

__attribute__((force_align_arg_pointer)) static int initVideoIn(void *vd, int width, int height, int fps,
                                                                int format, int grabMethod)
{
    int result = realInitVideoIn(vd, width, height, fps, format, grabMethod);
    if (result >= 0 || !vd || width <= 0 || height <= 0)
        return result;

    // (its failure freed the device name and closed what it opened)
    uint32_t size = (uint32_t)width * (uint32_t)height * 2;
    uint8_t *frame = malloc(size);
    if (!frame)
        return result;
    for (uint32_t i = 0; i < size; i += 4)
    {
        frame[i] = 0x50;     // Y
        frame[i + 1] = 0x80; // U
        frame[i + 2] = 0x50; // Y
        frame[i + 3] = 0x80; // V
    }
    FIELD(vd, VD_FD) = (uint32_t)-1;
    POINTER(vd, VD_DEVICE) = NULL;
    FIELD(vd, VD_LENGTH) = 0;
    POINTER(vd, VD_FRAME) = frame;
    FIELD(vd, VD_WIDTH) = (uint32_t)width;
    FIELD(vd, VD_HEIGHT) = (uint32_t)height;
    FIELD(vd, VD_FPS) = (uint32_t)(fps > 0 ? fps : 30);
    FIELD(vd, VD_FORMAT) = (uint32_t)format;
    FIELD(vd, VD_FRAMESIZE) = size;
    FIELD(vd, VD_BYTESUSED) = size;
    FIELD(vd, VD_STREAMING) = 1;
    standIn = vd;
    log_info("IGS: no camera, one stood in for (%dx%d)", width, height);
    return 0;
}

__attribute__((force_align_arg_pointer)) static int uvcGrab(void *vd)
{
    if (vd != standIn)
        return realUvcGrab(vd);
    uint32_t fps = FIELD(vd, VD_FPS);
    struct timespec wait = {0, 1000000000L / (fps ? fps : 30)};
    nanosleep(&wait, NULL);
    FIELD(vd, VD_BYTESUSED) = FIELD(vd, VD_FRAMESIZE);
    return 0;
}

__attribute__((force_align_arg_pointer)) static int closeV4l2(void *vd)
{
    if (vd != standIn)
        return realCloseV4l2(vd);
    FIELD(vd, VD_STREAMING) = 0;
    free(POINTER(vd, VD_FRAME));
    POINTER(vd, VD_FRAME) = NULL;
    standIn = NULL;
    return 0;
}

void igsCameraInstall(const IgsGame *game)
{
    if (!game->camera[0] || !game->camera[1] || !game->camera[2])
        return;
    if (MH_CreateHook((void *)(uintptr_t)game->camera[0], (void *)initVideoIn, (void **)&realInitVideoIn) != MH_OK ||
        MH_CreateHook((void *)(uintptr_t)game->camera[1], (void *)uvcGrab, (void **)&realUvcGrab) != MH_OK ||
        MH_CreateHook((void *)(uintptr_t)game->camera[2], (void *)closeV4l2, (void **)&realCloseV4l2) != MH_OK)
        log_error("IGS: cannot hook the game's camera");
}
