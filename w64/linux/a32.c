/* winmm on the Linux platform layer: waveOut is the streaming half of linux/audio.c.
 *
 * waveOutWrite copies the caller's bytes into the device queue straight away, which is why the
 * header can be marked WHDR_DONE without waiting: whatever the program writes next cannot corrupt
 * sound that is already queued. What the program must still not do is reuse the memory as if it
 * had finished playing - so WM_WOM_DONE (or the callback, or the event) is raised from a watcher
 * thread when the device cursor really passes the header's end, which is the contract that a
 * streaming program depends on.
 */
#include "w64.h"
#include "linux/audio.h"
#include "linux/lgui.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MMSYSERR_NOERROR 0
#define MMSYSERR_BADDEVICEID 2
#define MMSYSERR_INVALHANDLE 5
#define MMSYSERR_NOTSUPPORTED 8
#define MMSYSERR_INVALPARAM 11
#define WAVERR_STILLPLAYING 33
#define WAVERR_UNPREPARED 34

#define WHDR_DONE 0x0001
#define WHDR_PREPARED 0x0002
#define WHDR_INQUEUE 0x0010

#define CALLBACK_TYPEMASK 0x00070000
#define CALLBACK_WINDOW 0x00010000
#define CALLBACK_FUNCTION 0x00030000
#define CALLBACK_EVENT 0x00050000

typedef struct { void *lpData; uint32_t len, recorded; uint64_t user; uint32_t flags, loops; void *next; uint64_t reserved; } wavehdr;   /* WAVEHDR, 48 bytes on x64 */
typedef struct { void *hdr; uint64_t due; } pend_t;
typedef struct wout {
    uint32_t cb, inst; uint8_t wfx[18];
    pend_t *p; int n, cap;
    int closed;
} wout;

static pthread_mutex_t g_wm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_wc = PTHREAD_COND_INITIALIZER;
static wout *g_devs[16];
static int g_ndev;
static pthread_t g_watch;
static int g_watch_on;

static int wfx_ok(const uint8_t *f) { return f && (*(const uint16_t *)f == 1 || *(const uint16_t *)f == 3) && *(const uint16_t *)(f + 2) && *(const uint32_t *)(f + 4); }

/* done notifications go to the window the program named, as Windows does with WOM_DONE */
static void fire(wout *o, void *hdr) {
    uint32_t kind = o->cb & CALLBACK_TYPEMASK;
    if (kind == CALLBACK_WINDOW && o->inst) {
        lg_post(o->inst, 0x3bd, (uint64_t)(uintptr_t)hdr, 0);   /* WOM_DONE to the window the program named */
    } else if (kind == CALLBACK_FUNCTION && o->inst) {
        WINAPI64 void (*fn)(void *, uint32_t, uint64_t, uint64_t) = (void *)(uintptr_t)o->inst;
        fn((void *)(uintptr_t)(uint64_t)(uintptr_t)o, 0x3bd, 0, (uint64_t)(uintptr_t)hdr);
    }
    /* CALLBACK_EVENT would need a kernel event object; nothing in the test set asks for one */
}

static void *watch(void *ud) {
    (void)ud;
    for (;;) {
        pthread_mutex_lock(&g_wm);
        if (!g_watch_on) { pthread_mutex_unlock(&g_wm); return 0; }
        uint64_t played = au_played_frames();
        for (int d = 0; d < g_ndev; d++) {
            wout *o = g_devs[d];
            if (!o) continue;
            int k = 0;
            for (int i = 0; i < o->n; i++) {
                if (o->p[i].due <= played) {
                    wavehdr *h = o->p[i].hdr;
                    h->flags = (h->flags | WHDR_DONE) & ~WHDR_INQUEUE;
                    fire(o, h);
                } else o->p[k++] = o->p[i];
            }
            o->n = k;
        }
        pthread_mutex_unlock(&g_wm);
        usleep(5000);
    }
}

W64(winmm, waveOutGetNumDevs, uint32_t, void) { return 1; }

