#include "audio.h"
#include "plugins.h"

#include <psp2/audioout.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/io/dirent.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>

#define AUDIO_DIR   "ux0:data/Interspecies Cave/audio"
#define FRAMES      1024
#define AUDIO_PRIORITY 0x40
#define AUDIO_STACK 0x8000

#define MAX_SE      10
#define BGM_DEFAULT 10
#define SE_DEFAULT  5

typedef struct {
    FILE *f;
    int channels;
    int rate;
    int bits;
    long data_off;
    long data_bytes;
} WavFile;

typedef struct {
    short *pcm;
    int frames;
    int channels;
    int pos;
    int used;
} ActiveSe;

/* Decoded SE cache.  audio_play_se() used to reopen the WAV, read it and
 * allocate ~1 MB of PCM on the main thread for every single sound.  With the
 * tentacles crying two or three times a second, one file open and one large
 * calloc per footstep and per shot, that allocation/IO burst was the hitch the
 * player felt while moving, shooting and standing in a busy room.  Each name
 * is now decoded once into RAM and every voice borrows that buffer, so playing
 * a sound after the first one costs no file IO and no allocation at all. */
/* Every distinct SE name decodes once and stays.  The data folder holds 47
 * wavs and the game names a handful more at runtime, so the cap is set above
 * that; if a future folder overflows it the overflow is logged once instead of
 * silently dropping the sound. */
#define SE_CACHE_MAX 128

typedef struct {
    char name[40];
    short *pcm;
    int frames;
    int channels;
} SeClip;

static SeClip se_cache[SE_CACHE_MAX];
static int se_cache_count = 0;
/* The boot preload worker fills this cache while the splash and title are on
 * screen.  The lock also covers the main thread's lazy first-use decode. */
static SceUID se_cache_lock = -1;
static SceUID se_preload_thread = -1;
static void se_preload_all_impl(void);
static int se_preload_main(SceSize args, void *argp);

static SceUID audio_thread = -1;
static SceUID audio_lock = -1;
static int audio_port = -1;
static int audio_rate = 48000;
static volatile int audio_running = 0;

static SceUID bgm_loader_thread = -1;
static volatile int bgm_loader_running = 0;
static char bgm_request[128];
static unsigned int bgm_request_serial = 0;
static unsigned int bgm_loaded_serial = 0;
static unsigned int bgm_failed_serial = 0;
static int bgm_failed_count = 0;
static uint64_t bgm_retry_at = 0;
static volatile int bgm_loop = 1;
static volatile int bgm_gate = 0;
/* PC BGM.Stop fades (1 s into Stage1Boss, 0.5 s after the boss dies). */
static volatile int bgm_fade_left = 0;
static volatile int bgm_fade_total = 0;

/* Small text log so a hardware run can confirm the exact BGM path and whether
 * an allocation failed.  It is overwritten on every launch. */
static FILE *audio_log_file = NULL;
static SceUID audio_log_lock = -1;

static void audio_log(const char *fmt, ...)
{
    if (!audio_log_file) return;
    if (audio_log_lock >= 0) sceKernelLockMutex(audio_log_lock, 1, NULL);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(audio_log_file, fmt, ap);
    va_end(ap);
    fputc('\n', audio_log_file);
    fflush(audio_log_file);
    if (audio_log_lock >= 0) sceKernelUnlockMutex(audio_log_lock, 1);
}

/* The audio output thread must never touch the memory card.  The loader
 * thread reads the whole active track into RAM, then the output thread only
 * resamples/mixes it.  This removes storage stalls from the 21 ms output
 * grain, which is the usual source of Vita crackle. */
static short *bgm_pcm = NULL;
static int bgm_channels = 0;
static int bgm_rate = 0;
static long bgm_frames = 0;
static double bgm_pos = 0.0;

static ActiveSe se_clips[MAX_SE];
static int bgm_volume = BGM_DEFAULT;
static int se_volume = SE_DEFAULT;

static unsigned short le16(const unsigned char *p)
{
    return (unsigned short)(p[0] | (p[1] << 8));
}

