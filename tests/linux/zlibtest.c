/* Linux host: the same known-answer test the Mac runs (tests/w64/test.c) — zlib1.dll, rewritten, answers with
   its Windows code and the host's own zlib agrees on every length, including the 5552-byte adler32 block edge.
   The probe checks what a converted program needs at run time: gs holds this thread's Windows TEB, the thread
   variable and the TLS callbacks fire, and a Windows callback runs. */
#include "../../w64/w64.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <zlib.h>
extern const w64_mod zlib1_mod, probe_mod;
static int fails;
static void *need(const w64_mod *m, const char *n) { void *f = w64_export(m, n); if (!f) { printf("no export %s\n", n); exit(71); } return f; }
static void arm(const char *what, int ok, const char *fmt, uint64_t a, uint64_t b) { printf("%s  %s (", ok ? "ok  " : "FAIL", what); printf(fmt, a, b); puts(")"); fails += !ok; }
typedef struct { double x, y, z; int n; } big;
static WINAPI64 int (*tls_add)(int); static WINAPI64 uint64_t (*teb_self)(void);
static void *thr(void *p) { w64_thread_attach(); uint64_t *r = p; r[0] = teb_self() == (uint64_t)w64_teb(); r[1] = tls_add(1); return 0; }
int main(void) {
    setvbuf(stdout, 0, _IONBF, 0);
    w64_init();
    if (w64_load(&zlib1_mod) || w64_load(&probe_mod)) return 1;
#define F(m, n) need(&m, n)
    WINAPI64 unsigned (*crc)(unsigned, const void *, unsigned) = F(zlib1_mod, "crc32"), (*adl)(unsigned, const void *, unsigned) = F(zlib1_mod, "adler32");
    WINAPI64 int (*cmp)(void *, uint32_t *, const void *, uint32_t, int) = F(zlib1_mod, "compress2"); /* Windows long is 32-bit */
    WINAPI64 int (*unc)(void *, uint32_t *, const void *, uint32_t) = F(zlib1_mod, "uncompress");
    WINAPI64 const char *(*ver)(void) = F(zlib1_mod, "zlibVersion");
    printf("Windows zlib %s, Linux zlib %s\n", ver(), zlibVersion());
    uint32_t N = 1 << 22; uint8_t *buf = malloc(N + 8), *z = malloc(N * 2), *o = malloc(N + 8); srand(1234);
    for (uint32_t i = 0; i < N; i++) buf[i] = (i & 4096) ? rand() : "the quick brown fox "[i % 20];
    const uint32_t L[] = {0, 1, 3, 15, 16, 255, 5551, 5552, 5553, 65536, 1000003, 1 << 22}; int n = 0, d = 0, rn = 0, rd = 0;
    for (int i = 0; i < 12; i++) for (int off = 0; off < 4; off += 3) { n += 2; d += crc(0, buf + off, L[i]) != crc32(0, buf + off, L[i]); d += adl(1, buf + off, L[i]) != adler32(1, buf + off, L[i]); }
    arm("crc32 and adler32 equal Linux zlib", !d, "%llu compared, %llu differ", n, d);
    for (int lv = 1; lv <= 9; lv += 4) for (int i = 0; i < 12; i++) {
        uint32_t zl = N * 2, ol = N; uLongf ml = N; int r = cmp(z, &zl, buf, L[i], lv);
        rn++; int bad = r || uncompress(o, &ml, z, zl) || ml != L[i] || memcmp(o, buf, L[i]);          /* Windows -> Linux */
        uLongf z2 = N * 2; compress2(z, &z2, buf, L[i], lv); bad |= unc(o, &ol, z, (uint32_t)z2) || ol != L[i] || memcmp(o, buf, L[i]); rd += bad;   /* Linux -> Windows */
    }
    arm("compress both ways against Linux zlib", !rd, "%llu cases, %llu bad", rn, rd);
    unsigned c0 = crc(0, buf, 65536); buf[100] ^= 1; unsigned c1 = crc(0, buf, 65536);
    arm("control: one flipped byte changes the crc", c0 != c1, "%llx -> %llx", c0, c1);
    teb_self = F(probe_mod, "teb_self"); tls_add = F(probe_mod, "tls_add");
    WINAPI64 uint32_t (*tid)(void) = F(probe_mod, "teb_tid"); WINAPI64 uint64_t (*stk)(void) = F(probe_mod, "teb_stack"), (*regs)(void) = F(probe_mod, "gs_regs");
    WINAPI64 big (*mk)(double, float, int, uint64_t, double, int) = F(probe_mod, "make_big"); WINAPI64 double (*app)(WINAPI64 double (*)(double, int), int) = F(probe_mod, "apply");
    arm("gs:[30] is this thread's block", teb_self() == (uint64_t)w64_teb(), "%llx want %llx", teb_self(), (uint64_t)w64_teb());
    uint64_t t; pthread_threadid_np(0, &t); arm("gs:[48] thread id (32-bit read)", tid() == (uint32_t)t, "%llu want %llu", tid(), t);
    pthread_attr_t pa; void *sa; size_t ss; pthread_getattr_np(pthread_self(), &pa); pthread_attr_getstack(&pa, &sa, &ss); void *top = (char *)sa + ss;   /* glibc: lowest address, so the top is the end */
    arm("gs:[08] stack top", stk() == (uint64_t)top, "%llx want %llx", stk(), (uint64_t)top);
    arm("all 15 destination registers agree and the carry flag survives", regs() == 0, "%llx %llu", regs(), 0);
    int a1 = tls_add(1), a2 = tls_add(1); arm("thread variable starts at 1234 and counts", a1 == 1235 && a2 == 1236, "%llu, %llu", a1, a2);
    uint64_t r[2]; pthread_t p; pthread_create(&p, 0, thr, r); pthread_join(p, 0);
    arm("a second thread has its own block and its own thread variable", r[0] == 1 && r[1] == 1235, "%llu, %llu", r[0], r[1]);
    WINAPI64 uint32_t (*cbp)(void) = F(probe_mod, "cb_proc"), (*cbt)(void) = F(probe_mod, "cb_thread"), (*dmt)(void) = F(probe_mod, "dm_thread");
    WINAPI64 const char *(*dz)(void) = F(probe_mod, "dly_zver"); const char *dv = dz();
    arm("a delay-loaded import resolves (probe -> zlib1 zlibVersion)", dv && !strcmp(dv, ver()), "%llu %llu", (uint64_t)(dv && !strcmp(dv, "1.4")), 0);
    arm("TLS callback and DllMain fire on a new thread (DLL_THREAD_ATTACH)", cbp() >= 1 && cbt() >= 1 && dmt() >= 1, "%llu thread tls-cb, %llu thread DllMain", cbt(), dmt());
    big b = mk(1.5, 2.25f, 3, 1ull << 40, 4, -7); arm("mixed float/int arguments and a struct return", b.x == 6 && b.y == 5.25 && b.z == 1099511627776.0 && b.n == -7, "%llu %llu", (uint64_t)b.x, (uint64_t)b.z);
    WINAPI64 double (*cbc)(double, int) = F(probe_mod, "cb_calc");
    double want = 0; for (int i = 0; i < 9; i++) want += want * 0.5 + i; double got = app(cbc, 9); arm("Windows code calls back into Linux code", got == want, "%llu want %llu", (uint64_t)(got * 1000), (uint64_t)(want * 1000));
    printf("%d failed\n", fails); return fails;
}
