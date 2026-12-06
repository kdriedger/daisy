/* The shared audio device: see linux/audio.h for what it is for. */
#include "w64.h"
#include "linux/audio.h"
#include <SDL3/SDL.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RING_FRAMES (48000 * 4)
#define MAX_FRAMES 8192

static SDL_AudioStream *g_st;
static uint8_t g_wfx[18];
static int g_rate, g_ch, g_bpf, g_open;
static int16_t *g_ring;
static uint64_t g_wr, g_rd;                       /* frames in / frames played (monotonic) */
static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
static void (*g_tap)(int16_t *, int);

static const char *au_driver(void) { const char *d = getenv("SDL_AUDIODRIVER"); return d && *d ? d : "default"; }

static uint32_t wfx_tag(const uint8_t *f) { return f ? *(const uint16_t *)f : 0; }

/* the ring holds the device format; a source that already matches is copied, anything else goes
 * through an SDL_AudioStream so a program that asks for 22050 mono still plays correctly */
static int convert_and_append(const void *data, uint32_t len, const uint8_t *src) {
    SDL_AudioSpec from = {0}, to = {0};
    from.format = wfx_tag(src) == 3 ? SDL_AUDIO_F32LE : wfx_tag(src) == 1 ? (*(const uint16_t *)(src + 14) == 8 ? SDL_AUDIO_U8 : SDL_AUDIO_S16LE) : 0;
    from.channels = *(const uint16_t *)(src + 2);
    from.freq = *(const uint32_t *)(src + 4);
    to.format = SDL_AUDIO_S16LE; to.channels = g_ch; to.freq = g_rate;
    if (!from.format || !from.channels || !from.freq) return -1;
    SDL_AudioStream *st = SDL_CreateAudioStream(&from, &to);
    if (!st) return -1;
    if (!SDL_PutAudioStreamData(st, data, (int)len) || !SDL_FlushAudioStream(st)) { SDL_DestroyAudioStream(st); return -1; }
    int avail = SDL_GetAudioStreamAvailable(st);
    uint8_t *buf = malloc(avail > 0 ? (size_t)avail : 1);
    int got = avail > 0 ? SDL_GetAudioStreamData(st, buf, avail) : 0;
    SDL_DestroyAudioStream(st);
    if (got <= 0) { free(buf); return 0; }
    int r = au_append(buf, (uint32_t)got, g_wfx);   /* already in the device format */
    free(buf);
    return r;
}

static void SDLCALL au_get(void *ud, SDL_AudioStream *st, int add, int total) {
    (void)ud; (void)total;
    if (add <= 0 || g_bpf <= 0) return;
    static int16_t buf[MAX_FRAMES * 2];                 /* the audio thread's own scratch: no malloc per callback */
    int frames = add / g_bpf;
    if (frames > MAX_FRAMES) frames = MAX_FRAMES;
    int bytes = frames * g_bpf;
    memset(buf, 0, (size_t)bytes);
    pthread_mutex_lock(&g_mx);
    uint64_t have = g_wr - g_rd;
    int take = have < (uint64_t)frames ? (int)have : frames;
    for (int i = 0; i < take; i++) memcpy(buf + (size_t)i * g_ch, g_ring + (size_t)((g_rd + (uint64_t)i) % RING_FRAMES) * g_ch, (size_t)g_bpf);
    g_rd += (uint64_t)take;
    pthread_mutex_unlock(&g_mx);
    if (g_tap) g_tap(buf, frames);                  /* DirectSound adds its playing buffers */
    SDL_PutAudioStreamData(st, buf, bytes);         /* an underrun is silence: a device never stops pulling */
}

static void au_close(void);

