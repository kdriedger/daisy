/* What command-line and desktop tools ask for beyond games: OpenMP teams, locale names, pipes, registry answers, C library pieces. */
#ifndef __linux__
#include <malloc/malloc.h>
#endif
#include "w64.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <time.h>
#include <errno.h>
#include <unistd.h>
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/wait.h>
#ifndef __linux__
#include <sys/sysctl.h>
#include <mach/mach.h>
#endif
void *w64_native_fn(const char *, const char *); int w64_wide(const uint16_t *, char *, int); int w64_hpath(const char *, char *, int);
static void err(uint32_t e) { *(uint32_t *)(w64_teb() + 0x68) = e; }
#define K(n, r, ...) W64(KERNEL32, n, r, __VA_ARGS__)
#define C(n, r, ...) W64(msvcrt, n, r, __VA_ARGS__)
#define NO(d, n, code, val) W64(d, n, uint64_t, void) { err(code); return val; }
static int n2w(const char *s, uint16_t *o, int n) { int i = 0; for (; s[i] && i < n - 1; i++) o[i] = (uint8_t)s[i]; if (n) o[i] = 0; return i; }
/* ---- vcomp140: one team per parallel region, on Mac threads */
typedef struct team { int n; pthread_mutex_t m; pthread_cond_t c; int in; uint32_t gen; uint32_t dynseq, single; int64_t first, last, step, chunk, pos; uint64_t left; int dynin; } team;
static __thread team *t_team; static __thread int t_num; static __thread uint32_t t_dyn, t_single; static __thread int t_want; static int g_maxth;
static int ncpu(void) { int n = sysconf(_SC_NPROCESSORS_ONLN); return n < 1 ? 1 : n > 64 ? 64 : n; }
static int tn(void) { return t_team ? t_team->n : 1; }
typedef struct { team *t; int num, argc; void *fn; uint64_t a[32]; } fjob;
static void call(fjob *j) { team *o = t_team; int on = t_num; uint32_t od = t_dyn, os = t_single; t_team = j->t; t_num = j->num; t_dyn = t_single = 0; uint64_t *a = j->a;
#ifdef __aarch64__
    a64_call64((uint64_t)(uintptr_t)j->fn, 32, a);   /* all 32: past the eighth they are stack arguments, which a slot does not carry */
#else
    ((WINAPI64 void (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t))j->fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15], a[16], a[17], a[18], a[19], a[20], a[21], a[22], a[23], a[24], a[25], a[26], a[27], a[28], a[29], a[30], a[31]);
#endif
    t_team = o; t_num = on; t_dyn = od; t_single = os; }
static void *fth(void *p) { w64_thread_attach(); call(p); return 0; }
W64(vcomp140, _vcomp_fork, void, int go, int argc, void *fn, ...) { __builtin_ms_va_list ap; __builtin_ms_va_start(ap, fn); int n = !go || t_team ? 1 : t_want ? t_want : g_maxth ? g_maxth : ncpu(); if (n > 64) n = 64; t_want = 0; if (argc > 32) { fprintf(stderr, "w64: parallel region with %d arguments\n", argc); abort(); }
    team t = {.n = n}; pthread_mutex_init(&t.m, 0); pthread_cond_init(&t.c, 0); fjob *j = calloc(n, sizeof *j); for (int i = 0; i < argc; i++) j[0].a[i] = __builtin_va_arg(ap, uint64_t); __builtin_ms_va_end(ap); pthread_t th[64]; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 4 << 20);
    for (int i = 0; i < n; i++) { if (i) memcpy(j[i].a, j[0].a, sizeof j[0].a); j[i].t = &t; j[i].num = i; j[i].argc = argc; j[i].fn = fn; }
    for (int i = 1; i < n; i++) if (pthread_create(&th[i], &at, fth, &j[i])) { fprintf(stderr, "w64: parallel thread not created\n"); abort(); }
    call(&j[0]); for (int i = 1; i < n; i++) pthread_join(th[i], 0); free(j); pthread_mutex_destroy(&t.m); pthread_cond_destroy(&t.c); }
#define V(n, r, ...) W64(vcomp140, n, r, __VA_ARGS__)
V(_vcomp_barrier, void, void) { team *t = t_team; if (!t || t->n == 1) return; pthread_mutex_lock(&t->m); uint32_t g = t->gen; if (++t->in == t->n) { t->in = 0; t->gen++; pthread_cond_broadcast(&t->c); } else while (g == t->gen) pthread_cond_wait(&t->c, &t->m); pthread_mutex_unlock(&t->m); }
V(_vcomp_atomic_add_i4, void, int32_t *d, int32_t v) { __atomic_add_fetch(d, v, __ATOMIC_SEQ_CST); }
V(_vcomp_atomic_add_i8, void, int64_t *d, int64_t v) { __atomic_add_fetch(d, v, __ATOMIC_SEQ_CST); }
static pthread_mutex_t g_crit = PTHREAD_MUTEX_INITIALIZER;
V(_vcomp_enter_critsect, void, pthread_mutex_t **c) { pthread_mutex_lock(&g_crit); if (!*c) { *c = malloc(sizeof **c); pthread_mutex_init(*c, 0); } pthread_mutex_unlock(&g_crit); pthread_mutex_lock(*c); }
V(_vcomp_leave_critsect, void, pthread_mutex_t *c) { pthread_mutex_unlock(c); }
#define SIMPLE(nm, T, U) V(nm, void, T first, T last, T step, int inc, T *b, T *e) { int n = tn(), k = t_num; if (n == 1) { *b = first; *e = last; return; } if (step <= 0) { *b = 0; *e = -1; return; } U it; if (inc) it = 1 + (U)(last - first) / step; else { it = 1 + (U)(first - last) / step; step = -step; } U per = it / n, rem = it % n; if ((U)k < rem) per++; else if (per) first += (T)rem * step; else { *b = first; *e = first - step; return; } *b = first + (T)per * k * step; *e = *b + (T)(per - 1) * step; }
SIMPLE(_vcomp_for_static_simple_init, int32_t, uint32_t) SIMPLE(_vcomp_for_static_simple_init_i8, int64_t, uint64_t)
#define STATIC(nm, T, U) V(nm, void, T first, T last, T step, T chunk, U *loops, T *b, T *e, T *next, T *lastc) { int n = tn(), k = t_num; T nx = 0, lc = 0; if (chunk < 1) chunk = 1; if (n == 1 && chunk != 1) { *loops = 1; *b = first; *e = last; *next = 0; *lastc = first; return; } if (first == last) { *loops = !k; if (!k) { *b = first; *e = last; *next = 0; *lastc = first; } return; } if (step <= 0) { *loops = 0; return; } U it; if (first < last) it = 1 + (U)(last - first) / step; else { it = 1 + (U)(first - last) / step; step = -step; } U nc = (it + chunk - 1) / chunk, per = nc / n, rem = nc % n; *loops = per + ((U)k < rem); *b = first + k * chunk * step; *e = *b + (chunk - 1) * step; *next = chunk * n * step; *lastc = first + (T)(nc - 1) * chunk * step; }
STATIC(_vcomp_for_static_init, int32_t, uint32_t) STATIC(_vcomp_for_static_init_i8, int64_t, uint64_t)
V(_vcomp_for_static_end, void, void) {}
static __thread int64_t t_f, t_l, t_s, t_c; static __thread uint64_t t_it, t_done1; static __thread int t_inc;
static void dinit(uint32_t fl, int64_t f, int64_t l, int64_t s, int64_t c) { team *t = t_team; if (s <= 0) s = 1; int inc = !!(fl & 0x40); uint64_t it = inc ? (f > l ? 0 : 1 + (uint64_t)(l - f) / s) : (l > f ? 0 : 1 + (uint64_t)(f - l) / s); if (c < 1) c = 1; t_f = f; t_s = inc ? s : -s; t_it = it; t_l = l; t_c = (fl & 0xf) == 1 ? (int64_t)((it + tn() - 1) / tn()) : c; if (t_c < 1) t_c = 1; t_done1 = 0; t_dyn++;
    if (t && t->n > 1) { pthread_mutex_lock(&t->m); while (t->dynseq != t_dyn && t->dynin) pthread_cond_wait(&t->c, &t->m); if (t->dynseq != t_dyn) { t->dynseq = t_dyn; t->left = it; } t->dynin++; pthread_mutex_unlock(&t->m); } }
static int dnext(int64_t *b, int64_t *e) { team *t = t_team; uint64_t at, k; if (!t || t->n == 1) { if (t_done1 >= t_it) return 0; at = t_done1; k = t_it - at; t_done1 = t_it; } else { pthread_mutex_lock(&t->m); k = t->left < (uint64_t)t_c ? t->left : (uint64_t)t_c; at = t_it - t->left; t->left -= k; if (!k && !--t->dynin) pthread_cond_broadcast(&t->c); pthread_mutex_unlock(&t->m); if (!k) return 0; } *b = t_f + (int64_t)at * t_s; *e = at + k == t_it ? t_l : *b + (int64_t)(k - 1) * t_s; return 1; }
V(_vcomp_for_dynamic_init, void, uint32_t fl, int32_t f, int32_t l, int32_t s, int32_t c) { dinit(fl, f, l, s, c); }
V(_vcomp_for_dynamic_init_i8, void, uint32_t fl, int64_t f, int64_t l, int64_t s, int64_t c) { dinit(fl, f, l, s, c); }
V(_vcomp_for_dynamic_next, int, int32_t *b, int32_t *e) { int64_t x, y; if (!dnext(&x, &y)) return 0; *b = (int32_t)x; *e = (int32_t)y; return 1; }
V(_vcomp_for_dynamic_next_i8, int, int64_t *b, int64_t *e) { return dnext(b, e); }
V(_vcomp_single_begin, int, int fl) { team *t = t_team; t_single++; if (!t || t->n == 1) return 1; pthread_mutex_lock(&t->m); int r = (int32_t)(t_single - t->single) > 0; if (r) t->single = t_single; pthread_mutex_unlock(&t->m); return r; }
V(_vcomp_single_end, void, void) {}
V(_vcomp_reduction_r8, void, uint32_t fl, double *d, double v) { pthread_mutex_lock(&g_crit); switch ((fl >> 8) & 0xf) { case 1: *d += v; break; case 2: *d *= v; break; default: fprintf(stderr, "w64: reduction %x not handled\n", fl); abort(); } pthread_mutex_unlock(&g_crit); }
V(_vcomp_set_num_threads, void, int n) { if (n >= 1) t_want = n; }
V(omp_set_num_threads, void, int n) { if (n >= 1) g_maxth = n; }
V(omp_get_max_threads, int, void) { return g_maxth ? g_maxth : ncpu(); }
V(omp_get_num_threads, int, void) { return tn(); }
V(omp_get_num_procs, int, void) { return ncpu(); }
V(omp_get_thread_num, int, void) { return t_num; }
V(omp_in_parallel, int, void) { return tn() > 1; }
V(omp_set_nested, void, int n) {}
V(omp_set_dynamic, void, int n) {}
V(omp_init_lock, void, pthread_mutex_t **l) { *l = malloc(sizeof **l); pthread_mutex_init(*l, 0); }
V(omp_destroy_lock, void, pthread_mutex_t **l) { pthread_mutex_destroy(*l); free(*l); }
V(omp_set_lock, void, pthread_mutex_t **l) { pthread_mutex_lock(*l); }
V(omp_unset_lock, void, pthread_mutex_t **l) { pthread_mutex_unlock(*l); }
/* ---- kernel32 */
K(LocaleNameToLCID, uint32_t, const uint16_t *n, uint32_t f) { return 0x409; }
K(LCIDToLocaleName, int, uint32_t l, uint16_t *o, int n, uint32_t f) { if (!n) return 6; if (n < 6) { err(122); return 0; } n2w("en-US", o, n); return 6; }
K(ResolveLocaleName, int, const uint16_t *a, uint16_t *o, int n) { if (!n) return 6; n2w("en-US", o, n); return 6; }
K(GetSystemDefaultLocaleName, int, uint16_t *o, int n) { n2w("en-US", o, n); return 6; }
K(GetUserPreferredUILanguages, int, uint32_t f, uint32_t *c, uint16_t *o, uint32_t *n) { *c = 1; if (o && *n >= 7) { memset(o, 0, 14); n2w("en-US", o, 7); } *n = 7; return 1; }
K(CreatePipe, int, uint64_t *r, uint64_t *w, void *sa, uint32_t n) { int p[2]; if (pipe(p)) { err(8); return 0; } *r = p[0] + 0x100; *w = p[1] + 0x100; return 1; }
K(GetActiveProcessorCount, uint32_t, uint16_t g) { return ncpu(); }
K(SetThreadDescription, uint32_t, void *t, void *n) { return 0; }
K(AddDllDirectory, void *, void *p) { return (void *)1; }
K(RemoveDllDirectory, int, void *p) { return 1; }
K(SetDllDirectoryA, int, void *p) { return 1; }
K(GetErrorMode, uint32_t, void) { return 0; }
K(SetThreadErrorMode, int, uint32_t m, uint32_t *o) { if (o) *o = 0; return 1; }
K(GetPriorityClass, uint32_t, void *p) { return 0x20; }
K(GetThreadTimes, int, void *h, uint64_t *c, uint64_t *e, uint64_t *k, uint64_t *u) { uint64_t t = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) / 100; *c = *e = 0; *k = 0; *u = t; return 1; }
#ifdef __aarch64__
#include <time.h>
K(QueryThreadCycleTime, int, void *h, uint64_t *o) { *o = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); return 1; }
#else
K(QueryThreadCycleTime, int, void *h, uint64_t *o) { *o = __builtin_ia32_rdtsc(); return 1; }
#endif
#ifdef __linux__
/* /proc/self/status: resident pages now and at peak (VmRSS / VmPeak) */
static void meminfo(uint64_t *cur, uint64_t *peak) { FILE *f = fopen("/proc/self/status", "r"); if (!f) return; char b[200]; while (fgets(b, 200, f)) { if (!strncmp(b, "VmRSS:", 6)) *cur = atoll(b + 6) * 1024; if (!strncmp(b, "VmPeak:", 7)) *peak = atoll(b + 7) * 1024; } fclose(f); }
#else
static void meminfo(uint64_t *cur, uint64_t *peak) { struct mach_task_basic_info i; mach_msg_type_number_t c = MACH_TASK_BASIC_INFO_COUNT; task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (void *)&i, &c); *cur = i.resident_size; *peak = i.resident_size_max; }
#endif
K(K32GetProcessMemoryInfo, int, void *h, uint8_t *o, uint32_t n) { uint64_t cur = 0, peak = 0; meminfo(&cur, &peak); memset(o, 0, n); if (n < 72) return 0; *(uint32_t *)o = n; ((uint64_t *)o)[1] = peak; ((uint64_t *)o)[2] = cur; ((uint64_t *)o)[7] = cur; ((uint64_t *)o)[8] = peak; return 1; }
K(QueryFullProcessImageNameW, int, void *h, uint32_t f, uint16_t *o, uint32_t *n) { uint32_t k = ((WINAPI64 uint32_t (*)(void *, uint16_t *, uint32_t))w64_native_fn("KERNEL32.dll", "GetModuleFileNameW"))(0, o, *n); if (!k || k >= *n) { err(122); return 0; } *n = k; return 1; }
K(GetWindowsDirectoryA, uint32_t, char *o, uint32_t n) { if (n > 10) strcpy(o, "C:\\Windows"); return 10; }
K(GetLongPathNameW, uint32_t, const uint16_t *a, uint16_t *o, uint32_t n) { uint32_t k = 0; while (a[k]) k++; if (o && n > k) { memmove(o, a, k * 2 + 2); return k; } return k + 1; }
K(GetShortPathNameW, uint32_t, const uint16_t *a, uint16_t *o, uint32_t n) { return w_KERNEL32_GetLongPathNameW(a, o, n); }
K(GetLongPathNameA, uint32_t, const char *a, char *o, uint32_t n) { uint32_t k = (uint32_t)strlen(a); if (o && n > k) { memmove(o, a, k + 1); return k; } return k + 1; }
#include <fcntl.h>
K(GetTempFileNameW, uint32_t, const uint16_t *d, const uint16_t *pre, uint32_t u, uint16_t *o) { for (int tries = 0; tries < 64; tries++) { uint32_t v = u ? u & 0xffff : arc4random_uniform(0xffff) + 1; int k = 0; for (; d[k] && k < 240; k++) o[k] = d[k]; if (k && o[k - 1] != '\\') o[k++] = '\\'; for (int i = 0; i < 3 && pre && pre[i]; i++) o[k++] = pre[i]; char b[16]; snprintf(b, 16, "%X.tmp", v); n2w(b, o + k, 12); if (u) return v; char h[1024], q[1024]; if (!w64_wide(o, h, 1024) || !w64_hpath(h, q, 1024)) return 0; int f = open(q, O_CREAT | O_EXCL | O_NOFOLLOW | O_RDWR, 0600); if (f >= 0) { close(f); return v; } if (errno != EEXIST) { err(3); return 0; } } err(80); return 0; }
K(NeedCurrentDirectoryForExePathW, int, void *p) { return 1; }
K(GetNumaHighestNodeNumber, int, uint32_t *o) { *o = 0; return 1; }
K(GetVolumePathNameW, int, const uint16_t *p, uint16_t *o, uint32_t n) { n2w("C:\\", o, n); return 1; }
K(GetConsoleWindow, void *, void) { return 0; }
K(GetConsoleCursorInfo, int, void *h, uint32_t *o) { o[0] = 25; o[1] = 1; return 1; }
K(SetConsoleCursorInfo, int, void *h, void *o) { return 1; }
K(GetNumberOfConsoleInputEvents, int, void *h, uint32_t *n) { *n = 0; return 1; }
K(WaitForMultipleObjectsEx, uint32_t, uint32_t n, void *h, int all, uint32_t ms, int al) { return ((WINAPI64 uint32_t (*)(uint32_t, void *, int, uint32_t))w64_native_fn("KERNEL32.dll", "WaitForMultipleObjects"))(n, h, all, ms); }
/* the work-item pool: a queue and up to 2 x the processors (WT_EXECUTELONGFUNCTION, 0x10, may add one more each)
   worker threads that stay for the next item, as Windows' pool does. A thread per item made a program queueing
   thousands of small items start thousands of threads. */
