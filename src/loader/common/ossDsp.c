// OSS /dev/dsp emulation on top of SDL3 audio, for the PC-based arcade
// systems: the Raw Thrills g5 engine's JPS sound engine, the OSS backend of
// the OpenAL the Namco ES1 games ship, the Teamplay and Global VR games.
// The games only use the basic OSS API: format/channels/rate setup, fragment
// setup, GETOSPACE, mixer volume ioctls and blocking writes. The IGS games
// open /dev/mixer too: see ossMixerIsPath.

#if !defined(_WIN32) && !defined(__MINGW32__)
#include <dlfcn.h>
#include <signal.h>
#endif
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32) && !defined(__MINGW32__)
#include <sys/soundcard.h>
#else
// The Linux soundcard definitions the games were built against.
// (fields in <sys/soundcard.h>'s order: the game reads them by offset)
typedef struct
{
    int fragments;
    int fragstotal;
    int fragsize;
    int bytes;
} audio_buf_info;
typedef struct
{
    int bytes;
    int blocks;
    int ptr;
} count_info;
// <sys/soundcard.h>'s values (i386).
#define AFMT_U8 0x00000008
#define AFMT_S16_LE 0x00000010
#define SNDCTL_DSP_RESET 0x00005000
#define SNDCTL_DSP_SYNC 0x00005001
#define SNDCTL_DSP_SPEED 0xc0045002
#define SNDCTL_DSP_STEREO 0xc0045003
#define SNDCTL_DSP_GETBLKSIZE 0xc0045004
#define SNDCTL_DSP_SETFMT 0xc0045005
#define SNDCTL_DSP_CHANNELS 0xc0045006
#define SNDCTL_DSP_SETFRAGMENT 0xc004500a
#define SNDCTL_DSP_GETFMTS 0x8004500b
#define SNDCTL_DSP_GETOSPACE 0x8010500c
#define SNDCTL_DSP_GETODELAY 0x80045017
#define SNDCTL_DSP_GETOPTR 0x800c5012
#endif
#include <unistd.h>

#include <SDL3/SDL.h>

#include "ossDsp.h"
#include "../rawthrills/rawthrills.h"
#include "../namco/namcoEs1.h"
#include "../teamplay/teamplay.h"
#include "../globalvr/gvr.h"
#include "../igs/igs.h"
#include "../paokai/paokai.h"
#include "../byoyoyo/byoyoyo.h"
#include "../itech/itech.h"
#include "../log/log.h"

#define DSP_FRAGMENTS 4
#define DSP_FRAGMENT_SIZE 4096

// The game links SDL 1.2, whose SDL_Init/SDL_WasInit/SDL_Delay/... shadow
// SDL3's in the global scope: call SDL3 through its own library handle.
static struct
{
    SDL_InitFlags (*WasInit)(SDL_InitFlags);
    bool (*InitSubSystem)(SDL_InitFlags);
    const char *(*GetError)(void);
    SDL_AudioStream *(*OpenAudioDeviceStream)(SDL_AudioDeviceID, const SDL_AudioSpec *, SDL_AudioStreamCallback, void *);
    bool (*ResumeAudioStreamDevice)(SDL_AudioStream *);
    void (*DestroyAudioStream)(SDL_AudioStream *);
    int (*GetAudioStreamQueued)(SDL_AudioStream *);
    bool (*PutAudioStreamData)(SDL_AudioStream *, const void *, int);
    bool (*ClearAudioStream)(SDL_AudioStream *);
    void (*Delay)(Uint32);
} sdl3;

