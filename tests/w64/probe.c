/* Built as a real 64-bit Windows DLL (no C runtime): what a program needs from the thread block and the calling convention. */
typedef unsigned long long u64; typedef unsigned int u32;
#define EX __declspec(dllexport)
int _fltused;
unsigned long long __readgsqword(unsigned long); unsigned long __readgsdword(unsigned long);
#pragma intrinsic(__readgsqword, __readgsdword)
u32 _tls_index;
#pragma section(".tls", read, write)
#pragma section(".tls$ZZZ", read, write)
__declspec(allocate(".tls")) char _tls_start = 0;
__declspec(allocate(".tls$ZZZ")) char _tls_end = 0;
typedef struct { u64 a, b, c, d; u32 z, ch; } tlsdir;
#pragma section(".rdata$T", read)
/* a real TLS callback array: the loader must call these on process attach (reason 1) and on each new thread (reason 2) */
typedef void (__stdcall *tlscb_t)(void *, u32, void *);
static u32 cb_proc_n, cb_thr_n, dm_thr_n;
static void __stdcall tlscb(void *h, u32 r, void *p) { if (r == 1) cb_proc_n++; else if (r == 2) cb_thr_n++; }
__declspec(allocate(".rdata$T")) const tlscb_t _tls_cbs[2] = {tlscb, 0};
__declspec(allocate(".rdata$T")) const tlsdir _tls_used = {(u64)&_tls_start, (u64)&_tls_end, (u64)&_tls_index, (u64)&_tls_cbs, 0, 0};
__declspec(thread) int tv = 1234;
typedef struct { double x, y, z; int n; } big;
EX int __stdcall DllMain(void *h, u32 r, void *p) { if (r == 2) dm_thr_n++; return 1; }
EX u32 cb_proc(void) { return cb_proc_n; }
EX u32 cb_thread(void) { return cb_thr_n; }
EX u32 dm_thread(void) { return dm_thr_n; }
/* delay-loaded from zlib1.dll (/delayload): the loader fills the slot at load, so this helper must never run */
__declspec(dllimport) const char *zlibVersion(void);
void *__delayLoadHelper2(void *d, void *s) { return (void *)0; }
EX const char *dly_zver(void) { return zlibVersion(); }
EX u64 teb_self(void) { return __readgsqword(0x30); }
EX u32 teb_tid(void) { return __readgsdword(0x48); }
EX u64 teb_stack(void) { return __readgsqword(0x08); }
EX int tls_add(int n) { tv += n; return tv; }
EX big make_big(double a, float b, int c, u64 d, double e, int f) { big r = {a * e, b + c, (double)d, f}; return r; }
EX double apply(double (*cb)(double, int), int n) { double s = 0; for (int i = 0; i < n; i++) s += cb(s, i); return s; }
EX double cb_calc(double s, int i) { return s * 0.5 + i; }  /* the host hands this Windows pointer back through apply */
/* every destination register, flags must survive the rewritten read */
EX u64 gs_regs(void);
__asm__(".text\n.globl gs_regs\ngs_regs:\n"
"push %rbx; push %rbp; push %rsi; push %rdi; push %r12; push %r13; push %r14; push %r15; stc;movq %gs:0x30,%rax; movq %gs:0x30,%rcx; movq %gs:0x30,%rdx; movq %gs:0x30,%rbx; movq %gs:0x30,%rbp; movq %gs:0x30,%rsi; movq %gs:0x30,%rdi;movq %gs:0x30,%r8; movq %gs:0x30,%r9; movq %gs:0x30,%r10; movq %gs:0x30,%r11; movq %gs:0x30,%r12; movq %gs:0x30,%r13; movq %gs:0x30,%r14; movq %gs:0x30,%r15;jnc 1f; xor %rax,%rcx; xor %rax,%rdx; xor %rax,%rbx; xor %rax,%rbp; xor %rax,%rsi; xor %rax,%rdi; xor %rax,%r8; xor %rax,%r9; xor %rax,%r10; xor %rax,%r11; xor %rax,%r12; xor %rax,%r13; xor %rax,%r14; xor %rax,%r15;mov %rcx,%rax; or %rdx,%rax; or %rbx,%rax; or %rbp,%rax; or %rsi,%rax; or %rdi,%rax; or %r8,%rax; or %r9,%rax; or %r10,%rax; or %r11,%rax; or %r12,%rax; or %r13,%rax; or %r14,%rax; or %r15,%rax; jmp 2f;1: mov $-1,%rax; 2: pop %r15; pop %r14; pop %r13; pop %r12; pop %rdi; pop %rsi; pop %rbp; pop %rbx; ret\n");