typedef struct qwi { void *f, *a; struct qwi *next; } qwi;
static qwi *g_qh, *g_qt; static int g_qthreads, g_qidle; static pthread_mutex_t g_qm = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t g_qc = PTHREAD_COND_INITIALIZER;
static void *qrun(void *p) { (void)p; w64_thread_attach(); pthread_mutex_lock(&g_qm);
    for (;;) { while (!g_qh) { g_qidle++; pthread_cond_wait(&g_qc, &g_qm); g_qidle--; }
        qwi *q = g_qh; g_qh = q->next; if (!g_qh) g_qt = 0; pthread_mutex_unlock(&g_qm);
        ((WINAPI64 uint32_t (*)(void *))A64_FN(q->f))(q->a); free(q); pthread_mutex_lock(&g_qm); } }
K(QueueUserWorkItem, int, void *f, void *a, uint32_t fl) { qwi *q = calloc(1, sizeof *q); if (!q) { err(8); return 0; } q->f = f; q->a = a;
    static int cap; if (!cap) { long n = sysconf(_SC_NPROCESSORS_ONLN); cap = n > 0 ? (int)n * 2 : 8; }
    pthread_mutex_lock(&g_qm); if (g_qt) g_qt->next = q; else g_qh = q; g_qt = q;
    int need = !g_qidle && (g_qthreads < cap || (fl & 0x10)); if (need) g_qthreads++; pthread_cond_signal(&g_qc); pthread_mutex_unlock(&g_qm);
    if (need) { pthread_t t; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED); int e = pthread_create(&t, &at, qrun, 0); pthread_attr_destroy(&at);
        if (e) { pthread_mutex_lock(&g_qm); g_qthreads--; int none = !g_qthreads; pthread_mutex_unlock(&g_qm); if (none) { err(8); return 0; } } }
    return 1; }
K(HeapQueryInformation, int, void *h, int c, uint32_t *o, uint64_t n, uint64_t *r) { if (o && n >= 4) *o = 2; if (r) *r = 4; return 1; }
K(RtlCaptureStackBackTrace, uint16_t, uint32_t s, uint32_t n, void **o, uint32_t *h) { return 0; }
K(GetComputerNameA, int, char *o, uint32_t *n) { if (*n < 4) { *n = 4; err(111); return 0; } strcpy(o, "MAC"); *n = 3; return 1; }
NO(KERNEL32, GetLogicalProcessorInformationEx, 50, 0) NO(KERNEL32, PeekConsoleInputW, 6, 0) NO(KERNEL32, PeekConsoleInputA, 6, 0) NO(KERNEL32, ReadConsoleInputW, 6, 0) NO(KERNEL32, ReadConsoleInputA, 6, 0) NO(KERNEL32, GetConsoleTitleW, 6, 0)  NO(KERNEL32, CancelSynchronousIo, 1168, 0)   NO(KERNEL32, GetNamedPipeHandleStateW, 6, 0) NO(KERNEL32, Module32FirstW, 18, 0) NO(KERNEL32, Module32NextW, 18, 0) NO(KERNEL32, FindFirstVolumeW, 18, ~0ull) NO(KERNEL32, Wow64DisableWow64FsRedirection, 1, 0) NO(KERNEL32, Wow64RevertWow64FsRedirection, 1, 0)
/* registry: empty. Keys cannot be made or found. */
NO(advapi32, RegCreateKeyW, 0, 5) NO(advapi32, RegDeleteKeyW, 0, 2) NO(advapi32, RegDeleteKeyExW, 0, 2) NO(advapi32, RegDeleteValueW, 0, 2) NO(advapi32, RegEnumKeyA, 0, 259) NO(advapi32, RegEnumKeyExA, 0, 259) NO(advapi32, RegEnumKeyExW, 0, 259) NO(advapi32, RegEnumValueA, 0, 259) NO(advapi32, RegEnumValueW, 0, 259) NO(advapi32, RegFlushKey, 0, 0) NO(advapi32, RegGetValueW, 0, 2) NO(advapi32, RegQueryInfoKeyW, 0, 2) NO(advapi32, RegNotifyChangeKeyValue, 0, 2) NO(advapi32, RegConnectRegistryW, 0, 53)
NO(advapi32, EventRegister, 0, 0) NO(advapi32, EventUnregister, 0, 0) NO(advapi32, EventWriteTransfer, 0, 0) NO(advapi32, EventSetInformation, 0, 0) NO(advapi32, RegisterEventSourceW, 5, 0) NO(advapi32, RegisterEventSourceA, 5, 0) NO(advapi32, GetTokenInformation, 5, 0) NO(advapi32, AllocateAndInitializeSid, 5, 0) NO(advapi32, LookupAccountSidW, 1332, 0)
W64(advapi32, CryptAcquireContextW, int, void **h, void *a, void *b, uint32_t t, uint32_t f) { *h = (void *)1; return 1; }
W64(advapi32, CryptAcquireContextA, int, void **h, const char *c, const char *p, uint32_t t, uint32_t f) { *h = (void *)1; return 1; }
W64(advapi32, CryptGenRandom, int, void *h, uint32_t n, void *p) { arc4random_buf(p, n); return 1; }
W64(advapi32, CryptReleaseContext, int, void *h, uint32_t f) { return 1; }
NO(avicap32, capGetDriverDescriptionA, 0, 0) NO(shlwapi, SHLoadIndirectString, 0, 0x80004005) NO(dwrite, DWriteCreateFactory, 0, 0x80004005) NO(d2d1, D2D1CreateFactory, 0, 0x80004005)
NO(crypt32, CertOpenSystemStoreW, 2, 0) NO(crypt32, CertOpenStore, 2, 0) NO(crypt32, CertEnumCertificatesInStore, 2, 0) NO(crypt32, CertCloseStore, 0, 1)

W64(ole32, CoTaskMemAlloc, void *, uint64_t n) { return malloc(n); }
W64(ole32, CoTaskMemFree, void, void *p) { free(p); }
/* COM/OLE initialisation: per-thread, refcounted, as on Windows - the first call on a thread
 * answers S_OK and later ones S_FALSE, and the uninit pair only takes effect on the last.  There
 * is no apartment or message filter to set up here (nothing in this runtime marshals between
 * threads), so the count is the whole state; a non-NULL reserved argument is E_INVALIDARG, which
 * is how Windows rejects the pointer these functions never took. */
static __thread int t_ole, t_co;
W64(ole32, OleInitialize, uint32_t, void *reserved) { if (reserved) return 0x80070057u; int was = t_ole; t_ole++; return was ? 1u : 0u; }
W64(ole32, OleUninitialize, void, void) { if (t_ole > 0) t_ole--; }
W64(ole32, CoInitialize, uint32_t, void *reserved) { if (reserved) return 0x80070057u; int was = t_co; t_co++; return was ? 1u : 0u; }
W64(ole32, CoInitializeEx, uint32_t, void *reserved, uint32_t model) { if (reserved) return 0x80070057u;
    /* COINIT_MULTITHREADED (0) and APARTMENTTHREADED (2) are both just "the thread is initialised"
     * here; a model that is neither, or both at once, is RPC_E_CHANGED_MODE on Windows. */
    if (model & ~3u) return 0x80010106u; int was = t_co; t_co++; return was ? 1u : 0u; }
W64(ole32, CoUninitialize, void, void) { if (t_co > 0) t_co--; }
/* Drag and drop needs a real OLE target and an OS that delivers drops to it.  This layer has
 * neither, so the registration fails with E_NOTIMPL rather than pretending to have taken the
 * target: 7zFM's panel checks the result and carries on without dropping.  An HWND that is not a
 * window is the one error Windows reports differently (DRAGDROP_E_INVALIDHWND), and it is the
 * error a caller can actually fix, so it is still told apart from "not implemented here". */
W64(ole32, RegisterDragDrop, uint32_t, void *hwnd, void *target) {
    int iswin = ((WINAPI64 int (*)(void *))w64_native_fn("USER32.dll", "IsWindow"))(hwnd);
    if (!iswin || !target) return 0x80040102u;                 /* DRAGDROP_E_INVALIDHWND */
    return 0x80004001u;                                        /* E_NOTIMPL */
}
W64(ole32, RevokeDragDrop, uint32_t, void *hwnd) {
    int iswin = ((WINAPI64 int (*)(void *))w64_native_fn("USER32.dll", "IsWindow"))(hwnd);
    return iswin ? 0x80004001u : 0x80040102u;
}
/* Process information: the NT query behind GetCurrentProcess()-shaped questions.  ntdll.dll is
 * mapped onto KERNEL32 by the loader, so this is published under KERNEL32 and reaches an
 * ntdll!NtQueryInformationProcess import.  Only the classes something here actually asks for are
 * answered; anything else is STATUS_INVALID_INFO_CLASS, never a zero-filled buffer that would read
 * as a real answer.  comctl32 asks ProcessWx86Information (19) to find out whether it is running
 * under WOW64, and 0 - a native 64-bit process - is the truth on this host. */