static unsigned int le32(const unsigned char *p)
{
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8) |
           ((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
}

static int wav_open(const char *path, WavFile *w)
{
    unsigned char hdr[12];
    memset(w, 0, sizeof(*w));
    w->f = fopen(path, "rb");
    if (!w->f) return 0;
    /* The BGM tracks are 9-24 MB.  A large stdio buffer keeps the loader from
     * doing thousands of tiny memory-card reads while the screen is waiting
     * for music. */
    setvbuf(w->f, NULL, _IOFBF, 256 * 1024);
    if (fread(hdr, 1, 12, w->f) != 12 || memcmp(hdr, "RIFF", 4) != 0 ||
        memcmp(hdr + 8, "WAVE", 4) != 0) {
        fclose(w->f); w->f = NULL; return 0;
    }
    int have_fmt = 0;
    for (;;) {
        unsigned char ch[8];
        if (fread(ch, 1, 8, w->f) != 8) break;
        unsigned int size = le32(ch + 4);
        if (memcmp(ch, "fmt ", 4) == 0) {
            unsigned char fmt[16];
            if (size < 16 || fread(fmt, 1, 16, w->f) != 16) break;
            w->channels = le16(fmt + 2);
            w->rate = (int)le32(fmt + 4);
            w->bits = le16(fmt + 14);
            have_fmt = 1;
            if (size > 16) fseek(w->f, (long)(size - 16 + (size & 1)), SEEK_CUR);
        } else if (memcmp(ch, "data", 4) == 0) {
            w->data_off = ftell(w->f);
            w->data_bytes = (long)size;
            if (have_fmt && w->channels > 0 && w->bits == 16) return 1;
            fseek(w->f, (long)(size + (size & 1)), SEEK_CUR);
        } else {
            fseek(w->f, (long)(size + (size & 1)), SEEK_CUR);
        }
    }
    fclose(w->f); w->f = NULL;
    return 0;
}

static void wav_close(WavFile *w)
{
    if (w->f) fclose(w->f);
    memset(w, 0, sizeof(*w));
}

static long wav_frame_bytes(const WavFile *w)
{
    return (long)w->channels * 2;
}

static void bgm_loader_set_empty(unsigned int serial)
{
    sceKernelLockMutex(audio_lock, 1, NULL);
    if (bgm_pcm) free(bgm_pcm);
    bgm_pcm = NULL;
    bgm_channels = 0;
    bgm_rate = 0;
    bgm_frames = 0;
    bgm_pos = 0.0;
    bgm_loaded_serial = serial;
    sceKernelUnlockMutex(audio_lock, 1);
}

/* A failed load must not claim the request as loaded, otherwise a transient
 * malloc/read failure leaves that screen silent forever.  The loader retries
 * it a couple of times, then gives up until the requested track changes. */
static void bgm_loader_failed(void)
{
    sceKernelLockMutex(audio_lock, 1, NULL);
    if (bgm_pcm) free(bgm_pcm);
    bgm_pcm = NULL;
    bgm_channels = 0;
    bgm_rate = 0;
    bgm_frames = 0;
    bgm_pos = 0.0;
    sceKernelUnlockMutex(audio_lock, 1);
}

static int bgm_loader_load(const char *name, unsigned int serial)
{
    uint64_t load_start = sceKernelGetProcessTimeWide();
    char path[256];
    WavFile w;
    snprintf(path, sizeof(path), "%s/bgm/%s.wav", AUDIO_DIR, name);
    if (!wav_open(path, &w) || w.channels < 1 || w.channels > 2 ||
        w.data_bytes <= 0 || w.data_bytes > (long)(64 * 1024 * 1024)) {
        if (w.f) wav_close(&w);
        audio_log("BGM OPEN FAILED %s", path);
        bgm_loader_failed();
        return 0;
    }
    long frames = w.data_bytes / wav_frame_bytes(&w);
    if (frames <= 0) {
        wav_close(&w);
        audio_log("BGM EMPTY %s", path);
        bgm_loader_failed();
        return 0;
    }
    size_t samples = (size_t)frames * (size_t)w.channels;
    /* Drop the previous track before allocating its replacement.  The output
     * thread already silences itself while the request serial differs, so this
     * halves peak BGM memory (important for the 23 MB title/stage tracks). */
    sceKernelLockMutex(audio_lock, 1, NULL);
    if (serial != bgm_request_serial) {
        sceKernelUnlockMutex(audio_lock, 1);
        wav_close(&w);
        return 1;
    }
    if (bgm_pcm) {
        free(bgm_pcm);
        bgm_pcm = NULL;
        bgm_channels = 0;
        bgm_rate = 0;
        bgm_frames = 0;
        bgm_pos = 0.0;
    }
    sceKernelUnlockMutex(audio_lock, 1);
    short *pcm = (short *)malloc(samples * 2);
    if (!pcm) {
        audio_log("BGM MALLOC FAILED %s bytes=%u", path,
                  (unsigned)(samples * 2));
        wav_close(&w);
        bgm_loader_failed();
        return 0;
    }
    fseek(w.f, w.data_off, SEEK_SET);
    size_t got = fread(pcm, 2, samples, w.f);
    int channels = w.channels;
    int rate = w.rate;
    wav_close(&w);
    frames = (long)(got / (size_t)channels);
    if (frames <= 0) {
        free(pcm);
        audio_log("BGM READ FAILED %s", path);
        bgm_loader_failed();
        return 0;
    }

    sceKernelLockMutex(audio_lock, 1, NULL);
    if (serial != bgm_request_serial) {
        sceKernelUnlockMutex(audio_lock, 1);
        free(pcm);
        return 1;
    }
    if (bgm_pcm) free(bgm_pcm);
    bgm_pcm = pcm;
    bgm_channels = channels;
    bgm_rate = rate;
    bgm_frames = frames;
    bgm_pos = 0.0;
    bgm_loaded_serial = serial;
    sceKernelUnlockMutex(audio_lock, 1);
    audio_log("BGM LOADED %s frames=%d rate=%d ch=%d ms=%u", name,
              (int)frames, rate, channels,
              (unsigned)((sceKernelGetProcessTimeWide() - load_start) / 1000));
    return 1;
}

static int bgm_loader_main(SceSize args, void *argp)
{
    (void)args; (void)argp;
    while (bgm_loader_running) {
        sceKernelLockMutex(audio_lock, 1, NULL);
        unsigned int serial = bgm_request_serial;
        unsigned int loaded = bgm_loaded_serial;
        char name[sizeof(bgm_request)];
        memcpy(name, bgm_request, sizeof(name));
        sceKernelUnlockMutex(audio_lock, 1);

        if (serial != loaded) {
            if (!name[0]) {
                bgm_loader_set_empty(serial);
            } else {
                uint64_t now = sceKernelGetProcessTimeWide();
                if (serial != bgm_failed_serial) {
                    bgm_failed_serial = 0;
                    bgm_failed_count = 0;
                    bgm_retry_at = 0;
                }
                if (bgm_failed_count < 3 && now >= bgm_retry_at) {
                    audio_log("BGM LOAD %s serial=%u attempt=%d",
                              name, serial, bgm_failed_count + 1);
                    if (!bgm_loader_load(name, serial)) {
                        bgm_failed_serial = serial;
                        bgm_failed_count++;
                        bgm_retry_at = now + 1000000;
                    }
                }
            }
        }
        sceKernelDelayThread(50000);
    }
    return 0;
}

/* Fill one stereo block at out_rate from the fully loaded source clip. */
static void bgm_read_resampled(short *out, int frames, int out_rate, float gain)
{
    if (!bgm_pcm || bgm_frames <= 0 || bgm_channels < 1 || bgm_rate <= 0) return;
    for (int f = 0; f < frames; f++) {
        if (bgm_pos >= (double)bgm_frames) {
            if (!bgm_loop) break;
            bgm_pos -= (double)bgm_frames;
        }
        long i = (long)bgm_pos;
        int idx = (int)i;
        if (idx < 0 || idx >= bgm_frames) break;
        int nxt = idx + 1;
        if (nxt >= bgm_frames) nxt = bgm_loop ? 0 : idx;
        int l0 = bgm_pcm[idx * bgm_channels];
        int r0 = bgm_channels > 1 ? bgm_pcm[idx * bgm_channels + 1] : l0;
        int l1 = bgm_pcm[nxt * bgm_channels];
        int r1 = bgm_channels > 1 ? bgm_pcm[nxt * bgm_channels + 1] : l1;
        float frac = (float)(bgm_pos - (double)i);
        int l = (int)(l0 + (l1 - l0) * frac);
        int r = (int)(r0 + (r1 - r0) * frac);
        l = (int)(l * bgm_volume / 10 * gain);
        r = (int)(r * bgm_volume / 10 * gain);
        out[f * 2] = (short)l;
        out[f * 2 + 1] = (short)r;
        bgm_pos += (double)bgm_rate / (double)out_rate;
    }
}

/* Resample a fully loaded SE clip into the caller's buffer at the output rate. */
static void resample_se_into(const short *src, int frames, int channels,
                             int rate, short *dst, int n)
{
    for (int i = 0; i < n; i++) {
        double p = (double)i * rate / (double)audio_rate;
        int j = (int)p;
        if (j >= frames) j = frames - 1;
        int k = j + 1 < frames ? j + 1 : j;
        float frac = (float)(p - (double)j);
        for (int c = 0; c < channels; c++) {
            int a = src[j * channels + c];
            int b = src[k * channels + c];
            dst[i * channels + c] = (short)(a + (b - a) * frac);
        }
    }
}

/* A voice only references the cache entry's PCM; both the cache and the
 * ownership of the buffer outlive it. */
static void stop_se_voice(ActiveSe *c)
{
    memset(c, 0, sizeof(*c));
}

static void stop_all_se(void)
{
    for (int i = 0; i < MAX_SE; i++) stop_se_voice(&se_clips[i]);
}

/* Decode one WAV into a cache entry.  Split out of se_clip_get() so the frame
 * diagnostics can time a decode exactly (game_perf_sample() reports it). */
static void se_load_wav(SeClip *c, const char *name)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/se/%s.wav", AUDIO_DIR, name);
    WavFile w;
    if (!wav_open(path, &w)) return;
    long fb = wav_frame_bytes(&w);
    if (fb <= 0) { wav_close(&w); return; }
    long frames = w.data_bytes / fb;
    int channels = w.channels;
    int rate = w.rate;
    if (frames <= 0 || frames > 44100 * 12 || channels < 1 || channels > 2) {
        wav_close(&w);
        return;
    }
    /* Allocate the final (already resampled) size once, so a clip that needs
     * resampling does not need a second copy. */
    int out_frames = (int)frames;
    if (rate != audio_rate) {
        out_frames = (int)((long long)frames * audio_rate / rate);
        if (out_frames < 1) out_frames = 1;
    }
    short *dst = (short *)malloc((size_t)out_frames * (size_t)channels * 2);
    if (!dst) {
        audio_log("SE ALLOC FAILED %s frames=%d ch=%d", name, out_frames, channels);
        wav_close(&w);
        return;
    }
    short *src = dst;
    short *tmp = NULL;
    if (rate != audio_rate) {
        tmp = (short *)malloc((size_t)frames * (size_t)channels * 2);
        if (!tmp) { wav_close(&w); return; }
        src = tmp;
    }
    fseek(w.f, w.data_off, SEEK_SET);
    size_t got = fread(src, 2, (size_t)(frames * channels), w.f);
    wav_close(&w);
    if (got == 0) { if (tmp) free(tmp); return; }
    if (tmp) {
        resample_se_into(tmp, (int)frames, channels, rate, dst, out_frames);
        free(tmp);
    }
    c->pcm = dst;
    c->frames = out_frames;
    c->channels = channels;
}

