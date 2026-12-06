/* DirectSound 8 on the Linux platform layer: the random-access half of linux/audio.c.
 *
 * A secondary buffer is a block of memory the program locks and writes itself; the mixer reads it
 * while the cursor moves, at the buffer's own frequency and volume, looping if asked. There is no
 * copy on Play: the program's bytes are the source, so a program that streams by writing around the
 * cursor gets exactly the behaviour it was written for. GetCurrentPosition reports the mixer's read
 * cursor and a write cursor a little ahead of it, as DirectSound does.
 */
#include "w64.h"
#include "linux/audio.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DS_OK 0
#define DSERR_INVALIDPARAM 0x80070057u
#define DSERR_NOINTERFACE 0x80004002u
#define DSERR_UNSUPPORTED 0x80004005u

typedef struct dsbuf {
    void **vt;                                  /* first: the program calls through it */
    uint32_t ref, flags, size, channels, bits, freq, base_freq;
    uint8_t *data;
    int32_t volume, pan;
    int playing, looping, primary;
    double pos;                                 /* read cursor, in bytes */
    struct dsbuf *next;
} dsbuf;

static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
static dsbuf *g_bufs;
static void *vt_ds[12], *vt_dsb[24];
static int g_started;

static float db_gain(int32_t hundredths) { return hundredths <= -10000 ? 0.0f : powf(10.0f, (float)hundredths / 2000.0f); }

static float sample_at(dsbuf *b, uint32_t frame, int ch) {
    uint32_t bpf = b->channels * (b->bits / 8);
    if (!bpf) return 0;
    uint32_t off = frame * bpf + (uint32_t)(b->channels > 1 ? ch : 0) * (b->bits / 8);
    if (off + b->bits / 8 > b->size) return 0;
    return b->bits == 16 ? *(int16_t *)(b->data + off) / 32768.0f : (b->data[off] - 128) / 128.0f;
}

/* called by audio.c on the device thread, once per callback */
static void ds_mix(int16_t *out, int frames) {
    int dch = au_channels();
    float drate = (float)au_rate();
    pthread_mutex_lock(&g_mx);
    for (dsbuf *b = g_bufs; b; b = b->next) {
        if (!b->playing || b->primary || !b->data || !b->size || !b->channels) continue;
        uint32_t bpf = b->channels * (b->bits / 8), nframes = b->size / bpf;
        if (!bpf || !nframes) continue;
        float gain = db_gain(b->volume), gl = gain, gr = gain;
        if (b->pan < 0) gr *= db_gain(b->pan); else if (b->pan > 0) gl *= db_gain(-b->pan);
        double step = (double)(b->freq ? b->freq : b->base_freq) / drate;
        double fpos = b->pos / bpf;
        for (int i = 0; i < frames; i++) {
            uint32_t f0 = (uint32_t)fpos;
            if (f0 >= nframes) {
                if (b->looping) { fpos = fmod(fpos, (double)nframes); f0 = (uint32_t)fpos; }
                else { b->playing = 0; break; }
            }
            float t = (float)(fpos - f0);
            uint32_t f1 = f0 + 1 < nframes ? f0 + 1 : (b->looping ? 0 : f0);
            float L = sample_at(b, f0, 0) * (1 - t) + sample_at(b, f1, 0) * t;
            float R = b->channels > 1 ? sample_at(b, f0, 1) * (1 - t) + sample_at(b, f1, 1) * t : L;
            float l = L * gl, r = R * gr;
            if (dch == 2) {
                int a = out[2 * i] + (int)lrintf(l * 32768.0f), c = out[2 * i + 1] + (int)lrintf(r * 32768.0f);
                out[2 * i] = a > 32767 ? 32767 : a < -32768 ? -32768 : a;
                out[2 * i + 1] = c > 32767 ? 32767 : c < -32768 ? -32768 : c;
            } else {
                int a = out[i] + (int)lrintf((l + r) * 0.5f * 32768.0f);
                out[i] = a > 32767 ? 32767 : a < -32768 ? -32768 : a;
            }
            fpos += step;
        }
        b->pos = fpos * bpf;
        if (b->looping) { if (b->pos >= b->size) b->pos = fmod(b->pos, (double)b->size); }
        else if (b->pos >= b->size) b->pos = (double)(b->size - bpf);   /* a stopped cursor parks on the last frame, it does not snap back to 0 */
    }
    pthread_mutex_unlock(&g_mx);
}

static void ds_vt_fill(void);