int au_open(const uint8_t *wfx) {
    if (g_open) return wfx && !memcmp(wfx, g_wfx, 16) ? 0 : -1;
    if (!wfx || !*(const uint16_t *)wfx) return -1;
    g_rate = (int)*(const uint32_t *)(wfx + 4);
    g_ch = *(const uint16_t *)(wfx + 2);
    if (g_ch < 1 || g_ch > 2 || g_rate < 4000 || !*(const uint16_t *)(wfx + 14)) { fprintf(stderr, "audio: %d ch %d Hz not supported\n", g_ch, g_rate); return -1; }
    int16_t bits = (int16_t)*(const uint16_t *)(wfx + 14);
    SDL_AudioSpec spec = {0};
    spec.format = bits == 8 ? SDL_AUDIO_U8 : SDL_AUDIO_S16LE;
    spec.channels = g_ch; spec.freq = g_rate;
    g_bpf = g_ch * (bits / 8);
    memcpy(g_wfx, wfx, 18);
    if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) { fprintf(stderr, "audio: SDL_Init failed: %s\n", SDL_GetError()); return -1; }
    g_st = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, au_get, 0);
    if (!g_st) { fprintf(stderr, "audio: no output device (%s): %s\n", au_driver(), SDL_GetError()); return -1; }
    g_ring = calloc(RING_FRAMES * g_ch, sizeof(int16_t));
    if (!g_ring) return -1;
    SDL_AudioSpec got_src = {0}, got_dst = {0};
    if (SDL_GetAudioStreamFormat(g_st, &got_src, &got_dst))
        fprintf(stderr, "audio: asking %d ch %d Hz 0x%x, our callback gives %d ch %d Hz 0x%x, device takes %d ch %d Hz 0x%x\n",
                spec.channels, spec.freq, spec.format, got_src.channels, got_src.freq, got_src.format,
                got_dst.channels, got_dst.freq, got_dst.format);
    if (!SDL_ResumeAudioStreamDevice(g_st)) { fprintf(stderr, "audio: device did not start: %s\n", SDL_GetError()); return -1; }
    g_open = 1;
    atexit(au_close);                     /* the disk driver writes as it plays, but the tail is still a device
                                           * close away: exit() must drain it or the last frames never reach the file */
    fprintf(stderr, "audio: %s device, %d ch %d Hz %d bit\n", au_driver(), g_ch, g_rate, bits);
    return 0;
}

static void au_close(void) {
    if (!g_open) return;
    g_open = 0;                                          /* the callback may still be running: make it a no-op path */
    if (g_st) { SDL_DestroyAudioStream(g_st); g_st = 0; } /* the stream owns the device; closing it flushes the disk file */
    if (SDL_WasInit(SDL_INIT_AUDIO)) SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

int au_append(const void *data, uint32_t len, const uint8_t *wfx) {
    if (!g_open) return -1;
    if (!wfx || memcmp(wfx, g_wfx, 12)) return convert_and_append(data, len, wfx ? wfx : g_wfx);
    uint32_t frames = len / (uint32_t)g_bpf;
    pthread_mutex_lock(&g_mx);
    uint64_t room = RING_FRAMES - (g_wr - g_rd);
    if (frames > room) { fprintf(stderr, "audio: queue full, dropped %u frames\n", (unsigned)(frames - room)); frames = (uint32_t)room; }
    for (uint32_t i = 0; i < frames; i++) memcpy(g_ring + (size_t)((g_wr + i) % RING_FRAMES) * g_ch, (const uint8_t *)data + (size_t)i * g_bpf, (size_t)g_bpf);
    g_wr += frames;
    pthread_mutex_unlock(&g_mx);
    return 0;
}

void au_tap(void (*fn)(int16_t *, int)) { g_tap = fn; }
uint64_t au_played_frames(void) { return g_rd; }
uint64_t au_queued_frames(void) { return g_wr; }
int au_rate(void) { return g_rate; }
int au_channels(void) { return g_ch; }
int au_bytes_per_frame(void) { return g_bpf; }
const uint8_t *au_wfx(void) { return g_wfx; }