/* Frame-time attribution: how many SE lookups happened, how many of them had to
 * decode a WAV, and how long those decodes took in total.  Read by
 * game_perf_sample(); it does not affect playback in any way. */
static int se_stat_calls, se_stat_decodes;
static double se_stat_ms;

void audio_se_stats(int *calls, int *decodes, double *ms)
{
    if (calls) *calls = se_stat_calls;
    if (decodes) *decodes = se_stat_decodes;
    if (ms) *ms = se_stat_ms;
}

/* A failed or missing file is remembered as a silent entry so the game stops
 * reopening it on every call (enemy_se("red_bullet") names a file the PC asset
 * dump does not contain and used to hit the memory card ten times a second).
 * The cache lock serializes the boot preload worker and the main thread; an
 * existing entry is never moved or modified, so the returned pointer stays
 * valid after the unlock. */
static SeClip *se_clip_get(const char *name)
{
    se_stat_calls++;
    if (se_cache_lock >= 0) sceKernelLockMutex(se_cache_lock, 1, NULL);
    for (int i = 0; i < se_cache_count; i++) {
        if (strcmp(se_cache[i].name, name) == 0) {
            if (se_cache_lock >= 0) sceKernelUnlockMutex(se_cache_lock, 1);
            return &se_cache[i];
        }
    }
    if (se_cache_count >= SE_CACHE_MAX) {
        static int full_logged = 0;
        if (!full_logged) {
            full_logged = 1;
            audio_log("SE CACHE FULL (%d), %s not cached", SE_CACHE_MAX, name);
        }
        if (se_cache_lock >= 0) sceKernelUnlockMutex(se_cache_lock, 1);
        return NULL;
    }
    SeClip *c = &se_cache[se_cache_count++];
    memset(c, 0, sizeof(*c));
    snprintf(c->name, sizeof(c->name), "%s", name);
    se_stat_decodes++;
    uint64_t t0 = sceKernelGetProcessTimeWide();
    se_load_wav(c, name);
    se_stat_ms += (double)(sceKernelGetProcessTimeWide() - t0) / 1000.0;
    if (se_cache_lock >= 0) sceKernelUnlockMutex(se_cache_lock, 1);
    return c;
}