static void ds_start(void) {
    if (g_started) return;
    g_started = 1;
    ds_vt_fill();
    uint8_t wfx[18] = {1, 2, 0, 0, 0x44, 0xac, 0, 0, 0x10, 0xb1, 2, 0, 4, 0, 16, 0, 0, 0};   /* 44100 stereo 16 unless the program asked for something else already */
    if (au_open(wfx)) fprintf(stderr, "dsound: device already open with another format, mixing into it\n");
    au_tap(ds_mix);
}

/* ---------------- IDirectSound8 ---------------- */
static dsbuf *B(void *o) { return (dsbuf *)o; }

static WINAPI64 uint32_t ds_qi(void *s, const void *iid, void **out) { if (out) *out = s; return DS_OK; }
static WINAPI64 uint32_t ds_addref(void *s) { return ++B(s)->ref; }
static WINAPI64 uint32_t ds_release(void *s) { dsbuf *b = B(s); return b->ref ? --b->ref : 0; }
static WINAPI64 uint32_t ds_caps(void *s, void *c) {
    uint32_t *p = c; uint32_t sz = *p;
    if (sz >= 24) { memset(p + 1, 0, sz - 4); p[1] = 0x00000f5f; p[2] = 100; p[3] = 200000; p[5] = p[6] = 64; }
    return DS_OK;
}
static WINAPI64 uint32_t ds_dup(void *s, void *src, void **out) { if (out) *out = 0; return DSERR_INVALIDPARAM; }
static WINAPI64 uint32_t ds_coop(void *s, void *w, uint32_t lvl) { return DS_OK; }
static WINAPI64 uint32_t ds_compact(void *s) { return DS_OK; }
static WINAPI64 uint32_t ds_getspeaker(void *s, uint32_t *c) { if (c) *c = 4; return DS_OK; }   /* DSSPEAKER_STEREO */
static WINAPI64 uint32_t ds_setspeaker(void *s, uint32_t c) { return DS_OK; }
static WINAPI64 uint32_t ds_init(void *s, const void *g) { return DS_OK; }
static WINAPI64 uint32_t ds_verify(void *s, uint32_t *v) { if (v) *v = 0; return DS_OK; }

static dsbuf *buf_new(uint32_t flags, uint32_t size, const uint8_t *wfx, int primary) {
    dsbuf *b = calloc(1, sizeof *b);
    b->vt = vt_dsb; b->ref = 1; b->flags = flags; b->size = primary ? 0 : size; b->primary = primary;
    if (wfx) {
        b->channels = *(const uint16_t *)(wfx + 2);
        b->base_freq = b->freq = *(const uint32_t *)(wfx + 4);
        b->bits = *(const uint16_t *)(wfx + 14);
    }
    if (!b->channels) { b->channels = 2; b->base_freq = b->freq = 44100; b->bits = 16; }
    if (b->size) b->data = calloc(1, b->size);
    pthread_mutex_lock(&g_mx);
    b->next = g_bufs; g_bufs = b;
    pthread_mutex_unlock(&g_mx);
    return b;
}

static WINAPI64 uint32_t ds_createbuf(void *s, const uint8_t *desc, void **out) {
    if (!desc || !out) return DSERR_INVALIDPARAM;
    const uint32_t *d = (const uint32_t *)desc;           /* DSBUFFERDESC: size, flags, bytes, reserved, format */
    uint32_t flags = d[1], size = d[2], primary = flags & 1;
    const uint8_t *wfx = *(const uint8_t *const *)(desc + 16);
    if (!wfx && !primary) return DSERR_INVALIDPARAM;
    dsbuf *b = buf_new(flags, size, wfx, (int)(primary != 0));
    if (!primary && (!b->size || (b->bits != 8 && b->bits != 16))) { fprintf(stderr, "dsound: buffer %u ch %u bit not mixed\n", b->channels, b->bits); }
    *out = b;
    return DS_OK;
}

