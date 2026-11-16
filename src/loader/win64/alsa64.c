// libasound (see ll64.h): the PCM playback calls FMOD makes (Halo), on
// waveOut. One device, "default", 16-bit interleaved; the ALSA buffer is
// a ring of waveOut buffers of a period each. More than two channels (Nitro
// Trucks' 5.1) are mixed down to stereo, unless [Sound] SURROUND = 1 (or
// LL64_SURROUND=1): then they go out as such (WAVEFORMATEXTENSIBLE, the
// speakers in Windows' order), mixed down only if the device refuses them.
#include <windows.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <stdlib.h>
#include <string.h>
#include "ll64.h"

SYSV void *lxStrdup(const char *s);

#define FORMAT_S16_LE 2
#define MAX_PERIODS 16
#define EAGAIN 11
#define EINVAL 22
#define EIO 5

typedef struct
{
    int channels, rate, nonblock, running;
    int outChannels;   // the device's: channels, or 2 (mixed down)
    int order[8];      // output channel n <- ALSA channel order[n]
    lx_ulong periodFrames, bufferFrames;
    int periods, current;
    size_t fill;   // bytes in the period being filled
    HWAVEOUT out;
    HANDLE done;
    WAVEHDR hdr[MAX_PERIODS];
    uint8_t *data[MAX_PERIODS];
} Pcm;

static size_t frameBytes(const Pcm *p) { return (size_t)p->channels * 2; }
// KSDATAFORMAT_SUBTYPE_PCM (MinGW's is not linkable) and the speakers.
static const GUID subtypePcm = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
#ifndef SPEAKER_FRONT_LEFT
#define SPEAKER_FRONT_LEFT 0x1
#define SPEAKER_FRONT_RIGHT 0x2
#define SPEAKER_FRONT_CENTER 0x4
#define SPEAKER_LOW_FREQUENCY 0x8
#define SPEAKER_BACK_LEFT 0x10
#define SPEAKER_BACK_RIGHT 0x20
#define SPEAKER_SIDE_LEFT 0x200
#define SPEAKER_SIDE_RIGHT 0x400
#endif

static size_t outFrameBytes(const Pcm *p) { return (size_t)p->outChannels * 2; }

// ALSA's speakers: FL FR RL RR FC LFE SL SR. Windows': FL FR FC LFE BL BR
// SL SR (the masks below).
static DWORD speakerMask(int channels, int *order)
{
    static const int order6[8] = {0, 1, 4, 5, 2, 3, 6, 7};
    for (int i = 0; i < 8; i++)
        order[i] = i;
    switch (channels)
    {
    case 4:
        return SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT;
    case 6:
    case 8:
        memcpy(order, order6, sizeof(order6));
        return SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_FRONT_CENTER | SPEAKER_LOW_FREQUENCY |
               SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT | (channels == 8 ? SPEAKER_SIDE_LEFT | SPEAKER_SIDE_RIGHT : 0);
    default:
        return 0;
    }
}

// count frames of the game's into the device's format.
static void convert(const Pcm *p, const int16_t *in, int16_t *out, size_t count)
{
    if (p->outChannels == p->channels)
    {
        for (size_t f = 0; f < count; f++, in += p->channels, out += p->channels)
            for (int c = 0; c < p->channels; c++)
                out[c] = in[p->order[c]];
        return;
    }
    // Down to stereo: the centre and the rears at -3 dB, the LFE at -6 dB
    // (Nitro Trucks' engines are mostly there: left out, only the music).
    for (size_t f = 0; f < count; f++, in += p->channels, out += 2)
    {
        float l = in[0], r = p->channels > 1 ? in[1] : in[0];
        if (p->channels >= 4)
        {
            l += in[2] * 0.7071f;
            r += in[3] * 0.7071f;
        }
        if (p->channels >= 5)
        {
            l += in[4] * 0.7071f;
            r += in[4] * 0.7071f;
        }
        if (p->channels >= 6)
        {
            l += in[5] * 0.5f;
            r += in[5] * 0.5f;
        }
        if (p->channels >= 8)
        {
            l += in[6] * 0.7071f;
            r += in[7] * 0.7071f;
        }
        if (p->channels > 2)
        {
            l *= 0.5f;
            r *= 0.5f;
        }
        out[0] = (int16_t)(l > 32767.f ? 32767 : l < -32768.f ? -32768 : l);
        out[1] = (int16_t)(r > 32767.f ? 32767 : r < -32768.f ? -32768 : r);
    }
}