static void audio_mix_se(short *out, int frames)
{
    for (int i = 0; i < MAX_SE; i++) {
        ActiveSe *c = &se_clips[i];
        if (!c->used || !c->pcm) continue;
        int n = c->frames - c->pos;
        if (n > frames) n = frames;
        for (int f = 0; f < n; f++) {
            int l = c->pcm[(c->pos + f) * c->channels];
            int r = c->channels > 1 ? c->pcm[(c->pos + f) * c->channels + 1] : l;
            l = l * se_volume / 10;
            r = r * se_volume / 10;
            int ol = out[f * 2] + l;
            int orr = out[f * 2 + 1] + r;
            if (ol > 32767) ol = 32767;
            if (ol < -32768) ol = -32768;
            if (orr > 32767) orr = 32767;
            if (orr < -32768) orr = -32768;
            out[f * 2] = (short)ol;
            out[f * 2 + 1] = (short)orr;
        }
        c->pos += n;
        if (c->pos >= c->frames) stop_se_voice(c);
    }
}

static int audio_thread_main(SceSize args, void *argp)
{
    (void)args; (void)argp;
    /* Vita audio submission wants a cache-line aligned grain. */
    short out[FRAMES * 2] __attribute__((aligned(64)));
    int logged_output_error = 0;
    audio_log("audio thread start priority=%d aligned=%d",
              AUDIO_PRIORITY, (int)(((unsigned int)(uintptr_t)out & 63u) == 0));

    while (audio_running) {
        if (audio_lock >= 0) sceKernelLockMutex(audio_lock, 1, NULL);

        memset(out, 0, sizeof(out));
        if (bgm_pcm && bgm_loaded_serial == bgm_request_serial && !bgm_gate) {
            float gain = 1.0f;
            if (bgm_fade_left > 0) {
                gain = (float)bgm_fade_left / (float)bgm_fade_total;
                bgm_fade_left -= FRAMES;
                if (bgm_fade_left <= 0) {
                    bgm_fade_left = 0;
                    bgm_gate = 1;
                }
            }
            bgm_read_resampled(out, FRAMES, audio_rate, gain);
        }
        audio_mix_se(out, FRAMES);
        /* Final safety limiter: BGM and SE are individually headroom-scaled,
         * but a full-scale effect over full-scale music can still exceed the
         * 16-bit range.  Clamp once after the mix so loud overlaps cannot
         * wrap around into the harsh distortion the Vita was producing. */
        for (int i = 0; i < FRAMES * 2; i++) {
            int v = out[i];
            if (v > 32767) v = 32767;
            else if (v < -32768) v = -32768;
            out[i] = (short)v;
        }

        if (audio_lock >= 0) sceKernelUnlockMutex(audio_lock, 1);
        if (audio_port >= 0) {
            int ret = sceAudioOutOutput(audio_port, out);
            if (ret < 0 && !logged_output_error) {
                audio_log("AUDIO OUTPUT ERROR 0x%x", (unsigned)ret);
                logged_output_error = 1;
            }
        }
    }
    return 0;
}