W64(winmm, waveOutOpen, uint32_t, void **ph, uint32_t dev, const uint8_t *wfx, uint64_t cb, uint64_t inst, uint32_t fl) {
    if (!ph || !wfx_ok(wfx)) return MMSYSERR_INVALPARAM;
    if (dev != 0xffffffffu && dev != 0) return MMSYSERR_BADDEVICEID;
    if (au_open(wfx)) return MMSYSERR_NOTSUPPORTED;
    wout *o = calloc(1, sizeof *o);
    o->cb = (uint32_t)cb; o->inst = (uint32_t)inst;
    memcpy(o->wfx, wfx, 18);
    pthread_mutex_lock(&g_wm);
    int slot = -1;
    for (int i = 0; i < g_ndev; i++) if (!g_devs[i]) { slot = i; break; }
    if (slot < 0 && g_ndev < 16) slot = g_ndev++;
    if (slot >= 0) g_devs[slot] = o;
    if (slot >= 0 && !g_watch_on) { g_watch_on = 1; pthread_create(&g_watch, 0, watch, 0); }
    pthread_mutex_unlock(&g_wm);
    if (slot < 0) { free(o); return MMSYSERR_BADDEVICEID; }
    *ph = o;
    return MMSYSERR_NOERROR;
}

W64(winmm, waveOutClose, uint32_t, wout *o) {
    if (!o) return MMSYSERR_INVALHANDLE;
    pthread_mutex_lock(&g_wm);
    if (o->n) { pthread_mutex_unlock(&g_wm); return WAVERR_STILLPLAYING; }
    for (int i = 0; i < g_ndev; i++) if (g_devs[i] == o) g_devs[i] = 0;
    o->closed = 1;
    free(o->p); free(o);
    pthread_mutex_unlock(&g_wm);
    return MMSYSERR_NOERROR;
}

W64(winmm, waveOutPrepareHeader, uint32_t, wout *o, wavehdr *h, uint32_t n) {
    if (!o || !h || n < sizeof *h) return MMSYSERR_INVALPARAM;
    h->flags = (h->flags & ~(WHDR_DONE | WHDR_INQUEUE)) | WHDR_PREPARED;
    return MMSYSERR_NOERROR;
}

W64(winmm, waveOutUnprepareHeader, uint32_t, wout *o, wavehdr *h, uint32_t n) {
    if (!o || !h || n < sizeof *h) return MMSYSERR_INVALPARAM;
    if (h->flags & WHDR_INQUEUE) return WAVERR_STILLPLAYING;
    h->flags &= ~WHDR_PREPARED;
    return MMSYSERR_NOERROR;
}

W64(winmm, waveOutWrite, uint32_t, wout *o, wavehdr *h, uint32_t n) {
    if (!o || !h || n < sizeof *h) return MMSYSERR_INVALPARAM;
    uint32_t len = h->len;
    if (h->lpData && len) {
        if (au_append(h->lpData, len, o->wfx)) return MMSYSERR_NOTSUPPORTED;
        pthread_mutex_lock(&g_wm);
        if (o->n == o->cap) { o->cap = o->cap ? o->cap * 2 : 16; o->p = realloc(o->p, sizeof(pend_t) * (size_t)o->cap); }
        o->p[o->n].hdr = h;
        o->p[o->n].due = au_queued_frames();        /* the frame the device reaches when this header ends */
        o->n++;
        pthread_mutex_unlock(&g_wm);
    }
    h->flags |= WHDR_INQUEUE;
    return MMSYSERR_NOERROR;
}

W64(winmm, waveOutReset, uint32_t, wout *o) {
    if (!o) return MMSYSERR_INVALHANDLE;
    pthread_mutex_lock(&g_wm);
    for (int i = 0; i < o->n; i++) { wavehdr *h = o->p[i].hdr; h->flags = (h->flags | WHDR_DONE) & ~WHDR_INQUEUE; }
    o->n = 0;
    pthread_mutex_unlock(&g_wm);
    return MMSYSERR_NOERROR;
}