static int loadSdl3(void)
{
#if !defined(_WIN32) && !defined(__MINGW32__)
    void *h;
#endif
    if (sdl3.Delay)
        return 0;
#if defined(_WIN32) || defined(__MINGW32__)
    // The Windows loader links SDL3 statically: the names are local.
    sdl3.WasInit = SDL_WasInit;
    sdl3.InitSubSystem = SDL_InitSubSystem;
    sdl3.GetError = SDL_GetError;
    sdl3.OpenAudioDeviceStream = SDL_OpenAudioDeviceStream;
    sdl3.ResumeAudioStreamDevice = SDL_ResumeAudioStreamDevice;
    sdl3.DestroyAudioStream = SDL_DestroyAudioStream;
    sdl3.GetAudioStreamQueued = SDL_GetAudioStreamQueued;
    sdl3.PutAudioStreamData = SDL_PutAudioStreamData;
    sdl3.ClearAudioStream = SDL_ClearAudioStream;
    sdl3.Delay = SDL_Delay;
    return 0;
#else
    if (!(h = dlopen("libSDL3.so.0", RTLD_NOW | RTLD_NOLOAD)) && !(h = dlopen("libSDL3.so.0", RTLD_NOW)))
    {
        log_error("Raw Thrills: libSDL3.so.0 not found: %s", dlerror());
        return -1;
    }
#define LOAD(name) *(void **)&sdl3.name = dlsym(h, "SDL_" #name)
    LOAD(WasInit);
    LOAD(InitSubSystem);
    LOAD(GetError);
    LOAD(OpenAudioDeviceStream);
    LOAD(ResumeAudioStreamDevice);
    LOAD(DestroyAudioStream);
    LOAD(GetAudioStreamQueued);
    LOAD(PutAudioStreamData);
    LOAD(ClearAudioStream);
    LOAD(Delay);
#undef LOAD
    if (!sdl3.WasInit || !sdl3.InitSubSystem || !sdl3.OpenAudioDeviceStream || !sdl3.Delay)
        return -1;
    return 0;
#endif
}

static int dspFd = -1;
static SDL_AudioStream *dspStream;
static SDL_AudioSpec dspSpec = {SDL_AUDIO_S16LE, 2, 44100};
static int fragments = DSP_FRAGMENTS;
static int fragmentSize = DSP_FRAGMENT_SIZE;

int ossDspIsPath(const char *path)
{
    return (isRawThrillsGame() || isNamcoEs1Game() || isTeamplayGame() || isIgsGame() || isItechGame() || isPaokaiGame() || isGvrGame()
#ifdef __linux__
            || isByoyoyoGame()
#endif
            ) &&
           path && strcmp(path, "/dev/dsp") == 0;
}

int ossDspIsFd(int fd)
{
    return fd >= 0 && fd == dspFd;
}

// The device is (re)created on the first write, once the game has chosen
// its format.
static int dspStart(void)
{
    if (dspStream)
        return 0;
    if (loadSdl3() != 0)
        return -1;
#if !defined(_WIN32) && !defined(__MINGW32__)
    // SDL's D-Bus may start a session bus (dbus-launch, a child that exits at
    // once): its SIGCHLD is no game's (Rock Fever 4 takes any signal for a
    // fault: "singal interrupt (17)", exit), dropped while SDL starts
    struct sigaction gameChild, none = {0};
    none.sa_handler = SIG_DFL;
    sigaction(SIGCHLD, &none, &gameChild);
#endif
    int ready = sdl3.WasInit(SDL_INIT_AUDIO) || sdl3.InitSubSystem(SDL_INIT_AUDIO);
    if (ready)
        dspStream = sdl3.OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &dspSpec, NULL, NULL);
#if !defined(_WIN32) && !defined(__MINGW32__)
    sigaction(SIGCHLD, &gameChild, NULL);
#endif
    if (!ready)
    {
        // tried again at each write: told once (millions of lines a minute)
        static int told;
        if (!told++)
            log_error("Raw Thrills: SDL audio init failed: %s", sdl3.GetError());
        return -1;
    }
    if (!dspStream)
    {
        static int told;
        if (!told++)
            log_error("Raw Thrills: cannot open audio stream: %s", sdl3.GetError());
        return -1;
    }
    sdl3.ResumeAudioStreamDevice(dspStream);
#if defined(_WIN32) || defined(__MINGW32__)
    // LL_DSP_GAIN=<factor> boosts (or lowers) the game's sound (Star Trek:
    // Voyager's daemon plays quietly).
    const char *gain = getenv("LL_DSP_GAIN");
    if (gain && atof(gain) > 0.0)
    {
        SDL_SetAudioStreamGain(dspStream, (float)atof(gain));
        log_info("OSS dsp: gain %.2f", atof(gain));
    }
#endif
    return 0;
}

// OSS takes any byte count, SDL whole sample frames: a write's partial
// frame is kept for the next one (Target: Terror Gold writes 3 bytes).
static uint8_t partialFrame[8];
static int partialBytes;

static void dspStop(void)
{
    partialBytes = 0;
    if (dspStream)
    {
        sdl3.DestroyAudioStream(dspStream);
        dspStream = NULL;
    }
}