int audio_init(void)
{
    if (audio_running) return 1;
    int vols[2] = {SCE_AUDIO_OUT_MAX_VOL - 1, SCE_AUDIO_OUT_MAX_VOL - 1};
    /* The game's music is 44.1 kHz.  The MAIN port only accepts 48 kHz,
     * which forced every track through a resampler and changed its character.
     * Send the finished mix through the BGM port at the source rate instead;
     * the music then plays at its native clock.  Fall back to MAIN 48 kHz
     * only where the BGM port is unavailable. */
    audio_rate = 44100;
    audio_port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, FRAMES, audio_rate,
                                     SCE_AUDIO_OUT_MODE_STEREO);
    int audio_port_type = SCE_AUDIO_OUT_PORT_TYPE_BGM;
    if (audio_port < 0) {
        audio_rate = 48000;
        audio_port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_MAIN, FRAMES, audio_rate,
                                         SCE_AUDIO_OUT_MODE_STEREO);
        audio_port_type = SCE_AUDIO_OUT_PORT_TYPE_MAIN;
    }
    if (audio_port < 0) return 0;
    audio_log_lock = sceKernelCreateMutex("udonge_audlog", 0, 0, NULL);
    {
        char logpath[256];
        snprintf(logpath, sizeof(logpath), "%s/audio.log", AUDIO_DIR);
        audio_log_file = fopen(logpath, "w");
        audio_log("audio_init port=%d rate=%d type=%s", audio_port, audio_rate,
                  audio_port_type == SCE_AUDIO_OUT_PORT_TYPE_BGM ? "BGM" : "MAIN");

    }
    sceAudioOutSetVolume(audio_port, SCE_AUDIO_VOLUME_FLAG_L_CH | SCE_AUDIO_VOLUME_FLAG_R_CH,
                         vols);
    audio_lock = sceKernelCreateMutex("udonge_audio", 0, 0, NULL);
    if (audio_lock < 0) {
        sceAudioOutReleasePort(audio_port);
        audio_port = -1;
        return 0;
    }
    audio_running = 1;
    bgm_loader_running = 1;
    bgm_loader_thread = sceKernelCreateThread("udonge_bgm_loader", bgm_loader_main,
                                              0x10000100, 0x8000, 0,
                                              SCE_KERNEL_CPU_MASK_USER_ALL, NULL);
    if (bgm_loader_thread >= 0) {
        /* CapUnlocker lets a game application use CPU3, which stock firmware
         * reserves.  Track decoding is bursty and does not drive the audio
         * cadence, so it is the safe candidate; the mixer keeps its CPU0-CPU2
         * placement and the 21 ms grain timing is untouched. */
        if (sceKernelStartThread(bgm_loader_thread, 0, NULL) >= 0)
            plugins_move_to_cpu3(bgm_loader_thread);
    }
    audio_thread = sceKernelCreateThread("udonge_audio_thread", audio_thread_main,
                                         AUDIO_PRIORITY, AUDIO_STACK, 0,
                                         SCE_KERNEL_CPU_MASK_USER_ALL, NULL);
    if (audio_thread < 0) {
        audio_running = 0;
        bgm_loader_running = 0;
        if (bgm_loader_thread >= 0) {
            sceKernelWaitThreadEnd(bgm_loader_thread, NULL, NULL);
            sceKernelDeleteThread(bgm_loader_thread);
            bgm_loader_thread = -1;
        }
        if (audio_lock >= 0) sceKernelDeleteMutex(audio_lock);
        audio_lock = -1;
        sceAudioOutReleasePort(audio_port);
        audio_port = -1;
        return 0;
    }
    sceKernelStartThread(audio_thread, 0, NULL);
    /* Fill the SE cache while the splash and title are on screen.  The stage
     * load then waits only for any remainder instead of decoding all 8.5 MiB
     * on its own blocking screen. */
    se_cache_lock = sceKernelCreateMutex("udonge_secache", 0, 0, NULL);
    if (se_cache_lock >= 0) {
        se_preload_thread = sceKernelCreateThread("udonge_sepre", se_preload_main,
                                                  0x10000100, 0x8000, 0,
                                                  SCE_KERNEL_CPU_MASK_USER_ALL, NULL);
        if (se_preload_thread >= 0) {
            if (sceKernelStartThread(se_preload_thread, 0, NULL) >= 0)
                plugins_move_to_cpu3(se_preload_thread);
            else {
                sceKernelDeleteThread(se_preload_thread);
                se_preload_thread = -1;
            }
        }
    }
    return 1;
}