K(NtQueryInformationProcess, uint32_t, void *h, uint32_t cls, void *buf, uint32_t len, uint32_t *ret) {
    int cur = (intptr_t)h == -1;
    uint32_t need = cls == 0 ? 48 : cls == 7 ? 8 : cls == 19 ? 4 : cls == 26 ? 8 : 0;
    if (!need) return 0xc0000003u;                              /* STATUS_INVALID_INFO_CLASS */
    if (!buf) { if (ret) *ret = need; return 0xc0000004u; }     /* STATUS_INFO_LENGTH_MISMATCH */
    if (len < need) { if (ret) *ret = need; return 0xc0000004u; }
    memset(buf, 0, need);
    if (cls == 0) {                                            /* ProcessBasicInformation */
        *(void **)((uint8_t *)buf + 8) = w64_teb() + 0x60;     /* PebBaseAddress: the TEB's PEB pointer */
        *(uint64_t *)((uint8_t *)buf + 24) = (uint64_t)getpid();  /* UniqueProcessId */
    } else if (cls == 7) {                                      /* ProcessDebugPort: not debugged */
        *(uint64_t *)buf = 0;
    }
    if (ret) *ret = need;
    (void)cur; return 0;                                       /* the pseudo-handle and a real one are one process */
}
/* There is no token or privilege subsystem on this host (GetTokenInformation above already says
 * ERROR_ACCESS_DENIED), so no token handle is invented: the call fails the way Windows fails it
 * for a process the caller may not open.  7zFM asks for SeLockMemoryPrivilege to use large pages
 * and falls back to an ordinary allocation when it is refused. */
W64(advapi32, OpenProcessToken, int, void *proc, uint32_t access, void **tok) {
    if (tok) *tok = 0;
    err(5);                                                    /* ERROR_ACCESS_DENIED */
    return 0;
}
W64(rpcrt4, UuidCreate, uint32_t, uint8_t *u) { arc4random_buf(u, 16); u[7] = (u[7] & 15) | 0x40; u[8] = (u[8] & 63) | 0x80; return 0; }
W64(psapi, GetModuleFileNameExW, uint32_t, void *p, void *m, uint16_t *o, uint32_t n) { return ((WINAPI64 uint32_t (*)(void *, uint16_t *, uint32_t))w64_native_fn("KERNEL32.dll", "GetModuleFileNameW"))(m, o, n); }
W64(shlwapi, PathRemoveFileSpecW, int, uint16_t *p) { int l = -1, i = 0; for (; p[i]; i++) if (p[i] == '\\' || p[i] == '/') l = i; if (l < 0) return 0; p[l] = 0; return 1; }
/* ---- C library */
C(__fpe_flt_rounds, int, void) { return 1; }
C(asinhf, float, float x) { return asinhf(x); }
C(tanhf, float, float x) { return tanhf(x); }
C(erff, float, float x) { return erff(x); }
C(log1pf, float, float x) { return log1pf(x); }
C(llrint, int64_t, double x) { return llrint(x); }
C(llroundf, int64_t, float x) { return llroundf(x); }
C(strtoumax, uint64_t, const char *s, char **e, int b) { return strtoull(s, e, b); }
C(btowc, uint16_t, int c) { return c >= 0 && c < 128 ? c : 0xffff; }
C(wctob, int, uint16_t c) { return c < 128 ? c : -1; }
const char *w64_pgetenv(const char *); char **w64_penv(void); void w64_penv_changed(void);
C(_putenv_s, int, const char *n, const char *v) { int r = *v ? setenv(n, v, 1) : unsetenv(n); w64_penv_changed(); return r; }
C(_wputenv_s, int, const uint16_t *n, const uint16_t *v) { char a[512], b[4096]; if (!w64_wide(n, a, 512) || !w64_wide(v, b, 4096)) return 22; int r = *b ? setenv(a, b, 1) : unsetenv(a); w64_penv_changed(); return r; }
C(_set_thread_local_invalid_parameter_handler, void *, void *h) { static __thread void *o; void *p = o; o = h; return p; }
C(_create_locale, void *, int c, const char *l) { return (void *)1; }
C(_free_locale, void, void *l) {}
C(_aligned_realloc, void *, void *p, uint64_t n, uint64_t a) { WINAPI64 void *(*am)(uint64_t, uint64_t) = w64_native_fn("msvcrt.dll", "_aligned_malloc"); WINAPI64 void (*af)(void *) = w64_native_fn("msvcrt.dll", "_aligned_free"); if (!n) { af(p); return 0; } void *q = am(n, a); if (p && q) { uint64_t k = malloc_size(p); if (!k) { fprintf(stderr, "w64: _aligned_realloc size unknown\n"); abort(); } memcpy(q, p, k < n ? k : n); af(p); } return q; }
C(_pipe, int, int *f, uint32_t n, int m) { return pipe(f); }
C(_wcreat, int, const uint16_t *p, int m) { WINAPI64 int (*o)(const uint16_t *, int, int) = w64_native_fn("msvcrt.dll", "_wopen"); return o(p, 0x301, m); }
C(_ftime64_s, int, uint8_t *o) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); memset(o, 0, 16); int64_t s = t.tv_sec; memcpy(o, &s, 8); uint16_t ms = t.tv_nsec / 1000000; memcpy(o + 8, &ms, 2); return 0; }
C(_ctime64, char *, const int64_t *t) { time_t x = *t; return ctime(&x); }
C(asctime, char *, const struct tm *t) { return asctime(t); }
C(_heapmin, int, void) { return 0; }
C(_locking, int, int f, int m, int n) { return 0; }
C(wcstoll, int64_t, const uint16_t *s, uint16_t **e, int b) { char t[128]; int i = 0; for (; s[i] && i < 127 && s[i] < 128; i++) t[i] = (char)s[i]; t[i] = 0; char *q; int64_t v = strtoll(t, &q, b); if (e) *e = (uint16_t *)s + (q - t); return v; }
C(wcstoull, uint64_t, const uint16_t *s, uint16_t **e, int b) { char t[128]; int i = 0; for (; s[i] && i < 127 && s[i] < 128; i++) t[i] = (char)s[i]; t[i] = 0; char *q; uint64_t v = strtoull(t, &q, b); if (e) *e = (uint16_t *)s + (q - t); return v; }
C(wcstok_s, uint16_t *, uint16_t *s, const uint16_t *d, uint16_t **c) { if (!s) s = *c; if (!s) return 0; for (; *s; s++) { const uint16_t *q = d; while (*q && *q != *s) q++; if (!*q) break; } if (!*s) { *c = s; return 0; } uint16_t *r = s; for (; *s; s++) { const uint16_t *q = d; while (*q && *q != *s) q++; if (*q) { *s++ = 0; break; } } *c = s; return r; }
K(GetSystemTimeAdjustment, int, uint32_t *a, uint32_t *i, int *d) { *a = *i = 156250; *d = 1; return 1; }
K(PathCchSkipRoot, uint32_t, const uint16_t *p, const uint16_t **e) { if (p[0] && p[1] == ':') { *e = p + 2 + (p[2] == '\\'); return 0; } if (p[0] == '\\' && p[1] != '\\') { *e = p + 1; return 0; } return 0x80070057u; }
K(PathCchCombineEx, uint32_t, uint16_t *o, uint64_t n, const uint16_t *a, const uint16_t *b, uint32_t f) { uint16_t t[2048]; int k = 0; uint32_t la = 0, lb = 0; while (a && a[la]) la++; while (b && b[lb]) lb++; if (la > 990 || lb > 1030) return 0x800700ceu; int abs = b && b[0] && (b[1] == ':' || b[0] == '\\'); if (a && !abs) for (; a[k] && k < 1000; k++) t[k] = a[k]; if (k && b && b[0] && t[k - 1] != '\\') t[k++] = '\\'; for (int i = 0; b && b[i] && k < 2040; i++) t[k++] = b[i]; t[k] = 0;
    int w = 0, base = t[0] && t[1] == ':' ? 3 : 1; uint16_t q[2048]; for (int i = 0; i <= k;) { int j = i; while (j < k && t[j] != '\\' && t[j] != '/') j++; int l = j - i; if (l == 1 && t[i] == '.') { } else if (l == 2 && t[i] == '.' && t[i + 1] == '.') { if (w > base) { w--; while (w > base && q[w - 1] != '\\') w--; } } else { memcpy(q + w, t + i, l * 2); w += l; if (j < k) q[w++] = '\\'; } i = j + 1; } q[w] = 0; if ((uint64_t)w >= n) return 0x8007007au; memcpy(o, q, w * 2 + 2); return 0; }
/* ---- bcrypt on CommonCrypto: random, MD5, SHA and HMAC */
#ifdef __APPLE__
#include <CommonCrypto/CommonCrypto.h>
#else
/* the same calls answered by libcrypto on Linux (the test build links -lcrypto): identical digest results,
   just another library. HMAC holds a libcrypto context behind the pointer. */
#include <openssl/md5.h>
#include <openssl/sha.h>
#include <openssl/hmac.h>
typedef HMAC_CTX *CCHmacContext;
typedef enum { kCCHmacAlgMD5, kCCHmacAlgSHA1, kCCHmacAlgSHA256, kCCHmacAlgSHA384, kCCHmacAlgSHA512 } CCHmacAlgorithm;
#define CC_MD5_CTX MD5_CTX
#define CC_SHA1_CTX SHA_CTX
#define CC_SHA256_CTX SHA256_CTX
#define CC_SHA512_CTX SHA512_CTX          /* CC_SHA384_* sits on SHA-512 state on the Mac too */
#define CC_MD5_Init(c) MD5_Init(c)
#define CC_MD5_Update(c, d, n) MD5_Update(c, d, n)
#define CC_MD5_Final(o, c) MD5_Final(o, c)
#define CC_SHA1_Init SHA1_Init
#define CC_SHA1_Update SHA1_Update
#define CC_SHA1_Final SHA1_Final
#define CC_SHA256_Init SHA256_Init
#define CC_SHA256_Update SHA256_Update
#define CC_SHA256_Final SHA256_Final
#define CC_SHA384_Init SHA384_Init
#define CC_SHA384_Update SHA384_Update
#define CC_SHA384_Final SHA384_Final
#define CC_SHA512_Init SHA512_Init
#define CC_SHA512_Update SHA512_Update
#define CC_SHA512_Final SHA512_Final
static const EVP_MD *hmac_md(CCHmacAlgorithm a) { switch (a) { case kCCHmacAlgMD5: return EVP_md5(); case kCCHmacAlgSHA1: return EVP_sha1(); case kCCHmacAlgSHA256: return EVP_sha256(); case kCCHmacAlgSHA384: return EVP_sha384(); default: return EVP_sha512(); } }
static void CCHmacInit(CCHmacContext *c, CCHmacAlgorithm a, const void *k, size_t n) { *c = HMAC_CTX_new(); HMAC_Init_ex(*c, k, (int)n, hmac_md(a), 0); }
static void CCHmacUpdate(CCHmacContext *c, const void *d, size_t n) { HMAC_Update(*c, d, n); }
static void CCHmacFinal(CCHmacContext *c, void *o) { unsigned n = 0; HMAC_Final(*c, o, &n); }
#endif
typedef struct { int tag, alg, hmac, len; CCHmacContext h; union { CC_MD5_CTX m; CC_SHA1_CTX s1; CC_SHA256_CTX s2; CC_SHA512_CTX s5; } u; } bch;
static const struct { const char *n; int len; CCHmacAlgorithm a; } g_alg[] = {{"RNG", 0, 0}, {"MD5", 16, kCCHmacAlgMD5}, {"SHA1", 20, kCCHmacAlgSHA1}, {"SHA256", 32, kCCHmacAlgSHA256}, {"SHA384", 48, kCCHmacAlgSHA384}, {"SHA512", 64, kCCHmacAlgSHA512}};
#define B(n, ...) W64(bcrypt, n, uint32_t, __VA_ARGS__)
/* proxy settings: a direct connection, filled in as Windows does. Qt frees the strings of WINHTTP_PROXY_INFO even
   when the call fails, so a refusal left it freeing stack garbage (Flameshot aborted in GlobalFree). */
W64(winhttp, WinHttpGetDefaultProxyConfiguration, int, uint8_t *p) { if (!p) { err(87); return 0; } memset(p, 0, 24); *(uint32_t *)p = 1; return 1; }   /* NO_PROXY */
W64(winhttp, WinHttpGetIEProxyConfigForCurrentUser, int, uint8_t *p) { if (!p) { err(87); return 0; } memset(p, 0, 32); return 1; }
B(BCryptOpenAlgorithmProvider, bch **h, const uint16_t *id, void *im, uint32_t fl) { char b[32]; *h = 0; if (!w64_wide(id, b, 32)) return 0xc000000du; for (int i = 0; i < 6; i++) if (!strcmp(b, g_alg[i].n)) { bch *x = calloc(1, sizeof *x); x->tag = 1; x->alg = i; x->hmac = (fl & 8) != 0; x->len = g_alg[i].len; *h = x; return 0; } return 0xc0000225u; }
B(BCryptCloseAlgorithmProvider, bch *h, uint32_t f) { free(h); return 0; }
/* no Schannel cipher-suite list: Qt's TLS backend asks for one at start-up and used the unfilled pointer when the
   generic missing-function answer said success */