static MMRESULT openOut(Pcm *p, int channels)
{
    WAVEFORMATEXTENSIBLE wf;
    DWORD mask = speakerMask(channels, p->order);
    memset(&wf, 0, sizeof(wf));
    wf.Format.wFormatTag = mask ? WAVE_FORMAT_EXTENSIBLE : WAVE_FORMAT_PCM;
    wf.Format.nChannels = (WORD)channels;
    wf.Format.nSamplesPerSec = (DWORD)p->rate;
    wf.Format.wBitsPerSample = 16;
    wf.Format.nBlockAlign = (WORD)(channels * 2);
    wf.Format.nAvgBytesPerSec = wf.Format.nSamplesPerSec * wf.Format.nBlockAlign;
    if (mask)
    {
        wf.Format.cbSize = sizeof(wf) - sizeof(WAVEFORMATEX);
        wf.Samples.wValidBitsPerSample = 16;
        wf.dwChannelMask = mask;
        wf.SubFormat = subtypePcm;
    }
    p->outChannels = channels;
    return waveOutOpen(&p->out, WAVE_MAPPER, &wf.Format, (DWORD_PTR)p->done, 0, CALLBACK_EVENT);
}

static SYSV const char *alsaVersion(void) { return "1.1.3"; }
static SYSV const char *alsaStrerror(int e) { (void)e; return "ALSA error"; }

// Device hints: one, the default device.
static char *const hintList[] = {(char *)"default", NULL};
static SYSV int nameHint(int card, const char *iface, void ***hints)
{
    (void)card;
    (void)iface;
    *hints = (void **)hintList;
    return 0;
}
static SYSV int nameFreeHint(void **hints) { (void)hints; return 0; }
static SYSV char *nameGetHint(const void *hint, const char *id)
{
    if (!strcmp(id, "NAME"))
        return lxStrdup("default");
    if (!strcmp(id, "DESC"))
        return lxStrdup("Windows default output");
    return NULL;   // IOID: both directions
}

static SYSV int pcmOpen(Pcm **pcm, const char *name, int stream, int mode)
{
    Pcm *p;
    if (stream != 0)
        return -EINVAL;   // playback only
    if (!(p = calloc(1, sizeof(*p))))
        return -EINVAL;
    p->channels = 2;
    p->rate = 48000;
    p->periodFrames = 1024;
    p->bufferFrames = 4096;
    p->nonblock = (mode & 1) != 0;
    *pcm = p;
    lxLog("alsa: %s open\n", name ? name : "(null)");
    return 0;
}

static void stop(Pcm *p)
{
    if (!p->out)
        return;
    waveOutReset(p->out);
    for (int i = 0; i < p->periods; i++)
    {
        if (p->hdr[i].dwFlags & WHDR_PREPARED)
            waveOutUnprepareHeader(p->out, &p->hdr[i], sizeof(WAVEHDR));
        free(p->data[i]);
        p->data[i] = NULL;
    }
    waveOutClose(p->out);
    CloseHandle(p->done);
    p->out = NULL;
}

static SYSV int pcmClose(Pcm *p)
{
    if (!p)
        return 0;
    stop(p);
    free(p);
    return 0;
}