void audio_shutdown(void)
{
    if (!audio_running) return;
    audio_running = 0;
    bgm_loader_running = 0;
    if (bgm_loader_thread >= 0) {
        sceKernelWaitThreadEnd(bgm_loader_thread, NULL, NULL);
        sceKernelDeleteThread(bgm_loader_thread);
        bgm_loader_thread = -1;
    }
    if (audio_thread >= 0) {
        sceKernelWaitThreadEnd(audio_thread, NULL, NULL);
        sceKernelDeleteThread(audio_thread);
        audio_thread = -1;
    }
    if (se_preload_thread >= 0) {
        sceKernelWaitThreadEnd(se_preload_thread, NULL, NULL);
        sceKernelDeleteThread(se_preload_thread);
        se_preload_thread = -1;
    }
    if (audio_lock >= 0) sceKernelLockMutex(audio_lock, 1, NULL);
    if (bgm_pcm) free(bgm_pcm);
    bgm_pcm = NULL;
    bgm_channels = 0;
    bgm_rate = 0;
    bgm_frames = 0;
    stop_all_se();
    if (audio_lock >= 0) sceKernelUnlockMutex(audio_lock, 1);
    if (audio_lock >= 0) sceKernelDeleteMutex(audio_lock);
    audio_lock = -1;
    for (int i = 0; i < se_cache_count; i++) {
        free(se_cache[i].pcm);
        se_cache[i].pcm = NULL;
    }
    se_cache_count = 0;
    if (se_cache_lock >= 0) {
        sceKernelDeleteMutex(se_cache_lock);
        se_cache_lock = -1;
    }
    if (audio_port >= 0) sceAudioOutReleasePort(audio_port);
    audio_port = -1;
    if (audio_log_file) {
        audio_log("audio_shutdown");
        fclose(audio_log_file);
        audio_log_file = NULL;
    }
    if (audio_log_lock >= 0) {
        sceKernelDeleteMutex(audio_log_lock);
        audio_log_lock = -1;
    }
}