B(BCryptEnumContextFunctions, uint32_t t, const uint16_t *c, uint32_t i, uint32_t *n, void **b) { if (n) *n = 0; if (b) *b = 0; return 0xc0000225u; }   /* STATUS_NOT_FOUND */
W64(bcrypt, BCryptFreeBuffer, void, void *p) { free(p); }
B(BCryptGetProperty, bch *h, const uint16_t *p, uint32_t *o, uint32_t n, uint32_t *r, uint32_t f) { char b[32]; if (!w64_wide(p, b, 32) || n < 4) return 0xc0000023u; if (!strcmp(b, "HashDigestLength")) *o = h->len; else if (!strcmp(b, "ObjectLength")) *o = sizeof(bch); else return 0xc00000bbu; *r = 4; return 0; }
B(BCryptCreateHash, bch *a, bch **h, void *ob, uint32_t on, void *k, uint32_t kn, uint32_t f) { bch *x = calloc(1, sizeof *x); x->alg = a->alg; x->len = a->len; x->hmac = a->hmac; if (!x->len) { free(x); return 0xc00000bbu; } if (x->hmac) CCHmacInit(&x->h, g_alg[x->alg].a, k, kn); else switch (x->alg) { case 1: CC_MD5_Init(&x->u.m); break; case 2: CC_SHA1_Init(&x->u.s1); break; case 3: CC_SHA256_Init(&x->u.s2); break; case 4: CC_SHA384_Init(&x->u.s5); break; case 5: CC_SHA512_Init(&x->u.s5); } *h = x; return 0; }
B(BCryptHashData, bch *x, void *p, uint32_t n, uint32_t f) { if (x->hmac) CCHmacUpdate(&x->h, p, n); else switch (x->alg) { case 1: CC_MD5_Update(&x->u.m, p, n); break; case 2: CC_SHA1_Update(&x->u.s1, p, n); break; case 3: CC_SHA256_Update(&x->u.s2, p, n); break; case 4: CC_SHA384_Update(&x->u.s5, p, n); break; case 5: CC_SHA512_Update(&x->u.s5, p, n); } return 0; }
B(BCryptFinishHash, bch *x, uint8_t *o, uint32_t n, uint32_t f) { if (n < (uint32_t)x->len) return 0xc0000023u; if (x->hmac) CCHmacFinal(&x->h, o); else switch (x->alg) { case 1: CC_MD5_Final(o, &x->u.m); break; case 2: CC_SHA1_Final(o, &x->u.s1); break; case 3: CC_SHA256_Final(o, &x->u.s2); break; case 4: CC_SHA384_Final(o, &x->u.s5); break; case 5: CC_SHA512_Final(o, &x->u.s5); } return 0; }
B(BCryptDestroyHash, bch *x) { free(x); return 0; }
B(BCryptSetProperty, void *h, void *p, void *v, uint32_t n, uint32_t f) { return 0xc00000bbu; }
/* ---- desktop pieces: no theme engine, no printers, no sessions */
NO(uxtheme, IsThemeActive, 0, 0) NO(uxtheme, OpenThemeData, 0, 0) NO(uxtheme, SetWindowTheme, 0, 0) NO(uxtheme, SetWindowThemeAttribute, 0, 0) NO(uxtheme, GetThemeSysFont, 0, 0x80004005) NO(uxtheme, GetThemeColor, 0, 0x80004005) NO(uxtheme, IsAppThemed, 0, 0)
NO(dwmapi, DwmDefWindowProc, 0, 0) NO(dwmapi, DwmEnableBlurBehindWindow, 0, 0x80004005) NO(dwmapi, DwmExtendFrameIntoClientArea, 0, 0x80004005) NO(dwmapi, DwmGetWindowAttribute, 0, 0x80004005) NO(dwmapi, DwmSetWindowAttribute, 0, 0x80004005)
/* composition reads as off, as on the 32-bit layer: a program that sees it on removes the Windows caption and draws
   its own title bar in the client area (WinMerge 64 drew a second title row under the Mac one) */
W64(dwmapi, DwmIsCompositionEnabled, uint32_t, int *o) { if (o) *o = 0; return 0; }
NO(advapi32, DuplicateToken, 5, 0) NO(advapi32, GetNamedSecurityInfoW, 0, 5) NO(advapi32, GetEffectiveRightsFromAclW, 0, 5) NO(advapi32, BuildTrusteeWithSidW, 0, 0) NO(advapi32, AccessCheck, 5, 0) NO(advapi32, FreeSid, 0, 0) NO(advapi32, GetLengthSid, 0, 0)
NO(imm32, ImmAssociateContextEx, 0, 1) NO(imm32, ImmGetDefaultIMEWnd, 0, 0) NO(imm32, ImmGetOpenStatus, 0, 0) NO(imm32, ImmGetVirtualKey, 0, 0)
NO(ole32, OleSetClipboard, 0, 0) NO(ole32, OleGetClipboard, 0, 0x80004005) NO(ole32, OleFlushClipboard, 0, 0) NO(ole32, OleIsCurrentClipboard, 0, 1) NO(ole32, ReleaseStgMedium, 0, 0) NO(ole32, CoLockObjectExternal, 0, 0)
W64(ole32, CoCreateGuid, uint32_t, uint8_t *u) { arc4random_buf(u, 16); u[7] = (u[7] & 15) | 0x40; u[8] = (u[8] & 63) | 0x80; return 0; }
/* CoCreateInstance activates a class object out of the COM registry.  This runtime has no COM
 * server registry and no class objects to hand out, so the honest answer is REGDB_E_CLASSNOTREG
 * with the out pointer cleared - never S_OK and a NULL interface, which is what the missing-import
 * stub used to return and which a caller may dereference.  7-zip.dll asks for a shell-integration
 * object here; 7zFM's own archive browsing does not depend on it. */
W64(ole32, CoCreateInstance, uint32_t, const uint8_t *clsid, void *outer, uint32_t ctx, const uint8_t *iid, void **out) {
    (void)clsid; (void)outer; (void)ctx; (void)iid;
    if (out) *out = 0;
    return 0x80040154u;                                        /* REGDB_E_CLASSNOTREG */
}
W64(ole32, StringFromGUID2, int, const uint8_t *g, uint16_t *o, int n) { char b[48]; uint32_t a; uint16_t c, d; memcpy(&a, g, 4); memcpy(&c, g + 4, 2); memcpy(&d, g + 6, 2); int k = snprintf(b, 48, "{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", a, c, d, g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]); if (n < k + 1) return 0; n2w(b, o, n); return k + 1; }
/* ---- shell icons
 * SHGetFileInfoW is how a file manager gets the system image list and the per-file icon index.
 * There is no Windows shell here, so the list is SYNTHESIZED: four small icons drawn by this code
 * (folder, file, archive, drive), never copied from Windows.  What is faithful is the contract -
 * a real HIMAGELIST, a real index into it, and SHGFI_ICON handing back a real icon for that index.
 * The list is built once, lazily, in the size asked for (SHGFI_LARGEICON 0 vs SHGFI_SMALLICON 1).
 *
 * The icons are drawn as flat shapes with a few shades each, which is enough for a file manager to
 * show something distinguishable and for a test to assert exact pixels: a folder is a tan body
 * with a darker tab, a file is a white page with grey lines, an archive is a stack of bands, and a
 * drive is a grey box with a dark slot. */
#define SYSICON_FOLDER 0
#define SYSICON_FILE 1
#define SYSICON_ARCHIVE 2
#define SYSICON_DRIVE 3
static void *g_sysil[2];                            /* [0] large (32), [1] small (16) */
static void *g_sysicon[2][4];                       /* the same four icons as individual handles */
/* One icon's pixels: size x size, 0x00RRGGBB, transparent outside the shape. */
static void sysicon_pixels(int kind, int sz, uint32_t *px) {
    for (int i = 0; i < sz * sz; i++) px[i] = 0xffffffff;
    int b = sz / 16 ? sz / 16 : 1;                   /* a border that scales with the size */
    int tab = sz * 5 / 16;
    uint32_t body = 0xffd6a15c, edge = 0xff8a5a1c, paper = 0xffffffff, ink = 0xff5a5a5a;
    uint32_t band = 0xff3c78d8, band2 = 0xff9ec3f0, metal = 0xffb4b4b4, slot = 0xff303030;
    for (int y = 0; y < sz; y++) for (int x = 0; x < sz; x++) {
        uint32_t c = 0xffffffff; int on = 0;
        switch (kind) {
        case SYSICON_FOLDER:
            if (y >= b && y < tab && x >= b && x < sz / 2) { c = edge; on = 1; }
            else if (y >= tab && y < sz - b && x >= b && x < sz - b) { c = (y == tab || x == b || x == sz - b - 1 || y == sz - b - 1) ? edge : body; on = 1; }
            break;
        case SYSICON_FILE:
            if (y >= b && y < sz - b && x >= sz / 4 && x < sz - sz / 4) {
                c = paper; on = 1;
                if (x == sz / 4 || x == sz - sz / 4 - 1 || y == b) c = ink;
                else if (y > sz / 3 && y < sz - b - 1 && (y % (b + 1)) == 0 && x > sz / 4 + b && x < sz - sz / 4 - b) c = ink;
            }
            break;
        case SYSICON_ARCHIVE:
            if (y >= b && y < sz - b && x >= b && x < sz - b) {
                int row = (y - b) / (sz / 8 ? sz / 8 : 1);
                c = (row & 1) ? band2 : band; on = 1;
                if (x == b || x == sz - b - 1 || y == b || y == sz - b - 1) c = band;
            }
            break;
        case SYSICON_DRIVE:
            if (y >= sz / 3 && y < sz - sz / 3 && x >= b && x < sz - b) {
                c = (y < sz / 3 + b || y >= sz - sz / 3 - b || x == b || x == sz - b - 1) ? slot : metal; on = 1;
                if (y >= sz / 2 - b && y < sz / 2 + b && x > b + b && x < sz - b - b) c = slot;
            }
            break;
        }
        px[y * sz + x] = on ? c : 0xffffffff;
    }
}
/* Builds (or returns) the system image list of the requested size.  It is a real comctl32 image
 * list, made with ImageList_Create + ImageList_AddMasked, so a program can draw from it. */
static void *sys_imagelist(int small) {
    int k = small ? 1 : 0, sz = small ? 16 : 32;
    if (g_sysil[k]) return g_sysil[k];
    /* every w64 export is ms_abi (WINAPI64), so a function pointer into the table must be too:
     * called as SysV the arguments land in the wrong registers and the callee reads garbage */
    void *(WINAPI64 *ilc)(int, int, uint32_t, int, int) = w64_native_fn("COMCTL32.dll", "ImageList_Create");
    int (WINAPI64 *ila)(void *, void *, uint32_t) = w64_native_fn("COMCTL32.dll", "ImageList_AddMasked");
    void *(WINAPI64 *cbmp)(int, int, uint32_t, uint32_t, const void *) = w64_native_fn("GDI32.dll", "CreateBitmap");
    int (WINAPI64 *spx)(void *, int, int, uint32_t) = w64_native_fn("GDI32.dll", "SetPixel");
    int (WINAPI64 *del)(void *) = w64_native_fn("GDI32.dll", "DeleteObject");
    void *(WINAPI64 *cdc)(void *) = w64_native_fn("GDI32.dll", "CreateCompatibleDC");
    void *(WINAPI64 *sel)(void *, void *) = w64_native_fn("GDI32.dll", "SelectObject");
    int (WINAPI64 *ddc)(void *) = w64_native_fn("GDI32.dll", "DeleteDC");
    if (!ilc || !ila || !cbmp || !spx) return 0;
    void *il = ilc(sz, sz, 0x20, 4, 4);              /* ILC_COLOR32, four images, four to grow */
    if (!il) return 0;
    uint32_t *px = malloc((size_t)sz * sz * 4);
    for (int kind = 0; kind < 4; kind++) {
        sysicon_pixels(kind, sz, px);
        void *bm = cbmp(sz, sz, 1, 32, 0);
        if (!bm) continue;
        /* SetPixel works on a DC, not on a bitmap: a memory DC with the bitmap selected is how a
         * program fills one, and passing the bitmap handle straight in read a DC's fields out of
         * a bitmap (the pixels stayed black). */
        void *dc = cdc ? cdc(0) : 0, *old = dc && sel ? sel(dc, bm) : 0;
        for (int y = 0; y < sz; y++) for (int x = 0; x < sz; x++) spx(dc ? dc : bm, x, y, px[y * sz + x]);
        if (dc) { if (sel && old) sel(dc, old); if (ddc) ddc(dc); }
        g_sysicon[k][kind] = bm;
        ila(il, bm, 0xffffffff);                     /* the mask colour: the white background */
        if (del) del(bm);
    }
    free(px);
    g_sysil[k] = il;
    return il;
}
/* The index a path gets: an archive by extension, a directory by attribute, a drive by its
 * FILE_ATTRIBUTE, everything else a plain file. */
static int sysicon_index(const uint16_t *path, uint32_t attr) {
    if (attr & 0x2) return SYSICON_FOLDER;            /* FILE_ATTRIBUTE_HIDDEN is not it */
    if (attr & 0x10) return SYSICON_FOLDER;           /* FILE_ATTRIBUTE_DIRECTORY */
    if (!path) return SYSICON_FILE;
    char b[1024]; w64_wide(path, b, 1024);
    const char *dot = strrchr(b, '.');
    if (dot) {
        static const char *arc[] = {".7z", ".zip", ".rar", ".gz", ".tar", ".bz2", ".xz", ".cab", ".iso", 0};
        for (int i = 0; arc[i]; i++) if (!strcasecmp(dot, arc[i])) return SYSICON_ARCHIVE;
    }
    if (b[1] == ':' && (b[2] == '\\' || b[2] == '/') && !b[3]) return SYSICON_DRIVE;
    return SYSICON_FILE;
}
/* SHFILEINFOW is {hIcon, iIcon, dwAttributes, szDisplayName[MAX_PATH], szTypeName[80]}.  HICON is a
 * pointer, so on 64-bit iIcon is at 8 and dwAttributes at 12 (the 32-bit layout, 4 and 8, made 7zFM
 * read the attributes as its icon index and every row came out with icon 0). */