// Hardware parameters: kept in the PCM itself, the params block unused.
static SYSV size_t hwSizeof(void) { return 1024; }
static SYSV int hwAny(Pcm *p, void *hw) { (void)p; (void)hw; return 0; }
static SYSV int hwSetAccess(Pcm *p, void *hw, int access)
{
    (void)p;
    (void)hw;
    return access == 3 ? 0 : -EINVAL;   // SND_PCM_ACCESS_RW_INTERLEAVED
}
static SYSV int hwSetFormat(Pcm *p, void *hw, int format)
{
    (void)p;
    (void)hw;
    return format == FORMAT_S16_LE ? 0 : -EINVAL;
}
static SYSV int hwSetChannels(Pcm *p, void *hw, unsigned n)
{
    (void)hw;
    if (n < 1 || n > 8)
        return -EINVAL;
    p->channels = (int)n;
    return 0;
}
static SYSV int hwSetRate(Pcm *p, void *hw, unsigned rate, int dir)
{
    (void)hw;
    (void)dir;
    p->rate = (int)rate;
    return 0;
}
static SYSV int hwTestRate(Pcm *p, void *hw, unsigned rate, int dir)
{
    (void)p;
    (void)hw;
    (void)dir;
    return rate >= 8000 && rate <= 192000 ? 0 : -EINVAL;
}
static SYSV int hwSetBufferNear(Pcm *p, void *hw, lx_ulong *frames)
{
    (void)hw;
    p->bufferFrames = *frames;
    return 0;
}
static SYSV int hwSetPeriodNear(Pcm *p, void *hw, lx_ulong *frames, int *dir)
{
    (void)hw;
    (void)dir;
    if (*frames < 64)
        *frames = 64;
    p->periodFrames = *frames;
    return 0;
}

static SYSV int hwParams(Pcm *p, void *hw)
{
    MMRESULT r;
    (void)hw;
    stop(p);
    p->periods = (int)(p->bufferFrames / p->periodFrames);
    if (p->periods < 2)
        p->periods = 2;
    if (p->periods > MAX_PERIODS)
        p->periods = MAX_PERIODS;
    p->bufferFrames = p->periodFrames * (lx_ulong)p->periods;
    p->done = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (p->channels > 2 && !lxIniInt("Sound", "SURROUND", 0) && !getenv("LL64_SURROUND"))
        r = openOut(p, 2);
    else
    {
        r = openOut(p, p->channels);
        if (r != MMSYSERR_NOERROR && p->channels > 2)
        {
            lxLog("alsa: %d channels refused (%u), mixed down to stereo\n", p->channels, r);
            r = openOut(p, 2);
        }
    }
    if (r != MMSYSERR_NOERROR)
    {
        lxLog("alsa: waveOutOpen %d Hz %d channels failed (%u)\n", p->rate, p->channels, r);
        CloseHandle(p->done);
        p->out = NULL;
        return -EIO;
    }
    for (int i = 0; i < p->periods; i++)
    {
        p->data[i] = malloc(p->periodFrames * outFrameBytes(p));
        p->hdr[i].lpData = (LPSTR)p->data[i];
        p->hdr[i].dwFlags = WHDR_DONE;
    }
    p->current = 0;
    p->fill = 0;
    lxLog("alsa: %d Hz, %d channels (%d out), %d periods of %llu frames\n", p->rate, p->channels, p->outChannels,
          p->periods, (unsigned long long)p->periodFrames);
    return 0;
}

static SYSV size_t swSizeof(void) { return 256; }
static SYSV int swOk(void) { return 0; }

static SYSV int pcmNonblock(Pcm *p, int nonblock)
{
    p->nonblock = nonblock != 0;
    return 0;
}
static SYSV int pcmOk(Pcm *p) { (void)p; return 0; }

static SYSV lx_long pcmAvail(Pcm *p)
{
    lx_long free = 0;
    if (!p->out)
        return -EIO;
    for (int i = 0; i < p->periods; i++)
        free += (p->hdr[(p->current + i) % p->periods].dwFlags & WHDR_DONE) != 0;
    return free ? free * (lx_long)p->periodFrames - (lx_long)(p->fill / outFrameBytes(p)) : 0;
}