void audio_preload_bgm(const char *name)
{
    if (!audio_running || audio_lock < 0) return;
    if (!name) name = "";
    sceKernelLockMutex(audio_lock, 1, NULL);
    if (strncmp(bgm_request, name, sizeof(bgm_request) - 1) != 0) {
        snprintf(bgm_request, sizeof(bgm_request), "%s", name);
        bgm_request_serial++;
    }
    bgm_gate = 1;
    sceKernelUnlockMutex(audio_lock, 1);
}

void audio_play_bgm(const char *name)
{
    if (!audio_running || audio_lock < 0) return;
    if (!name) name = "";
    sceKernelLockMutex(audio_lock, 1, NULL);
    bgm_loop = 1;
    bgm_gate = 0;
    bgm_fade_left = bgm_fade_total = 0;
    if (strncmp(bgm_request, name, sizeof(bgm_request) - 1) != 0) {
        snprintf(bgm_request, sizeof(bgm_request), "%s", name);
        bgm_request_serial++;
        audio_log("BGM request '%s' serial=%u", name, bgm_request_serial);
    }
    sceKernelUnlockMutex(audio_lock, 1);
}

void audio_play_bgm_once(const char *name)
{
    if (!audio_running || audio_lock < 0) return;
    if (!name) name = "";
    sceKernelLockMutex(audio_lock, 1, NULL);
    bgm_loop = 0;
    bgm_fade_left = bgm_fade_total = 0;
    bgm_gate = 0;
    snprintf(bgm_request, sizeof(bgm_request), "%s", name);
    bgm_request_serial++;
    audio_log("BGM one-shot '%s' serial=%u", name, bgm_request_serial);
    sceKernelUnlockMutex(audio_lock, 1);
}

void audio_fade_bgm(float seconds)
{
    if (!audio_running || audio_lock < 0) return;
    int frames = (int)(seconds * (float)(audio_rate > 0 ? audio_rate : 44100));
    if (frames < 1) frames = 1;
    sceKernelLockMutex(audio_lock, 1, NULL);
    bgm_fade_total = frames;
    bgm_fade_left = frames;
    sceKernelUnlockMutex(audio_lock, 1);
}

void audio_stop_bgm(void)
{
    audio_play_bgm("");
}

void audio_restart_bgm(const char *name)
{
    if (!audio_running || audio_lock < 0) return;
    if (!name) name = "";
    sceKernelLockMutex(audio_lock, 1, NULL);
    bgm_loop = 1;
    bgm_fade_left = bgm_fade_total = 0;
    snprintf(bgm_request, sizeof(bgm_request), "%s", name);
    bgm_request_serial++;
    bgm_gate = 0;
    audio_log("BGM restart '%s' serial=%u", name, bgm_request_serial);
    sceKernelUnlockMutex(audio_lock, 1);
}