W64(dsound, DirectSoundCreate, uint32_t, const void *g, void **out, void *outer) {
    if (!out) return DSERR_INVALIDPARAM;
    ds_start();
    if (!vt_ds[0]) {
        vt_ds[0] = (void *)ds_qi; vt_ds[1] = (void *)ds_addref; vt_ds[2] = (void *)ds_release;
        vt_ds[3] = (void *)ds_createbuf; vt_ds[4] = (void *)ds_caps; vt_ds[5] = (void *)ds_dup;
        vt_ds[6] = (void *)ds_coop; vt_ds[7] = (void *)ds_compact; vt_ds[8] = (void *)ds_getspeaker;
        vt_ds[9] = (void *)ds_setspeaker; vt_ds[10] = (void *)ds_init; vt_ds[11] = (void *)ds_verify;
        vt_dsb[0] = (void *)ds_qi; vt_dsb[1] = (void *)ds_addref; vt_dsb[2] = (void *)ds_release;
    }
    dsbuf *d = calloc(1, sizeof *d);
    d->vt = vt_ds; d->ref = 1; d->channels = 2; d->bits = 16; d->freq = d->base_freq = 44100;
    *out = d;
    return DS_OK;
}
W64(dsound, DirectSoundCreate8, uint32_t, const void *g, void **out, void *outer) { return w_dsound_DirectSoundCreate(g, out, outer); }
W64(dsound, DirectSoundEnumerateA, uint32_t, void *f, void *ctx) { return DS_OK; }
W64(dsound, DirectSoundEnumerateW, uint32_t, void *f, void *ctx) { return DS_OK; }
W64(dsound, DirectSoundCaptureCreate, uint32_t, const void *g, void **o, void *u) { if (o) *o = 0; return 0x88780078u; }
W64(dsound, DirectSoundCaptureCreate8, uint32_t, const void *g, void **o, void *u) { if (o) *o = 0; return 0x88780078u; }
W64(dsound, GetDeviceID, uint32_t, const void *g, void *o) { return DS_OK; }