W64(shell32, SHGetFileInfoW, uint64_t, const uint16_t *path, uint32_t attr, uint8_t *info, uint32_t cbsz, uint32_t flags) {
    int small = (flags & 0x1) ? 1 : 0;               /* SHGFI_SMALLICON 1 vs SHGFI_LARGEICON 0 */
    int idx = sysicon_index(path, attr);
    int want_icon = (flags & 0x100) != 0;             /* SHGFI_ICON */
    int want_idx = (flags & 0x4000) != 0;             /* SHGFI_SYSICONINDEX */
    int want_attr = (flags & 0x600) != 0;             /* SHGFI_ATTRIBUTES / SHGFI_USEFILEATTRIBUTES */
    if (info && cbsz) {
        memset(info, 0, cbsz < 16 ? cbsz : 16);
        if (cbsz >= 12) *(int32_t *)(info + 8) = idx;
        if (want_attr && cbsz >= 16) *(uint32_t *)(info + 12) = attr ? attr : 0x80;   /* NORMAL */
        if (cbsz > 16 && path) {                      /* the display name, as far as it fits */
            int n = 0; while (n < (int)((cbsz - 16) / 2) - 1 && path[n]) n++;
            memcpy(info + 16, path, (size_t)n * 2);
        }
    }
    if (want_icon && info && cbsz >= 8) {
        void *il = sys_imagelist(small);
        void *(WINAPI64 *geticon)(void *, int) = w64_native_fn("COMCTL32.dll", "ImageList_GetIcon");
        void *ic = geticon && il ? geticon(il, idx) : 0;
        if (ic) memcpy(info, &ic, 8);
    }
    if (want_idx) return (uint64_t)sys_imagelist(small);
    return want_icon ? 1 : 0;
}
#define PIDL_MAGIC 0x4c444950u
typedef struct { uint16_t cb; uint32_t magic; uint16_t path[260]; } daisy_pidl;
static int csidl_winpath(int csidl, char *out, size_t cap) {
    const char *home = getenv("HOME");
    if (!home || !*home) home = "/tmp";
    const char *sub = 0;
    switch (csidl & 0xff) {
    case 5: case 12: sub = "Documents"; break;          /* CSIDL_PERSONAL / CSIDL_MYDOCUMENTS */
    case 0: case 0x10: sub = "Desktop"; break;          /* CSIDL_DESKTOP / DESKTOPDIRECTORY */
    case 0x28: sub = ""; break;                         /* CSIDL_PROFILE */
    case 0x1a: sub = ".config"; break;                  /* CSIDL_APPDATA */
    case 0x1c: sub = ".local/share"; break;             /* CSIDL_LOCAL_APPDATA */
    default: return 0;
    }
    char probe[512];
    if (sub[0]) snprintf(probe, sizeof probe, "%s/%s", home, sub);
    else snprintf(probe, sizeof probe, "%s", home);
    struct stat st;
    if (sub[0] && (csidl & 0xff) != 0x1a && (csidl & 0xff) != 0x1c && (stat(probe, &st) != 0 || !S_ISDIR(st.st_mode)))
        snprintf(probe, sizeof probe, "%s", home);
    int n = snprintf(out, cap, "C:%s", probe);
    if (n < 0 || (size_t)n >= cap) return 0;
    for (char *p = out; *p; p++) if (*p == '/') *p = '\\';
    return 1;
}
W64(shell32, SHGetSpecialFolderLocation, uint32_t, void *w, int csidl, void **o) {
    (void)w;
    if (!o) return 0x80070057u;
    *o = 0;
    char p[512];
    if (!csidl_winpath(csidl, p, sizeof p)) return 0x80004005u;
    daisy_pidl *id = calloc(1, sizeof *id);
    if (!id) return 0x8007000eu;
    id->cb = 4; id->magic = PIDL_MAGIC;
    n2w(p, id->path, 260);
    *o = id;
    return 0;
}
W64(shell32, SHGetPathFromIDListW, int, const void *pidl, uint16_t *out) {
    if (!out) return 0;
    out[0] = 0;
    if (!pidl || (uintptr_t)pidl < 0x10000) return 0;
    const daisy_pidl *id = pidl;
    if (id->magic != PIDL_MAGIC) return 0;
    for (int i = 0; i < 260; i++) { out[i] = id->path[i]; if (!out[i]) break; }
    return 1;
}
#ifdef __linux__
W64(shell32, SHGetFolderPathA, uint32_t, void *w, int id, void *t, uint32_t f, char *o) {
    (void)w; (void)t; (void)f;
    if (!o) return 0x80070057u;
    return csidl_winpath(id, o, 260) ? 0 : 0x80004005u;
}
W64(shell32, SHGetFolderPathW, uint32_t, void *w, int id, void *t, uint32_t f, uint16_t *o) {
    (void)w; (void)t; (void)f;
    char p[512];
    if (!o) return 0x80070057u;
    if (!csidl_winpath(id, p, sizeof p)) return 0x80004005u;
    n2w(p, o, 260);
    return 0;
}
W64(shell32, SHGetSpecialFolderPathW, int, void *w, uint16_t *o, int id, int mk) { (void)mk; return w_shell32_SHGetFolderPathW(w, id, 0, 0, o) == 0; }
W64(shell32, SHGetSpecialFolderPathA, int, void *w, char *o, int id, int mk) { (void)mk; return w_shell32_SHGetFolderPathA(w, id, 0, 0, o) == 0; }
#endif
NO(shell32, SHGetStockIconInfo, 0, 0x80004005) NO(shell32, SHGetKnownFolderIDList, 0, 0x80070002)
NO(wtsapi32, WTSQuerySessionInformationW, 0, 0) NO(KERNEL32, GetGeoInfoW, 0, 0) NO(KERNEL32, GetUserGeoID, 0, 244) NO(KERNEL32, FindFirstChangeNotificationW, 50, ~0ull) NO(KERNEL32, GetVolumePathNamesForVolumeNameW, 18, 0) NO(KERNEL32, GetVolumeNameForVolumeMountPointW, 18, 0) NO(KERNEL32, CheckRemoteDebuggerPresent, 0, 0) NO(KERNEL32, WTSGetActiveConsoleSessionId, 0, 1) NO(KERNEL32, GetProductInfo, 0, 0) NO(KERNEL32, SetSearchPathMode, 0, 1) NO(KERNEL32, RegisterWaitForSingleObject, 50, 0) NO(KERNEL32, UnregisterWaitEx, 0, 1) 
W64(KERNEL32, NtQueryTimerResolution, uint32_t, uint32_t *a, uint32_t *b, uint32_t *c) { *a = 156250; *b = 5000; *c = 10000; return 0; }
NO(gdi32, SetGraphicsMode, 0, 1) NO(gdi32, SetWorldTransform, 0, 1) NO(gdi32, SetLayout, 0, 0) NO(gdi32, AddFontMemResourceEx, 0, 0) NO(gdi32, RemoveFontMemResourceEx, 0, 0) NO(gdi32, RemoveFontResourceExW, 0, 0)
C(_get_initial_narrow_environment, char **, void) { return w64_penv(); }
C(copysignf, float, float a, float b) { return copysignf(a, b); }
C(_get_timezone, int, int *o) { time_t t = time(0); struct tm m; localtime_r(&t, &m); *o = -(int)m.tm_gmtoff; return 0; }
C(_wgetdcwd, uint16_t *, int d, uint16_t *b, int n) { if (b && n < 9) { errno = ERANGE; return 0; } if (!b) { n = n > 9 ? n : 9; b = malloc(n * 2); } n2w("C:\\daisy", b, n); return b; }
/* secur32: an empty security package table; TLS from Windows itself is not offered */
static WINAPI64 uint32_t nosec(void) { return 0x80090302u; }
W64(secur32, InitSecurityInterfaceA, void *, void) { static void *t[40]; if (!t[0]) { for (int i = 1; i < 40; i++) t[i] = (void *)nosec; *(uint32_t *)t = 1; } return t; }
W64(secur32, InitSecurityInterfaceW, void *, void) { return w_secur32_InitSecurityInterfaceA(); }
C(_wgetenv_s, int, uint64_t *n, uint16_t *o, uint64_t k, const uint16_t *v) { char b[256]; *n = 0; if (!w64_wide(v, b, 256)) return 22; const char *e = w64_pgetenv(b); if (!e) { if (o && k) o[0] = 0; return 0; } uint64_t l = strlen(e) + 1; *n = l; if (!o) return 0; if (k < l) return 34; n2w(e, o, (int)k); return 0; }
W64(KERNEL32, PathAllocCanonicalize, uint32_t, const uint16_t *p, uint32_t f, uint16_t **o) { uint16_t *b = malloc(4096); uint32_t r = w_KERNEL32_PathCchCombineEx(b, 2048, p, 0, 0); if (r) { free(b); *o = 0; return r; } *o = b; return 0; }
NO(KERNEL32, RoInitialize, 0, 0) NO(KERNEL32, RoUninitialize, 0, 0) NO(KERNEL32, NtSetTimerResolution, 0, 0)
W64(ole32, CoIncrementMTAUsage, uint32_t, void **c) { *c = (void *)1; return 0; }
NO(ole32, CoDecrementMTAUsage, 0, 0)
NO(winhttp, WinHttpGetProxyForUrl, 12180, 0)

/* GDI+ is not here (status 18, not initialized). A program that runs GDI+'s background work itself
   (SuppressBackgroundThread) calls the hook GdiplusStartup hands back whatever the status (SumatraPDF): it gets
   ones that do nothing rather than a null pointer. */
W64(gdiplus, GdiplusNotificationHook, int, uint64_t *tok) { if (tok) *tok = 0; return 18; }
W64(gdiplus, GdiplusNotificationUnhook, int, uint64_t tok) { (void)tok; return 0; }
W64(gdiplus, GdiplusStartup, int, uint64_t *tok, const uint32_t *in, void **out) {
    void *w64_native_fn(const char *, const char *);   /* the table's entries, which the program's code can call */
    if (tok) *tok = 0;
    if (out && in && in[4]) { out[0] = w64_native_fn("gdiplus.dll", "GdiplusNotificationHook"); out[1] = w64_native_fn("gdiplus.dll", "GdiplusNotificationUnhook"); }
    return 18;
}
/* local security policy (7-Zip asks for the large-pages right): no policy store here, access denied like a normal user */
W64(advapi32, LsaOpenPolicy, uint32_t, void *sys, void *attr, uint32_t acc, void **h) { if (h) *h = 0; return 0xC0000022; }
W64(advapi32, LsaClose, uint32_t, void *h) { return 0; }
W64(advapi32, LsaAddAccountRights, uint32_t, void *h, void *sid, void *r, uint32_t n) { return 0xC0000022; }
W64(advapi32, LsaNtStatusToWinError, uint32_t, uint32_t s) { return s == 0xC0000022 ? 5 : s ? 317 : 0; }
W64(advapi32, LsaFreeMemory, uint32_t, void *p) { return 0; }

/* IMalloc on the task allocator: DirectX's shader compiler (in Flameshot's Qt) cannot start without one, and its
   cleanup then crashed on the thread-local it never made */
static WINAPI64 uint32_t im_qi(void *t, const void *iid, void **o) { if (o) *o = t; return 0; }
static WINAPI64 uint32_t im_ref(void *t) { return 1; }
static WINAPI64 void *im_alloc(void *t, uint64_t n) { return malloc(n ? n : 1); }
static WINAPI64 void *im_realloc(void *t, void *p, uint64_t n) { return realloc(p, n ? n : 1); }
static WINAPI64 void im_free(void *t, void *p) { free(p); }
static WINAPI64 uint64_t im_size(void *t, void *p) { return p ? malloc_size(p) : (uint64_t)-1; }
static WINAPI64 int im_did(void *t, void *p) { return -1; }
static WINAPI64 void im_min(void *t) { }
static void *im_vt[9] = {im_qi, im_ref, im_ref, im_alloc, im_realloc, im_free, im_size, im_did, im_min};
static void *im_obj = im_vt;

/* WinRT, the little that desktop programs ask of it: string handles, and Windows.UI.ViewManagement.UISettings (Audacity
   reads the theme colours through it). Every other class is not registered, as on a Windows without that feature. */
/* Windows' own HSTRING layout: flags (1 = a reference), length, padding, then the pointer at +16. C++/WinRT builds
   strings of this shape itself (Qt 6 did, and the old {own, len, p} read their pointer as 0). 24 bytes: the caller's
   HSTRING_HEADER holds a reference. */
typedef struct { uint32_t flags, len, pad1, pad2; const uint16_t *p; } hstr;
static const uint16_t hs_empty[1];
K(WindowsCreateString, uint32_t, const uint16_t *src, uint32_t n, hstr **o) {
    if (!o) return 0x80070057; if (!n) { *o = 0; return 0; }
    hstr *h = malloc(sizeof *h + 2ull * n + 2); uint16_t *d = (uint16_t *)(h + 1);
    memcpy(d, src, 2ull * n); d[n] = 0; h->flags = 0; h->len = n; h->pad1 = h->pad2 = 0; h->p = d; *o = h; return 0; }
K(WindowsCreateStringReference, uint32_t, const uint16_t *src, uint32_t n, hstr *hdr, hstr **o) {
    if (!o || !hdr) return 0x80070057; if (!n) { *o = 0; return 0; }
    hdr->flags = 1; hdr->len = n; hdr->pad1 = hdr->pad2 = 0; hdr->p = src; *o = hdr; return 0; }
K(WindowsDeleteString, uint32_t, hstr *h) { if (h && !(h->flags & 1)) free(h); return 0; }
K(WindowsDuplicateString, uint32_t, hstr *h, hstr **o) { return w_KERNEL32_WindowsCreateString(h ? h->p : 0, h ? h->len : 0, o); }
K(WindowsGetStringRawBuffer, const uint16_t *, hstr *h, uint32_t *n) { if (n) *n = h ? h->len : 0; return h ? h->p : hs_empty; }
K(WindowsGetStringLen, uint32_t, hstr *h) { return h ? h->len : 0; }
K(WindowsIsStringEmpty, int, hstr *h) { return !h || !h->len; }

static int iid_is(const void *iid, const char *g) {   /* g: the 16 bytes of the GUID as Windows stores them */
    return !memcmp(iid, g, 16); }
/* every interface a WinRT object here is asked for and does not have (first 32), so the next one a program needs is
   named in the log; the IID is printed in its registry form */
static uint32_t rt_miss(const char *who, const void *iid, void **o) {
    static int n; if (o) *o = 0; if (n++ < 32) { const uint8_t *g = iid; fprintf(stderr, "w64: WinRT %s has no interface {%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X}\n", who,
        g[3], g[2], g[1], g[0], g[5], g[4], g[7], g[6], g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]); }
    return 0x80004002; }