int ossDspOpen(int flags)
{
    if ((flags & O_ACCMODE) == O_RDONLY)
    {
        errno = ENODEV;
        return -1;
    }
    if (dspFd >= 0)
        return dspFd;
    // A real descriptor the game can keep; all I/O on it is intercepted.
#if defined(_WIN32) || defined(__MINGW32__)
    dspFd = _open("nul", O_WRONLY);
#else
    dspFd = open("/dev/null", O_WRONLY | O_CLOEXEC);
#endif
    return dspFd;
}

void ossDspClose(void)
{
    dspStop();
    dspFd = -1;
}

// OSS /dev/mixer, for the IGS games: they play no sound unless it opens
// (Gold Captain) or exit unless it answers its devices (Pirate Revenge). A
// master and a PCM volume, kept and read back; the sound itself is not
// scaled.
#if defined(_WIN32) || defined(__MINGW32__)
// (Linux's numbers: _IOC(dir, 'M', device, 4))
#define SOUND_MIXER_NRDEVICES 25
#define SOUND_MASK_VOLUME 0x01
#define SOUND_MASK_PCM 0x10
#define SOUND_MIXER_READ_DEVMASK 0x80044dfe
#define SOUND_MIXER_READ_STEREODEVS 0x80044dfb
#define SOUND_MIXER_READ_RECMASK 0x80044dfd
#define SOUND_MIXER_READ_RECSRC 0x80044dff
#define SOUND_MIXER_READ_CAPS 0x80044dfc
#define _IOC_NR(r) ((r) & 0xff)
#define _IOC_TYPE(r) (((r) >> 8) & 0xff)
#define _IOC_DIR(r) (((r) >> 30) & 3)
#define _IOC_WRITE 1
#endif
static int mixerFd = -1;
static int mixerVolumes[SOUND_MIXER_NRDEVICES];

int ossMixerIsPath(const char *path)
{
#if defined(_WIN32) || defined(__MINGW32__)
    return isIgsGame() && path && strcmp(path, "/dev/mixer") == 0;
#else
    return (isIgsGame() || isPaokaiGame()) && path && strcmp(path, "/dev/mixer") == 0;
#endif
}

int ossMixerIsFd(int fd)
{
    return fd >= 0 && fd == mixerFd;
}

int ossMixerOpen(void)
{
    if (mixerFd >= 0)
        return mixerFd;
    for (int i = 0; i < SOUND_MIXER_NRDEVICES; i++)
        mixerVolumes[i] = 100 | 100 << 8;
#if defined(_WIN32) || defined(__MINGW32__)
    mixerFd = _open("nul", O_RDWR);
#else
    mixerFd = open("/dev/null", O_RDWR | O_CLOEXEC);
#endif
    return mixerFd;
}

void ossMixerClose(void)
{
    mixerFd = -1;
}

int ossMixerIoctl(unsigned long request, void *arg)
{
    int *value = arg;
    unsigned int device = _IOC_NR(request);

    if (!value || _IOC_TYPE(request) != 'M')
        return 0;
    switch (request)
    {
    case SOUND_MIXER_READ_DEVMASK:
    case SOUND_MIXER_READ_STEREODEVS:
        *value = SOUND_MASK_VOLUME | SOUND_MASK_PCM;
        return 0;
    case SOUND_MIXER_READ_RECMASK:
    case SOUND_MIXER_READ_RECSRC:
    case SOUND_MIXER_READ_CAPS:
        *value = 0;
        return 0;
    }
    if (device < SOUND_MIXER_NRDEVICES)
    {
        // MIXER_WRITE is read-write: the volume set is handed back.
        if (_IOC_DIR(request) & _IOC_WRITE)
            mixerVolumes[device] = *value;
        else
            *value = mixerVolumes[device];
    }
    return 0;
}

static int bufferSize(void)
{
    return fragments * fragmentSize;
}

static int queuedBytes(void)
{
    return dspStream ? sdl3.GetAudioStreamQueued(dspStream) : 0;
}

// The bytes the game wrote, for GETOPTR's position (played: written but no
// longer queued).
static long long writtenBytes, reportedBytes;