static SYSV lx_long pcmWritei(Pcm *p, const void *buf, lx_ulong frames)
{
    const uint8_t *src = buf;
    size_t left = frames, period = p->periodFrames * outFrameBytes(p);
    static uint64_t total, lastLog;
    if (!p->out)
        return -EIO;
    total += frames;
    if (GetTickCount64() - lastLog > 5000)
    {
        lastLog = GetTickCount64();
        lxTraceLog("alsa: %llu frames written\n", (unsigned long long)total);
    }
    while (left)
    {
        WAVEHDR *h = &p->hdr[p->current];
        size_t k;
        if (!(h->dwFlags & WHDR_DONE))
        {
            // A card's buffer full: a non-blocking write takes what fit.
            if (p->nonblock)
                break;
            WaitForSingleObject(p->done, 100);
            continue;
        }
        if (h->dwFlags & WHDR_PREPARED)
            waveOutUnprepareHeader(p->out, h, sizeof(WAVEHDR));
        k = (period - p->fill) / outFrameBytes(p);
        if (k > left)
            k = left;
        convert(p, (const int16_t *)src, (int16_t *)(p->data[p->current] + p->fill), k);
        p->fill += k * outFrameBytes(p);
        src += k * frameBytes(p);
        left -= k;
        if (p->fill == period)
        {
            h->dwBufferLength = (DWORD)period;
            h->dwFlags = 0;
            waveOutPrepareHeader(p->out, h, sizeof(WAVEHDR));
            waveOutWrite(p->out, h, sizeof(WAVEHDR));
            p->current = (p->current + 1) % p->periods;
            p->fill = 0;
        }
    }
    if (left == frames)
        return -EAGAIN;
    return (lx_long)(frames - left);
}

static SYSV lx_long pcmReadi(Pcm *p, void *buf, lx_ulong frames)
{
    (void)p;
    (void)buf;
    (void)frames;
    return -EIO;
}

static const LxSym alsaSyms[] = {
    {"snd_asoundlib_version", alsaVersion}, {"snd_strerror", alsaStrerror},
    {"snd_device_name_hint", nameHint}, {"snd_device_name_free_hint", nameFreeHint},
    {"snd_device_name_get_hint", nameGetHint},
    {"snd_pcm_open", pcmOpen}, {"snd_pcm_close", pcmClose},
    {"snd_pcm_hw_params_sizeof", hwSizeof}, {"snd_pcm_hw_params_any", hwAny},
    {"snd_pcm_hw_params_set_access", hwSetAccess}, {"snd_pcm_hw_params_set_format", hwSetFormat},
    {"snd_pcm_hw_params_set_channels", hwSetChannels}, {"snd_pcm_hw_params_set_rate", hwSetRate},
    {"snd_pcm_hw_params_test_rate", hwTestRate}, {"snd_pcm_hw_params_set_buffer_size_near", hwSetBufferNear},
    {"snd_pcm_hw_params_set_period_size_near", hwSetPeriodNear}, {"snd_pcm_hw_params", hwParams},
    {"snd_pcm_sw_params_sizeof", swSizeof}, {"snd_pcm_sw_params_current", swOk},
    {"snd_pcm_sw_params_set_avail_min", swOk}, {"snd_pcm_sw_params_set_start_threshold", swOk},
    {"snd_pcm_sw_params", swOk},
    {"snd_pcm_nonblock", pcmNonblock}, {"snd_pcm_prepare", pcmOk}, {"snd_pcm_start", pcmOk},
    {"snd_pcm_resume", pcmOk}, {"snd_pcm_avail_update", pcmAvail}, {"snd_pcm_writei", pcmWritei},
    {"snd_pcm_readi", pcmReadi},
};

void lxAlsaInit(void)
{
    lxRegister(alsaSyms, LX_COUNT(alsaSyms));
}