#define IID_UNKNOWN     "\x00\x00\x00\x00\x00\x00\x00\x00\xc0\x00\x00\x00\x00\x00\x00\x46"
#define IID_INSPECTABLE "\xe0\xe2\x86\xaf\x2d\xb1\x6a\x4c\x9c\x5a\xd7\xaa\x65\x10\x1e\x90"
#define IID_AGILE       "\x94\x2b\xea\x94\xcc\xe9\xe0\x49\xc0\xff\xee\x64\xca\x8f\x5b\x90"
#define IID_ACTFACTORY  "\x35\x00\x00\x00\x00\x00\x00\x00\xc0\x00\x00\x00\x00\x00\x00\x46"
#define IID_UISETTINGS  "\x00\x16\x36\x85\x63\x1c\x27\x46\xbc\xb1\x3a\x89\xe0\xbc\x9c\x55"   /* 85361600-1C63-4627-BCB1-3A89E0BC9C55 */
#define IID_UISETTINGS3 "\xe4\x1b\x02\x03\x54\x52\x81\x47\x81\x94\x51\x68\xf7\xd0\x6d\x7b"
static WINAPI64 uint32_t rt_ref(void *t) { return 1; }
static WINAPI64 uint32_t rt_iids(void *t, uint32_t *n, void **v) { if (n) *n = 0; if (v) *v = 0; return 0; }
static WINAPI64 uint32_t rt_trust(void *t, int *l) { if (l) *l = 0; return 0; }
static WINAPI64 uint32_t rt_name(void *t, hstr **o) {
    static const uint16_t nm[] = u"Windows.UI.ViewManagement.UISettings";
    return w_KERNEL32_WindowsCreateString(nm, sizeof nm / 2 - 1, o); }
/* UISettings: Windows' defaults, light theme */
static WINAPI64 uint32_t us_u32(void *t, uint32_t *o) { if (o) *o = 0; return 0; }
static WINAPI64 uint32_t us_hand(void *t, uint32_t *o) { if (o) *o = 1; return 0; }          /* RightHanded */
static WINAPI64 uint32_t us_size(void *t, float *o) { if (o) o[0] = o[1] = 17; return 0; }
static WINAPI64 uint32_t us_msg(void *t, uint32_t *o) { if (o) *o = 5; return 0; }
static WINAPI64 uint32_t us_on(void *t, uint8_t *o) { if (o) *o = 1; return 0; }
static WINAPI64 uint32_t us_off(void *t, uint8_t *o) { if (o) *o = 0; return 0; }
static WINAPI64 uint32_t us_blink(void *t, uint32_t *o) { if (o) *o = 530; return 0; }
static WINAPI64 uint32_t us_one(void *t, uint32_t *o) { if (o) *o = 1; return 0; }
static WINAPI64 uint32_t us_dbl(void *t, uint32_t *o) { if (o) *o = 500; return 0; }
static WINAPI64 uint32_t us_hover(void *t, uint32_t *o) { if (o) *o = 400; return 0; }
static void us_color(int type, uint8_t *c) {   /* Color = A, R, G, B */
    c[0] = 255; if (type == 0) c[1] = c[2] = c[3] = 255; else if (type == 1) c[1] = c[2] = c[3] = 0; else { c[1] = 0; c[2] = 120; c[3] = 215; } }
static WINAPI64 uint32_t us_elem(void *t, int type, uint8_t *c) { if (!c) return 0x80004003; us_color(type == 3 || type == 4 || type == 6 ? 0 : 1, c); return 0; }
static WINAPI64 uint32_t us3_value(void *t, int type, uint8_t *c) { if (!c) return 0x80004003; us_color(type, c); return 0; }
static WINAPI64 uint32_t us3_add(void *t, void *h, int64_t *tok) { if (tok) *tok = 1; return 0; }
static WINAPI64 uint32_t us3_rem(void *t, int64_t tok) { return 0; }
static WINAPI64 uint32_t us_qi(void *t, const void *iid, void **o);
/* the later UISettings interfaces (text scale, transparency, scroll bars, animations) and a weak reference: C++/WinRT
   asks for IWeakReferenceSource whenever a program subscribes with auto_revoke, and throws (a terminate() inside a
   noexcept function) when it is missing */
#define IID_UISETTINGS2 "\x01\x24\xd8\xba\x21\x27\xf9\x44\xbb\x91\x2b\xb2\x28\xbe\x44\x2f"
#define IID_UISETTINGS4 "\x02\x30\xbb\x52\x9b\x91\x6b\x4d\x9b\x78\x8d\xd6\x6f\xf4\xb9\x3b"
#define IID_UISETTINGS5 "\x88\xd5\x49\x53\xb5\x0c\x05\x5f\xbd\x34\x70\x6b\x32\x31\xf0\xbd"
#define IID_UISETTINGS6 "\xd7\x9b\xf1\xae\x31\xfe\x04\x5a\xad\xa4\x46\x9a\xae\xc6\xdf\xa9"
#define IID_WEAKREFSRC  "\x38\x00\x00\x00\x00\x00\x00\x00\xc0\x00\x00\x00\x00\x00\x00\x46"
#define IID_WEAKREF     "\x37\x00\x00\x00\x00\x00\x00\x00\xc0\x00\x00\x00\x00\x00\x00\x46"
static WINAPI64 uint32_t us_scale(void *t, double *o) { if (o) *o = 1.0; return 0; }
static void *us_vt1[19] = {us_qi, rt_ref, rt_ref, rt_iids, rt_name, rt_trust,
    us_hand, us_size, us_size, us_size, us_size, us_msg, us_on, us_off, us_blink, us_one, us_dbl, us_hover, us_elem};
static void *us_vt2[9] = {us_qi, rt_ref, rt_ref, rt_iids, rt_name, rt_trust, us_scale, us3_add, us3_rem};
static void *us_vt3[9] = {us_qi, rt_ref, rt_ref, rt_iids, rt_name, rt_trust, us3_value, us3_add, us3_rem};
static void *us_vt4[9] = {us_qi, rt_ref, rt_ref, rt_iids, rt_name, rt_trust, us_on, us3_add, us3_rem};    /* AdvancedEffectsEnabled */
static void *us_vt5[9] = {us_qi, rt_ref, rt_ref, rt_iids, rt_name, rt_trust, us_on, us3_add, us3_rem};    /* AutoHideScrollBars */
static void *us_vt6[10] = {us_qi, rt_ref, rt_ref, rt_iids, rt_name, rt_trust, us3_add, us3_rem, us3_add, us3_rem};   /* the animation and message-duration events */
static WINAPI64 uint32_t wr_resolve(void *t, const void *iid, void **o) { return us_qi(0, iid, o); }
static WINAPI64 uint32_t wr_qi(void *t, const void *iid, void **o);
static void *wr_vt[4] = {wr_qi, rt_ref, rt_ref, wr_resolve}; static void *wr_obj = wr_vt;
static WINAPI64 uint32_t wr_qi(void *t, const void *iid, void **o) { if (!o) return 0x80004003; if (iid_is(iid, IID_UNKNOWN) || iid_is(iid, IID_WEAKREF)) { *o = &wr_obj; return 0; } return rt_miss("weak reference", iid, o); }
static WINAPI64 uint32_t wrs_get(void *t, void **o) { if (!o) return 0x80004003; *o = &wr_obj; return 0; }
static void *wrs_vt[4] = {us_qi, rt_ref, rt_ref, wrs_get};
static struct { void **v1, **v3, **v2, **v4, **v5, **v6, **wrs; } us_obj = {us_vt1, us_vt3, us_vt2, us_vt4, us_vt5, us_vt6, wrs_vt};
static WINAPI64 uint32_t us_qi(void *t, const void *iid, void **o) {
    if (!o) return 0x80004003;
    if (iid_is(iid, IID_UISETTINGS3)) { *o = &us_obj.v3; return 0; }
    if (iid_is(iid, IID_UISETTINGS2)) { *o = &us_obj.v2; return 0; }
    if (iid_is(iid, IID_UISETTINGS4)) { *o = &us_obj.v4; return 0; }
    if (iid_is(iid, IID_UISETTINGS5)) { *o = &us_obj.v5; return 0; }
    if (iid_is(iid, IID_UISETTINGS6)) { *o = &us_obj.v6; return 0; }
    if (iid_is(iid, IID_WEAKREFSRC)) { *o = &us_obj.wrs; return 0; }
    if (iid_is(iid, IID_UNKNOWN) || iid_is(iid, IID_INSPECTABLE) || iid_is(iid, IID_AGILE) || iid_is(iid, IID_UISETTINGS)) { *o = &us_obj.v1; return 0; }
    return rt_miss("UISettings", iid, o); }
static WINAPI64 uint32_t uf_qi(void *t, const void *iid, void **o);
static WINAPI64 uint32_t uf_make(void *t, void **o) { if (!o) return 0x80004003; *o = &us_obj.v1; return 0; }
static void *uf_vt[7] = {uf_qi, rt_ref, rt_ref, rt_iids, rt_name, rt_trust, uf_make};
static void *uf_obj = uf_vt;
static WINAPI64 uint32_t uf_qi(void *t, const void *iid, void **o) {
    if (!o) return 0x80004003;
    if (iid_is(iid, IID_UNKNOWN) || iid_is(iid, IID_INSPECTABLE) || iid_is(iid, IID_AGILE) || iid_is(iid, IID_ACTFACTORY)) { *o = &uf_obj; return 0; }
    return rt_miss("UISettings factory", iid, o); }
/* Windows.System.UserProfile.GlobalizationPreferences: Qt 6's QLocale asks it for the user's languages through C++/WinRT,
   which throws when the class is not registered; that throw ended Audacity and Flameshot in terminate(). One user,
   English (United States). Its statics return a list of strings (IVectorView<HSTRING>: GetAt, Size, IndexOf, GetMany). */
#define IID_GLOBPREF "\x26\x43\xbf\x01\x37\xed\x96\x4e\xb0\xe9\xc1\x34\x0d\x1e\xa1\x58"
typedef struct { void **vt; const char *const *v; uint32_t n; } strlist;
static uint32_t hs_new(const char *a, hstr **o) { uint16_t w[64]; uint32_t n = 0; for (; a[n] && n < 63; n++) w[n] = (uint8_t)a[n]; return w_KERNEL32_WindowsCreateString(w, n, o); }
static WINAPI64 uint32_t sl_qi(void *t, const void *iid, void **o) { if (!o) return 0x80004003; if (iid_is(iid, IID_UNKNOWN) || iid_is(iid, IID_INSPECTABLE) || iid_is(iid, IID_AGILE)) { *o = t; return 0; } return rt_miss("string list", iid, o); }
static WINAPI64 uint32_t sl_name(void *t, hstr **o) { return hs_new("Windows.Foundation.Collections.IVectorView`1<String>", o); }
static WINAPI64 uint32_t sl_at(strlist *t, uint32_t i, hstr **o) { if (!o) return 0x80004003; if (i >= t->n) { *o = 0; return 0x8000000b; } return hs_new(t->v[i], o); }   /* E_BOUNDS */
static WINAPI64 uint32_t sl_size(strlist *t, uint32_t *o) { if (o) *o = t->n; return 0; }
static WINAPI64 uint32_t sl_index(strlist *t, hstr *h, uint32_t *i, uint8_t *found) { *i = 0; *found = 0; for (uint32_t k = 0; h && k < t->n; k++) { uint32_t L = (uint32_t)strlen(t->v[k]), j = 0; if (L != h->len) continue; while (j < L && h->p[j] == (uint8_t)t->v[k][j]) j++; if (j == L) { *i = k; *found = 1; break; } } return 0; }
static WINAPI64 uint32_t sl_many(strlist *t, uint32_t st, uint32_t cap, hstr **o, uint32_t *got) { uint32_t k = 0; for (; st + k < t->n && k < cap; k++) hs_new(t->v[st + k], &o[k]); if (got) *got = k; return 0; }
static void *sl_vt[10] = {sl_qi, rt_ref, rt_ref, rt_iids, sl_name, rt_trust, sl_at, sl_size, sl_index, sl_many};
static const char *const gp_lang[] = {"en-US"}, *const gp_cal[] = {"GregorianCalendar"}, *const gp_clock[] = {"12HourClock"}, *const gp_cur[] = {"USD"};
static strlist gp_l = {sl_vt, gp_lang, 1}, gp_c = {sl_vt, gp_cal, 1}, gp_k = {sl_vt, gp_clock, 1}, gp_u = {sl_vt, gp_cur, 1};
static WINAPI64 uint32_t gp_list(strlist *l, void **o) { if (!o) return 0x80004003; *o = l; return 0; }
static WINAPI64 uint32_t gp_cals(void *t, void **o) { return gp_list(&gp_c, o); }
static WINAPI64 uint32_t gp_clocks(void *t, void **o) { return gp_list(&gp_k, o); }
static WINAPI64 uint32_t gp_curs(void *t, void **o) { return gp_list(&gp_u, o); }
static WINAPI64 uint32_t gp_langs(void *t, void **o) { return gp_list(&gp_l, o); }
static WINAPI64 uint32_t gp_region(void *t, hstr **o) { if (!o) return 0x80004003; return hs_new("US", o); }
static WINAPI64 uint32_t gp_week(void *t, int32_t *o) { if (o) *o = 0; return 0; }   /* Sunday */
static WINAPI64 uint32_t gp_qi(void *t, const void *iid, void **o);
static WINAPI64 uint32_t gp_name(void *t, hstr **o) { return hs_new("Windows.System.UserProfile.GlobalizationPreferences", o); }
static void *gp_vt[12] = {gp_qi, rt_ref, rt_ref, rt_iids, gp_name, rt_trust, gp_cals, gp_clocks, gp_curs, gp_langs, gp_region, gp_week};
static void *gp_obj = gp_vt;
static WINAPI64 uint32_t gp_qi(void *t, const void *iid, void **o) { if (!o) return 0x80004003; if (iid_is(iid, IID_UNKNOWN) || iid_is(iid, IID_INSPECTABLE) || iid_is(iid, IID_AGILE) || iid_is(iid, IID_ACTFACTORY) || iid_is(iid, IID_GLOBPREF)) { *o = &gp_obj; return 0; } return rt_miss("GlobalizationPreferences", iid, o); }
static int hs_is(hstr *h, const char *a) { uint32_t L = (uint32_t)strlen(a); if (!h || h->len != L) return 0; for (uint32_t i = 0; i < L; i++) if (h->p[i] != (uint8_t)a[i]) return 0; return 1; }
K(RoGetActivationFactory, uint32_t, hstr *cls, const void *iid, void **o) {
    if (!o) return 0x80004003; *o = 0;
    if (hs_is(cls, "Windows.UI.ViewManagement.UISettings")) return uf_qi(&uf_obj, iid, o);
    if (hs_is(cls, "Windows.System.UserProfile.GlobalizationPreferences")) return gp_qi(&gp_obj, iid, o);
    if (cls) { char b[128]; uint32_t i = 0; for (; i < cls->len && i < 127; i++) b[i] = cls->p[i] < 128 ? (char)cls->p[i] : '?'; b[i] = 0; static int n; if (n++ < 32) fprintf(stderr, "w64: WinRT class %s is not available\n", b); }   /* the next one a program needs */
    return 0x80040154; }   /* REGDB_E_CLASSNOTREG */