// Like OSS, block while the device buffer is full.
ssize_t ossDspWrite(const void *buf, size_t count)
{
    if (dspStart() != 0)
        return (ssize_t)count;
    const uint8_t *data = buf;
    size_t left = count;
    int frame = SDL_AUDIO_FRAMESIZE(dspSpec);
    if (frame <= 0 || frame > (int)sizeof(partialFrame))
        frame = 1;
    while (queuedBytes() > bufferSize())
        sdl3.Delay(1);
    if (partialBytes)
    {
        int take = frame - partialBytes;
        if ((size_t)take > left)
            take = (int)left;
        memcpy(partialFrame + partialBytes, data, take);
        partialBytes += take;
        data += take;
        left -= take;
        if (partialBytes < frame)
            return (ssize_t)count;
        partialBytes = 0;
        if (!sdl3.PutAudioStreamData(dspStream, partialFrame, frame))
            return -1;
    }
    size_t whole = left - left % frame;
    if (whole && !sdl3.PutAudioStreamData(dspStream, data, (int)whole))
        return -1;
    partialBytes = (int)(left - whole);
    memcpy(partialFrame, data + whole, partialBytes);
    writtenBytes += (long long)count;
    return (ssize_t)count;
}

int ossDspIoctl(unsigned long request, void *arg)
{
    static int trace = -1;
    int *value = arg;

    if (trace < 0)
        trace = getenv("OSS_DSP_TRACE") != NULL;
    if (trace && request != SNDCTL_DSP_GETOSPACE && request != SNDCTL_DSP_GETODELAY)
        fprintf(stderr, "OSS dsp: ioctl %08lx %d\n", request, value ? *value : 0);

    switch (request)
    {
    case SNDCTL_DSP_RESET:
    case SNDCTL_DSP_SYNC:
        partialBytes = 0;
        if (dspStream)
            sdl3.ClearAudioStream(dspStream);
        writtenBytes = reportedBytes = 0;
        return 0;
    case SNDCTL_DSP_GETFMTS:
        *value = AFMT_S16_LE | AFMT_U8;
        return 0;
    case SNDCTL_DSP_SETFMT:
        if (*value == AFMT_U8)
            dspSpec.format = SDL_AUDIO_U8;
        else
            *value = AFMT_S16_LE, dspSpec.format = SDL_AUDIO_S16LE;
        dspStop();
        return 0;
    case SNDCTL_DSP_CHANNELS:
        dspSpec.channels = *value > 0 ? *value : 2;
        dspStop();
        return 0;
    case SNDCTL_DSP_STEREO:
        dspSpec.channels = *value ? 2 : 1;
        dspStop();
        return 0;
    case SNDCTL_DSP_SPEED:
        dspSpec.freq = *value > 0 ? *value : 44100;
        dspStop();
        return 0;
    case SNDCTL_DSP_SETFRAGMENT:
        // 0xMMMMSSSS: max fragments, log2 of the fragment size.
        fragments = (*value >> 16) & 0xffff;
        fragmentSize = 1 << (*value & 0xffff);
        if (fragments <= 0 || fragments > 64)
            fragments = DSP_FRAGMENTS;
        if (fragmentSize < 256 || fragmentSize > 65536)
            fragmentSize = DSP_FRAGMENT_SIZE;
        return 0;
    case SNDCTL_DSP_GETBLKSIZE:
        *value = fragmentSize;
        return 0;
    case SNDCTL_DSP_GETOSPACE:
    {
        audio_buf_info *info = arg;
        int space = bufferSize() - queuedBytes();
        if (space < 0)
            space = 0;
        info->fragstotal = fragments;
        info->fragsize = fragmentSize;
        info->fragments = space / fragmentSize;
        info->bytes = space;
        return 0;
    }
    case SNDCTL_DSP_GETODELAY:
        *value = queuedBytes();
        return 0;
    case SNDCTL_DSP_GETOPTR:
    {
        // The playing position (Percussion Master 2 scrolls its notes by
        // it): the bytes played, the fragments played since the last call,
        // the place in the buffer.
        count_info *info = arg;
        // (32 bits: no 64-bit division in the loader)
        unsigned played = (unsigned)(writtenBytes - queuedBytes());
        info->bytes = (int)played;
        info->blocks = (int)((played - (unsigned)reportedBytes) / (unsigned)fragmentSize);
        info->ptr = (int)(played % (unsigned)bufferSize());
        reportedBytes = played;
        return 0;
    }
    default:
        // Mixer volume settings (SOUND_MIXER_WRITE_*) and anything else.
        return 0;
    }
}