void audio_play_se(const char *name)
{
    if (!audio_running || audio_lock < 0 || !name || !name[0]) return;
    SeClip *clip = se_clip_get(name);
    if (!clip || !clip->pcm || clip->frames <= 0) return;

    sceKernelLockMutex(audio_lock, 1, NULL);
    int slot = -1;
    for (int i = 0; i < MAX_SE; i++) {
        if (!se_clips[i].used) { slot = i; break; }
    }
    if (slot < 0) {
        /* All voices are busy: drop the one that had played the longest. */
        slot = 0;
        for (int i = 1; i < MAX_SE; i++) {
            if (se_clips[i].pos > se_clips[slot].pos) slot = i;
        }
        stop_se_voice(&se_clips[slot]);
    }
    ActiveSe *v = &se_clips[slot];
    v->pcm = clip->pcm;
    v->frames = clip->frames;
    v->channels = clip->channels;
    v->pos = 0;
    v->used = 1;
    sceKernelUnlockMutex(audio_lock, 1);
}

/* Warm the cache from a loading screen.  The boot worker normally fills the
 * rest while the splash/title is up; later stages, shots and footsteps are
 * silent RAM reads. */
void audio_preload_se(const char *const *names, int count)
{
    if (!audio_running || !names) return;
    int loaded = 0;
    for (int i = 0; i < count; i++) {
        SeClip *c = se_clip_get(names[i]);
        if (c && c->pcm) loaded++;
    }
    audio_log("SE preload: %d/%d playable, %d cache entries", loaded, count,
              se_cache_count);
}

/* Every SE the game can play is only 47 files / 8.5 MiB decoded.  A first-use
 * decode costs 1 ms for a short impact and up to 116 ms for a boss scream
 * (measured on hardware), and it lands on whichever gameplay frame first plays
 * that sound.  The boot worker runs this scan while the splash/title is up;
 * the stage load only waits for any remainder.  Scanning the folder means a
 * sound added to the data folder later is also covered. */
static void se_preload_all_impl(void)
{
    if (!audio_running) return;
    /* Once per run is enough: the cache is never evicted and survives stage
     * changes, so a stage transition must not walk the card again. */
    static int scanned = 0;
    if (scanned) return;
    scanned = 1;
    SceUID dfd = sceIoDopen(AUDIO_DIR "/se");
    if (dfd < 0) {
        audio_log("SE preload all: cannot open %s/se", AUDIO_DIR);
        return;
    }
    SceIoDirent de;
    int seen = 0, loaded = 0;
    memset(&de, 0, sizeof(de));
    while (sceIoDread(dfd, &de) > 0) {
        size_t n = strlen(de.d_name);
        if (n > 4 && de.d_name[n - 4] == '.' &&
            (de.d_name[n - 3] == 'w' || de.d_name[n - 3] == 'W') &&
            (de.d_name[n - 2] == 'a' || de.d_name[n - 2] == 'A') &&
            (de.d_name[n - 1] == 'v' || de.d_name[n - 1] == 'V')) {
            char name[48];
            size_t cut = n - 4 < sizeof(name) - 1 ? n - 4 : sizeof(name) - 1;
            memcpy(name, de.d_name, cut);
            name[cut] = '\0';
            SeClip *c = se_clip_get(name);
            if (c && c->pcm && c->frames > 0) loaded++;
            seen++;
        }
        memset(&de, 0, sizeof(de));
    }
    sceIoDclose(dfd);
    audio_log("SE preload all: %d/%d playable, %d cache entries", loaded, seen,
              se_cache_count);
}

static int se_preload_main(SceSize args, void *argp)
{
    (void)args;
    (void)argp;
    se_preload_all_impl();
    return 0;
}

void audio_preload_se_all(void)
{
    /* The worker is already doing this scan.  Wait for it so the stage load
     * never starts gameplay while a 116 ms decode is still in flight. */
    if (se_preload_thread >= 0) {
        sceKernelWaitThreadEnd(se_preload_thread, NULL, NULL);
        sceKernelDeleteThread(se_preload_thread);
        se_preload_thread = -1;
    }
    se_preload_all_impl();
}

void audio_set_bgm_volume(int volume)
{
    if (volume < 0) volume = 0;
    if (volume > 10) volume = 10;
    bgm_volume = volume;
}

void audio_set_se_volume(int volume)
{
    if (volume < 0) volume = 0;
    /* Keep enough headroom for the loudest 0.9 full-scale effects over the
     * music.  The settings screen caps at the same value. */
    if (volume > 5) volume = 5;
    se_volume = volume;
}