K(RoActivateInstance, uint32_t, hstr *cls, void **o) {
    void *f = 0; uint32_t r = w_KERNEL32_RoGetActivationFactory(cls, IID_ACTFACTORY, &f); if (r) { if (o) *o = 0; return r; }
    if (f != &uf_obj) { if (o) *o = 0; fprintf(stderr, "w64: WinRT class has no instances (RoActivateInstance)\n"); return 0x80004001; }   /* GlobalizationPreferences has statics only: no instances */
    return uf_make(f, o); }
W64(ole32, CoGetMalloc, uint32_t, uint32_t ctx, void **o) { if (!o) return 0x80070057u; *o = &im_obj; return 0; }
W64(shell32, SHGetMalloc, uint32_t, void **o) { if (!o) return 0x80070057u; *o = &im_obj; return 0; }
#ifdef __linux__
/* ---- IShellFolder / IContextMenu ("Properties" verb for Info / Properties) ---- */
static const uint8_t IID_ISHELLFOLDER[16] = {0xe6,0x14,0x02,0x00,0x00,0x00,0x00,0x00,0xc0,0x00,0x00,0x00,0x00,0x00,0x00,0x46};
static const uint8_t IID_ICONTEXTMENU[16] = {0xe4,0x14,0x02,0x00,0x00,0x00,0x00,0x00,0xc0,0x00,0x00,0x00,0x00,0x00,0x00,0x46};
typedef struct { void **vt; int ref; uint16_t path[260]; } sf_obj;
typedef struct { void **vt; int ref; uint16_t path[260]; } cm_obj;
static void u16_join_win(uint16_t *dst, int cap, const uint16_t *base, const uint16_t *sub) {
    int n = 0;
    if (!sub || !sub[0]) { if (base) for (; base[n] && n < cap - 1; n++) dst[n] = base[n]; dst[n] = 0; return; }
    int has_drv = ((sub[0] && sub[1] == ':') || sub[0] == '\\' || sub[0] == '/');
    if (base && base[0] && !has_drv) {
        for (; base[n] && n < cap - 1; n++) dst[n] = base[n];
        if (n > 0 && dst[n - 1] != '\\' && dst[n - 1] != '/' && n < cap - 1) dst[n++] = '\\';
    }
    for (int i = 0; sub[i] && n < cap - 1; i++) dst[n++] = (sub[i] == '/') ? '\\' : sub[i];
    dst[n] = 0;
}
static WINAPI64 uint32_t cm_qi(cm_obj *t, const uint8_t *iid, void **o) {
    if (!o) return 0x80004003u;
    if (iid_is(iid, IID_UNKNOWN) || iid_is(iid, IID_ICONTEXTMENU)) { *o = t; __atomic_add_fetch(&t->ref, 1, __ATOMIC_RELAXED); return 0; }
    *o = 0; return 0x80004002u;
}
static WINAPI64 uint32_t cm_addref(cm_obj *t) { return (uint32_t)__atomic_add_fetch(&t->ref, 1, __ATOMIC_RELAXED); }
static WINAPI64 uint32_t cm_release(cm_obj *t) { uint32_t r = (uint32_t)__atomic_sub_fetch(&t->ref, 1, __ATOMIC_ACQ_REL); if (!r) free(t); return r; }
static WINAPI64 uint32_t cm_query(cm_obj *t, void *hm, uint32_t idx, uint32_t idf, uint32_t idl, uint32_t fl) {
    (void)t; (void)hm; (void)idx; (void)idf; (void)idl; (void)fl;
    return 0;
}
static int u8_to_u16(const char *s, uint16_t *o, int cap) {
    if (!o || cap <= 0) return 0;
    const uint8_t *p = (const uint8_t *)s;
    int n = 0;
    while (p && *p && n < cap - 1) {
        uint32_t c = *p++;
        int m = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        c &= m == 3 ? 7 : m == 2 ? 0xf : m == 1 ? 0x1f : 0xff;
        for (int k = 0; k < m && (*p & 0xc0) == 0x80; k++) c = (c << 6) | (*p++ & 0x3f);
        if (c >= 0x10000) {
            if (n + 2 >= cap) break;
            c -= 0x10000;
            o[n++] = (uint16_t)(0xd800 + (c >> 10));
            o[n++] = (uint16_t)(0xdc00 + (c & 0x3ff));
        } else {
            o[n++] = (uint16_t)c;
        }
    }
    o[n] = 0;
    return n;
}
static int rm_rf_host(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return errno == ENOENT ? 0 : -1;
    if (!S_ISDIR(st.st_mode)) return unlink(path);
    DIR *dir = opendir(path);
    if (!dir) return -1;
    struct dirent *de;
    int err_rc = 0;
    while ((de = readdir(dir)) != 0) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        size_t need = strlen(path) + 1 + strlen(de->d_name) + 1;
        char *child = malloc(need);
        if (!child) { err_rc = -1; break; }
        snprintf(child, need, "%s/%s", path, de->d_name);
        if (rm_rf_host(child) != 0) err_rc = -1;
        free(child);
    }
    closedir(dir);
    if (err_rc != 0) return -1;
    return rmdir(path);
}
static int trash_or_delete_host(const char *path, int allow_undo) {
    struct stat st;
    if (lstat(path, &st) != 0) return errno == ENOENT ? 0 : -1;
    const char *drv = getenv("SDL_VIDEODRIVER");
    int headless = drv && (!strcmp(drv, "offscreen") || !strcmp(drv, "dummy"));
    if (allow_undo && !headless && !getenv("DAISY_NO_TRASH")) {
        pid_t pid = fork();
        if (pid == 0) {
            int dn = open("/dev/null", O_RDWR);
            if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); if (dn > 2) close(dn); }
            const char *av[] = {"gio", "trash", path, 0};
            execvp("gio", (char *const *)av);
            _exit(127);
        }
        if (pid > 0) {
            int status = 0;
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return 0;
        }
    }
    return rm_rf_host(path);
}
static int copy_file_host(const char *src, const char *dst, mode_t mode) {
    int in = open(src, O_RDONLY);
    if (in < 0) return -1;
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, mode & 0777 ? (mode & 0777) : 0644);
    if (out < 0) { close(in); return -1; }
    char buf[65536];
    ssize_t r;
    int rc = 0;
    while ((r = read(in, buf, sizeof buf)) > 0) {
        ssize_t off = 0;
        while (off < r) {
            ssize_t w = write(out, buf + off, (size_t)(r - off));
            if (w <= 0) { rc = -1; break; }
            off += w;
        }
        if (rc < 0) break;
    }
    if (r < 0) rc = -1;
    close(out);
    close(in);
    return rc;
}
static int copy_rf_host(const char *src, const char *dst) {
    struct stat st;
    if (lstat(src, &st) != 0) return -1;
    if (!S_ISDIR(st.st_mode)) return copy_file_host(src, dst, st.st_mode);
    if (mkdir(dst, 0755) != 0 && errno != EEXIST) return -1;
    DIR *dir = opendir(src);
    if (!dir) return -1;
    struct dirent *de;
    int rc = 0;
    while ((de = readdir(dir)) != 0) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        size_t sl = strlen(src) + 1 + strlen(de->d_name) + 1;
        size_t dl = strlen(dst) + 1 + strlen(de->d_name) + 1;
        char *cs = malloc(sl), *cd = malloc(dl);
        if (!cs || !cd) { free(cs); free(cd); rc = -1; break; }
        snprintf(cs, sl, "%s/%s", src, de->d_name);
        snprintf(cd, dl, "%s/%s", dst, de->d_name);
        if (copy_rf_host(cs, cd) != 0) rc = -1;
        free(cs); free(cd);
    }
    closedir(dir);
    return rc;
}
static int sh_delete_paths(void *hwnd, char *const *paths, int count, uint16_t flags, int *aborted) {
    if (aborted) *aborted = 0;
    if (count <= 0) return 0;
    if (!(flags & 0x10u) && !(flags & 0x04u)) {
        char msg[2048] = "", cap[128] = "";
        int allow_undo = (flags & 0x40u) != 0;
        if (count == 1) {
            struct stat st;
            int is_dir = (lstat(paths[0], &st) == 0 && S_ISDIR(st.st_mode));
            const char *base = strrchr(paths[0], '/');
            base = (base && base[1]) ? base + 1 : paths[0];
            snprintf(cap, sizeof cap, "%s", is_dir ? "Confirm Folder Delete" : "Confirm File Delete");
            snprintf(msg, sizeof msg, allow_undo
                     ? "Are you sure you want to move '%s' to the Trash?"
                     : "Are you sure you want to permanently delete '%s'?", base);
        } else {
            snprintf(cap, sizeof cap, "Confirm Multiple File Delete");
            snprintf(msg, sizeof msg, allow_undo
                     ? "Are you sure you want to move these %d items to the Trash?"
                     : "Are you sure you want to permanently delete these %d items?", count);
        }
        uint16_t wmsg[2048], wcap[128];
        u8_to_u16(msg, wmsg, 2048);
        u8_to_u16(cap, wcap, 128);
        int (WINAPI64 *mbw)(void *, const uint16_t *, const uint16_t *, uint32_t) = w64_native_fn("USER32.dll", "MessageBoxW");
        if (mbw) {
            int ans = mbw(hwnd, wmsg, wcap, 0x24u);
            if (ans != 6) {
                if (aborted) *aborted = 1;
                return 0;
            }
        }
    }
    const char *sl = getenv("DAISY_SHELL_LOG");
    int allow_undo = (flags & 0x40u) != 0;
    for (int i = 0; i < count; i++) {
        if (sl && *sl) {
            FILE *lf = fopen(sl, "ab");
            if (lf) { fprintf(lf, "delete: %s\n", paths[i]); fclose(lf); }
        }
        if (trash_or_delete_host(paths[i], allow_undo) != 0)
            return errno == ENOENT ? 2 : (errno == EACCES || errno == EPERM) ? 5 : 1;
    }
    return 0;
}
static int parse_zz_paths(const void *zz, int wide_in, char ***out_v, int *out_n) {
    *out_v = 0; *out_n = 0;
    if (!zz) return 0;
    int cap = 8, n = 0;
    char **v = calloc((size_t)cap, sizeof *v);
    if (!v) return 0;
    if (wide_in) {
        const uint16_t *p = zz;
        while (*p) {
            int len = 0; while (p[len]) len++;
            char wbuf[1024] = "", hbuf[1024] = "";
            if (w64_wide(p, wbuf, sizeof wbuf) && w64_hpath(wbuf, hbuf, sizeof hbuf)) {
                size_t hl = strlen(hbuf);
                while (hl > 1 && hbuf[hl - 1] == '/') hbuf[--hl] = 0;
                if (n == cap) { cap *= 2; v = realloc(v, (size_t)cap * sizeof *v); }
                v[n++] = strdup(hbuf);
            }
            p += len + 1;
        }
    } else {
        const char *p = zz;
        while (*p) {
            size_t len = strlen(p);
            char hbuf[1024] = "";
            if (w64_hpath(p, hbuf, sizeof hbuf)) {
                size_t hl = strlen(hbuf);
                while (hl > 1 && hbuf[hl - 1] == '/') hbuf[--hl] = 0;
                if (n == cap) { cap *= 2; v = realloc(v, (size_t)cap * sizeof *v); }
                v[n++] = strdup(hbuf);
            }
            p += len + 1;
        }
    }
    *out_v = v; *out_n = n;
    return n;
}
static void free_str_arr(char **v, int n) {
    for (int i = 0; i < n; i++) free(v[i]);
    free(v);
}
static int sh_file_op(uint8_t *op, int wide_in) {
    if (!op) return 87;
    void *hwnd = *(void *const *)(op + 0);
    uint32_t func = *(const uint32_t *)(op + 8);
    const void *pfrom = *(const void *const *)(op + 16);
    const void *pto = *(const void *const *)(op + 24);
    uint16_t flags = *(const uint16_t *)(op + 32);
    int32_t zero = 0;
    memcpy(op + 36, &zero, 4);
    char **from = 0, **to = 0;
    int nf = 0, nt = 0;
    parse_zz_paths(pfrom, wide_in, &from, &nf);
    if (nf <= 0) { free_str_arr(from, nf); return 0; }
    int rc = 0, aborted = 0;
    if (func == 3) {                                                        /* FO_DELETE */
        rc = sh_delete_paths(hwnd, from, nf, flags, &aborted);
        int32_t ab = aborted ? 1 : 0;
        memcpy(op + 36, &ab, 4);
    } else if (func == 1 || func == 2 || func == 4) {                       /* FO_MOVE / COPY / RENAME */
        parse_zz_paths(pto, wide_in, &to, &nt);
        if (nt <= 0) rc = 87;
        else {
            struct stat dst_st;
            int single_dst_dir = (nt == 1 && stat(to[0], &dst_st) == 0 && S_ISDIR(dst_st.st_mode));
            for (int i = 0; i < nf; i++) {
                const char *dst_raw = (nt == 1) ? to[0] : to[i < nt ? i : nt - 1];
                char dst[2048];
                if (single_dst_dir && (nf > 1 || func != 4)) {
                    const char *base = strrchr(from[i], '/');
                    base = (base && base[1]) ? base + 1 : from[i];
                    snprintf(dst, sizeof dst, "%s/%s", dst_raw, base);
                } else {
                    snprintf(dst, sizeof dst, "%s", dst_raw);
                }
                if (func == 2) {
                    if (copy_rf_host(from[i], dst) != 0) { rc = 1; break; }
                } else {
                    if (rename(from[i], dst) != 0) {
                        if (errno == EXDEV && copy_rf_host(from[i], dst) == 0 && rm_rf_host(from[i]) == 0)
                            continue;
                        rc = 1; break;
                    }
                }
            }
        }
    } else {
        rc = 50;
    }
    free_str_arr(from, nf);
    free_str_arr(to, nt);
    return rc;
}
W64(shell32, SHFileOperationW, int, uint8_t *op) { return sh_file_op(op, 1); }
W64(shell32, SHFileOperationA, int, uint8_t *op) { return sh_file_op(op, 0); }