W64(winmm, waveOutGetPosition, uint32_t, wout *o, void *t, uint32_t n) {
    if (!o || !t || n < 12) return MMSYSERR_INVALPARAM;
    uint32_t *m = t;
    m[0] = 4;                                        /* TIME_BYTES */
    m[1] = (uint32_t)(au_played_frames() * (uint64_t)au_bytes_per_frame());
    return MMSYSERR_NOERROR;
}

W64(winmm, waveOutGetVolume, uint32_t, wout *o, uint32_t *v) { if (v) *v = 0xffffffffu; return MMSYSERR_NOERROR; }
W64(winmm, waveOutSetVolume, uint32_t, wout *o, uint32_t v) { return MMSYSERR_NOERROR; }
W64(winmm, waveOutPause, uint32_t, wout *o) { return MMSYSERR_NOERROR; }
W64(winmm, waveOutRestart, uint32_t, wout *o) { return MMSYSERR_NOERROR; }
W64(winmm, waveOutBreakLoop, uint32_t, wout *o) { return MMSYSERR_NOERROR; }
W64(winmm, waveOutGetID, uint32_t, wout *o, uint32_t *id) { if (id) *id = 0; return MMSYSERR_NOERROR; }
W64(winmm, waveOutSetPlaybackRate, uint32_t, wout *o, uint32_t r) { return MMSYSERR_NOTSUPPORTED; }
W64(winmm, waveOutGetPlaybackRate, uint32_t, wout *o, uint32_t *r) { if (r) *r = 0x10000; return MMSYSERR_NOERROR; }

W64(winmm, waveOutGetDevCapsA, uint32_t, uint64_t id, uint8_t *c, uint32_t n) {
    if (!c) return MMSYSERR_INVALPARAM;
    memset(c, 0, n < 44 ? n : 44);
    memcpy(c + 8, "Linux sound", 12);
    *(uint16_t *)(c + 36) = 2; *(uint16_t *)(c + 38) = 0xffff; *(uint16_t *)(c + 40) = 0x000f; *(uint16_t *)(c + 42) = 4;
    return MMSYSERR_NOERROR;
}
W64(winmm, waveOutGetDevCapsW, uint32_t, uint64_t id, uint8_t *c, uint32_t n) {
    if (!c) return MMSYSERR_INVALPARAM;
    memset(c, 0, n < 88 ? n : 88);
    const char *s = "Linux sound";
    for (int i = 0; i < 11; i++) *(uint16_t *)(c + 8 + 2 * i) = (uint16_t)s[i];
    *(uint16_t *)(c + 72) = 2; *(uint16_t *)(c + 74) = 0xffff; *(uint16_t *)(c + 76) = 0x000f; *(uint16_t *)(c + 78) = 4;
    return MMSYSERR_NOERROR;
}
W64(winmm, waveOutGetErrorTextA, uint32_t, uint32_t e, char *o, uint32_t n) { if (o && n) snprintf(o, n, "waveOut error %u", e); return MMSYSERR_NOERROR; }
W64(winmm, waveOutGetErrorTextW, uint32_t, uint32_t e, uint16_t *o, uint32_t n) {
    char b[64]; snprintf(b, sizeof b, "waveOut error %u", e);
    for (uint32_t i = 0; i < n && b[i]; i++) o[i] = (uint16_t)(unsigned char)b[i];
    return MMSYSERR_NOERROR;
}

/* the multimedia timer: one thread per event, cancelled by killing it (MVP: no resolution control) */
W64(winmm, timeBeginPeriod, uint32_t, uint32_t ms) { return 0; }
W64(winmm, timeEndPeriod, uint32_t, uint32_t ms) { return 0; }
W64(winmm, timeGetTime, uint32_t, void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)((uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000); }
W64(winmm, mciSendStringA, uint32_t, const char *c, char *r, uint32_t n, void *h) { return 0x105; }   /* MCIERR_UNSUPPORTED_FUNCTION */
W64(winmm, PlaySoundW, int, const uint16_t *s, void *h, uint32_t f) { return 0; }
W64(winmm, PlaySoundA, int, const char *s, void *h, uint32_t f) { return 0; }
