/* 64-bit runtime: loads modules that pe64.py placed at fixed addresses. */
#pragma once
#ifdef __linux__
#define _GNU_SOURCE 1          /* pthread_getattr_np, sched_getcpu */
#endif
#include <stdint.h>
#include <stddef.h>
#ifdef __OBJC__
#include <CoreGraphics/CoreGraphics.h>
/* the primary screen's size in points. [NSScreen mainScreen] is main-thread only and is nil while the app is still
   launching, which gave Windows programs a 0 x 0 screen on their own thread (ScummVM failed 1 start in 3).
   CoreGraphics answers from any thread. */
static inline CGSize w64_screen(void) { return CGDisplayBounds(CGMainDisplayID()).size; }
#endif
#ifdef DAISY_W32
#include "w32.h"
#else
#ifdef __aarch64__
#include "a64.h"                                 /* lifted code: WINAPI64, WCALL and GCALL for arm64 */
#else
#define WINAPI64 __attribute__((ms_abi))
#endif
#ifdef __linux__
/* ---- Linux: glibc owns fs (its TLS), gs is free for the Windows TEB (loader.c sets it per thread). The calls macOS
   answers from its kernel and libc come from here, so w64 stays one body of code for both hosts. */
#include <malloc.h>          /* malloc_usable_size in place of malloc_size */
#include <pthread.h>
#include <time.h>
#include <sys/random.h>      /* getrandom in place of arc4random_buf */
#include <sys/syscall.h>
#include <unistd.h>
#include <errno.h>
static inline size_t malloc_size(const void *p) { return p ? malloc_usable_size((void *)(uintptr_t)p) : 0; }
/* glibc 2.36 grew arc4random_buf/arc4random_uniform of its own, declared in stdlib.h. In a TU that
   reaches stdlib.h before this header (Vulkan's headers do, through stddef/stdio), defining ours is a
   static declaration after a non-static one and the link fails. On those libc versions use the libc
   pair - the same calls over the same kernel random source. */
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 36))
#include <stdlib.h>
#else
static inline void arc4random_buf(void *b, size_t n) { for (size_t o = 0; o < n; ) { ssize_t r = getrandom((char *)b + o, n - o, 0); o += r > 0 ? (size_t)r : 1; } }
static inline uint32_t arc4random_uniform(uint32_t m) { uint32_t v = 0; arc4random_buf(&v, 4); return v % m; }
#endif
#define st_birthtimespec st_ctim    /* struct stat: Linux has no creation time; the change time stands in */
#define st_atimespec st_atim
#define st_mtimespec st_mtim
#define st_ctimespec st_ctim
#define st_birthtime st_ctime
#define SO_NOSIGPIPE 0              /* SIGPIPE is ignored process-wide in w64_init; the socket flag is a no-op */
#define CLOCK_UPTIME_RAW CLOCK_MONOTONIC_RAW
static inline uint64_t clock_gettime_nsec_np(int clk) { struct timespec ts; clock_gettime(clk, &ts); return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec; }
static inline int pthread_cond_timedwait_relative_np(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *rel) { struct timespec a; clock_gettime(CLOCK_REALTIME, &a); a.tv_sec += rel->tv_sec; a.tv_nsec += rel->tv_nsec; if (a.tv_nsec >= 1000000000) { a.tv_nsec -= 1000000000; a.tv_sec++; } return pthread_cond_timedwait(c, m, &a); }
#define pthread_threadid_np(thr, out) ((*(uint64_t *)(out) = (thr) ? 0 : (uint64_t)syscall(SYS_gettid)), 0)
#define PTHREAD_RECURSIVE_MUTEX_INITIALIZER PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP
#define getprogname() program_invocation_short_name
extern char *program_invocation_short_name;
#endif
typedef struct { uint64_t base, size, entry, slot; char name[]; } w64_mod;
#ifndef __APPLE__            /* ELF: a bare section name; the linker hands out __start_w64nat/__stop_w64nat */
#define W64NAT_SEC "w64nat"
#else
#define W64NAT_SEC "__DATA,w64nat"
#endif
typedef struct { const char *dll, *name; void *fn; } w64_native;
#define W64(dll, nm, ret, ...) static WINAPI64 ret w_##dll##_##nm(__VA_ARGS__); \
    __attribute__((used, section(W64NAT_SEC))) static const w64_native r_##dll##_##nm = {#dll ".dll", #nm, (void *)w_##dll##_##nm}; \
    static WINAPI64 ret w_##dll##_##nm(__VA_ARGS__)
#define W64ADDR(dll, nm, sym) __attribute__((used, section(W64NAT_SEC))) static const w64_native r_##dll##_##nm = {#dll ".dll", #nm, (void *)(sym)};
#define W64ALIAS(dll, dll2, nm) __attribute__((used, section(W64NAT_SEC))) static const w64_native r_##dll2##_##nm = {#dll2 ".dll", #nm, (void *)w_##dll##_##nm};
void w64_seh_init(void); void w64_seh_thread(void); int w64_run(const w64_mod *m, int argc, char **argv);
#define W64ADDRN(dll, nm, sym, n) W64ADDR(dll, nm, sym)
/* calls into the program's own code; the 32-bit build (w32.h) and arm64 (a64.h) route these through the runtime */
#ifndef __aarch64__
#define WCALL(p, h, m, wp, lp) ((wndproc)(p))((void *)(h), (m), (wp), (lp))
#define GCALL(type, f, n, ...) (f)(__VA_ARGS__)
#define A64_FN(p) (p)                            /* the program's code is callable as it is */
#endif
#define W32_PROC(p) (p)
#define W32_LOW(p, n) (p)
#define DAISY_W32_TID 0x48                       /* thread id in the 64-bit TEB */
#endif
/* a C function whose Windows name is the same as the macOS one */
void  w64_init(void);                       /* once, main thread */
void  w64_thread_attach(void);              /* each thread, before it runs Windows code */
int   w64_load(const w64_mod *m);           /* bind imports, TLS, DllMain; 0 on success */
void *w64_export(const w64_mod *m, const char *name);
const char *w64_tmpdir(void);              /* this user's own temporary folder, ends in '/' */
uint8_t *w64_teb(void);