static WINAPI64 uint32_t cm_invoke(cm_obj *t, const uint8_t *ici) {
    if (!ici) return 0x80070057u;
    uint32_t cb = *(const uint32_t *)(ici + 0);
    uint32_t fmask = *(const uint32_t *)(ici + 4);
    void *hwnd = *(void *const *)(ici + 8);
    uint64_t verb_a = *(const uint64_t *)(ici + 16);
    uint64_t verb_w = (cb >= 72 && (fmask & 0x4000u)) ? *(const uint64_t *)(ici + 64) : 0;
    char verb[64] = "";
    if (verb_w > 0xffff) w64_wide((const uint16_t *)(uintptr_t)verb_w, verb, sizeof verb);
    else if (verb_a > 0xffff) snprintf(verb, sizeof verb, "%s", (const char *)(uintptr_t)verb_a);
    char wpath[1024] = "", hpath[1024] = "";
    if (!w64_wide(t->path, wpath, sizeof wpath) || !w64_hpath(wpath, hpath, sizeof hpath))
        snprintf(hpath, sizeof hpath, "%s", wpath);
    size_t hl = strlen(hpath);
    while (hl > 1 && hpath[hl - 1] == '/') hpath[--hl] = 0;
    if (strcasecmp(verb, "delete") == 0) {
        char *hp_arr[1] = { hpath };
        int aborted = 0;
        int rc = sh_delete_paths(hwnd, hp_arr, 1, 0x40u, &aborted);
        return (rc == 0) ? 0 : 0x80004005u;
    }
    if (strcasecmp(verb, "properties") != 0) return 0x80004005u;
    const char *sl = getenv("DAISY_SHELL_LOG");
    if (sl && *sl) {
        FILE *lf = fopen(sl, "ab");
        if (lf) { fprintf(lf, "properties: %s\n", hpath); fclose(lf); }
    }
    struct stat st;
    char body[1536];
    const char *base = strrchr(hpath, '/');
    base = (base && base[1]) ? base + 1 : hpath;
    if (stat(hpath, &st) == 0) {
        char mb[64] = "";
        struct tm tm; localtime_r(&st.st_mtime, &tm);
        snprintf(mb, sizeof mb, "%04d-%02d-%02d %02d:%02d:%02d",
                 tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
        snprintf(body, sizeof body, "Name: %s\nPath: %s\nType: %s\nSize: %llu bytes\nModified: %s",
                 base, hpath, S_ISDIR(st.st_mode) ? "Folder" : "File",
                 (unsigned long long)st.st_size, mb);
    } else {
        snprintf(body, sizeof body, "Name: %s\nPath: %s\n(Not found on host)", base, hpath);
    }
    uint16_t wmsg[1536], wcap[280];
    n2w(body, wmsg, 1536);
    char cap[280]; snprintf(cap, sizeof cap, "%s Properties", base);
    n2w(cap, wcap, 280);
    int (WINAPI64 *mbw)(void *, const uint16_t *, const uint16_t *, uint32_t) = w64_native_fn("USER32.dll", "MessageBoxW");
    if (mbw) mbw(hwnd, wmsg, wcap, 0x40u);
    return 0;
}
static WINAPI64 uint32_t cm_getcmd(cm_obj *t, uint64_t id, uint32_t type, void *res, char *name, uint32_t cch) {
    (void)t; (void)id; (void)type; (void)res; (void)name; (void)cch;
    return 0x80004001u;
}
static void *cm_vt[6] = {cm_qi, cm_addref, cm_release, cm_query, cm_invoke, cm_getcmd};

static sf_obj *sf_new(const uint16_t *path);
static WINAPI64 uint32_t sf_qi(sf_obj *t, const uint8_t *iid, void **o) {
    if (!o) return 0x80004003u;
    if (iid_is(iid, IID_UNKNOWN) || iid_is(iid, IID_ISHELLFOLDER)) { *o = t; __atomic_add_fetch(&t->ref, 1, __ATOMIC_RELAXED); return 0; }
    *o = 0; return 0x80004002u;
}
static WINAPI64 uint32_t sf_addref(sf_obj *t) { return (uint32_t)__atomic_add_fetch(&t->ref, 1, __ATOMIC_RELAXED); }
static WINAPI64 uint32_t sf_release(sf_obj *t) { uint32_t r = (uint32_t)__atomic_sub_fetch(&t->ref, 1, __ATOMIC_ACQ_REL); if (!r) free(t); return r; }
static WINAPI64 uint32_t sf_parse(sf_obj *t, void *hwnd, void *pbc, const uint16_t *disp, uint32_t *eaten, void **ppidl, uint32_t *attr) {
    (void)hwnd; (void)pbc;
    if (!disp || !ppidl) return 0x80070057u;
    daisy_pidl *id = calloc(1, sizeof *id);
    if (!id) return 0x8007000eu;
    id->cb = sizeof *id; id->magic = PIDL_MAGIC;
    u16_join_win(id->path, 260, t->path, disp);
    int n = 0; while (disp[n]) n++;
    if (eaten) *eaten = (uint32_t)n;
    if (attr) *attr = 0;
    *ppidl = id;
    return 0;
}
static WINAPI64 uint32_t sf_enum(sf_obj *t, void *hwnd, uint32_t f, void **o) { (void)t; (void)hwnd; (void)f; if (o) *o = 0; return 0x80004001u; }
static WINAPI64 uint32_t sf_bind(sf_obj *t, const void *pidl, void *pbc, const uint8_t *riid, void **ppv) {
    (void)pbc;
    if (!ppv) return 0x80070057u;
    *ppv = 0;
    const daisy_pidl *id = pidl;
    if (!id || (uintptr_t)id < 0x10000 || id->magic != PIDL_MAGIC) return 0x80070057u;
    uint16_t full[260];
    u16_join_win(full, 260, t->path, id->path);
    sf_obj *ch = sf_new(full);
    if (!ch) return 0x8007000eu;
    uint32_t hr = sf_qi(ch, riid, ppv);
    sf_release(ch);
    return hr;
}
static WINAPI64 uint32_t sf_stub(void) { return 0x80004001u; }
static WINAPI64 uint32_t sf_getui(sf_obj *t, void *hwnd, uint32_t cidl, const void *const *apidl, const uint8_t *riid, uint32_t *res, void **ppv) {
    (void)hwnd; (void)res;
    if (!ppv) return 0x80070057u;
    *ppv = 0;
    if (!iid_is(riid, IID_ICONTEXTMENU) && !iid_is(riid, IID_UNKNOWN)) return 0x80004002u;
    if (cidl == 0 || !apidl || !apidl[0]) return 0x80070057u;
    const daisy_pidl *id = apidl[0];
    if (!id || (uintptr_t)id < 0x10000 || id->magic != PIDL_MAGIC) return 0x80070057u;
    cm_obj *cm = calloc(1, sizeof *cm);
    if (!cm) return 0x8007000eu;
    cm->vt = cm_vt; cm->ref = 1;
    u16_join_win(cm->path, 260, t->path, id->path);
    *ppv = cm;
    return 0;
}
static void *sf_vt[13] = {
    sf_qi, sf_addref, sf_release,
    sf_parse, sf_enum, sf_bind, sf_stub, sf_stub, sf_stub, sf_stub, sf_getui, sf_stub, sf_stub
};
static sf_obj *sf_new(const uint16_t *path) {
    sf_obj *o = calloc(1, sizeof *o);
    if (!o) return 0;
    o->vt = sf_vt; o->ref = 1;
    if (path) { int i = 0; for (; path[i] && i < 259; i++) o->path[i] = path[i]; o->path[i] = 0; }
    return o;
}
W64(shell32, SHGetDesktopFolder, uint32_t, void **out) {
    if (!out) return 0x80070057u;
    sf_obj *o = sf_new(0);
    *out = o;
    return o ? 0 : 0x8007000eu;
}
static int pick_dir_host(const char *title, char *out, size_t cap) {
    const char *ov = getenv("DAISY_PICK_DIR");
    if (ov && *ov) { snprintf(out, cap, "%s", ov); return 1; }
    const char *drv = getenv("SDL_VIDEODRIVER");
    if ((drv && (!strcmp(drv, "offscreen") || !strcmp(drv, "dummy"))) || getenv("DAISY_NO_OPEN") ||
        (!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY")))
        return 0;
    int fds[2];
    if (pipe(fds) != 0) return 0;
    pid_t pid = fork();
    if (pid < 0) { close(fds[0]); close(fds[1]); return 0; }
    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], 1);
        close(fds[1]);
        const char *av[8]; int ai = 0;
        char tflag[300];
        av[ai++] = "zenity";
        av[ai++] = "--file-selection";
        av[ai++] = "--directory";
        if (title && *title) { snprintf(tflag, sizeof tflag, "--title=%s", title); av[ai++] = tflag; }
        av[ai] = 0;
        execvp("zenity", (char *const *)av);
        _exit(127);
    }
    close(fds[1]);
    size_t pos = 0; ssize_t r;
    while (pos + 1 < cap && (r = read(fds[0], out + pos, cap - 1 - pos)) > 0) pos += (size_t)r;
    out[pos] = 0;
    close(fds[0]);
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    while (pos > 0 && (out[pos - 1] == '\n' || out[pos - 1] == '\r')) out[--pos] = 0;
    return WIFEXITED(st) && WEXITSTATUS(st) == 0 && pos > 0;
}
W64(shell32, SHBrowseForFolderW, void *, uint8_t *bi) {
    if (!bi) return 0;
    uint16_t *disp = *(uint16_t **)(bi + 16);
    const uint16_t *wtit = *(const uint16_t *const *)(bi + 24);
    char tit[256] = "", host[1024] = "", rp[1024] = "", rh[1024] = "", wp[1024] = "";
    if (wtit && wtit[0]) w64_wide(wtit, tit, sizeof tit);
    if (!pick_dir_host(tit, host, sizeof host)) return 0;
    const char *hp = host;
    if (realpath(host, rh)) hp = rh;
    const char *root = getenv("W64_ROOT");
    if (root && *root && realpath(root, rp)) {
        size_t n = strlen(rp);
        if (!strncmp(hp, rp, n) && (!hp[n] || hp[n] == '/'))
            snprintf(wp, sizeof wp, "C:\\daisy%s", hp + n);
        else
            snprintf(wp, sizeof wp, hp[0] == '/' ? "C:%s" : "%s", hp);
    } else {
        snprintf(wp, sizeof wp, hp[0] == '/' ? "C:%s" : "%s", hp);
    }
    for (char *q = wp; *q; q++) if (*q == '/') *q = '\\';
    daisy_pidl *id = calloc(1, sizeof *id);
    if (!id) return 0;
    id->cb = sizeof *id; id->magic = PIDL_MAGIC;
    n2w(wp, id->path, 260);
    if (disp) {
        const char *base = strrchr(wp, '\\');
        n2w((base && base[1]) ? base + 1 : wp, disp, 260);
    }
    return id;
}
#endif
/* mpr.dll: no Windows SMB network neighborhood on Linux; return ERROR_NO_MORE_ITEMS (259) / ERROR_NO_NETWORK (1222) so WNetEnumResourceW stops cleanly instead of looping on w64_missing's 0. */
W64(mpr, WNetOpenEnumW, uint32_t, uint32_t scope, uint32_t type, uint32_t usage, void *res, void **out) {
    (void)scope; (void)type; (void)usage; (void)res;
    if (out) *out = (void *)1;
    return 0; }
W64(mpr, WNetEnumResourceW, uint32_t, void *h, uint32_t *cnt, void *buf, uint32_t *sz) {
    (void)h; (void)buf; (void)sz;
    if (cnt) *cnt = 0;
    return 259; }
W64(mpr, WNetCloseEnum, uint32_t, void *h) { (void)h; return 0; }
W64(mpr, WNetGetResourceParentW, uint32_t, void *res, void *buf, uint32_t *sz) { (void)res; (void)buf; (void)sz; return 1222; }
W64(mpr, WNetGetResourceInformationW, uint32_t, void *res, void *buf, uint32_t *sz, void **sys) {
    (void)res; (void)buf; (void)sz; if (sys) *sys = 0; return 1222; }
W64(mpr, WNetAddConnection2W, uint32_t, void *res, const void *pw, const void *user, uint32_t flags) {
    (void)res; (void)pw; (void)user; (void)flags; return 1222; }