/* ---------------- IDirectSoundBuffer8 ---------------- */
static WINAPI64 uint32_t b_qi(void *s, const void *iid, void **out) {
    dsbuf *b = B(s);
    const uint32_t *g = iid;                       /* only the first word distinguishes the Data1 field */
    if (g && (*g == 0x6825A449u || *g == 0x279AFA85u)) { b->ref++; if (out) *out = b; return DS_OK; }
    if (out) *out = 0;
    return DSERR_NOINTERFACE;
}
static WINAPI64 uint32_t b_addref(void *s) { return ++B(s)->ref; }
static WINAPI64 uint32_t b_release(void *s) { dsbuf *b = B(s); if (b->ref) b->ref--; return b->ref; }
static WINAPI64 uint32_t b_caps(void *s, void *c) {
    dsbuf *b = B(s); uint32_t *p = c;
    if (p && *p >= 20) { uint32_t sz = *p; memset(p + 1, 0, sz - 4); p[1] = b->flags; p[2] = b->size; }
    return DS_OK;
}
static WINAPI64 uint32_t b_pos(void *s, uint32_t *play, uint32_t *write) {
    dsbuf *b = B(s);
    uint32_t p = 0, lead = 0;
    pthread_mutex_lock(&g_mx);
    uint32_t bpf = b->channels * (b->bits / 8); if (!bpf) bpf = 4;
    if (b->size) {
        uint32_t cur = b->pos > 0 ? (uint32_t)b->pos : 0;
        if (cur > b->size) cur = b->size;
        p = cur / bpf * bpf;
        if (p >= b->size) p = b->size > bpf ? b->size - bpf : 0;      /* the cursor at the end is the last frame, not 0 */
        lead = (uint32_t)((double)(b->freq ? b->freq : 44100) * 0.015) * bpf % b->size;
    }
    pthread_mutex_unlock(&g_mx);
    if (play) *play = p;
    if (write) *write = b->size ? (p + lead) % b->size : 0;
    return DS_OK;
}
static WINAPI64 uint32_t b_format(void *s, uint8_t *w, uint32_t n, uint32_t *got) {
    dsbuf *b = B(s); uint8_t f[18] = {0};
    *(uint16_t *)f = 1; *(uint16_t *)(f + 2) = (uint16_t)b->channels; *(uint32_t *)(f + 4) = b->base_freq;
    *(uint16_t *)(f + 12) = (uint16_t)(b->channels * b->bits / 8);
    *(uint32_t *)(f + 8) = b->base_freq * *(uint16_t *)(f + 12); *(uint16_t *)(f + 14) = (uint16_t)b->bits;
    if (w && n) memcpy(w, f, n < 18 ? n : 18);
    if (got) *got = 18;
    return DS_OK;
}
static WINAPI64 uint32_t b_getvol(void *s, int32_t *v) { if (v) *v = B(s)->volume; return DS_OK; }
static WINAPI64 uint32_t b_getpan(void *s, int32_t *v) { if (v) *v = B(s)->pan; return DS_OK; }
static WINAPI64 uint32_t b_getfreq(void *s, uint32_t *v) { if (v) *v = B(s)->freq; return DS_OK; }
static WINAPI64 uint32_t b_status(void *s, uint32_t *v) { dsbuf *b = B(s); if (v) *v = b->playing ? (1u | (b->looping ? 4u : 0u)) : 0u; return DS_OK; }
static WINAPI64 uint32_t b_init(void *s, void *d, void *f) { return DS_OK; }
static WINAPI64 uint32_t b_lock(void *s, uint32_t off, uint32_t n, void **p1, uint32_t *n1, void **p2, uint32_t *n2, uint32_t flags) {
    dsbuf *b = B(s);
    if (flags & 2) n = b->size;                       /* DSBLOCK_ENTIREBUFFER */
    if (!b->size) {
        if (p1) *p1 = 0; if (n1) *n1 = 0; if (p2) *p2 = 0; if (n2) *n2 = 0;
        return DS_OK;
    }
    off %= b->size;
    if (n > b->size) n = b->size;
    uint32_t first = off + n > b->size ? b->size - off : n;
    if (p1) *p1 = b->data + off;
    if (n1) *n1 = first;
    if (p2) *p2 = n > first ? b->data : 0;
    if (n2) *n2 = n > first ? n - first : 0;
    return DS_OK;
}
static WINAPI64 uint32_t b_play(void *s, uint32_t res, uint32_t pri, uint32_t flags) {
    dsbuf *b = B(s);
    pthread_mutex_lock(&g_mx);
    b->playing = 1; b->looping = flags & 1;
    if (b->pos >= b->size) b->pos = 0;
    pthread_mutex_unlock(&g_mx);
    return DS_OK;
}
static WINAPI64 uint32_t b_stop(void *s) { dsbuf *b = B(s); pthread_mutex_lock(&g_mx); b->playing = 0; pthread_mutex_unlock(&g_mx); return DS_OK; }
static WINAPI64 uint32_t b_setpos(void *s, uint32_t p) {
    dsbuf *b = B(s);
    pthread_mutex_lock(&g_mx);
    b->pos = b->size ? p % b->size : 0;
    pthread_mutex_unlock(&g_mx);
    return DS_OK;
}
static WINAPI64 uint32_t b_setformat(void *s, const uint8_t *f) {
    dsbuf *b = B(s);
    if (!f) return DSERR_INVALIDPARAM;
    pthread_mutex_lock(&g_mx);
    b->channels = *(const uint16_t *)(f + 2); b->base_freq = b->freq = *(const uint32_t *)(f + 4); b->bits = *(const uint16_t *)(f + 14);
    pthread_mutex_unlock(&g_mx);
    return DS_OK;
}
static WINAPI64 uint32_t b_setvol(void *s, int32_t v) { B(s)->volume = v; return DS_OK; }
static WINAPI64 uint32_t b_setpan(void *s, int32_t v) { B(s)->pan = v > 10000 ? 10000 : v < -10000 ? -10000 : v; return DS_OK; }
static WINAPI64 uint32_t b_setfreq(void *s, uint32_t f) { dsbuf *b = B(s); b->freq = f ? f : b->base_freq; return DS_OK; }
static WINAPI64 uint32_t b_unlock(void *s, void *p1, uint32_t n1, void *p2, uint32_t n2) { return DS_OK; }
static WINAPI64 uint32_t b_restore(void *s) { return DS_OK; }
static WINAPI64 uint32_t b_setfx(void *s, void *g, void **fx, uint32_t fl) { if (fx) *fx = 0; return DSERR_NOINTERFACE; }
static WINAPI64 uint32_t b_acq(void *s, uint32_t fl, uint32_t n, void *d) { return DS_OK; }
static WINAPI64 uint32_t b_obj(void *s, const void *g, uint32_t p, const void *iid, void **o) { if (o) *o = 0; return DSERR_NOINTERFACE; }

static void ds_vt_fill(void) {
    if (vt_dsb[3]) return;
    vt_dsb[3] = (void *)b_caps; vt_dsb[4] = (void *)b_pos; vt_dsb[5] = (void *)b_format;
    vt_dsb[6] = (void *)b_getvol; vt_dsb[7] = (void *)b_getpan; vt_dsb[8] = (void *)b_getfreq;
    vt_dsb[9] = (void *)b_status; vt_dsb[10] = (void *)b_init; vt_dsb[11] = (void *)b_lock;
    vt_dsb[12] = (void *)b_play; vt_dsb[13] = (void *)b_setpos; vt_dsb[14] = (void *)b_setformat;
    vt_dsb[15] = (void *)b_setvol; vt_dsb[16] = (void *)b_setpan; vt_dsb[17] = (void *)b_setfreq;
    vt_dsb[18] = (void *)b_stop; vt_dsb[19] = (void *)b_unlock; vt_dsb[20] = (void *)b_restore;
    vt_dsb[21] = (void *)b_setfx; vt_dsb[22] = (void *)b_acq; vt_dsb[23] = (void *)b_obj;
}
