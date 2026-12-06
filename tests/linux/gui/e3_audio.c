/* e3: sound. waveOut (winmm) and DirectSound are two different contracts over one device, and both
 * are checked by their PCM rather than by having made no noise:
 *
 *   waveOut  - 4096 frames of a 128-frame sawtooth at 44100 mono 16-bit, written through a WAVEHDR
 *              and awaited through WHDR_DONE, then waveOutGetPosition must agree with the bytes.
 *   DirectSound - a 2048-frame buffer, wrote through Lock/Unlock, played looping, stopped, at a
 *              different period (64) so the two streams cannot be confused. Looping is what makes
 *              the cursor observable: 2048 frames are 46 ms, and a check that sleeps longer than
 *              that would find a finished buffer, which is exactly the bug this test caught.
 *
 * Every sample is integer arithmetic, so the checker can rebuild the same bytes with nothing but
 * Python and require them in the captured PCM, in order:
 *   SDL_AUDIODRIVER=disk SDL_AUDIO_DISK_OUTPUT_FILE=e3.raw
 */
#include "win32mini.h"

#define RATE 44100
#define N1 4096
#define N2 2048
static short wave1[N1], wave2[N2];

static int bad;
static void check(int cond, const char *what) {
    if (cond) printf("  ok   %s\n", what);
    else { printf("  FAIL %s\n", what); bad++; }
}

/* a sawtooth of pure integer values: the same formula the checker uses */
static void fill(short *p, int n, int period, int stepv) {
    for (int i = 0; i < n; i++) p[i] = (short)((i % period) * stepv - 16384);
}

int main(void) {
    WAVEFORMATEX wf;
    HWAVEOUT hwo;
    WAVEHDR h;
    MMTIME mt;
    u32 r;
    int i;

    wf.tag = 1; wf.channels = 1; wf.rate = RATE; wf.bits = 16; wf.cb = 0;
    wf.align = (u16)(wf.channels * wf.bits / 8);
    wf.avg = wf.rate * wf.align;
    fill(wave1, N1, 128, 256);

    printf("e3 wfx %u bytes, bits field at %u = %u\n", (unsigned)sizeof wf, (unsigned)((char *)&wf.bits - (char *)&wf), (unsigned)wf.bits);
    r = waveOutOpen(&hwo, WAVE_MAPPER, &wf, 0, 0, 0);
    check(r == 0, "waveOutOpen on the default device");
    if (r) { printf("e3 FAIL %d\n", bad); return 1; }

    h.data = wave1; h.len = N1 * 2; h.recorded = 0; h.user = 0; h.flags = 0; h.loops = 0; h.next = 0; h.reserved = 0;
    check(waveOutPrepareHeader(hwo, &h, sizeof h) == 0 && (h.flags & WHDR_PREPARED), "PrepareHeader marks it prepared");
    check(waveOutWrite(hwo, &h, sizeof h) == 0, "waveOutWrite queues 4096 frames");
    for (i = 0; i < 400 && !(h.flags & WHDR_DONE); i++) Sleep(10);
    check((h.flags & WHDR_DONE) != 0, "WHDR_DONE arrives when the frames have played");
    check((h.flags & WHDR_INQUEUE) == 0, "the header leaves the queue");
    mt.type = 0; mt.u[0] = 0;
    check(waveOutGetPosition(hwo, &mt, sizeof mt) == 0 && mt.u[0] >= N1 * 2, "waveOutGetPosition counts those bytes as played");
    printf("e3 waveOut position %u bytes for %d queued\n", mt.u[0], N1 * 2);
    waveOutUnprepareHeader(hwo, &h, sizeof h);
    waveOutClose(hwo);

    /* ---- DirectSound: the same device, a buffer the program owns ---- */
    {
        void *ds = 0, *buf = 0;
        u8 desc[24];
        u32 *d = (u32 *)desc, b1 = 0, b2 = 0, status = 0, pos = 0, wr = 0;
        void *p1 = 0, *p2 = 0;
        fill(wave2, N2, 64, 512);

        r = (u32)DirectSoundCreate8(0, &ds, 0);
        check(r == 0 && ds, "DirectSoundCreate8");
        check((u32)ds_call(ds, IDS_SetCooperativeLevel, 0, 2, 0, 0) == 0, "SetCooperativeLevel(DSSCL_PRIORITY)");
        for (i = 0; i < 24; i++) desc[i] = 0;
        d[0] = 24; d[1] = DSBCAPS_CTRLVOLUME; d[2] = N2 * 2; d[3] = 0;
        *(const void **)(desc + 16) = &wf;
        r = (u32)ds_call(ds, IDS_CreateSoundBuffer, (u64)(u64)desc, (u64)&buf, 0, 0);
        check(r == 0 && buf, "CreateSoundBuffer 2048 frames mono 16-bit");
        if (!buf) { printf("e3 FAIL %d\n", bad); return 1; }

        r = (u32)ds_call7(buf, IDSB_Lock, 0, N2 * 2, (u64)&p1, (u64)&b1, (u64)&p2, (u64)&b2, 0);
        check(r == 0 && p1 && b1 == N2 * 2 && !p2 && !b2, "Lock hands over the whole buffer in one piece");
        if (p1) { for (i = 0; i < N2; i++) ((short *)p1)[i] = wave2[i]; }
        ds_call(buf, IDSB_Unlock, (u64)p1, b1, (u64)p2, b2);
        ds_call(buf, IDSB_SetVolume, 0, 0, 0, 0);            /* 0 dB: unity gain, so samples stay exact */
        r = (u32)ds_call(buf, IDSB_Play, 0, 0, DSBPLAY_LOOPING, 0);
        check(r == 0, "Play(DSBPLAY_LOOPING)");
        for (i = 0; i < 80 && !pos; i++) {                   /* the device pulls every few ms: wait for one cursor */
            ds_call(buf, IDSB_GetCurrentPosition, (u64)&pos, (u64)&wr, 0, 0);
            if (!pos) Sleep(5);
        }
        ds_call(buf, IDSB_GetStatus, (u64)&status, 0, 0, 0);
        printf("e3 DirectSound position %u/%u write %u status %u\n", pos, N2 * 2, wr, status);
        check(pos > 0 && pos < N2 * 2, "GetCurrentPosition moves while it plays");
        check((status & 1) != 0, "status says playing");
        check((status & 4) != 0, "status says looping");
        Sleep(250);                                          /* five laps of a 46 ms buffer */
        status = 0;
        ds_call(buf, IDSB_GetStatus, (u64)&status, 0, 0, 0);
        check((status & 1) != 0, "a looping buffer is still playing 250 ms later");
        ds_call(buf, IDSB_Stop, 0, 0, 0, 0);
        status = 0;
        ds_call(buf, IDSB_GetStatus, (u64)&status, 0, 0, 0);
        check((status & 1) == 0, "Stop clears DSBSTATUS_PLAYING");
        ds_call(buf, IDSB_Release, 0, 0, 0, 0);
        ds_call(ds, IDS_Release, 0, 0, 0, 0);
    }

    printf(bad ? "e3 FAIL %d checks\n" : "e3 ok\n", bad);
    return bad ? 1 : 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
