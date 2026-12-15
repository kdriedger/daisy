/* user32 on the Linux platform layer: classes, the window tree, the message queue, painting and
 * input queries. The macOS runtime answers these from Cocoa (user32.m/w32glue.m); here the window
 * objects are lgwin and the platform layer (plat.c) turns SDL events into the messages this file
 * queues. Window procedures are Windows code and are called with the Windows ABI (WCALL).
 */
#include "w64.h"
#include "linux/lgui.h"
#include <SDL3/SDL.h>
/* A control's metrics that more than one part of this file needs. A combo box is one item tall
 * when closed: the height it is created with describes the DROPPED list, not the window. */
#define CB_ITEM_H 18
#define CB_CLOSED_H (CB_ITEM_H + 6)   /* one item plus the border */
/* Horizontal pad inside a control, matching Omarchy Style.spacing.lg / the menu bar's 8 px
 * around a label (Commons/Style.qml controlGap, Tray padding).  List cells and combo text
 * used 4 px, which read tight against walker / waybar. */
#define PAD_UI 8
static int dpi_px(int v) { int d = lp_dpi(); return d > 96 ? (v * d + 48) / 96 : v; }
static void *ui_font(void) { return lg_font(-dpi_px(12), 400, 0, 0); }
typedef int64_t (WINAPI64 *dlgproc_t)(void *, uint32_t, uint64_t, int64_t);
typedef struct { dlgproc_t proc; int ended; int64_t res; int defid; } dlg_st;
/* A combo box is one row tall when it is closed - the height it is created with is the size of
 * the DROPPED list, not of the window. comctl32's ComboBoxEx32 is a frame around a combo and has
 * no proc of ours, so the rule is enforced here, in the window layer, for both classes. It
 * matters beyond looks: 7zFM reads the control's height when it inserts the rebar band, so a
 * 520-tall ComboBoxEx32 made the band 520, the rebar 520, and the file panel's list view 768x1.
 * A shown drop-down is the one case that may be taller, which g_cb_drop tracks. */
static int g_cb_drop;
/* Class names are case-insensitive on Windows, and 7-Zip registers its drive combo as the
 * lowercase "combobox": a case-sensitive test missed it, the 520-tall window stayed 520 tall and
 * swallowed every click meant for the file panel below it. */
static int name_is(const char *cn, const char *want) {
    if (!cn) return 0;
    for (; *cn && *want; cn++, want++) {
        int a = (*cn >= 'A' && *cn <= 'Z') ? *cn + 32 : *cn;
        int b = (*want >= 'A' && *want <= 'Z') ? *want + 32 : *want;
        if (a != b) return 0;
    }
    return !*cn && !*want;
}
static int combo_cls(const char *cn) { return name_is(cn, "ComboBox") || name_is(cn, "ComboBoxEx32"); }
static int combo_h(int ch) { return (!g_cb_drop && ch > CB_CLOSED_H) ? CB_CLOSED_H : ch; }

/* WH_CBT (5) is how MFC attaches a CWnd to an HWND: AfxHookWindowCreate installs the filter,
 * CreateWindow then delivers HCBT_CREATEWND before WM_NCCREATE so Attach + GWLP_WNDPROC subclass
 * happen on a live handle.  A stub that swallowed the hook left CDialog::m_hWnd NULL and the
 * first GetDlgItem threw CInvalidArgException (CPU-Z). */
typedef int64_t (WINAPI64 *hookproc_t)(int, uint64_t, int64_t);
static struct { int id; hookproc_t fn; } g_hk[16];
static int g_nhk, g_hk_cur = -1;
static int64_t fire_hooks(int id, int code, uint64_t wp, int64_t lp) {
    int i;
    for (i = g_nhk - 1; i >= 0; i--) if (g_hk[i].fn && g_hk[i].id == id) break;
    if (getenv("DAISY_DBG") && (id == 5 || i >= 0)) fprintf(stderr, "u32: fire_hooks id %d code %d hit %d fn %p\n", id, code, i, i >= 0 ? (void *)g_hk[i].fn : 0);
    if (i < 0 || !g_hk[i].fn) return 0;
    int saved = g_hk_cur;
    g_hk_cur = i;
    int64_t r = g_hk[i].fn(code, wp, lp);
    g_hk_cur = saved;
    return r;
}

#include <stdarg.h>
#include <ctype.h>
#include <time.h>

int w64_wide(const uint16_t *, char *, int);   /* ShellExecuteW's two strings, spelled for a trace */
void *w64_native_fn(const char *, const char *);   /* GlobalAlloc/Lock/Free, as mac/menu.h reaches them */
void *w64_module(const char *), *w64_proc(void *, const char *);   /* the loaded-module table (loader.c) */
extern const w64_mod *w64_main;
typedef int64_t (WINAPI64 *wndproc)(void *, uint32_t, uint64_t, int64_t);

typedef struct { void *h; uint32_t m, pad; uint64_t w; int64_t l; uint32_t t; int32_t x, y; } msg64;   /* Windows MSG, 48 bytes */

static int u16_len(const uint16_t *s);
static void u16copy(uint16_t *o, const uint16_t *s, int n);
static void u16_from_a(uint16_t *o, const char *s, int n);
static int wcscmp_l(const uint16_t *a, const uint16_t *b);
static int64_t WINAPI64 w_user32_SendMessageW(void *, uint32_t, uint64_t, int64_t);
int lg_trace(void) { static int t = -1; if (t < 0) t = getenv("DAISY_TRACE") != 0; return t; }
int16_t lg_i16(int64_t v) { return (int16_t)v; }

/* ---- the window registry ---- */
static lgwin *g_all;                 /* every live window, parents and children */
lgwin *lg_win(void *h) {
    lgwin *w = h; if (!w || (uintptr_t)h < 0x10000) return 0;
    return w->magic == LGW_MAGIC && !w->dead ? w : 0;
}
/* The registry has its own link.  `next` is the parent's child list for a child window and the
 * top-window list for a top one - one field, because a window is one or the other - but the
 * registry holds every window, and sharing `next` with it used to graft each new child onto the
 * global chain: walking the tops reached children, and destroying a parent followed a link into
 * windows that were already freed. */
static lgwin *reg(lgwin *w) { w->allnext = 0; w->magic = LGW_MAGIC; if (!g_all) { g_all = w; return w; }
    lgwin *p = g_all; while (p->allnext) p = p->allnext; p->allnext = w; return w; }
static void unreg(lgwin *w) { lgwin **p = &g_all; while (*p && *p != w) p = &(*p)->allnext; if (*p) *p = w->allnext; w->magic = 0; }

/* ---- the message queue: one process-wide ring, as Windows has one queue per thread ---- */
#define QN 4096
static msg64 g_q[QN]; static uint32_t g_qr, g_qw; static pthread_mutex_t g_qm = PTHREAD_MUTEX_INITIALIZER;
static int g_quit;                   /* PostQuitMessage: the next GetMessage returns 0 */
static int g_quit_code;              /* ...carrying the code, which GetMessage leaves in msg.wParam and
                                      * a WinMain returns as the exit code. It cannot live in g_quit:
                                      * 0 means no quit is pending, so PostQuitMessage(0) - what almost
                                      * every program calls - used to hand WinMain a 1 and exit 1. */
void lg_post(uint64_t hwnd, uint32_t msg, uint64_t wp, int64_t lp) {
    pthread_mutex_lock(&g_qm);
    if (g_qw - g_qr >= QN) { pthread_mutex_unlock(&g_qm); return; }
    msg64 *m = &g_q[(g_qw++) % QN];
    m->h = (void *)(uintptr_t)hwnd; m->m = msg; m->w = wp; m->l = lp; m->t = (uint32_t)lg_now();
    m->x = g_lp_mx; m->y = g_lp_my;
    pthread_mutex_unlock(&g_qm);
}
static int q_pop(msg64 *o, void *hwnd, uint32_t lo, uint32_t hi, int remove) {
    int got = 0; pthread_mutex_lock(&g_qm);
    for (uint32_t i = g_qr; i != g_qw; i++) {
        msg64 *m = &g_q[i % QN];
        if (hwnd && m->h != hwnd) continue;
        if ((lo || hi) && (m->m < lo || m->m > hi)) continue;
        *o = *m;
        if (remove) { for (uint32_t j = i; j + 1 != g_qw; j++) g_q[j % QN] = g_q[(j + 1) % QN]; g_qw--; }
        got = 1; break;
    }
    pthread_mutex_unlock(&g_qm); return got;
}
static int q_empty(void) { pthread_mutex_lock(&g_qm); int e = g_qr == g_qw; pthread_mutex_unlock(&g_qm); return e; }

/* ---- timers ---- */
typedef struct { void *w; uint64_t id, every, next; void *cb; } ltimer;
static ltimer g_tm[64]; static int g_ntm;
uint64_t lg_set_timer(void *h, uint64_t id, uint32_t ms, void *cb) {
    for (int i = 0; i < g_ntm; i++) if (g_tm[i].w == h && g_tm[i].id == id) { g_tm[i].every = ms ? ms : 1; g_tm[i].next = lg_now() + g_tm[i].every; g_tm[i].cb = cb; return id; }
    if (g_ntm == 64) return 0;
    ltimer *t = &g_tm[g_ntm++]; t->w = h; t->id = id ? id : (uint64_t)(g_ntm + 0x1000); t->every = ms ? ms : 1; t->next = lg_now() + t->every; t->cb = cb;
    return t->id;
}
int lg_kill_timer(void *h, uint64_t id) {
    for (int i = 0; i < g_ntm; i++) if (g_tm[i].w == h && g_tm[i].id == id) { g_tm[i] = g_tm[--g_ntm]; return 1; }
    return 0;
}
void lg_timers(void) {
    uint64_t now = lg_now();
    for (int i = 0; i < g_ntm; i++) if (now >= g_tm[i].next) {
        g_tm[i].next = now + g_tm[i].every;
        lg_post((uint64_t)g_tm[i].w, 0x0113, g_tm[i].id, (int64_t)(uintptr_t)g_tm[i].cb);
    }
}

/* ---- focus, capture, activation ---- */
static lgwin *g_focus, *g_cap; static int g_hide;
lgwin *lg_focus_get(void) { return lg_win(g_focus) ? g_focus : 0; }
void lg_focus_set(lgwin *w) {
    if (w && w->magic != LGW_MAGIC) return;
    lgwin *o = g_focus; if (o == w) return;
    g_focus = w;
    if (lg_win(o)) lg_send(o, 0x0008, 0, 0);            /* WM_KILLFOCUS */
    if (w) { lgwin *t = w; while (t->parent) t = t->parent; t->lastf = w; lg_send(w, 0x0007, (uint64_t)(uintptr_t)o, 0); }   /* WM_SETFOCUS */
}
lgwin *lg_capture_get(void) { return lg_win(g_cap) ? g_cap : 0; }
void lg_capture_set(lgwin *w) { lgwin *o = g_cap; g_cap = w; if (lg_win(o) && o != w) lg_send(o, 0x0215, 0, 0); }

int lg_client_size(lgwin *w, int *cw, int *ch) { *cw = w->cw > 0 ? w->cw : 0; *ch = w->ch > 0 ? w->ch : 0; return 1; }

void lg_invalidate(lgwin *w, const int32_t *r, int erase) {
    if (!lg_win(w)) return;
    (void)r; w->dirty = 1; if (erase) w->erase = 1;
    /* A child paints into its own surface, and the top window composites it: the top has to be
     * presented again for that paint to be seen, so it is dirtied with the child. */
    lgwin *t = w; while (t->parent) t = t->parent;
    if (t != w) t->dirty = 1;
}

/* ---- class registry ---- */
typedef struct { uint16_t name[128]; wndproc proc; uint32_t style; int cextra, wextra; void *inst, *icon, *cur, *bk, *menu; int used, sys; } lcls;
static lcls g_cls[512];
static int cls_find(const uint16_t *n) { for (int i = 0; i < 512; i++) if (g_cls[i].used && !wcscmp_l(n, g_cls[i].name)) return i; return -1; }
static void u16copy(uint16_t *o, const uint16_t *s, int n) { int i = 0; for (; s && s[i] && i < n - 1; i++) o[i] = s[i]; o[i] = 0; }
static void u16_from_a(uint16_t *o, const char *s, int n) { int i = 0; for (; s && s[i] && i < n - 1; i++) o[i] = (uint8_t)s[i]; o[i] = 0; }
static uint16_t *u16dup(const uint16_t *s) { if (!s) return 0; int n = u16_len(s); uint16_t *o = malloc((size_t)(n + 1) * 2); if (o) memcpy(o, s, (size_t)(n + 1) * 2); return o; }
/* the reverse, for trace lines: a UTF-16 name as ASCII, non-ASCII as '?' */
void u16_to_a(char *o, const uint16_t *s, int n) { int i = 0; for (; s && s[i] && i < n - 1; i++) o[i] = s[i] < 0x80 ? (char)s[i] : '?'; o[i] = 0; }
static int u16_len(const uint16_t *s) { int n = 0; while (s && s[n]) n++; return n; }
static int wcscmp_l(const uint16_t *a, const uint16_t *b) {
    /* Class and property names compare case-insensitively on Windows, and comctl32 registers
     * its classes in one casing while a program asks for another ("combobox" from ComboBoxEx32
     * against the registry's "ComboBox"). Folding ASCII covers every class name a program uses. */
    for (int i = 0; ; i++) {
        uint16_t x = a ? a[i] : 0, y = b ? b[i] : 0;
        if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32;
        if (!x || !y || x != y) return (x > y) - (x < y);
    }
}

static int reg_cls(const uint16_t *name, wndproc p, uint32_t style, int cextra, int wextra, void *inst, void *icon, void *cur, void *bk, void *menu, int sys) {
    if (!name || !name[0]) return 0;
    int i = cls_find(name);
    /* Native SysListView32 / ToolbarWindow32 / ... must not lose their procs when converted
     * comctl32.dll calls RegisterClassNameW after InitCommonControlsEx: that swap is what left
     * 7zFM's toolbar painting through BitBlt SRCAND/SRCPAINT onto a dark COLOR_BTNFACE. */
    if (i >= 0 && g_cls[i].sys && !sys) return 0xc000 + i;
    if (i < 0) { for (i = 0; i < 512 && g_cls[i].used; i++) ; if (i == 512) return 0; }
    lcls *c = &g_cls[i];
    u16copy(c->name, name, 128); c->proc = p; c->style = style; c->cextra = cextra; c->wextra = wextra;
    c->inst = inst; c->icon = icon; c->cur = cur; c->bk = bk; c->menu = menu; c->used = 1; c->sys = sys;
    return 0xc000 + i;
}
/* Does this window's class ask for WM_*BUTTONDBLCLK (CS_DBLCLKS, 0x8)?  The class registry is
 * here, so the platform layer's click synthesis asks this instead of keeping its own copy. */
int lg_cls_dblclks(lgwin *w) {
    if (!w) return 0;
    int i = cls_find(w->cls);
    return i >= 0 && (g_cls[i].style & 0x8) != 0;
}

/* ---- painting and the default procedure ---- */
static int64_t lg_defp(lgwin *w, uint32_t m, uint64_t wp, int64_t lp);
int64_t lg_defproc(lgwin *w, uint32_t m, uint64_t wp, int64_t lp) { return lg_defp(w, m, wp, lp); }

int64_t lg_send(lgwin *w, uint32_t m, uint64_t wp, int64_t lp) {
    if (!lg_win(w)) return 0;
    if (m == 0x0010) { lgwin *q = w; while (q->parent) q = q->parent; (void)q; }
    if (lg_trace() && m != 0x200 && m != 0xf) fprintf(stderr, "u32: %p msg %x wp %llx lp %lld\n", (void *)w, m, (unsigned long long)wp, (long long)lp);
    if (w->proc) { int64_t r = WCALL(w->proc, w, m, wp, lp); return r; }
    return lg_defp(w, m, wp, lp);
}

/* a window's property list (the lgwin field `props` points at it); the exports are below the
 * window code that frees it in destroy_win */
typedef struct lgprop { uint16_t *name; void *val; struct lgprop *next; } lgprop;
static void destroy_win(lgwin *w) {
    if (!lg_win(w) || w->dying) return;
    w->dying = 1;
    /* WM_DESTROY first, while the children are still alive: DestroyWindow on Windows notifies the
     * parent before it destroys what it owns, and a parent's WM_DESTROY handler is allowed to talk
     * to its children (7zFM's CPanel::OnDestroy asks its list view for its column widths). Children
     * destroyed first leave those handles stale, and the program's SendMessage gets 0 for a window
     * that still exists on Windows. */
    lg_send(w, 0x0002, 0, 0);                    /* WM_DESTROY: the program's chance to PostQuitMessage */
    /* then the children, as Windows destroys them with the parent */
    while (w->kids) destroy_win(w->kids);
    /* WM_NCDESTROY before w->dead: lg_send drops messages for a dead window (lg_win() checks it),
     * so marking it dead first meant WM_NCDESTROY - the message a C++ window class frees its object
     * in - was never delivered to anything. w->dying already blocks re-entry. */
    lg_send(w, 0x0082, 0, 0);                    /* WM_NCDESTROY: the last message, where a C++ class frees its object */
    w->dead = 1;
    /* a property's name is either a copied string or the caller's atom number (below 0x10000),
     * which is not ours to free */
    while (w->props) { lgprop *p = w->props; w->props = p->next; if ((uintptr_t)p->name >= 0x10000) free(p->name); free(p); }
    lg_kill_timer(w, 0);
    if (g_focus == w) g_focus = 0;
    if (g_cap == w) g_cap = 0;
    if (w->parent) { lgwin **p = &w->parent->kids; while (*p && *p != w) p = &(*p)->next; if (*p) *p = w->next; }
    /* Only a top-level window owns the SDL window and its surface: closing the whole tree because
     * one child went away would leave the parent painting into a freed buffer. A child that fails
     * WM_CREATE is the common case, and it must cost the parent nothing. */
    if (!w->parent) lp_close(w);
    unreg(w); free(w);
}

/* A class background brush is a Win32 HBRUSH, not a colour: a program sets it with
 * (HBRUSH)(COLOR_BTNFACE+1) as often as with CreateSolidBrush.  A colour brush is a tagged value
 * whose low 24 bits are the colour (g32.c's lg_brush); a small handle is a stock colour index,
 * which is what the toolbar, the rebar and every other comctl32 control pass.  Casting the
 * handle straight to a colour painted COLOR_BTNFACE+1 (0x10) as 0x000010 - near black - which
 * is why the toolbar band came out black while its buttons drew nothing.
 * GetSysColor answers COLORREF (0x00BBGGRR).  lg_fill_rect wants framebuffer RGB, so a stock
 * colour index is swapped here; a tagged brush already stored the swapped bits. */
static uint32_t brush_color(void *b) {
    uintptr_t v = (uintptr_t)b;
    if (!v) return 0;
    if ((v & 0xf0000000u) == 0x10000000u) return (uint32_t)(v & 0xffffff);   /* a colour brush */
    if (v < 0x10000) return lg_syscolor_rgb((int)v - 1);                       /* a stock colour index */
    return 0;
}

static int64_t lg_defp(lgwin *w, uint32_t m, uint64_t wp, int64_t lp) {
    switch (m) {
    case 0x0001: return 1;                       /* WM_CREATE */
    case 0x0010: destroy_win(w); return 0;       /* WM_CLOSE */
    case 0x0002: return 0;                        /* WM_DESTROY: already being delivered */
    case 0x000f: {                                /* WM_PAINT: paint the class background */
        if (w->bk) { int cw, ch; lg_client_size(w, &cw, &ch); gdc *d = lg_dc(w, 0, 0);
            if (d) { lg_fill_rect(d, 0, 0, cw, ch, brush_color(w->bk)); lg_dc_free(d); } }
        w->dirty = 0; w->erase = 0; return 0; }
    case 0x0014: {                                 /* WM_ERASEBKGND */
        if (!w->bk) return 0; int cw, ch; lg_client_size(w, &cw, &ch);
        return lg_fill_rect((void *)(uintptr_t)wp, 0, 0, cw, ch, brush_color(w->bk)); }
    case 0x0005: {                                 /* WM_SIZE */
        w->dirty = 1; w->erase = 1; return 0; }
    case 0x0081: return 1;                        /* WM_NCCREATE */
    case 0x0006: return 0;                        /* WM_ACTIVATE */
    case 0x0007: return 0;                        /* WM_SETFOCUS */
    case 0x0008: return 0;                        /* WM_KILLFOCUS */
    case 0x000c: u16copy(w->title, (const uint16_t *)lp, 512); lp_title(w); return 1;
    case 0x000d: { int n = (int)wp; int k = u16_len(w->title); if (n <= 0) return 0; if (k > n - 1) k = n - 1;
        uint16_t *o = (uint16_t *)lp; memcpy(o, w->title, (size_t)k * 2); o[k] = 0; return k; }
    case 0x000e: return u16_len(w->title);
    case 0x0018: return 0;                        /* WM_SHOWWINDOW */
    case 0x0047: {                                 /* WM_WINDOWPOSCHANGED */
        return 0; }
    case 0x0021: if (w->parent) return lg_send(w->parent, 0x0021, wp, lp); return 1;   /* WM_MOUSEACTIVATE */
    case 0x0020: return 0;                        /* WM_SETCURSOR */
    case 0x0112: {                                 /* WM_SYSCOMMAND */
        if ((wp & 0xfff0) == 0xf060) lg_send(w, 0x0010, 0, 0);
        return 0; }
    case 0x0104: if (wp == 0x73) { lgwin *t = w; while (t->parent) t = t->parent; lg_send(t, 0x0010, 0, 0); } return 0;   /* Alt+F4 */
    case 0x0113: return 0;                        /* WM_TIMER */
    default: return 0;
    }
}

/* ---- windows ---- */
static lgwin *mkwin(const uint16_t *cls, const uint16_t *title, uint32_t style, uint32_t ex, int x, int y, int cw, int ch, lgwin *parent, void *menu, void *inst) {
    lgwin *w = calloc(1, sizeof *w);
    if (!w) return 0;
    u16copy(w->cls, cls, 128); u16copy(w->title, title, 512);
    w->style = style; w->ex = ex; w->x = x; w->y = y; w->ww = w->cw = cw > 0 ? cw : 1; w->wh = w->ch = ch > 0 ? ch : 1;
    w->sbon[0] = !!(style & 0x100000); w->sbon[1] = !!(style & 0x200000);   /* WS_HSCROLL / WS_VSCROLL */
    w->parent = parent; w->menu = menu; w->inst = inst;
    int ci = cls_find(cls);
    if (ci >= 0) { w->proc = g_cls[ci].proc; w->bk = g_cls[ci].bk; if (!w->proc) w->proc = 0; }
    if (parent) { w->client = 1; w->next = parent->kids; parent->kids = w;
        w->px = calloc((size_t)w->cw * w->ch, 4);
        /* a child's coordinates are relative to the parent client area */
        w->x = x; w->y = y; }
    else { if (!(style & 0x10000000)) w->shown = 0; }
    reg(w);
    return w;
}

static void cx_utf16(const void *s, uint16_t *o, int n, int ansi) { if (ansi) u16_from_a(o, (const char *)s, n); else u16copy(o, (const uint16_t *)s, n); }

/* CW_USEDEFAULT is a value, not a number: a top-level window asked for with it is placed where the
 * system likes and sized to three quarters of the display, and y (or the height) is then ignored.
 * Without it a program that creates its main window as CW_USEDEFAULT,CW_USEDEFAULT,... got a 1x1
 * client area and laid its whole interface out in it. */
#define CW_USEDEFAULT_ ((uint32_t)0x80000000u)
static void default_rect(void *parent, int *x, int *y, int *cw, int *ch) {
    if (parent) return;
    int dw, dh; lp_desktop(&dw, &dh);
    if ((uint32_t)*x == CW_USEDEFAULT_) { *x = dw / 8; *y = dh / 8; }
    if ((uint32_t)*cw == CW_USEDEFAULT_) { *cw = dw * 3 / 4; *ch = dh * 3 / 4; }
}

static void sys_classes(void);
/* A class name is either a string or an integer ATOM (below 0x10000) - RegisterClassW answers
 * with 0xc000 + index, and a program that passes that number back to CreateWindowExW is asking
 * for the class it registered. Dereferencing the number as a string reads the program's memory
 * at address 0xc001 and crashes or matches nothing. */
static const uint16_t *cls_name(const void *cls, uint16_t *tmp, int n) {
    if (!cls) { tmp[0] = 0; return tmp; }
    if ((uintptr_t)cls < 0x10000) { int i = (int)(uintptr_t)cls - 0xc000; if (i >= 0 && i < 512 && g_cls[i].used) return g_cls[i].name; tmp[0] = 0; return tmp; }
    return cls;
}
/* A class name against an ASCII literal, case-insensitively (Windows class names are). */
static int wcsicmp_a(const uint16_t *s, const char *a) {
    for (int i = 0; ; i++) {
        uint16_t x = s ? s[i] : 0, y = (uint16_t)(unsigned char)a[i];
        if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32;
        if (!x || !y || x != y) return (int)x - (int)y;
    }
}
/* iml here is an ImageList handle: its body is comctl32's (w64/ctl.h, W64(comctl32, ImageList_*)), and this
 * file only stores and draws it. A handle is opaque, so the fields are read through a copy of the layout that
 * iml has there - kind 11 marks a live list, im[] are its ARGB bitmaps - and every check is repeated here so a
 * stale or foreign pointer draws nothing instead of reading past an allocation. */
typedef struct { int kind, w, h, bpp, stride; uint32_t *px; } simg;   /* gobj's leading fields (g32.c) */
typedef struct { int kind, cx, cy, n, cap; simg **im; uint32_t bk; } liml;
typedef struct { int magic; lgwin *w; simg *bmp; uint32_t *px; int W, H, stride, ox, oy; } sdc;  /* gdc's leading fields */
static void limdraw(void *hl, int i, gdc *gd, int x, int y) {
    liml *l = hl; sdc *d = (sdc *)gd;
    if ((uint64_t)hl < 0x10000 || l->kind != 11 || i < 0 || i >= l->n) return;
    if (!d || d->magic != 0x44433121u || !d->px) return;
    simg **im = l->im;
    if ((uint64_t)im < 0x10000 || !(uint64_t)im[i]) return;
    simg *o = im[i]; if (!o->px) return;
    x += d->ox; y += d->oy;
    for (int Y = 0; Y < o->h; Y++) for (int X = 0; X < o->w; X++) {
        int tx = x + X, ty = y + Y;
        if (tx < 0 || ty < 0 || tx >= d->W || ty >= d->H) continue;
        uint32_t c = o->px[(size_t)Y * o->w + X], a = c >> 24;
        if (!a) continue;
        uint32_t *t = &d->px[(size_t)ty * d->W + tx], b = *t;
        uint32_t r = ((c >> 16 & 255) * a + (b >> 16 & 255) * (255 - a)) / 255;
        uint32_t g = ((c >> 8 & 255) * a + (b >> 8 & 255) * (255 - a)) / 255;
        uint32_t bl = ((c & 255) * a + (b & 255) * (255 - a)) / 255;
        *t = r << 16 | g << 8 | bl;
    }
}
static int combo_w(lgwin *w) { return w && (wcsicmp_a(w->cls, "ComboBox") == 0 || wcsicmp_a(w->cls, "ComboBoxEx32") == 0); }
/* ---- image lists ---------------------------------------------------------------------------------
 * The list view stores an image list handle and draws from it, and the handle's body is comctl32's
 * (w64/ctl.h, W64(comctl32, ImageList_*)) - but this layer links no ctl.h, so on a Linux build the
 * ImageList_* exports do not exist in the w64nat table at all, and a program that makes its list
 * through GetProcAddress("comctl32.dll") gets 0. These are the four functions that path needs,
 * published under the same DLL and names, with the layout the macOS body uses (iml: kind 11, size,
 * count, gobj** images).
 * ImageList_Add must copy the bitmap: the caller usually deletes it at once, and a list that kept
 * the pointer drew freed memory. A 32bpp bitmap masks on its own alpha only when its pixels carry
 * some (a CreateBitmap source has none and is opaque); otherwise the mask bitmap decides, 1 meaning
 * transparent, as Windows does. */
typedef struct { int kind, w, h, bpp, stride; uint32_t *px; } lbmp;   /* gobj's leading fields (g32.c) */
typedef struct { int kind, cx, cy, n, cap; lbmp **im; uint32_t bk; } limg;
static int imadd_cell(limg *l, lbmp *o) { if (l->n == l->cap) l->im = realloc(l->im, sizeof *l->im * (l->cap = l->cap * 2 + 8)); l->im[l->n] = o; return l->n++; }
/* A cell that is a dark near-monochrome glyph (toolbar Add/Extract) is inverted so it reads on
 * a dark COLOR_BTNFACE.  A drawing that is already light or colourful (the synthesised folder /
 * file icons, e7's red/green cells) is left alone: mean luma and chroma of the opaque pixels
 * decide. */
static void cell_contrast(uint32_t *px, int n) {
    int op = 0, sy = 0, sc = 0;
    for (int i = 0; i < n; i++) {
        uint32_t c = px[i];
        if (!(c >> 24)) continue;
        uint32_t rgb = c & 0xffffff;
        int r = (int)((rgb >> 16) & 255), g = (int)((rgb >> 8) & 255), b = (int)(rgb & 255);
        int mx = r > g ? r : g; if (b > mx) mx = b;
        int mn = r < g ? r : g; if (b < mn) mn = b;
        sy += (r * 77 + g * 150 + b * 29) >> 8;
        sc += mx - mn;
        op++;
    }
    if (op < 4 || sy / op > 140 || sc / op > 40) return;
    lg_glyph_contrast(px, n, 1);
}
/* ImageList_Draw is the same blend the list view's limdraw does, but on any DC: read the target
 * through the layout a DC has at its head (g32.c's gdc) instead of touching it as a gdc, because
 * this file links no gdi32 header. fStyle is ignored - ILD_NORMAL is what a program that just
 * wants its icon on a surface asks for; a mask/focus/selected style is a later slice. */
typedef struct { int magic; lgwin *w; simg *bmp; uint32_t *px; int W, H, stride, ox, oy; } ddc;
static void ilblend(ddc *d, simg *o, int x, int y) {
    for (int Y = 0; Y < o->h; Y++) for (int X = 0; X < o->w; X++) {
        int tx = x + X, ty = y + Y;
        if (tx < 0 || ty < 0 || tx >= d->W || ty >= d->H) continue;
        uint32_t c = o->px[(size_t)Y * o->w + X], a = c >> 24;
        if (!a) continue;
        uint32_t *t = &d->px[(size_t)ty * d->W + tx], b = *t;
        uint32_t r = ((c >> 16 & 255) * a + (b >> 16 & 255) * (255 - a)) / 255;
        uint32_t g = ((c >> 8 & 255) * a + (b >> 8 & 255) * (255 - a)) / 255;
        uint32_t bl = ((c & 255) * a + (b & 255) * (255 - a)) / 255;
        *t = r << 16 | g << 8 | bl;
    }
}
W64(comctl32, ImageList_Draw, int, limg *l, int i, ddc *d, int x, int y, uint32_t f) {
    (void)f;
    if (!l || l->kind != 11 || i < 0 || i >= l->n) return 0;
    if (!d || d->magic != 0x44433121u || !d->px) return 0;
    simg *o = (simg *)l->im[i];
    if ((uint64_t)o < 0x10000 || !o->px) return 0;
    ilblend(d, o, x, y);
    return 1;
}
W64(comctl32, ImageList_Create, void *, int cx, int cy, uint32_t f, int n, int g) {
    (void)f; (void)n; (void)g; limg *l = calloc(1, sizeof *l); l->kind = 11; l->cx = cx > 0 ? cx : 16; l->cy = cy > 0 ? cy : 16;
    if (lg_trace()) fprintf(stderr, "imagelist: create %p %dx%d\n", (void *)l, l->cx, l->cy);
    return l; }
W64(comctl32, ImageList_Destroy, int, limg *l) {
    if (!l || l->kind != 11) return 0;
    for (int i = 0; i < l->n; i++) { free(l->im[i]->px); free(l->im[i]); }
    free(l->im); free(l); return 1; }
W64(comctl32, ImageList_GetImageCount, int, limg *l) {
    int n = l && l->kind == 11 ? l->n : 0;
    if (lg_trace()) fprintf(stderr, "imagelist: getcount %p -> %d\n", (void *)l, n);
    return n;
}
W64(comctl32, ImageList_Add, int, limg *l, lbmp *b, lbmp *mask) {
    if (!l || l->kind != 11 || (uint64_t)b < 0x10000 || b->kind != 1 || !b->px) return -1;
    int first = l->n, cells = b->w / l->cx; if (cells < 1) cells = 1, b->w = l->cx;
    int alpha = 0;
    if (b->bpp == 32) for (int y = 0; y < b->h && !alpha; y++) for (int x = 0; x < b->w; x++) if (b->px[(size_t)y * b->w + x] >> 24) { alpha = 1; break; }
    for (int k = 0; k < cells; k++) {
        lbmp *o = calloc(1, sizeof *o); o->kind = 8; o->w = l->cx; o->h = l->cy;
        o->px = calloc((size_t)l->cx * l->cy, 4);
        for (int y = 0; y < l->cy && y < b->h; y++) for (int x = 0; x < l->cx; x++) {
            uint32_t c = b->px[(size_t)y * b->w + k * l->cx + x];
            int hide = alpha ? !(c >> 24) : mask && (uint64_t)mask > 0x10000 && mask->px ? (mask->px[(size_t)y * mask->w + k * l->cx + x] & 0xffffff) != 0 : 0;
            o->px[(size_t)y * l->cx + x] = hide ? 0 : alpha ? c : c | 0xff000000;
        }
        cell_contrast(o->px, l->cx * l->cy);
        imadd_cell(l, o);
    }
    if (lg_trace()) fprintf(stderr, "imagelist: add %p cells %d -> n %d kind %d %dx%d bpp %d\n",
        (void *)l, cells, l->n, b->kind, b->w, b->h, b->bpp);
    return first;
}
/* ImageList_AddMasked is ImageList_Add with the mask given as a single colour instead of a bitmap:
 * the pixels of that colour are the transparent ones. comctl32 does exactly this internally, and
 * the system image list (w64/pro.c, sys_imagelist) is built with it. */
W64(comctl32, ImageList_AddMasked, int, limg *l, lbmp *b, uint32_t mask) {
    if (!l || l->kind != 11 || (uint64_t)b < 0x10000 || b->kind != 1 || !b->px) {
        if (lg_trace()) fprintf(stderr, "imagelist: addmasked FAIL l %p kind %d b %p bkind %d px %p\n",
            (void *)l, l ? l->kind : -1, (void *)b, b && (uint64_t)b > 0x10000 ? b->kind : -1, b && (uint64_t)b > 0x10000 ? (void *)b->px : 0);
        return -1;
    }
    int first = l->n, cells = b->w / l->cx; if (cells < 1) cells = 1, b->w = l->cx;
    int alpha = 0;
    if (b->bpp == 32) for (int y = 0; y < b->h && !alpha; y++) for (int x = 0; x < b->w; x++) if (b->px[(size_t)y * b->w + x] >> 24) { alpha = 1; break; }
    uint32_t key = lg_cref_rgb(mask);                                   /* COLORREF in, pixels are RGB */
    for (int k = 0; k < cells; k++) {
        lbmp *o = calloc(1, sizeof *o); o->kind = 8; o->w = l->cx; o->h = l->cy;
        o->px = calloc((size_t)l->cx * l->cy, 4);
        for (int y = 0; y < l->cy && y < b->h; y++) for (int x = 0; x < l->cx; x++) {
            uint32_t c = b->px[(size_t)y * b->w + k * l->cx + x];
            int hide = alpha ? !(c >> 24) : (c & 0xffffff) == (mask & 0xffffff) || (c & 0xffffff) == key;
            o->px[(size_t)y * l->cx + x] = hide ? 0 : alpha ? c : c | 0xff000000;
        }
        cell_contrast(o->px, l->cx * l->cy);
        imadd_cell(l, o);
    }
    if (lg_trace()) fprintf(stderr, "imagelist: addmasked %p cells %d -> n %d kind %d %dx%d bpp %d mask %08x\n",
        (void *)l, cells, l->n, b->kind, b->w, b->h, b->bpp, mask);
    return first;
}
W64(comctl32, ImageList_DrawEx, int, limg *l, int i, ddc *d, int x, int y, int dx, int dy, uint32_t bg, uint32_t fg, uint32_t f) {
    (void)dx; (void)dy; (void)bg; (void)fg;
    return w_comctl32_ImageList_Draw(l, i, d, x, y, f);
}
W64(comctl32, ImageList_SetBkColor, uint32_t, limg *l, uint32_t c) {
    if (!l || l->kind != 11) return 0xffffffffu;
    uint32_t o = l->bk; l->bk = c; return o;
}
W64(comctl32, ImageList_GetIconSize, int, limg *l, int *x, int *y) {
    if (!l || l->kind != 11) return 0;
    if (x) *x = l->cx; if (y) *y = l->cy; return 1;
}
/* 7zFM imports ReplaceIcon to drop a loaded HICON into a cell.  LoadIconW answers a GDI bitmap
 * (kind 1); a cell copied out of a list is kind 8.  i < 0 appends. */
W64(comctl32, ImageList_ReplaceIcon, int, limg *l, int i, lbmp *ic) {
    if (lg_trace()) fprintf(stderr, "imagelist: replaceicon in l %p i %d ic %p kind %d\n",
        (void *)l, i, (void *)ic, ic && (uint64_t)ic > 0x10000 ? ic->kind : -1);
    if (!l || l->kind != 11 || (uint64_t)ic < 0x10000 || !ic->px) return -1;
    if (ic->kind != 1 && ic->kind != 8) return -1;
    lbmp *o = calloc(1, sizeof *o); o->kind = 8; o->w = l->cx; o->h = l->cy;
    o->px = calloc((size_t)l->cx * l->cy, 4);
    for (int y = 0; y < l->cy; y++) for (int x = 0; x < l->cx; x++) {
        int sx = ic->w ? x * ic->w / l->cx : 0, sy = ic->h ? y * ic->h / l->cy : 0;
        if (sx >= ic->w) sx = ic->w - 1; if (sy >= ic->h) sy = ic->h - 1;
        if (sx < 0) sx = 0; if (sy < 0) sy = 0;
        uint32_t c = ic->px[(size_t)sy * ic->w + sx];
        o->px[(size_t)y * l->cx + x] = (c >> 24) ? c : (c | 0xff000000);
    }
    cell_contrast(o->px, l->cx * l->cy);
    if (lg_trace()) fprintf(stderr, "imagelist: replaceicon %p i %d n %d ic kind %d %dx%d\n",
        (void *)l, i, l->n, ic->kind, ic->w, ic->h);
    if (i < 0) return imadd_cell(l, o);
    if (i >= l->n) { free(o->px); free(o); return -1; }
    free(l->im[i]->px); free(l->im[i]); l->im[i] = o; return i;
}

/* comctl32.dll registers its own control classes on demand, the way Windows user32 does: a
 * program that asks for "ToolbarWindow32" before InitCommonControlsEx has run gets the class
 * from the library's own RegisterClassNameW. Without this the window is created with no window
 * procedure at all - a 1x1 zombie that never answers TB_BUTTONSTRUCTSIZE or TB_AUTOSIZE, which
 * is what left 7zFM's toolbar empty. */
static int lazy_reg(const uint16_t *c) {
    void *m = w64_module("comctl32.dll");
    if (!m) { if (lg_trace()) fprintf(stderr, "lazy_reg: comctl32.dll is not loaded\n"); return 0; }
    int (WINAPI64 *rf)(const uint16_t *) = (int (WINAPI64 *)(const uint16_t *))w64_proc(m, "RegisterClassNameW");
    if (!rf) { if (lg_trace()) fprintf(stderr, "lazy_reg: comctl32.dll has no RegisterClassNameW\n"); return 0; }
    return rf(c) != 0;
}
static lgwin *create_win(uint32_t ex, const void *cls, const void *title, uint32_t style, int x, int y, int cw, int ch,
                         void *parent, void *menu, void *inst, void *param, int ansi) {
    sys_classes();
    default_rect(parent, &x, &y, &cw, &ch);
    uint16_t c[128], t[512], ct[128];
    cx_utf16(cls_name(cls, ct, 128), c, 128, ansi); cx_utf16(title && (uintptr_t)title > 0x10000 ? title : (const uint16_t *)L"", t, 512, ansi);
    if (cls_find(c) < 0) lazy_reg(c);
    lgwin *p = lg_win(parent);
    /* A combo box is created with the height of its DROPPED list and then keeps one item's
     * height: clamp before the window exists, or the first layout reads the requested height as
     * the control's own (the rebar band grew to 520 and squeezed the file panel to 768x1). */
    char cba[32]; for (int i = 0; i < 32; i++) { cba[i] = (char)c[i]; if (!c[i]) break; }
    if (combo_cls(cba)) { if (ch > CB_CLOSED_H) ch = CB_CLOSED_H; }
    lgwin *w = mkwin(c, t, style, ex, x, y, cw, ch, p, menu, inst);
    if (!w) return 0;
    if (!p) lp_attach(w);
    if (lg_trace()) { char ca[64], ta[64]; u16_to_a(ca, w->cls, 64); u16_to_a(ta, w->title, 64);
        fprintf(stderr, "u32: create %p cls '%s' title '%s' %dx%d style %x proc %p\n", (void *)w, ca, ta, w->cw, w->ch, style, (void *)w->proc); }
    /* WM_NCCREATE comes first, with the CREATESTRUCT: a C++ window class (MFC, WTL) makes its
     * object there and answers 0 to refuse the window. Sent only WM_CREATE, 7-Zip's panel never
     * made its list view - the object the later messages are meant for did not exist. */
    uint8_t cs[80] = {0};
    *(void **)(cs + 0) = param; *(void **)(cs + 8) = inst; *(void **)(cs + 16) = menu; *(void **)(cs + 24) = parent;
    *(int *)(cs + 32) = ch; *(int *)(cs + 36) = cw; *(int *)(cs + 40) = y; *(int *)(cs + 44) = x;
    *(uint32_t *)(cs + 48) = style; *(const uint16_t **)(cs + 56) = t; *(const uint16_t **)(cs + 64) = c;
    *(uint32_t *)(cs + 72) = ex;
    /* HCBT_CREATEWND (3): MFC's filter Attach()s the CWnd and subclasses GWLP_WNDPROC here,
     * before WM_NCCREATE.  A nonzero return refuses the window, as on Windows. */
    { uint8_t cbt[16]; memset(cbt, 0, 16); *(void **)cbt = cs;
      if (fire_hooks(5, 3, (uint64_t)(uintptr_t)w, (int64_t)(uintptr_t)cbt)) { destroy_win(w); return 0; } }
    if (!lg_send(w, 0x0081, 0, (int64_t)(uintptr_t)cs)) { destroy_win(w); return 0; }   /* WM_NCCREATE */
    if (lg_send(w, 0x0001, 0, (int64_t)(uintptr_t)cs) == -1) { destroy_win(w); return 0; }   /* WM_CREATE */
    if (style & 0x10000000) { w->shown = 1; lp_show(w, 1); }
    return w;
}

/* ---- exports ---- */
#define U(nm, ret, ...) W64(user32, nm, ret, __VA_ARGS__)

U(RegisterClassExW, uint16_t, const uint8_t *c) {
    if (!c || *(const uint32_t *)c < 48) return 0;
    const uint8_t *q = c;
    uint32_t style; memcpy(&style, q + 4, 4);
    void *proc; memcpy(&proc, q + 8, 8);
    void *inst; memcpy(&inst, q + 24, 8);
    void *icon; memcpy(&icon, q + 32, 8);
    void *cur; memcpy(&cur, q + 40, 8);
    void *bk; memcpy(&bk, q + 48, 8);
    void *mn; memcpy(&mn, q + 56, 8);
    const uint16_t *cls; memcpy(&cls, q + 64, 8);
    return (uint16_t)reg_cls(cls, (wndproc)proc, style, 0, 0, inst, icon, cur, bk, mn, 0);
}
U(RegisterClassA, uint16_t, const uint8_t *c) {   /* WNDCLASS (not EX): same fields but no cbSize/hIconSm */
    if (!c) return 0;
    uint32_t style; memcpy(&style, c, 4);
    void *proc; memcpy(&proc, c + 8, 8);
    void *inst; memcpy(&inst, c + 24, 8);
    void *icon; memcpy(&icon, c + 32, 8);
    void *cur; memcpy(&cur, c + 40, 8);
    void *bk; memcpy(&bk, c + 48, 8);
    void *mn; memcpy(&mn, c + 56, 8);
    const char *cls; memcpy(&cls, c + 64, 8);
    uint16_t n[128]; u16_from_a(n, cls, 128);
    return (uint16_t)reg_cls(n, (wndproc)proc, style, 0, 0, inst, icon, cur, bk, mn, 0);
}
/* x64 has 8-byte pointers, so the layout of these two is style at 0 and the window procedure at 8;
 * the 32-bit offsets (proc at 4, name at 60/64-minus-4) belong to a 32-bit build and are what an
 * EXE linked for 64-bit never has. */
U(RegisterClassW, uint16_t, const uint8_t *c) {
    if (!c) return 0;
    uint32_t style; memcpy(&style, c, 4);
    void *proc; memcpy(&proc, c + 8, 8);
    void *inst; memcpy(&inst, c + 24, 8);
    void *icon; memcpy(&icon, c + 32, 8);
    void *cur; memcpy(&cur, c + 40, 8);
    void *bk; memcpy(&bk, c + 48, 8);
    void *mn; memcpy(&mn, c + 56, 8);
    const uint16_t *cls; memcpy(&cls, c + 64, 8);
    return (uint16_t)reg_cls(cls, (wndproc)proc, style, 0, 0, inst, icon, cur, bk, mn, 0);
}
/* WNDCLASSEXA: WNDCLASSEXW with char* names. Same offsets, cbSize first. */
U(RegisterClassExA, uint16_t, const uint8_t *c) {
    if (!c || *(const uint32_t *)c < 48) return 0;
    uint32_t style; memcpy(&style, c + 4, 4);
    void *proc; memcpy(&proc, c + 8, 8);
    void *inst; memcpy(&inst, c + 24, 8);
    void *icon; memcpy(&icon, c + 32, 8);
    void *cur; memcpy(&cur, c + 40, 8);
    void *bk; memcpy(&bk, c + 48, 8);
    void *mn; memcpy(&mn, c + 56, 8);
    const char *cls; memcpy(&cls, c + 64, 8);
    uint16_t n[128]; u16_from_a(n, cls, 128);
    return (uint16_t)reg_cls(n, (wndproc)proc, style, 0, 0, inst, icon, cur, bk, mn, 0);
}
U(UnregisterClassW, int, const uint16_t *n, void *inst) { int i = cls_find(n); if (i >= 0) g_cls[i].used = 0; return 1; }
U(UnregisterClassA, int, const char *n, void *inst) { uint16_t b[128]; u16_from_a(b, n, 128); return w_user32_UnregisterClassW(b, inst); }

U(CreateWindowExW, void *, uint32_t ex, const uint16_t *cls, const uint16_t *title, uint32_t style, int x, int y, int w, int h, void *parent, void *menu, void *inst, void *param) {
    if (lg_trace()) fprintf(stderr, "u32: CreateWindowExW %p\n", (void *)cls);
    return create_win(ex, cls, title, style, x, y, w, h, parent, menu, inst, param, 0);
}
U(CreateWindowExA, void *, uint32_t ex, const char *cls, const char *title, uint32_t style, int x, int y, int w, int h, void *parent, void *menu, void *inst, void *param) {
    return create_win(ex, cls, title, style, x, y, w, h, parent, menu, inst, param, 1);
}
U(CreateWindowW, void *, const uint16_t *cls, const uint16_t *t, uint32_t s, int x, int y, int w, int h, void *p, void *m, void *i, void *q) { return create_win(0, cls, t, s, x, y, w, h, p, m, i, q, 0); }
U(CreateWindowA, void *, const char *cls, const char *t, uint32_t s, int x, int y, int w, int h, void *p, void *m, void *i, void *q) { return create_win(0, cls, t, s, x, y, w, h, p, m, i, q, 1); }

U(DestroyWindow, int, void *h) { lgwin *w = lg_win(h); if (!w) return 0; destroy_win(w); return 1; }
U(IsWindow, int, void *h) { return lg_win(h) != 0; }
U(IsWindowVisible, int, void *h) { lgwin *w = lg_win(h); return w && w->shown; }
U(GetParent, void *, void *h) { lgwin *w = lg_win(h); return w ? w->parent : 0; }
/* The sibling and child walks.  A list here is in Z order with the newest window first - mkwin
 * prepends a child and plat.c prepends a top - so GW_HWNDFIRST is the head of the list, GW_CHILD the
 * head of a parent's kids, and GW_HWNDNEXT the link after.  A top window's list belongs to plat.c,
 * which is why the head comes from lg_top() and not from w->next. */
U(GetWindow, void *, void *h, uint32_t cmd) {
    lgwin *w = lg_win(h);
    if (!w) return 0;
    lgwin *head = w->parent ? w->parent->kids : lg_top();
    switch (cmd) {
    case 0: return head;                                            /* GW_HWNDFIRST */
    case 1: { lgwin *q = w; while (q->next) q = q->next; return q; } /* GW_HWNDLAST */
    case 2: return w->next;                                         /* GW_HWNDNEXT */
    case 3: { for (lgwin *q = head; q; q = q->next) if (q->next == w) return q; return 0; }  /* GW_HWNDPREV */
    case 4: return 0;                                               /* GW_OWNER: no window here is owned */
    case 5: return w->kids;                                         /* GW_CHILD */
    default: return 0;                                             /* GW_ENABLEDPOPUP */
    }
}
/* A child's control id is the hMenu its CreateWindow was given - the same field the list view reads
 * as its own id - and a top window has none: GetDlgCtrlID answers 0 for it, as Windows does. */
U(GetDlgCtrlID, int, void *h) { lgwin *w = lg_win(h); return w && w->parent ? (int)(intptr_t)w->menu : 0; }
U(IsChild, int, void *ph, void *ch) {
    lgwin *p = lg_win(ph), *c = lg_win(ch);
    if (!p || !c) return 0;
    for (lgwin *q = c->parent; q; q = q->parent) if (q == p) return 1;
    return 0;
}
/* Reparenting moves a window between two child lists, or between a child list and the top list -
 * which is plat.c's, so it is left (lp_close) or joined (lp_attach) through the platform layer
 * rather than by writing w->next by hand. */
U(SetParent, void *, void *h, void *np) {
    lgwin *w = lg_win(h);
    if (!w) return 0;
    lgwin *p = lg_win(np), *old = w->parent;
    if (old == p) return old;
    if (old) { lgwin **q = &old->kids; while (*q && *q != w) q = &(*q)->next; if (*q) *q = w->next; }
    else if (p) lp_close(w);                     /* a top window becoming a child keeps no SDL window */
    w->parent = p;
    if (p) { w->client = 1; w->next = p->kids; p->kids = w; }
    else { w->client = 0; free(w->px); w->px = 0; lp_attach(w); }
    return old;
}
/* The screen origin of a window's window rect: a child's x/y is relative to its parent's
 * client area, so the chain has to be summed - each ancestor contributes its own x/y, and
 * nothing else (the menu bar is not part of the window rect). */
static void win_origin(lgwin *w, int *x, int *y) { int ox = 0, oy = 0; for (; w; w = w->parent) { ox += w->x; oy += w->y; } *x = ox; *y = oy; }
/* The screen origin of a window's CLIENT area, which is what a child's coordinates, a WM_*
 * lParam point and ClientToScreen are all relative to: the window origin plus the non-client
 * strip this layer draws at the top of the surface (the menu bar, mh). A child has mh 0, a top
 * window with a menu has MENU_BAR_H - and only the sum over the whole parent chain is right:
 * reading one level made a grandchild's coordinates wrong by everything above its parent. */
static void win_client_origin(lgwin *w, int *x, int *y) { int ox = 0, oy = 0; for (lgwin *k = w; k; k = k->parent) { ox += k->x; oy += k->y + k->mh; } *x = ox; *y = oy; }
U(MapWindowPoints, int, void *from, void *to, int32_t *pts, uint32_t n) {
    lgwin *a = lg_win(from), *b = lg_win(to);
    int ax = 0, ay = 0, bx = 0, by = 0;
    if (a) win_client_origin(a, &ax, &ay);
    if (b) win_client_origin(b, &bx, &by);
    int dx = ax - bx, dy = ay - by;
    for (uint32_t i = 0; pts && i < n; i++) { pts[2 * i] += dx; pts[2 * i + 1] += dy; }
    return (int)(((uint32_t)(uint16_t)dy << 16) | (uint16_t)dx);   /* the offset, packed as Windows packs it */
}
U(GetWindowThreadProcessId, uint32_t, void *h, uint32_t *pid) {
    uint32_t (*tf)(void) = (uint32_t (*)(void))w64_native_fn("KERNEL32.dll", "GetCurrentThreadId");
    uint32_t (*pf)(void) = (uint32_t (*)(void))w64_native_fn("KERNEL32.dll", "GetCurrentProcessId");
    if (pid) *pid = pf ? pf() : 0;
    return tf ? tf() : 0;
}
U(GetDesktopWindow, void *, void) { static lgwin d; d.magic = LGW_MAGIC; d.cw = 1920; d.ch = 1080; return &d; }
U(GetTopWindow, void *, void *h) {
    if (!h) {
        for (lgwin *w = g_all; w; w = w->allnext)
            if (!w->dead && !w->parent && w->shown) return w;
        return g_all;
    }
    lgwin *w = lg_win(h);
    return w ? w->kids : 0;
}

U(ShowWindow, int, void *h, int cmd) {
    lgwin *w = lg_win(h); if (!w) return 0;
    int was = w->shown;
    int show = !(cmd == 0 || cmd == 4);
    /* SW_MAXIMIZE 3 and SW_SHOWMAXIMIZED 3 / SW_MINIMIZE 6 / SW_SHOWMINIMIZED 2 are the states
     * IsZoomed and IsIconic answer about; SW_RESTORE 9 and SW_SHOWNORMAL 1 clear both */
    if (cmd == 3) { w->zoomed = 1; w->iconic = 0; }
    else if (cmd == 2 || cmd == 6 || cmd == 7) { w->iconic = 1; w->zoomed = 0; }
    else if (cmd == 1 || cmd == 9 || cmd == 5 || cmd == 8 || cmd == 10) { w->zoomed = 0; w->iconic = 0; }
    if (w->client) { w->shown = show; }
    else { w->shown = show; lp_show(w, show); if (show) lp_present(w); }
    if (was != show) lg_send(w, 0x0018, show, 0);
    if (show) { if (!w->client) { int cw, ch; lg_client_size(w, &cw, &ch); lg_send(w, 0x0005, 0, (int64_t)(uint32_t)ch << 16 | (uint32_t)cw); } lg_invalidate(w, 0, 1); }
    return was;
}
/* IsZoomed / IsIconic: the window state the last ShowWindow set.  There is no window manager here
 * to change it behind the program's back, so remembering the request is the whole answer - and it
 * is the right one, where answering always-0 would be wrong the moment a program maximises. */
U(IsZoomed, int32_t, void *h) { lgwin *w = lg_win(h); return w && w->zoomed; }
U(ShowWindowAsync, int, void *h, int c) { return w_user32_ShowWindow(h, c); }
/* ---- window properties (GetPropW / SetPropW / RemovePropW) ----
 * A property is a name (a string, matched case-insensitively as Windows does, or an integer atom
 * below 0x10000) and one value per window.  Programs use them to hang their own object off someone
 * else's window - a subclass's state off the control it subclasses, a dialog's data off its hwnd -
 * so the list belongs to the window and goes away with it in destroy_win.  SetPropW on a name that
 * exists replaces the value (it does not add a second entry), and returns 0 only on failure. */
static int prop_atom(const uint16_t *n) { return (uintptr_t)n < 0x10000; }   /* an ATOM, not a pointer */
static int prop_same(const uint16_t *a, const uint16_t *b) {
    if (prop_atom(a) || prop_atom(b)) return (uintptr_t)a == (uintptr_t)b;   /* atoms compare by value */
    for (;; a++, b++) { uint16_t x = *a, y = *b; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0; if (!x) return 1; }
}
/* the name an entry owns: a string was copied at Set time, an atom is the caller's number */
static void prop_free(lgprop *p) { if (!prop_atom(p->name)) free(p->name); free(p); }
U(GetPropW, void *, void *h, const uint16_t *n) {
    lgwin *w = lg_win(h); if (!w || !n) return 0;
    for (lgprop *p = w->props; p; p = p->next) if (prop_same(p->name, n)) return p->val;
    return 0;
}
U(SetPropW, int, void *h, const uint16_t *n, void *v) {
    lgwin *w = lg_win(h); if (!w || !n) return 0;
    for (lgprop *p = w->props; p; p = p->next) if (prop_same(p->name, n)) { p->val = v; return 1; }
    lgprop *p = calloc(1, sizeof *p); if (!p) return 0;
    if (prop_atom(n)) p->name = (uint16_t *)n;
    else { int k = u16_len(n); p->name = malloc((size_t)(k + 1) * 2); if (!p->name) { free(p); return 0; }
        memcpy(p->name, n, (size_t)(k + 1) * 2); }
    p->val = v; p->next = w->props; w->props = p;
    return 1;
}
U(RemovePropW, void *, void *h, const uint16_t *n) {
    lgwin *w = lg_win(h); if (!w || !n) return 0;
    for (lgprop **pp = &w->props; *pp; pp = &(*pp)->next) if (prop_same((*pp)->name, n)) {
        lgprop *p = *pp; void *v = p->val; *pp = p->next; prop_free(p); return v; }
    return 0;
}
U(GetPropA, void *, void *h, const char *n) {    /* the ANSI forms convert the name and share the list */
    uint16_t b[256]; if (!n) return 0; u16_from_a(b, n, 256); return w_user32_GetPropW(h, b);
}
U(SetPropA, int, void *h, const char *n, void *v) { uint16_t b[256]; if (!n) return 0; u16_from_a(b, n, 256); return w_user32_SetPropW(h, b, v); }
U(RemovePropA, void *, void *h, const char *n) { uint16_t b[256]; if (!n) return 0; u16_from_a(b, n, 256); return w_user32_RemovePropW(h, b); }

U(UpdateWindow, int, void *h) { lgwin *w = lg_win(h); if (!w) return 0; if (w->dirty) lg_send(w, 0x000f, 0, 0); lp_present(w); return 1; }
U(InvalidateRect, int, void *h, const int32_t *r, int erase) { lgwin *w = lg_win(h); if (w) lg_invalidate(w, r, erase); return 1; }
/* RedrawWindow is InvalidateRect plus the "do it now" flags: RDW_INVALIDATE marks the window
 * dirty, RDW_UPDATENOW delivers the WM_PAINT immediately, RDW_ERASE asks for the background
 * first. A control that repaints its band after a layout change calls this with
 * RDW_INVALIDATE|RDW_UPDATENOW|RDW_ERASE|RDW_ALLCHILDREN, so dropping the children walk would
 * leave the toolbar's buttons unpainted after every resize. */
U(RedrawWindow, int, void *h, const int32_t *r, void *rgn, uint32_t f) {
    lgwin *w = lg_win(h); if (!w) return 0;
    if (f & 0x0001) lg_invalidate(w, r, (f & 0x0004) != 0);   /* RDW_INVALIDATE | RDW_ERASE */
    if (f & 0x0080) w_user32_UpdateWindow(h);                  /* RDW_UPDATENOW */
    if (f & 0x0400) { for (lgwin *k = w->kids; k; k = k->next) w_user32_RedrawWindow(k, r, rgn, f); }   /* RDW_ALLCHILDREN */
    (void)rgn;
    return 1;
}
/* AdjustWindowRect grows a client rectangle into a window rectangle by the non-client area.
 * This layer has no border or caption - the window rect IS the client rect plus the menu bar
 * strip - so the only adjustment is the menu bar, and only when the caller says there is one.
 * comctl32 asks for it when it sizes a toolbar to fit its buttons. */
U(AdjustWindowRect, int, int32_t *r, uint32_t style, int menu) {
    if (!r) return 0;
    if (menu) r[3] += 20;   /* MENU_BAR_H: the menu strip this layer draws at the top of the surface */
    (void)style;
    return 1;
}
U(AdjustWindowRectEx, int, int32_t *r, uint32_t style, int menu, uint32_t ex) { (void)ex; return w_user32_AdjustWindowRect(r, style, menu); }
/* EnableWindow: WS_DISABLED lives in the window's style, and a disabled window drops its input.
 * The style bit is the whole state - IsWindowEnabled reads it back, which is what a toolbar
 * checks before it grays a button. */
U(EnableWindow, int, void *h, int en) {
    lgwin *w = lg_win(h); if (!w) return 0;
    int was = !(w->style & 0x08000000);
    if (en) w->style &= ~0x08000000u; else w->style |= 0x08000000u;
    if (was && !en && lg_focus_get() == w) lg_focus_set(0);
    return was;
}
U(IsWindowEnabled, int, void *h) { lgwin *w = lg_win(h); return w && !(w->style & 0x08000000); }
U(GetDoubleClickTime, uint32_t, void) { return 500; }
/* EnumChildWindows walks the child list depth-first, and a callback that returns 0 stops the
 * walk. The list is newest-first, which is the Z order Windows enumerates in. */
U(EnumChildWindows, int, void *parent, int (WINAPI64 *fn)(void *, int64_t), int64_t param) {
    lgwin *p = lg_win(parent); if (!p || !fn) return 0;
    for (lgwin *k = p->kids; k; k = k->next) {
        if (!fn(k, param)) return 0;
        if (!w_user32_EnumChildWindows(k, fn, param)) return 0;
    }
    return 1;
}
/* SubtractRect(r, a, b) = a minus b, and it only succeeds when b takes a whole edge off a -
 * the intersection must span a's full width or its full height. Otherwise a is left alone and
 * the call reports failure, exactly as Windows documents. */
U(SubtractRect, int, int32_t *out, const int32_t *a, const int32_t *b) {
    if (!out || !a || !b) return 0;
    int32_t x0 = a[0] > b[0] ? a[0] : b[0], y0 = a[1] > b[1] ? a[1] : b[1];
    int32_t x1 = a[2] < b[2] ? a[2] : b[2], y1 = a[3] < b[3] ? a[3] : b[3];
    if (x0 >= x1 || y0 >= y1) { memcpy(out, a, 16); return 0; }          /* no overlap: nothing removed */
    if (y0 <= a[1] && y1 >= a[3]) {                                       /* b takes a full-height band */
        if (x0 <= a[0]) { out[0] = x1; out[1] = a[1]; out[2] = a[2]; out[3] = a[3]; return 1; }
        if (x1 >= a[2]) { out[0] = a[0]; out[1] = a[1]; out[2] = x0; out[3] = a[3]; return 1; }
    }
    if (x0 <= a[0] && x1 >= a[2]) {                                       /* b takes a full-width band */
        if (y0 <= a[1]) { out[0] = a[0]; out[1] = y1; out[2] = a[2]; out[3] = a[3]; return 1; }
        if (y1 >= a[3]) { out[0] = a[0]; out[1] = a[1]; out[2] = a[2]; out[3] = y0; return 1; }
    }
    memcpy(out, a, 16);
    return 0;
}
U(InvalidateRgn, int, void *h, void *r, int e) { lgwin *w = lg_win(h); if (w) lg_invalidate(w, 0, e); return 1; }
U(ValidateRect, int, void *h, const int32_t *r) { lgwin *w = lg_win(h); if (w) { w->dirty = 0; w->erase = 0; } return 1; }
U(ValidateRgn, int, void *h, void *r) { return w_user32_ValidateRect(h, 0); }
U(GetUpdateRect, int, void *h, int32_t *r, int erase) { lgwin *w = lg_win(h); int d = w ? w->dirty : 0;
    if (r) { r[0] = r[1] = 0; if (w) { r[2] = w->cw; r[3] = w->ch; } } return d; }
U(GetDC, void *, void *h) { lgwin *w = lg_win(h); if (!w) return lg_dc(0, 0, 0); return lg_dc(w, 0, 0); }
U(GetWindowDC, void *, void *h) { lgwin *w = lg_win(h); return w ? lg_dc_window(w) : lg_dc(0, 0, 0); }
U(GetDCEx, void *, void *h, void *r, uint32_t f) { return w_user32_GetDC(h); }
U(ReleaseDC, int, void *h, gdc *d) { (void)h; lg_dc_free(d); return 1; }
U(WindowFromDC, void *, gdc *d) { (void)d; return 0; }

/* FillRect is USER32's export on Windows even though it is GDI work (the same is true of FrameRect,
 * DrawText and InvertRect) - a program that calls it links against user32, so g32.c publishes the
 * same function a second time under that DLL; the record is built there, where the body lives. */

U(BeginPaint, void *, void *h, uint8_t *ps) {
    lgwin *w = lg_win(h); if (!w || !ps) return 0;
    memset(ps, 0, 72);
    /* Windows erases the background inside BeginPaint when the update region was invalidated
     * with erase set, before handing the DC over - that is why a control can paint only its
     * buttons and still get a filled band.  Consuming the flag without erasing left the surface
     * at whatever it was allocated with (zero, which is black): the toolbar's buttons drew, but
     * the band behind them stayed black.  The flag goes into the DC's fErase too, and the
     * program's own WM_ERASEBKGND still runs if it wants a different fill. */
    int erase = w->erase;
    if (erase) { gdc *ed = lg_dc(w, 0, 0); if (ed) { lg_send(w, 0x0014, (uint64_t)(uintptr_t)ed, 0); lg_dc_free(ed); } }
    gdc *d = lg_dc(w, 0, 0);
    memcpy(ps, &d, 8);
    int32_t r[4] = {0, 0, w->cw, w->ch};
    memcpy(ps + 8, &erase, 4);
    memcpy(ps + 12, r, 16);
    w->dirty = 0; w->erase = 0;
    return d;
}
U(EndPaint, int, void *h, uint8_t *ps) { gdc *d = 0; if (ps) memcpy(&d, ps, 8); if (d) { lg_flush_dc(d); lg_dc_free(d); } return 1; }
U(GetClientRect, int, void *h, int32_t *r) { lgwin *w = lg_win(h); memset(r, 0, 16); if (w) { r[2] = w->cw; r[3] = w->ch; } return 1; }

/* ---- DPI: what the program declared, and what the window actually is ---- */
U(SetProcessDPIAware, int, void) { lp_dpi_set(1); return 1; }
U(GetDpiForWindow, uint32_t, void *h) { lgwin *w = lg_win(h); return (uint32_t)(w ? lp_dpi_of(w) : lp_dpi()); }
U(GetDpiForSystem, uint32_t, void) { return (uint32_t)lp_dpi(); }

/* One monitor: the whole desktop, which is all an emulated desktop has. The rects are in pixels for
 * a DPI-aware process (the ruler it asked for), which is what a DPI-aware program multiplies its
 * layout against; an unaware one keeps logical units, as before. ImGui's example asks
 * MonitorFromPoint for the primary monitor and then GetDpiForMonitor for its scale, so this is the
 * handle that makes a program's own DPI scaling work. */
U(MonitorFromPoint, void *, int32_t x, int32_t y, uint32_t f) { (void)x; (void)y; (void)f; return (void *)1; }
U(MonitorFromRect, void *, int32_t *r, uint32_t f) { (void)r; (void)f; return (void *)1; }
U(MonitorFromWindow, void *, void *h, uint32_t f) { (void)h; (void)f; return (void *)1; }
U(EnumDisplayMonitors, int, void *hdc, void *clip, WINAPI64 int (*fn)(void *, void *, int32_t *, int64_t), int64_t data) {
    int32_t r[4]; int dw = 0, dh = 0; lp_desktop(&dw, &dh);
    r[0] = 0; r[1] = 0; r[2] = dw; r[3] = dh;
    (void)clip;
    if (fn) fn((void *)1, hdc, r, data);
    return 1;
}
U(GetMonitorInfoW, int, void *m, int32_t *mi) {
    if (!mi) return 0;
    int dw = 0, dh = 0; lp_desktop(&dw, &dh);
    mi[2] = 0; mi[3] = 0; mi[4] = dw; mi[5] = dh;      /* rcMonitor */
    mi[6] = 0; mi[7] = 0; mi[8] = dw; mi[9] = dh;      /* rcWork: no taskbar to subtract */
    mi[10] = 1;                                        /* MONITORINFOF_PRIMARY */
    return 1;
}
/* GetWindowRect is in SCREEN coordinates, and a child's (x, y) is relative to its parent's
 * client area - so a child's rect is its parent's client origin plus its own offset. Reading
 * w->x/w->y directly (as if every window were top-level) put a grandchild at its own offset
 * from the desktop corner, and comctl32's ReBar, which positions its bands from
 * GetWindowRect -> MapWindowPoints, drifted by the whole panel origin. */
U(GetWindowRect, int, void *h, int32_t *r) {
    lgwin *w = lg_win(h); memset(r, 0, 16); if (!w) return 1;
    /* r[0] below already adds w->x, so the parent's client origin is the whole offset for a child
     * and nothing at all for a top-level window - setting it to w->x doubled the position. */
    int ox = 0, oy = 0;
    if (w->parent) win_client_origin(w->parent, &ox, &oy);
    r[0] = ox + w->x; r[1] = oy + w->y; r[2] = r[0] + w->ww; r[3] = r[1] + w->wh;
    return 1;
}
U(ClientToScreen, int, void *h, int32_t *p) { lgwin *w = lg_win(h); if (w) { int ox, oy; win_client_origin(w, &ox, &oy); p[0] += ox; p[1] += oy; } return 1; }
U(ScreenToClient, int, void *h, int32_t *p) { lgwin *w = lg_win(h); if (w) { int ox, oy; win_client_origin(w, &ox, &oy); p[0] -= ox; p[1] -= oy; } return 1; }

/* A move or resize is a message exchange, not just a field write: comctl32's ReBar and Toolbar
 * constrain their own height in WM_WINDOWPOSCHANGING and lay their bands out in
 * WM_WINDOWPOSCHANGED, so a SetWindowPos that only set w->x/w->ww left them at their default
 * size with nothing inside. WINDOWPOS is 5 pointers/ints: hwnd, after, x, y, cx, cy, flags -
 * the program may rewrite it in the CHANGING message, so read it back before applying. */
U(SetWindowPos, int, void *h, void *after, int x, int y, int cw, int ch, uint32_t f) {
    lgwin *w = lg_win(h); if (!w) return 0;
    if (!(f & 1) && combo_w(w)) ch = combo_h(ch);
    struct { void *hwnd, *after; int32_t x, y, cx, cy; uint32_t flags; } wp =
        { h, after, x, y, cw, ch, f };
    if (!(f & 0x0400)) lg_send(w, 0x0046, 0, (int64_t)(uintptr_t)&wp);   /* WM_WINDOWPOSCHANGING */
    x = wp.x; y = wp.y; cw = wp.cx; ch = wp.cy; f = wp.flags;
    int ow = w->ww, oh = w->wh;
    if (!(f & 2)) { w->x = x; w->y = y; }
    if (!(f & 1)) {
        w->ww = w->cw = cw > 0 ? cw : 1; w->wh = ch > 0 ? ch : 1;
        w->ch = w->wh - w->mh; if (w->ch < 1) w->ch = 1;
        if (w->client) { free(w->px); w->px = calloc((size_t)w->cw * w->ch, 4); } else lp_resize(w);
    }
    /* Compare against the WINDOW size, not the client height: for a window with a menu bar
     * ch is always wh - mh, so "oh != w->ch" was true on every call and every position change
     * looked like a resize. */
    if (ow != w->ww || oh != w->wh) lg_send(w, 0x0005, 0, (int64_t)(uint32_t)w->ch << 16 | (uint32_t)w->cw);
    if (!w->client) lp_sync(w);
    if (f & 0x40) w_user32_ShowWindow(h, 5); else if (f & 0x80) w_user32_ShowWindow(h, 0);
    lg_invalidate(w, 0, 1);
    if (!(wp.flags & 0x0400)) lg_send(w, 0x0047, 0, (int64_t)(uintptr_t)&wp);   /* WM_WINDOWPOSCHANGED */
    return 1;
}
U(MoveWindow, int, void *h, int x, int y, int cw, int ch, int repaint) { return w_user32_SetWindowPos(h, 0, x, y, cw, ch, repaint ? 0x14 : 0x04); }
/* A batch of SetWindowPos calls, applied when the batch ends: a program that lays out a dialog's
 * controls defers each move so the whole set lands at once, and reads the returned HDWP back for
 * the next call - so DeferWindowPos has to answer with the same block it was given, and 0 (which
 * cancels the batch) only when the block cannot be grown. */
typedef struct { void *h; void *after; int x, y, cw, ch; uint32_t f; } dpos;
typedef struct { int n, cap; dpos *v; } hdwp;
U(BeginDeferWindowPos, void *, int n) {
    hdwp *b = calloc(1, sizeof *b);
    if (!b) return 0;
    b->cap = n > 0 ? n : 8;
    b->v = calloc((size_t)b->cap, sizeof(dpos));
    if (!b->v) { free(b); return 0; }
    return b;
}
U(DeferWindowPos, void *, void *hd, void *h, void *after, int x, int y, int cw, int ch, uint32_t f) {
    hdwp *b = hd;
    if (!b || !lg_win(h)) return hd;
    if (b->n == b->cap) {
        int cap = b->cap * 2;
        dpos *v = realloc(b->v, (size_t)cap * sizeof(dpos));
        if (!v) return 0;
        b->v = v; b->cap = cap;
    }
    dpos *e = &b->v[b->n++];
    e->h = h; e->after = after; e->x = x; e->y = y; e->cw = cw; e->ch = ch; e->f = f;
    return b;
}
U(EndDeferWindowPos, int, void *hd) {
    hdwp *b = hd;
    if (!b) return 0;
    for (int i = 0; i < b->n; i++) {
        dpos *e = &b->v[i];
        w_user32_SetWindowPos(e->h, e->after, e->x, e->y, e->cw, e->ch, e->f);
    }
    free(b->v); free(b);
    return 1;
}
U(BringWindowToTop, int, void *h) { return 1; }
U(SetForegroundWindow, int, void *h) { lgwin *w = lg_win(h); if (w) { lg_focus_set(w); lg_active(w, 1); } return 1; }
U(SetActiveWindow, void *, void *h) { lgwin *o = lg_focus_get(); w_user32_SetForegroundWindow(h); return o; }
U(GetActiveWindow, void *, void) { lgwin *w = lg_focus_get(); return w ? w : 0; }
U(GetForegroundWindow, void *, void) { return w_user32_GetActiveWindow(); }
U(SetFocus, void *, void *h) { lgwin *w = lg_win(h); lg_focus_set(w); return w; }
U(GetFocus, void *, void) { return lg_focus_get(); }
U(SetCapture, void *, void *h) { lgwin *o = lg_capture_get(); lg_capture_set(lg_win(h)); return o; }
U(ReleaseCapture, int, void) { lg_capture_set(0); return 1; }
U(GetCapture, void *, void) { return lg_capture_get(); }

/* A program asks to be told once when the pointer leaves its client area: TME_LEAVE arms it, and
 * TME_CANCEL (which comes with TME_LEAVE set: 0x80000002) takes the request back. The platform layer
 * posts the WM_MOUSELEAVE and clears the arm - one answer per request, as Windows does, because
 * Dear ImGui re-arms on every WM_MOUSEMOVE and treats a stray answer as "the pointer left". */
U(TrackMouseEvent, int, const uint8_t *p) {
    if (!p) return 0;
    uint32_t flags; void *h;
    memcpy(&flags, p + 4, 4); memcpy(&h, p + 8, 8);
    lgwin *w = lg_win(h);
    if (w && (flags & 2)) w->trk = !(flags & 0x80000000);
    return 1;
}

void lg_active(lgwin *w, int on) {
    if (!lg_win(w)) return;
    lg_send(w, 0x0006, on, 0);
    if (on) { lgwin *f = lg_win(w->lastf); lg_focus_set(f && f->parent == w ? f : w); }
}

U(SetWindowTextW, int, void *h, const uint16_t *t) { lgwin *w = lg_win(h); if (!w) return 0; lg_send(w, 0x000c, 0, (int64_t)(uintptr_t)t); return 1; }
U(SetWindowTextA, int, void *h, const char *t) { uint16_t b[512]; u16_from_a(b, t, 512); return w_user32_SetWindowTextW(h, b); }
U(GetWindowTextW, int, void *h, uint16_t *o, int n) { return (int)w_user32_SendMessageW(h, 0x000d, (uint64_t)n, (int64_t)(uintptr_t)o); }
U(GetWindowTextA, int, void *h, char *o, int n) { uint16_t b[512]; int k = w_user32_GetWindowTextW(h, b, n > 0 && n < 512 ? n : 512);
    for (int i = 0; i < k; i++) o[i] = (char)(b[i] < 128 ? b[i] : '?'); if (n > 0) o[k < n ? k : n - 1] = 0; return k; }
U(GetWindowTextLengthW, int, void *h) { return (int)w_user32_SendMessageW(h, 0x000e, 0, 0); }
/* Walking a string one character at a time. These are single-byte/UTF-16 steps: a DBCS lead byte
 * would be two, and no program on this ladder asks for a DBCS code page. CharPrev at the start of
 * the string is the start, never one before it - 7-Zip's DLL dereferences what CharPrevExA returns. */
U(CharNextA, char *, const char *s) { return (char *)(s && *s ? s + 1 : s); }
U(CharPrevA, char *, const char *start, const char *cur) { return (char *)(cur > start ? cur - 1 : start); }
U(CharNextExA, char *, uint16_t cp, const char *s, uint32_t f) { (void)cp; (void)f; return w_user32_CharNextA(s); }
U(CharPrevExA, char *, uint16_t cp, const char *start, const char *cur, uint32_t f) { (void)cp; (void)f; return w_user32_CharPrevA(start, cur); }
U(CharNextW, uint16_t *, const uint16_t *s) { return (uint16_t *)(s && *s ? s + 1 : s); }
U(CharPrevW, uint16_t *, const uint16_t *start, const uint16_t *cur) { return (uint16_t *)(cur > start ? cur - 1 : start); }
U(GetWindowTextLengthA, int, void *h) { return w_user32_GetWindowTextLengthW(h); }
U(SetClassNameW, int, void *h, const uint16_t *n) { return 0; }
U(GetClassNameW, int, void *h, uint16_t *o, int n) { lgwin *w = lg_win(h); if (!w) return 0; int k = u16_len(w->cls); if (k > n - 1) k = n - 1; memcpy(o, w->cls, (size_t)k * 2); o[k] = 0; return k; }
U(GetClassNameA, int, void *h, char *o, int n) { uint16_t b[128]; int k = w_user32_GetClassNameW(h, b, 128); for (int i = 0; i < k && i < n - 1; i++) o[i] = (char)b[i]; if (n) o[k < n ? k : n - 1] = 0; return k; }

U(SendMessageW, int64_t, void *h, uint32_t m, uint64_t wp, int64_t lp) { return lg_send(lg_win(h), m, wp, lp); }
U(SendMessageA, int64_t, void *h, uint32_t m, uint64_t wp, int64_t lp) { return lg_send(lg_win(h), m, wp, lp); }
U(PostMessageW, int, void *h, uint32_t m, uint64_t wp, int64_t lp) { if (h && (uintptr_t)h != 0xffff && !lg_win(h)) return 0; lg_post((uint64_t)(uintptr_t)h, m, wp, lp); return 1; }
U(PostMessageA, int, void *h, uint32_t m, uint64_t wp, int64_t lp) { return w_user32_PostMessageW(h, m, wp, lp); }
U(SendNotifyMessageW, int, void *h, uint32_t m, uint64_t a, int64_t b) { lg_send(lg_win(h), m, a, b); return 1; }
U(PostQuitMessage, void, int code) { if (lg_trace()) fprintf(stderr, "u32: PostQuitMessage %d\n", code);
    g_quit = 1; g_quit_code = code; }
U(CallWindowProcW, int64_t, wndproc p, void *h, uint32_t m, uint64_t a, int64_t b) { if (p) return WCALL(p, h, m, a, b); return lg_defp(lg_win(h), m, a, b); }
U(CallWindowProcA, int64_t, wndproc p, void *h, uint32_t m, uint64_t a, int64_t b) { return w_user32_CallWindowProcW(p, h, m, a, b); }
U(DefWindowProcW, int64_t, void *h, uint32_t m, uint64_t a, int64_t b) { return lg_defp(lg_win(h), m, a, b); }
U(DefWindowProcA, int64_t, void *h, uint32_t m, uint64_t a, int64_t b) { return lg_defp(lg_win(h), m, a, b); }
U(DefDlgProcW, int64_t, void *h, uint32_t m, uint64_t a, int64_t b) { return lg_defp(lg_win(h), m, a, b); }

/* Windows translates a key message here because it owns the keyboard layout. Linux does not: SDL
 * sends SDL_EVENT_TEXT_INPUT with the character the layout actually produced (dead keys and IME
 * included) and plat.c queues that as WM_CHAR next to the WM_KEYDOWN, which is the same order a
 * Windows program sees. Translating again would deliver every character twice. */
U(TranslateMessage, int, const msg64 *m) { (void)m; return 0; }

/* Every live window, for diagnostics that must see children too (plat.c's DAISY_TRACE_WIN). */
lgwin *u_all_windows(void) { return g_all; }

/* the paint message Windows makes up when a window is invalid */
static int paint_msg(msg64 *o, void *hwnd) {
    lgwin *list = g_all;
    for (lgwin *w = list; w; w = w->allnext) {
        if (w->magic != LGW_MAGIC || w->dead || !w->dirty) continue;
        if (hwnd && (void *)w != hwnd) continue;
        if (!w->shown) { w->dirty = 0; continue; }
        memset(o, 0, sizeof *o); o->h = w; o->m = 0x000f; o->t = (uint32_t)lg_now();
        return 1;
    }
    return 0;
}

/* WM_QUIT is a thread message, not a window's, and it is consumed when it is taken: PostQuitMessage
 * raises a flag, the next PeekMessage or GetMessage that asks for everything hands the message over
 * once, and the flag is gone with it.
 *
 * Handing it over again is not the harmless repetition it looks like. A program's loop is
 *
 *     while (::PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { dispatch; if (msg.message == WM_QUIT)
 *     done = true; }
 *
 * and it only reaches the test when PeekMessage reports the queue empty. A quit that never leaves
 * the queue keeps the inner loop turning, so `done` is set and the program never looks at it - this
 * is exactly where Dear ImGui's DX9 example sat: its window closed at 200 ms, the WM_QUIT reached
 * it, and the loop kept spinning on a destroyed window until the process was killed. */
static int quit_msg(msg64 *o, int remove) {
    memset(o, 0, sizeof *o); o->m = 0x0012; o->w = (uint64_t)(int64_t)g_quit_code;
    if (remove) g_quit = 0;                          /* taking it is what ends the quit */
    return 1;
}

static int take_msg(msg64 *o, void *hwnd, uint32_t lo, uint32_t hi, int remove) {
    int want = !hwnd && (!lo || (lo <= 0x0012 && hi >= 0x0012));   /* WM_QUIT has no window */
    if (q_pop(o, hwnd, lo, hi, remove)) return 1;
    if (g_quit && want) return quit_msg(o, remove);
    if ((!lo || (lo <= 0x113 && hi >= 0x113)) && g_ntm) { lg_timers(); if (q_pop(o, hwnd, lo, hi, remove)) return 1; }
    if ((!lo || (lo <= 0xf && hi >= 0xf)) && paint_msg(o, hwnd)) return 1;
    return 0;
}

/* The rm argument is PM_REMOVE (0x0001) or PM_NOREMOVE (0): a caller that only looks must not take
 * the message away, or the next PeekMessage finds an empty queue and the program drops the input. */
U(PeekMessageW, int, msg64 *o, void *h, uint32_t lo, uint32_t hi, uint32_t rm) {
    lp_pump(0);
    if (take_msg(o, h, lo, hi, (int)(rm & 1))) return 1;
    lp_present_all();
    return 0;
}
U(PeekMessageA, int, msg64 *o, void *h, uint32_t lo, uint32_t hi, uint32_t rm) { return w_user32_PeekMessageW(o, h, lo, hi, rm); }
U(GetMessageW, int, msg64 *o, void *h, uint32_t lo, uint32_t hi) {
    for (;;) {
        if (take_msg(o, h, lo, hi, 1)) {
            if (o->m == 0x0012) return 0;            /* the quit itself is what ends a GetMessage loop */
            return 1;
        }
        lp_pump(4);
    }
}
U(GetMessageA, int, msg64 *o, void *h, uint32_t lo, uint32_t hi) { return w_user32_GetMessageW(o, h, lo, hi); }
U(WaitMessage, int, void) { lp_pump(8); return 1; }
static int64_t disp(msg64 *m) {
    if (!m) return 0;
    /* DispatchMessage of WM_QUIT does nothing on Windows: the flag was already consumed when the
     * message was taken, and a program can dispatch a queue it read with PM_NOREMOVE. */
    if (m->m == 0x0012) return 0;
    return lg_send(lg_win(m->h), m->m, m->w, m->l);
}
U(DispatchMessageW, int64_t, msg64 *m) { return disp(m); }
U(DispatchMessageA, int64_t, msg64 *m) { return disp(m); }
U(GetMessageTime, int, void) { return (int)lg_now(); }
U(GetMessagePos, uint32_t, void) { return (uint32_t)((uint32_t)(uint16_t)g_lp_my << 16 | (uint16_t)g_lp_mx); }
U(GetMessageExtraInfo, int64_t, void) { return 0; }

/* ---- timers ---- */
uint64_t lg_set_timer(void *h, uint64_t id, uint32_t ms, void *cb);
int lg_kill_timer(void *h, uint64_t id);
U(SetTimer, uint64_t, void *h, uint64_t id, uint32_t ms, void *cb) { return lg_set_timer(h, id, ms, cb); }
U(KillTimer, int, void *h, uint64_t id) { return lg_kill_timer(h, id); }

/* ---- input state ---- */
U(GetAsyncKeyState, int16_t, int vk) {
    if (vk <= 0 || vk >= 512) return 0;
    int16_t r = (int16_t)(g_lp_down[vk] ? 0x8000 : 0);
    if (g_lp_down[vk]) g_lp_down[vk] = 0x10000 | 1;
    return r;
}
U(GetKeyState, int16_t, int vk) { return vk > 0 && vk < 512 && g_lp_down[vk] ? (int16_t)0x8000 : 0; }
U(GetKeyboardState, int, uint8_t *o) { for (int i = 0; i < 256; i++) o[i] = (uint8_t)(g_lp_down[i] ? 0x80 : 0); return 1; }
U(GetKeyNameTextW, int, int32_t lp, uint16_t *o, int n) { if (n > 0) o[0] = 0; return 0; }
/* MapVirtualKeyW: vk -> character (MAPVK_VK_TO_CHAR, 2) is what a menu or an accelerator table
 * asks to print a shortcut or to match one; vk -> scan code (0) and the reverse (1) have no
 * meaning without real hardware scancodes, and Windows itself returns 0 for a key it cannot
 * map.  Only the printable set is answered, and it is answered exactly (letters uppercase, as
 * Windows does - the shift state is the caller's business), because a wrong character would
 * silently break a shortcut match. */
U(MapVirtualKeyW, uint32_t, uint32_t code, uint32_t type) {
    if (type == 2) {                                       /* MAPVK_VK_TO_CHAR */
        if ((code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9')) return code;
        if (code >= 0x70 && code <= 0x87) return 0;         /* F1..F24 have no character */
        switch (code) {
        case 0x08: return 8;  case 0x09: return 9;  case 0x0d: return 13; case 0x1b: return 27;
        case 0x20: return ' '; case 0x21: return 0; case 0x22: return 0;
        case 0x6a: return '*'; case 0x6b: return '+'; case 0x6d: return '-'; case 0x6e: return '.';
        case 0x6f: return '/'; case 0xba: return ';'; case 0xbb: return '='; case 0xbc: return ',';
        case 0xbd: return '-'; case 0xbe: return '.'; case 0xbf: return '/'; case 0xc0: return '`';
        case 0xdb: return '['; case 0xdc: return '\\'; case 0xdd: return ']'; case 0xde: return '\'';
        default: return 0;
        }
    }
    if (type == 0) {                                       /* MAPVK_VK_TO_VSC */
        if ((code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9')) return code;
        switch (code) { case 0x0d: return 0x1c; case 0x1b: return 1; case 0x20: return 0x39;
                        case 0x08: return 0x0e; case 0x09: return 0x0f; case 0x28: return 0x50;
                        case 0x26: return 0x48; case 0x25: return 0x4b; case 0x27: return 0x4d; }
        if (code >= 0x70 && code <= 0x87) return 0x3b + (code - 0x70);
        return 0;
    }
    return 0;
}
U(GetCursorPos, int, int32_t *p) { if (p) { p[0] = g_lp_mx; p[1] = g_lp_my; } return 1; }
/* ---- scroll bars ----
 * The numbers a window keeps for SB_HORZ/SB_VERT, plus a thin overlay paint. GetClientRect is
 * not inset: the bar sits on the last SB_THIN pixels of the client in COLOR_BTNFACE with a 1px
 * COLOR_WINDOWFRAME border and a COLOR_WINDOWFRAME thumb, the way an Omarchy overlay scrollbar
 * looks, not a 16px Win9x elevator. SM_CXVSCROLL stays 17 so 7-Zip's toolbar layout (which
 * sizes from that metric) does not collapse. A SCROLLINFO is {cbSize, fMask, nMin, nMax, nPage,
 * nPos, nTrackPos} of 7 ints, and fMask says which fields the caller owns: SIF_RANGE 1, SIF_PAGE
 * 2, SIF_POS 4, SIF_DISABLENOSCROLL 8, SIF_TRACKPOS 16, SIF_ALL 23. SetScrollInfo returns the
 * position, GetScrollInfo returns non-zero (and sets nTrackPos to the position, which is all
 * this layer can honestly say: a drag has no thumb to track). SB_BOTH (3) is only a bar argument
 * where Win32 documents it - SetScrollInfo, ShowScrollBar and EnableScrollBar - so the getters
 * reject it like Windows does.
 */
#define SB_THIN 8
static int sb_of(int b) { return b == 1 ? 1 : b == 0 ? 0 : -1; }
static void sb_clamp(lgwin *w, int b) {
    int mx = w->sb[b].max - (w->sb[b].page > 1 ? w->sb[b].page - 1 : 0);
    if (w->sb[b].pos > mx) w->sb[b].pos = mx;
    if (w->sb[b].pos < w->sb[b].min) w->sb[b].pos = w->sb[b].min;
}
static int sb_apply(lgwin *w, int b, const int32_t *si) {          /* one bar */
    uint32_t f = (uint32_t)si[1];
    if (f & 1) { w->sb[b].min = si[2]; w->sb[b].max = si[3]; }
    if (f & 2) w->sb[b].page = si[4];
    if (f & 4) w->sb[b].pos = si[5];
    sb_clamp(w, b);
    return w->sb[b].pos;
}
static int sb_setinfo(lgwin *w, int b, const int32_t *si) {
    if (!w || !si) return 0;
    if (b == 3) { sb_apply(w, 0, si); return sb_apply(w, 1, si); }  /* SB_BOTH: both, and the vertical position is the answer */
    if (sb_of(b) < 0) return 0;
    return sb_apply(w, b, si);
}
static void sb_show(lgwin *w, int b, int on) {
    on = !!on;
    if (w->sbon[b] == on) return;
    w->sbon[b] = on;
    uint32_t st = b ? 0x200000u : 0x100000u;
    if (on) w->style |= st; else w->style &= ~st;
    lg_invalidate(w, 0, 0);
}
static void sb_fill(lgwin *w, int x, int y, int bw, int bh, uint32_t c) {
    int W = w->cw, H = w->ch, oy = w->mh;
    if (!w->px || bw <= 0 || bh <= 0) return;
    if (x < 0) { bw += x; x = 0; }
    if (y < 0) { bh += y; y = 0; }
    if (x + bw > W) bw = W - x;
    if (y + bh > H) bh = H - y;
    if (bw <= 0 || bh <= 0) return;
    for (int j = 0; j < bh; j++) {
        uint32_t *p = w->px + (size_t)(y + oy + j) * W + x;
        for (int i = 0; i < bw; i++) p[i] = c;
    }
}
static void sb_frame(lgwin *w, int x, int y, int bw, int bh, uint32_t c) {
    sb_fill(w, x, y, bw, 1, c);
    sb_fill(w, x, y + bh - 1, bw, 1, c);
    sb_fill(w, x, y, 1, bh, c);
    sb_fill(w, x + bw - 1, y, 1, bh, c);
}
static void sb_thumb(lgwin *w, int b, int len, int *a, int *z) {
    int range = w->sb[b].max - w->sb[b].min + 1;
    if (range < 1) range = 1;
    int page = w->sb[b].page > 0 ? w->sb[b].page : 1;
    int t = (int)((int64_t)len * page / range);
    if (t < SB_THIN * 2) t = SB_THIN * 2;
    if (t > len) t = len;
    int mx = range - page;
    if (mx < 1) { *a = 0; *z = len; return; }
    int p = w->sb[b].pos - w->sb[b].min;
    if (p < 0) p = 0;
    *a = (int)((int64_t)(len - t) * p / mx);
    *z = *a + t;
}
void lg_sb_paint(lgwin *w) {
    if (!w || !w->px || w->cw < SB_THIN || w->ch < SB_THIN) return;
    int vb = w->sbon[1], hb = w->sbon[0];
    if (!vb && !hb) return;
    uint32_t face = lg_syscolor_rgb(15), edge = lg_syscolor_rgb(6);
    int W = w->cw, H = w->ch;
    int vw = vb ? SB_THIN : 0, hh = hb ? SB_THIN : 0;
    if (vb) {
        int x = W - SB_THIN, y = 0, bw = SB_THIN, bh = H - hh;
        sb_fill(w, x, y, bw, bh, face);
        sb_frame(w, x, y, bw, bh, edge);
        int inner = bh - 2;
        if (inner > 0) {
            int a, z; sb_thumb(w, 1, inner, &a, &z);
            sb_fill(w, x + 1, y + 1 + a, bw - 2, z - a, edge);
        }
    }
    if (hb) {
        int x = 0, y = H - SB_THIN, bw = W - vw, bh = SB_THIN;
        sb_fill(w, x, y, bw, bh, face);
        sb_frame(w, x, y, bw, bh, edge);
        int inner = bw - 2;
        if (inner > 0) {
            int a, z; sb_thumb(w, 0, inner, &a, &z);
            sb_fill(w, x + 1 + a, y + 1, z - a, bh - 2, edge);
        }
    }
    if (vb && hb) sb_fill(w, W - SB_THIN, H - SB_THIN, SB_THIN, SB_THIN, face);
    w->pxdirty = 1;
}
U(SetScrollInfo, int, void *h, int b, const int32_t *si, int redraw) {
    lgwin *w = lg_win(h);
    int r = sb_setinfo(w, b, si);
    if (redraw && w) lg_invalidate(w, 0, 0);
    return r;
}
U(GetScrollInfo, int, void *h, int b, int32_t *si) {
    lgwin *w = lg_win(h);
    if (!w || !si || sb_of(b) < 0) return 0;
    int k = sb_of(b); uint32_t f = (uint32_t)si[1];
    if (f & 1) { si[2] = w->sb[k].min; si[3] = w->sb[k].max; }
    if (f & 2) si[4] = w->sb[k].page;
    if (f & 4) si[5] = w->sb[k].pos;
    if (f & 16) si[6] = w->sb[k].pos;
    return 1;
}
U(SetScrollPos, int, void *h, int b, int p, int redraw) {
    lgwin *w = lg_win(h);
    if (!w || sb_of(b) < 0) return 0;
    int o = w->sb[sb_of(b)].pos; w->sb[sb_of(b)].pos = p; sb_clamp(w, sb_of(b));
    if (redraw) lg_invalidate(w, 0, 0);
    return o;
}
U(GetScrollPos, int, void *h, int b) { lgwin *w = lg_win(h); return w && sb_of(b) >= 0 ? w->sb[sb_of(b)].pos : 0; }
U(SetScrollRange, int, void *h, int b, int lo, int hi, int redraw) {
    lgwin *w = lg_win(h);
    if (!w || sb_of(b) < 0) return 0;
    int32_t si[7] = {28, 1, lo, hi};
    sb_setinfo(w, b, si);
    if (redraw) lg_invalidate(w, 0, 0);
    return 1;
}
U(GetScrollRange, int, void *h, int b, int32_t *lo, int32_t *hi) {
    lgwin *w = lg_win(h);
    if (!w || sb_of(b) < 0) return 0;
    if (lo) *lo = w->sb[sb_of(b)].min;
    if (hi) *hi = w->sb[sb_of(b)].max;
    return 1;
}
U(ShowScrollBar, int, void *h, int b, int show) {
    lgwin *w = lg_win(h);
    if (!w) return 0;
    if (b == 3) { sb_show(w, 0, show); sb_show(w, 1, show); }
    else if (sb_of(b) >= 0) sb_show(w, sb_of(b), show);
    else return 0;
    return 1;
}
U(EnableScrollBar, int, void *h, uint32_t b, uint32_t arrows) { (void)b; (void)arrows; return lg_win(h) ? 1 : 0; }
/* ScrollWindowEx scrolls a window's own pixels and moves its children with the content, then
 * invalidates the exposed band. Nothing else needs to know: the window owns its surface. */
U(ScrollWindowEx, int, void *h, int dx, int dy, const int32_t *clip, const int32_t *upd, void *rgn, int32_t *upd_rgn, uint32_t flags) {
    lgwin *w = lg_win(h);
    if (!w || !w->px) return 0;
    int W = w->cw, H = w->ch, oy = w->mh;
    int cl = clip ? clip[0] : 0, ct = clip ? clip[1] : 0, cr = clip ? clip[2] : W, cb = clip ? clip[3] : H;
    if (cl < 0) cl = 0; if (ct < 0) ct = 0; if (cr > W) cr = W; if (cb > H) cb = H;
    if (dx || dy) {
        for (int y = ct; y < cb; y++) for (int x = cl; x < cr; x++) {
            int sx = x - dx, sy = y - dy;                 /* the source of this destination pixel */
            uint32_t v = 0;
            int have = sx >= cl && sx < cr && sy >= ct && sy < cb;
            if (have) v = w->px[(size_t)(sy + oy) * W + sx];
            w->px[(size_t)(y + oy) * W + x] = v;
        }
        /* SW_SCROLLCHILDREN (1) moves the child windows with the scrolled content; SW_INVALIDATE
         * (2) is handled below by the exposed band, and SW_ERASE (4) only decides whether that
         * band is erased as well, which this layer always does. */
        if (flags & 0x0001) for (lgwin *k = w->kids; k; k = k->next) { k->x += dx; k->y += dy; }
        w->pxdirty = 1;
    }
    int32_t band[4] = {0, 0, 0, 0};
    if (dx > 0) { band[0] = cl; band[2] = cl + dx; } else if (dx < 0) { band[0] = cr + dx; band[2] = cr; }
    if (dy > 0) { band[1] = ct; band[3] = ct + dy; } else if (dy < 0) { band[1] = cb + dy; band[3] = cb; }
    if (band[2] > band[0]) lg_invalidate(w, band, 1); else if (band[3] > band[1]) lg_invalidate(w, band, 1);
    if (upd_rgn && upd) { memcpy(upd_rgn, upd, 16); }
    if (rgn && upd) { memcpy(rgn, upd, 16); return 1; }    /* ERROR (1) means the update region was not empty */
    return 2;                                             /* NULLREGION (2) */
}
U(SetCursorPos, int, int x, int y) { g_lp_mx = x; g_lp_my = y; return 1; }
U(GetCursorInfo, int, uint8_t *p) { return 0; }
U(ShowCursor, int, int s) { g_hide += s ? 1 : -1; return g_hide; }
U(SetCursor, void *, void *c) { return c; }
U(GetCursor, void *, void) { return (void *)32512; }
U(LoadCursorW, void *, void *inst, const uint16_t *n) { return (void *)(0x7f00 + (uintptr_t)n); }
U(LoadCursorA, void *, void *inst, const char *n) { return (void *)(0x7f00 + (uintptr_t)n); }
/* LoadIconW / LoadIconA / LoadImageW / LoadImageA / CreateIconIndirect / DestroyIcon are further
 * down, where the resource directory and the bitmap objects are in reach. */
U(SetCursorPosRaw, int, int x, int y) { g_lp_mx = x; g_lp_my = y; return 1; }
U(ClipCursor, int, const int32_t *r) { return 1; }
U(SetCapture2, void *, void) { return 0; }

/* ---- window properties ---- */
U(SetWindowLongPtrW, uint64_t, void *h, int idx, uint64_t v) {
    lgwin *w = lg_win(h); if (!w) return 0;
    switch (idx) {
    case -16: { uint64_t o = w->style; w->style = (uint32_t)v; return o; }
    case -20: { uint64_t o = w->ex; w->ex = (uint32_t)v; return o; }
    case -21: { uint64_t o = w->userdata; w->userdata = v; return o; }
    case -4: { uint64_t o = (uint64_t)(uintptr_t)w->proc; w->proc = (wndproc)(uintptr_t)v; return o; }
    case -12: { uint64_t o = w->extra[0]; w->extra[0] = v; return o; }
    case 8:
        if (wcsicmp_a(w->cls, "#32770") == 0 && w->ctl) {
            dlg_st *ds = w->ctl;
            uint64_t o = (uint64_t)(uintptr_t)ds->proc;
            ds->proc = (dlgproc_t)(uintptr_t)v;
            w->extra[1] = v;
            return o;
        }
        /* fall through */
    default: if (idx >= 0 && idx < 64) { uint64_t o = w->extra[idx / 8]; w->extra[idx / 8] = v; return o; } return 0;
    }
}
U(SetWindowLongW, uint32_t, void *h, int idx, uint32_t v) { return (uint32_t)w_user32_SetWindowLongPtrW(h, idx, v); }
U(GetWindowLongPtrW, uint64_t, void *h, int idx) {
    lgwin *w = lg_win(h); if (!w) return 0;
    switch (idx) {
    case -16: return w->style; case -20: return w->ex; case -21: return w->userdata;
    case -4: return (uint64_t)(uintptr_t)w->proc; case -12: return w->extra[0];
    case 8:
        if (wcsicmp_a(w->cls, "#32770") == 0 && w->ctl) return (uint64_t)(uintptr_t)((dlg_st *)w->ctl)->proc;
        /* fall through */
    default: return idx >= 0 && idx < 64 ? w->extra[idx / 8] : 0;
    }
}
U(GetWindowLongW, uint32_t, void *h, int idx) { return (uint32_t)w_user32_GetWindowLongPtrW(h, idx); }
U(SetClassLongPtrW, uint64_t, void *h, int idx, uint64_t v) { return 0; }
U(GetClassLongPtrW, uint64_t, void *h, int idx) { return 0; }
U(SetWindowLongPtrA, uint64_t, void *h, int i, uint64_t v) { return w_user32_SetWindowLongPtrW(h, i, v); }
U(GetWindowLongPtrA, uint64_t, void *h, int i) { return w_user32_GetWindowLongPtrW(h, i); }
U(GetDialogBaseUnits, uint32_t, void) { return ((uint32_t)16 << 16) | 8; }   /* the system font's average char box */
static int fill_cls_info(void *inst, const uint16_t *n, uint8_t *wc, int ex) {
    sys_classes();
    uint16_t tmp[128];
    const uint16_t *qn = cls_name(n, tmp, 128);
    int i = cls_find(qn);
    if (i < 0 || !g_cls[i].used) return 0;
    lcls *c = &g_cls[i];
    if (!wc) return 1;
    if (ex) {
        memset(wc, 0, 80);
        *(uint32_t *)wc = 80;
        *(uint32_t *)(wc + 4) = c->style;
        *(uint64_t *)(wc + 8) = (uint64_t)(uintptr_t)c->proc;
        *(int *)(wc + 16) = c->cextra; *(int *)(wc + 20) = c->wextra;
        *(void **)(wc + 24) = c->inst ? c->inst : inst;
        *(void **)(wc + 32) = c->icon; *(void **)(wc + 40) = c->cur;
        *(void **)(wc + 48) = c->bk; *(void **)(wc + 56) = c->menu;
        *(const uint16_t **)(wc + 64) = c->name;
    } else {
        memset(wc, 0, 72);
        *(uint32_t *)wc = c->style;
        *(uint64_t *)(wc + 8) = (uint64_t)(uintptr_t)c->proc;
        *(int *)(wc + 16) = c->cextra; *(int *)(wc + 20) = c->wextra;
        *(void **)(wc + 24) = c->inst ? c->inst : inst;
        *(void **)(wc + 32) = c->icon; *(void **)(wc + 40) = c->cur;
        *(void **)(wc + 48) = c->bk; *(void **)(wc + 56) = c->menu;
        *(const uint16_t **)(wc + 64) = c->name;
    }
    return 1;
}
U(GetClassInfoW, int, void *inst, const uint16_t *n, uint8_t *wc) { return fill_cls_info(inst, n, wc, 0); }
U(GetClassInfoA, int, void *inst, const char *n, uint8_t *wc) {
    if ((uintptr_t)n < 0x10000) return fill_cls_info(inst, (const uint16_t *)(uintptr_t)n, wc, 0);
    uint16_t b[128]; u16_from_a(b, n, 128);
    return fill_cls_info(inst, b, wc, 0);
}
U(GetClassInfoExW, int, void *inst, const uint16_t *n, uint8_t *wc) { return fill_cls_info(inst, n, wc, 1); }
U(GetClassInfoExA, int, void *inst, const char *n, uint8_t *wc) {
    if ((uintptr_t)n < 0x10000) return fill_cls_info(inst, (const uint16_t *)(uintptr_t)n, wc, 1);
    uint16_t b[128]; u16_from_a(b, n, 128);
    return fill_cls_info(inst, b, wc, 1);
}
U(SetWindowsHookExW, void *, int id, void *fn, void *mod, uint32_t tid) {
    (void)mod; (void)tid;
    if (getenv("DAISY_DBG")) fprintf(stderr, "u32: SetWindowsHookEx id %d fn %p\n", id, fn);
    if (!fn || g_nhk >= 16) return 0;
    g_hk[g_nhk].id = id;
    g_hk[g_nhk].fn = (hookproc_t)fn;
    return (void *)(uintptr_t)(++g_nhk);
}
U(SetWindowsHookExA, void *, int id, void *fn, void *mod, uint32_t tid) { return w_user32_SetWindowsHookExW(id, fn, mod, tid); }
U(UnhookWindowsHookEx, int, void *h) {
    int i = (int)(uintptr_t)h - 1;
    if (i < 0 || i >= g_nhk) return 0;
    g_hk[i].fn = 0;
    return 1;
}
U(CallNextHookEx, int64_t, void *h, int code, uint64_t wp, int64_t lp) {
    (void)h;
    int i = g_hk_cur;
    if (i < 0) return 0;
    int id = g_hk[i].id;
    for (int j = i - 1; j >= 0; j--) if (g_hk[j].fn && g_hk[j].id == id) {
        g_hk_cur = j;
        int64_t r = g_hk[j].fn(code, wp, lp);
        g_hk_cur = i;
        return r;
    }
    return 0;
}
U(GetWindowPlacement, int, void *h, uint8_t *pl) {
    lgwin *w = lg_win(h);
    if (!w || !pl) return 0;
    /* As on Windows, the caller sets length to sizeof(WINDOWPLACEMENT) first; anything else is a
       failure, never a reason to write as many bytes as the field happens to hold. */
    if (*(uint32_t *)pl < 44) return 0;
    memset(pl, 0, 44);
    *(uint32_t *)pl = 44;                    /* sizeof(WINDOWPLACEMENT) on x64 */
    *(int *)(pl + 8) = w->shown ? 1 : 0;     /* SW_SHOWNORMAL / SW_HIDE */
    *(int *)(pl + 28) = w->x; *(int *)(pl + 32) = w->y;
    *(int *)(pl + 36) = w->x + w->ww; *(int *)(pl + 40) = w->y + w->wh;
    return 1;
}
U(SetWindowPlacement, int, void *h, const uint8_t *pl) {
    lgwin *w = lg_win(h);
    if (!w || !pl) return 0;
    int show = *(const int *)(pl + 8);
    const int32_t *r = (const int32_t *)(pl + 28);       /* rcNormalPosition */
    if (r[2] > r[0] && r[3] > r[1]) w_user32_SetWindowPos(h, 0, r[0], r[1], r[2] - r[0], r[3] - r[1], 0x14);
    if (show == 0) w_user32_ShowWindow(h, 0);
    else if (show == 1 || show == 3 || show == 9) w_user32_ShowWindow(h, show == 3 ? 3 : 9);
    return 1;
}

/* ---- message boxes and common dialogs: the runtime reports them, it cannot draw Win32 ones ---- */
U(MessageBoxW, int, void *h, const uint16_t *t, const uint16_t *c, uint32_t type) {
    char tb[1024] = {0}, cb[2048] = {0};
    for (int i = 0; c && c[i] && i < 1023; i++) cb[i] = c[i] < 128 ? (char)c[i] : '?';
    for (int i = 0; t && t[i] && i < 1023; i++) tb[i] = t[i] < 128 ? (char)t[i] : '?';
    fprintf(stderr, "daisy: message box [%s] %s\n", tb, cb); fflush(stderr);
    (void)h;
    uint32_t kind = type & 0xf;
    if (kind == 4 || kind == 3) return 7;   /* MB_YESNO / YESNOCANCEL: IDNO, so CPU-Z does not try to open a log */
    if (kind == 2) return 2;                /* MB_ABORTRETRYIGNORE: IDCANCEL */
    return 1;                               /* IDOK */
}
U(MessageBoxA, int, void *h, const char *t, const char *c, uint32_t type) {
    uint16_t wt[1024] = {0}, wc[512] = {0};
    if (t) u16_from_a(wt, t, 1024);
    if (c) u16_from_a(wc, c, 512);
    return w_user32_MessageBoxW(h, t ? wt : 0, c ? wc : 0, type);
}
U(MessageBeep, int, uint32_t t) { return 1; }

/* ---- resources ---------------------------------------------------------------------------------
 * A module's PE image is mapped at its base with its sections at their RVAs, so the resource
 * directory is reachable by the RVAs in the headers: no separate file is read. RT_STRING is the
 * only type used here for now; RT_MENU and the rest follow the same three levels (type, name,
 * language). */
static const uint8_t *rres(void *inst, uint32_t type, uint32_t id, uint32_t *len) {
    const uint8_t *b = inst;
    if (len) *len = 0;
    if (!b || (uintptr_t)b < 0x10000 || *(const uint16_t *)b != 0x5a4d) return 0;   /* MZ */
    uint32_t pe = *(const uint32_t *)(b + 0x3c);
    if (*(const uint32_t *)(b + pe) != 0x4550) return 0;                          /* PE\0\0 */
    uint32_t rr = *(const uint32_t *)(b + pe + 24 + 112 + 2 * 8);                  /* data dir 2 */
    if (!rr) return 0;
    const uint8_t *r = b + rr;
    uint32_t off = 0;
    for (int lvl = 0; lvl < 3; lvl++) {
        const uint8_t *d = r + off;
        int nn = *(const uint16_t *)(d + 12), ni = *(const uint16_t *)(d + 14);
        uint32_t want = lvl == 0 ? type : lvl == 1 ? id : 0;   /* language: the first one offered */
        const uint8_t *hit = 0;
        for (int i = 0; i < nn + ni; i++) {
            const uint8_t *e = d + 16 + 8 * i;
            uint32_t name = *(const uint32_t *)e;
            if (lvl == 2 || (!(name & 0x80000000) && name == want)) { hit = e; break; }
        }
        if (!hit) return 0;
        off = *(const uint32_t *)(hit + 4);
        if (lvl < 2) { if (!(off & 0x80000000)) return 0; off &= 0x7fffffff; }
    }
    const uint8_t *de = r + off;
    uint32_t data = *(const uint32_t *)de, size = *(const uint32_t *)(de + 4);
    if (!data) return 0;
    if (len) *len = size;
    return b + data;
}
/* The three-level resource directory, published for KERNEL32: FindResourceW answers the directory
 * entry (an HRSRC is that pointer, exactly the rdata a LoadResource reads), and LoadResource /
 * SizeofResource already exist under that DLL.  A string name is not supported here - every caller
 * in 7-Zip passes an integer MAKEINTRESOURCE - so only the id form is matched. */
static int res_name_eq(const uint8_t *rdir, uint32_t ent, const void *want) {
    if (!want) return 1;
    if ((uintptr_t)want < 0x10000) return !(ent & 0x80000000) && ent == (uint32_t)(uintptr_t)want;
    if (!(ent & 0x80000000)) return 0;
    const uint8_t *s = rdir + (ent & 0x7fffffff);
    uint16_t n = *(const uint16_t *)s;
    const uint16_t *p = (const uint16_t *)(s + 2), *w = want;
    int i = 0;
    for (; i < n && w[i]; i++) {
        uint16_t a = p[i], b = w[i];
        if (a >= 'A' && a <= 'Z') a = (uint16_t)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (uint16_t)(b + 32);
        if (a != b) return 0;
    }
    return i == n && !w[i];
}
U(FindResourceW, void *, void *m, const uint16_t *name, const uint16_t *type) {
    /* An HRSRC is the resource directory entry at the data level - what LoadResource reads a
     * BITMAPINFOHEADER-sized {rva, size} pair out of - so the three levels are walked here.
     * Integer MAKEINTRESOURCE and string names are both matched (MFC looks up named types). */
    if (getenv("DAISY_DBG")) {
        if ((uintptr_t)type < 0x10000 && (uintptr_t)name < 0x10000)
            fprintf(stderr, "u32: FindResourceW type %u name %u\n", (unsigned)(uintptr_t)type, (unsigned)(uintptr_t)name);
        else {
            char tn[64] = {0}, nn[64] = {0};
            if ((uintptr_t)type >= 0x10000) w64_wide(type, tn, 64); else snprintf(tn, 64, "#%u", (unsigned)(uintptr_t)type);
            if ((uintptr_t)name >= 0x10000) w64_wide(name, nn, 64); else snprintf(nn, 64, "#%u", (unsigned)(uintptr_t)name);
            fprintf(stderr, "u32: FindResourceW type %s name %s\n", tn, nn);
        }
    }
    if (!m && w64_main) m = (void *)(uintptr_t)w64_main->base;
    const uint8_t *b = m;
    if (!b || (uintptr_t)b < 0x10000 || *(const uint16_t *)b != 0x5a4d) return 0;
    uint32_t pe = *(const uint32_t *)(b + 0x3c);
    if (*(const uint32_t *)(b + pe) != 0x4550) return 0;
    uint32_t rr = *(const uint32_t *)(b + pe + 24 + 112 + 2 * 8);
    if (!rr) return 0;
    const uint8_t *r = b + rr;
    uint32_t off = 0;
    const void *want[3] = {type, name, 0};
    for (int lvl = 0; lvl < 3; lvl++) {
        const uint8_t *d = r + off;
        int nn = *(const uint16_t *)(d + 12), ni = *(const uint16_t *)(d + 14);
        const uint8_t *hit = 0;
        for (int i = 0; i < nn + ni; i++) {
            const uint8_t *e = d + 16 + 8 * i;
            uint32_t id = *(const uint32_t *)e;
            if (lvl == 2 || res_name_eq(r, id, want[lvl])) { hit = e; break; }
        }
        if (!hit) return 0;
        off = *(const uint32_t *)(hit + 4);
        if (lvl < 2) { if (!(off & 0x80000000)) return 0; off &= 0x7fffffff; }
    }
    void *hr = (void *)(r + off);
    if (getenv("DAISY_DBG")) fprintf(stderr, "u32: FindResourceW -> %p size %u\n", hr, hr ? *(const uint32_t *)((const uint8_t *)hr + 4) : 0);
    return hr;
}
U(FindResourceA, void *, void *m, const char *name, const char *type) {
    uint16_t tn[128], nn[128];
    const uint16_t *pt = (uintptr_t)type < 0x10000 ? (const uint16_t *)(uintptr_t)type : (u16_from_a(tn, type, 128), tn);
    const uint16_t *pn = (uintptr_t)name < 0x10000 ? (const uint16_t *)(uintptr_t)name : (u16_from_a(nn, name, 128), nn);
    return w_user32_FindResourceW(m, pn, pt);
}
W64ALIAS(user32, KERNEL32, FindResourceA)
/* LoadResource / SizeofResource / LockResource are KERNEL32's too, and an HRSRC is the data-level
 * directory entry {rva, size, codepage, reserved}: the resource's bytes are the image at that RVA,
 * because a DAISY module is mapped at its base with its sections in place. */
U(LoadResource, void *, void *m, const uint8_t *r) {
    void *p = r ? (uint8_t *)m + *(const uint32_t *)r : 0;
    if (getenv("DAISY_DBG")) fprintf(stderr, "u32: LoadResource m %p r %p -> %p\n", m, (void *)r, p);
    return p;
}
U(SizeofResource, uint32_t, void *m, const uint8_t *r) { return r ? *(const uint32_t *)(r + 4) : 0; }
U(LockResource, void *, void *r) { return r; }
/* FreeResource is the 16-bit era's pair for LoadResource: a loaded resource is the image's own
 * bytes, so there is nothing to free, and Windows keeps it as a no-op that returns 0 for success.
 * Programs still import it (7zFM does), so it has to exist and answer "fine". */
U(FreeResource, int, void *h) { (void)h; return 0; }
/* the same four under the DLL a Windows program imports them from */
W64ALIAS(user32, KERNEL32, FindResourceW)
W64ALIAS(user32, KERNEL32, LoadResource)
W64ALIAS(user32, KERNEL32, SizeofResource)
W64ALIAS(user32, KERNEL32, LockResource)
W64ALIAS(user32, KERNEL32, FreeResource)
U(LoadStringW, int, void *m, uint32_t id, uint16_t *o, int n) {
    uint32_t len = 0; const uint8_t *p = rres(m, 6, (id >> 4) + 1, &len);          /* RT_STRING */
    if (!p && o) { if (n > 0) o[0] = 0; return 0; }
    uint32_t k = 0;
    for (int i = 0; p && i < 16; i++) {
        if (k + 2 > len) break;
        uint16_t sl = *(const uint16_t *)(p + k); k += 2;
        if (k + 2u * sl > len) sl = (uint16_t)((len - k) / 2);
        if (i == (int)(id & 15)) {
            if (!o) return sl;
            if (!n) { *(const uint16_t **)o = (const uint16_t *)(p + k); return sl; }
            int c = sl > n - 1 ? n - 1 : sl;
            memcpy(o, p + k, (size_t)c * 2); o[c] = 0;
            return c;
        }
        k += 2u * sl;
    }
    if (o && n > 0) o[0] = 0;
    return 0;
}

/* ---- menus ---------------------------------------------------------------------------------------
 * An HMENU is a heap block, not a window handle, so it is validated by its own magic.  The layout is
 * a flat array of items with submenus owning their own array, which is what MENUITEMINFOW and the
 * Get/SetMenu* family address: Windows' menu ids are only unique among the items of one menu, and
 * GetSubMenu/GetMenuItemInfoW are position-based, so a tree of arrays is the shape that matches.
 *
 * A menu resource (RT_MENU) is the classic MENUHEADER + MENUITEMTEMPLATE stream: a 4-byte header,
 * then per item a 16-bit option word, an id (only when the item is not a popup - the popup's is
 * implicit), a NUL-terminated UTF-16 string, and for a popup the submenu's items inline, ended by a
 * template with MF_END. */
#define HMNU_MAGIC 0x4d4e5537u   /* "MNU7" */
typedef struct mitem { uint32_t id, type, state; uint16_t *str; void *sub; uint64_t data; void *bmp; } mitem;
typedef struct hmenu { uint32_t magic; int n, cap; mitem *i; } hmenu;
static hmenu *HM(void *h) { hmenu *m = h; return m && (uintptr_t)h >= 0x10000 && m->magic == HMNU_MAGIC ? m : 0; }
static hmenu *mnew(void) { hmenu *m = calloc(1, sizeof *m); m->magic = HMNU_MAGIC; return m; }
static mitem *madd(hmenu *m) {
    if (m->n == m->cap) { m->cap = m->cap ? m->cap * 2 : 8; m->i = realloc(m->i, (size_t)m->cap * sizeof(mitem)); }
    mitem *x = &m->i[m->n++];
    memset(x, 0, sizeof *x);
    return x;
}
/* the menu bar of a window is w->menu only when it is a menu: a child's hMenu field is its control id */
static hmenu *win_menu(lgwin *w) { return w ? HM(w->menu) : 0; }
static const uint8_t *mparse(const uint8_t *p, hmenu *m) {
    for (;;) {
        uint16_t f = *(const uint16_t *)p; p += 2;
        uint16_t id = 0;
        if (!(f & 0x10)) { id = *(const uint16_t *)p; p += 2; }
        const uint16_t *s = (const uint16_t *)p;
        while (*(const uint16_t *)p) p += 2;
        p += 2;
        mitem *x = madd(m);
        x->id = id; x->state = f & 0xb; x->type = f & 0x60;
        if (*s) { int k = u16_len(s); x->str = malloc((size_t)(k + 1) * 2); memcpy(x->str, s, (size_t)(k + 1) * 2); }
        if (f & 0x10) { hmenu *c = mnew(); x->sub = c; p = mparse(p, c); }
        if (f & 0x80) return p;
    }
}
U(LoadMenuW, void *, void *inst, const uint16_t *name) {
    uint32_t len = 0;
    const uint8_t *p = rres(inst, 4, (uint32_t)(uintptr_t)name, &len);       /* RT_MENU */
    if (!p) return 0;
    hmenu *m = mnew();
    uint16_t hdr = *(const uint16_t *)(p + 2);                              /* MENUHEADER.wOffset */
    mparse(p + hdr + 4, m);                                                  /* menu items start after the extended header */
    return m;
}
U(LoadMenuA, void *, void *inst, const char *name) { uint16_t b[256]; u16_from_a(b, name, 256); return w_user32_LoadMenuW(inst, b); }
U(CreateMenu, void *, void) { return mnew(); }
U(CreatePopupMenu, void *, void) { return mnew(); }
U(AppendMenuW, int, void *h, uint32_t flags, uint64_t id, const uint16_t *s) {
    hmenu *m = HM(h);
    if (!m) return 0;
    mitem *x = madd(m);
    x->id = (uint32_t)id; x->state = flags & 0xb; x->type = flags & 0x60;
    if (flags & 0x10) x->sub = (void *)(uintptr_t)id;
    if (s && !(flags & 0x400)) { int k = u16_len(s); x->str = malloc((size_t)(k + 1) * 2); memcpy(x->str, s, (size_t)(k + 1) * 2); }
    return 1;
}
U(AppendMenuA, int, void *h, uint32_t flags, uint64_t id, const char *s) { uint16_t b[512]; u16_from_a(b, s ? s : "", 512); return w_user32_AppendMenuW(h, flags, id, b); }
/* RT_BITMAP is a DIB with no file header: the resource starts at BITMAPINFOHEADER.  The pixel
 * conversion is gdi32's (w64_bitmap_dib in draw.h), reached through the module's own export so this
 * file does not need the drawing headers. */
U(LoadBitmapW, void *, void *inst, const uint16_t *name) {
    uint32_t len = 0;
    if (!inst || (uintptr_t)inst < 0x10000) inst = (void *)(w64_main ? (void *)(uintptr_t)w64_main->base : 0);
    const uint8_t *p = rres(inst, 2, (uint32_t)(uintptr_t)name, &len);       /* RT_BITMAP */
    void *(WINAPI64 *dib)(const uint8_t *, uint32_t, uint32_t) = w64_native_fn("GDI32.dll", "CreateDIBitmapFromResource");
    void *o = p && dib ? dib(p, len, 0) : 0;
    if (lg_trace()) fprintf(stderr, "LoadBitmapW inst %p id %u len %u -> %p\n",
        inst, (unsigned)(uintptr_t)name, len, o);
    return o;
}
/* ---- icons
 * An icon is a bitmap plus a mask, and the resource formats are two levels deep: RT_GROUP_ICON
 * (type 14) is a directory of GRPICONDIRENTRYs pointing at RT_ICON (type 3) images, each of which
 * is a BITMAPINFOHEADER whose height is DOUBLE the icon's because the AND mask is stored under
 * the XOR image.  RT_BITMAP (type 2) is a bare DIB.  Both come out of this layer as a GDI bitmap
 * handle, which is what BitBlt, DrawIconEx and ImageList_AddMasked all read.
 *
 * The bitmap object itself is g32.c's private type, so its geometry is read through GetObjectW
 * into a BITMAP and its pixels through GetDIBits - the same public route a Windows program takes.
 *
 * Every function here answers from the program's OWN resources and returns a real Win32 failure
 * otherwise - never a fake success.  There are no Windows shell icons in this: what 7zFM asks
 * SHGetFileInfoW for is synthesized, not copied from Windows. */
typedef struct { int32_t type, w, h, stride; uint16_t planes, bpp; void *bits; } wbitmap;
static int bmp_geom(void *h, wbitmap *bm) {
    int (WINAPI64 *gobj_)(void *, int, void *) = w64_native_fn("GDI32.dll", "GetObjectW");
    memset(bm, 0, sizeof *bm);
    return gobj_ && h && gobj_(h, (int)sizeof *bm, bm) == (int)sizeof *bm;
}
/* Creates a GDI bitmap from a DIB and hands back its pixels as a fresh 32bpp array with alpha:
 * 0xff where the AND mask is clear, 0 where it is set.  A resource icon's colour image is
 * followed by its mask, which is why the height is halved first. */
static void *icon_from_dib(const uint8_t *p, uint32_t n, int *ow, int *oh, uint32_t **opx) {
    if (!p || n < 40) return 0;
    int32_t w = 0, h = 0; uint16_t bpp = 0;
    memcpy(&w, p + 4, 4); memcpy(&h, p + 8, 4); memcpy(&bpp, p + 14, 2);
    int iw = w, ih = h > 0 ? h / 2 : -h / 2;         /* the mask is the other half */
    if (iw <= 0 || ih <= 0) return 0;
    uint8_t *tmp = malloc(n);
    if (!tmp) return 0;
    memcpy(tmp, p, n);
    int32_t half = ih;
    memcpy(tmp + 8, &half, 4);                       /* height: just the colour half */
    void *(WINAPI64 *dib)(const uint8_t *, uint32_t, uint32_t) = w64_native_fn("GDI32.dll", "CreateDIBitmapFromResource");
    void *o = dib ? dib(tmp, n, 0) : 0;
    free(tmp);
    if (!o) return 0;
    wbitmap bm;
    if (!bmp_geom(o, &bm)) return 0;
    uint32_t *px = calloc((size_t)(bm.w ? bm.w : 1) * (bm.h ? bm.h : 1), 4);
    if (!px) return 0;
    for (int y = 0; y < bm.h; y++) for (int x = 0; x < bm.w; x++) px[(size_t)y * bm.w + x] = 0xff000000u | ((uint32_t *)bm.bits)[(size_t)y * bm.w + x] & 0xffffff;
    /* the AND mask sits right after the colour rows; a 1 there means transparent */
    int npal = bpp <= 8 ? 1 << bpp : 0;
    size_t xrw = (size_t)(((iw * (int)bpp + 31) / 32) * 4);
    const uint8_t *m = p + 40 + 4 * npal + xrw * (size_t)ih;
    size_t mrw = (size_t)(((iw + 31) / 32) * 4);
    for (int y = 0; y < ih && y < bm.h; y++) for (int x = 0; x < iw && x < bm.w; x++)
        if ((m[(size_t)y * mrw + x / 8] >> (7 - (x & 7))) & 1) px[(size_t)y * bm.w + x] = 0;
    *ow = bm.w; *oh = bm.h; *opx = px;
    return o;
}
/* the best RT_ICON of an RT_GROUP_ICON for the requested size */
static void *icon_from_group(void *inst, const uint16_t *name, int cx, int *ow, int *oh, uint32_t **opx) {
    uint32_t n = 0;
    const uint8_t *g = rres(inst, 14, (uint32_t)(uintptr_t)name, &n);        /* RT_GROUP_ICON */
    if (!g || n < 6) return 0;
    int cnt = *(const uint16_t *)(g + 4), best = -1, bs = -1;
    for (int i = 0; i < cnt && 6 + 14 * (i + 1) <= (int)n; i++) {
        const uint8_t *e = g + 6 + 14 * i;
        int w = e[0] ? e[0] : 256, bpp = *(const uint16_t *)(e + 6);
        /* prefer the size asked for, then the largest - an icon scales badly up */
        int sc = (cx && w == cx ? 1000000 : cx && w > cx ? 500000 - w : w) + bpp;
        if (sc > bs) { bs = sc; best = i; }
    }
    if (best < 0) return 0;
    uint32_t id = *(const uint16_t *)(g + 6 + 14 * best + 12), len = 0;
    const uint8_t *p = rres(inst, 3, id, &len);                              /* RT_ICON */
    return p ? icon_from_dib(p, len, ow, oh, opx) : 0;
}
U(LoadIconW, void *, void *inst, const uint16_t *name) {
    int w = 0, h = 0; uint32_t *px = 0;
    if ((uintptr_t)name < 0x10000) {                 /* a resource id: OIC_* have no resource */
        void *o = icon_from_group(inst, name, 32, &w, &h, &px);
        free(px);
        if (o) return o;
        /* 7zFM's toolbar glyphs are RT_BITMAP ids handed to LoadIconW; an HICON here is the bitmap */
        o = w_user32_LoadBitmapW(inst, name);
        if (lg_trace()) fprintf(stderr, "LoadIconW id %u -> bitmap %p\n", (unsigned)(uintptr_t)name, o);
        return o;
    }
    return 0;                                       /* a real failure, not a made-up handle */
}
U(LoadIconA, void *, void *inst, const char *name) {
    if ((uintptr_t)name >= 0x10000) return 0;        /* string names are not supported */
    return w_user32_LoadIconW(inst, (const uint16_t *)(uintptr_t)name);
}
/* LoadImageW: IMAGE_BITMAP 0, IMAGE_ICON 1, IMAGE_CURSOR 2.  LR_LOADFROMFILE (0x10) is not
 * implemented - there is no file-backed resource loader in this layer - so it fails honestly. */
U(LoadImageW, void *, void *inst, const uint16_t *name, uint32_t type, int cx, int cy, uint32_t flags) {
    if (flags & 0x10) return 0;                      /* LR_LOADFROMFILE */
    if (type == 0) {                                /* IMAGE_BITMAP */
        void *o = w_user32_LoadBitmapW(inst, name);
        if (o && cx && cy) {
            wbitmap bm;
            if (bmp_geom(o, &bm) && (bm.w != cx || bm.h != cy)) {
                void *(*cp)(void *, uint32_t, int, int, uint32_t) = w64_native_fn("USER32.dll", "CopyImage");
                if (cp) o = cp(o, 0, cx, cy, 0);
            }
        }
        return o;
    }
    if (type == 1) {
        int w = 0, h = 0; uint32_t *px = 0;
        void *o = icon_from_group(inst, name, cx ? cx : (flags & 0x40 ? 32 : 0), &w, &h, &px);
        free(px);
        return o;
    }
    return 0;                                       /* IMAGE_CURSOR: no cursor resources here */
}
U(LoadImageA, void *, void *inst, const char *name, uint32_t type, int cx, int cy, uint32_t flags) {
    if ((uintptr_t)name >= 0x10000) return 0;
    return w_user32_LoadImageW(inst, (const uint16_t *)(uintptr_t)name, type, cx, cy, flags);
}
/* CreateIconIndirect: ICONINFO is {fIcon, xHotspot, yHotspot, hbmMask, hbmColor}.  The colour
 * bitmap is the icon; the mask only matters where the colour image has no alpha, and a colour
 * bitmap here always carries it, so the colour bitmap is the answer. */
U(CreateIconIndirect, void *, const uint8_t *p) {
    if (!p) return 0;
    void *color = 0;
    memcpy(&color, p + 24, 8);
    return color;
}
U(DestroyIcon, int, void *i) { (void)i; return 1; }  /* icons are resource-derived bitmaps here */
U(GetMenu, void *, void *h) { lgwin *w = lg_win(h); return w ? w->menu : 0; }
U(SetMenu, int, void *h, void *m) { lgwin *w = lg_win(h); if (!w) return 0; w->menu = m; w->ncdirty = 1; w->mopen = -1; lp_menu_update(w); return 1; }
U(DestroyMenu, int, void *h) {
    hmenu *m = HM(h);
    if (!m) return 0;
    for (int i = 0; i < m->n; i++) { free(m->i[i].str); if (m->i[i].sub) w_user32_DestroyMenu(m->i[i].sub); }
    for (lgwin *w = g_all; w; w = w->allnext) if (w->menu == h) w->menu = 0;
    free(m->i); m->magic = 0; free(m);
    return 1;
}
U(GetSubMenu, void *, void *h, int pos) {
    hmenu *m = HM(h);
    if (!m || pos < 0 || pos >= m->n) return 0;
    return m->i[pos].sub;
}
U(GetMenuItemCount, int, void *h) { hmenu *m = HM(h); return m ? m->n : -1; }

/* ---- the menu bar, drawn ----------------------------------------------------------------
 * This layer has no non-client area of its own (the compositor draws the title bar and the
 * border), so a window's menu bar is the one piece of non-client the runtime paints: a strip at
 * the top of the window surface, rows 0..mh. Everything that reasons about the client has to
 * agree that the strip is not part of it - GetClientRect, the DC origin, child compositing and
 * pointer hit tests - which is what w->mh is: the client is the surface below it, as on Windows,
 * where a menu bar shrinks the client area of the same window rect.
 *
 * Height from the font metric a real menu bar uses (SM_CYMENU is 20 at 96 dpi) and the fonts are
 * the ones the GDI layer already renders, so the bar is drawn with text_out, not a second text
 * path. The item rects are measured from the same text, so the highlight under an item and the
 * glyphs of the item cannot disagree. */
#define MENU_BAR_H 20
int lg_menu_height(lgwin *w) { return w && !w->client && win_menu(w) ? MENU_BAR_H : 0; }

/* A label's drawn text: the '&' of a mnemonic is not painted ("&File" shows "File"), and '&&'
 * is a literal one, as on Windows.  The mnemonic letter is still the one after the '&'. */
static int menu_label(const uint16_t *s, uint16_t *o, int cap) {
    int n = 0;
    for (int k = 0; s && s[k] && n < cap - 1; k++) {
        if (s[k] == '&' && s[k + 1]) k++;
        o[n++] = s[k];
    }
    o[n] = 0;
    return n;
}
/* item i of the bar, measured the way it is drawn: 8 px of padding around the label */
static int menu_item_rect(hmenu *m, int i, int *x0, int *x1) {
    if (!m || i < 0 || i >= m->n) return 0;
    gdc *d = lg_dc(0, 0, 0);
    int x = 8;
    for (int k = 0; k < i; k++) {
        int w = 0;
        uint16_t lab[64]; int ln = menu_label(m->i[k].str, lab, 64);
        if (ln) { int32_t sz[2] = {0, 0}; lg_text_size(d, lab, ln, sz); w = sz[0]; }
        x += (w ? w : 20) + 16;
    }
    int w = 0;
    uint16_t lab[64]; int ln = menu_label(m->i[i].str, lab, 64);
    if (ln) { int32_t sz[2] = {0, 0}; lg_text_size(d, lab, ln, sz); w = sz[0]; }
    lg_dc_free(d);
    *x0 = x; *x1 = x + (w ? w : 20) + 16;
    return 1;
}

int lg_menu_hit(lgwin *w, int x, int y) {
    hmenu *m = win_menu(w);
    if (!m || y < 0 || y >= MENU_BAR_H || x < 0) return -1;
    for (int i = 0; i < m->n; i++) {
        int x0, x1;
        if (!menu_item_rect(m, i, &x0, &x1)) continue;
        if (x >= x0 && x < x1) return i;
    }
    return -1;
}

void lg_menu_paint(lgwin *w) {
    hmenu *m = win_menu(w);
    if (!m || !w->px) return;
    gdc *d = lg_dc_window(w);
    if (!d) return;
    w->mh = MENU_BAR_H;
    /* the bar's face, and the track under the hot item: COLOR_MENUBAR / COLOR_MENUHILIGHT */
    lg_fill_rect(d, 0, 0, w->cw, MENU_BAR_H, lg_syscolor_rgb(30));
    /* the hot item is lit below the bar, not around it: rows 0..1 stay the bar's edge, so a
     * pointer at surface row 0 or 1 lights nothing and a hit test at the item's top row agrees
     * with the picture. */
    if (w->mhot >= 0 && w->mhot < m->n) {
        int x0, x1;
        if (menu_item_rect(m, w->mhot, &x0, &x1)) lg_fill_rect(d, x0, 2, x1 - x0, MENU_BAR_H - 2, lg_syscolor_rgb(29));
    }
    int asc = 0;
    for (int i = 0; i < m->n; i++) {
        int x0, x1;
        if (!menu_item_rect(m, i, &x0, &x1) || !m->i[i].str) continue;
        int hot = i == w->mhot;
        lg_text_colors(d, hot ? lg_syscolor_rgb(14) : lg_syscolor_rgb(7), 0);
        uint16_t lab[64]; int ln = menu_label(m->i[i].str, lab, 64);
        int32_t sz[2] = {0, 0}; lg_text_size(d, lab, ln, sz);
        if (!asc) asc = sz[1];
        lg_text(d, x0 + 8, (MENU_BAR_H - sz[1]) / 2, lab, ln);
    }
    lg_dc_free(d);
}
/* ---- an open popup ------------------------------------------------------------------------
 * Clicking a bar item drops its submenu below the item, which is Windows' behaviour for a menu
 * in a normal window (not the alt-key system menu). The popup is drawn on the window surface
 * like the bar: columns start at the item's left edge, one row per item, and a separator (a
 * non-string item with no submenu) draws as a two-line rule. w->mopen is the bar item whose
 * popup is open (-1 = none); clicking an item inside it posts WM_COMMAND with the item's id, the
 * same message an accelerator sends, so a program has one path to its commands. */
#define MENU_POP_H 20
/* The menu path helpers: menu is the popup at the deepest open level, and a nested popup starts
 * where its parent item does and one row-height below it, which is what a Windows submenu does. */
static hmenu *menu_at(lgwin *w, int d) {
    hmenu *m = win_menu(w);
    for (int k = 0; k <= d && m; k++) {
        if (w->mp[k] < 0 || w->mp[k] >= m->n) return 0;
        m = HM(m->i[w->mp[k]].sub);
    }
    return m;
}
static hmenu *open_menu(lgwin *w) { return w->md > 0 ? menu_at(w, w->md - 1) : 0; }
/* where the popup at depth d starts: x at its parent item, y below the parent's row (or below the bar) */
static int pop_y(lgwin *w, int d) {
    if (d <= 0) return MENU_BAR_H;
    /* a child drops below the row that opened it: mp[d] is the lit row of the popup at d-1 */
    return pop_y(w, d - 1) + (w->mp[d] + 1) * MENU_POP_H;
}
static int pop_x0(lgwin *w, int d) {
    hmenu *m = win_menu(w);
    int x0 = 8, x1;
    if (d <= 0 || !m) return x0;
    if (menu_item_rect(m, w->mp[0], &x0, &x1)) ;
    /* each deeper popup is indented from its parent, so the stack reads as one and stays on screen */
    for (int k = 1; k < d; k++) x0 += 20;
    return x0;
}
/* the item of the popup at depth d under a surface point, or -1 */
static int pop_hit_d(lgwin *w, int d, int x, int y) {
    hmenu *p = menu_at(w, d);
    if (!p) return -1;
    int y0 = pop_y(w, d);
    if (y < y0) return -1;
    int i = (y - y0) / MENU_POP_H;
    if (i < 0 || i >= p->n) return -1;
    int x0 = pop_x0(w, d);
    return x >= x0 && x < x0 + 160 ? i : -1;
}
/* the deepest popup that contains the point: (level, item), level -1 when none */
static int pop_hit(lgwin *w, int x, int y, int *item) {
    int level = -1, it = -1;
    for (int d = 0; d < w->md; d++) {
        int i = pop_hit_d(w, d, x, y);
        if (i >= 0) { level = d; it = i; }
    }
    if (item) *item = it;
    return level;
}
/* the popup's item under a surface point, or -1: rows run from the bar's height down */
int lg_menu_pop_hit(lgwin *w, int x, int y) { int it; int l = pop_hit(w, x, y, &it); return l >= 0 ? it : -1; }
int lg_menu_pop_level(lgwin *w, int x, int y, int *item) { return pop_hit(w, x, y, item); }
static void pop_paint_d(lgwin *w, gdc *d, int dep) {
    hmenu *p = menu_at(w, dep);
    if (!p) return;
    int x0 = pop_x0(w, dep), y0 = pop_y(w, dep), pw = 160, ph = p->n * MENU_POP_H;
    uint32_t face = lg_syscolor_rgb(4), border = lg_syscolor_rgb(6);   /* COLOR_MENU, COLOR_WINDOWFRAME */
    uint32_t ink = lg_syscolor_rgb(7), hi = lg_syscolor_rgb(29), hit = lg_syscolor_rgb(14);
    lg_fill_rect(d, x0, y0, pw, ph, face);
    /* 1px theme border, no Win9x bevel and no drop shadow: walker / waybar popups are flat */
    lg_fill_rect(d, x0, y0, pw, 1, border); lg_fill_rect(d, x0, y0 + ph - 1, pw, 1, border);
    lg_fill_rect(d, x0, y0, 1, ph, border); lg_fill_rect(d, x0 + pw - 1, y0, 1, ph, border);
    int hot = w->mp[dep + 1];   /* the row that opened the next level stays lit, as on Windows */
    for (int i = 0; i < p->n; i++) {
        int y = y0 + i * MENU_POP_H;
        if (!p->i[i].str && !p->i[i].sub) { lg_fill_rect(d, x0 + 4, y + 9, pw - 8, 1, border); continue; }
        if (i == hot) lg_fill_rect(d, x0 + 2, y + 1, pw - 4, MENU_POP_H - 2, hi);
        if (p->i[i].str) {
            lg_text_colors(d, i == hot ? hit : ink, 0);
            uint16_t lab[64]; int ln = menu_label(p->i[i].str, lab, 64);
            int32_t sz[2] = {0, 0}; lg_text_size(d, lab, ln, sz);
            lg_text(d, x0 + PAD_UI, y + (MENU_POP_H - sz[1]) / 2, lab, ln);
        }
        if (p->i[i].sub)     /* the arrow every submenu row carries: a right-pointing triangle */
            for (int k = 0; k < 4; k++) lg_fill_rect(d, x0 + pw - 14 + k, y + 10 - k, 1, 1 + 2 * k, i == hot ? hit : ink);
    }
}
void lg_menu_pop_paint(lgwin *w) {
    if (w->md <= 0 || !w->px) return;
    gdc *d = lg_dc_window(w); if (!d) return;
    for (int dep = 0; dep < w->md; dep++) pop_paint_d(w, d, dep);
    lg_dc_free(d);
}
/* closing the popup repaints what it covered: the popup was drawn into the window surface over
 * the client, so the client has to be asked for those pixels again, not just the bar redrawn */
static void menu_pop_close(lgwin *w) {
    w->md = 0; w->mopen = -1; w->mpop = -1;
    for (int k = 0; k < 8; k++) w->mp[k] = -1;
    w->pxdirty = 1;
    lg_invalidate(w, 0, 0);
}
/* the path is the state: mp[0..md) is what is open, and mopen/mpop mirror its ends for the code
 * that only ever cared about the first popup */
static void path_sync(lgwin *w) {
    w->mopen = w->md > 0 ? w->mp[0] : -1;
    w->mpop = w->md > 0 ? w->mp[w->md] : -1;   /* the lit row: one past the last open level */
    w->pxdirty = 1;
}
/* a click on the bar or on an open popup.  Returns 1 when the click was the menu's (the program
 * gets WM_COMMAND for an item, or nothing for the bar itself), 0 when it belongs to the client. */
int lg_menu_click(lgwin *w, int x, int y) {
    hmenu *m = win_menu(w);
    if (!m || w->mh <= 0) return 0;
    if (y < MENU_BAR_H) {                      /* the bar: toggle the clicked item's popup */
        int hit = lg_menu_hit(w, x, y);
        if (hit >= 0 && hit == w->mopen && w->md > 0) { menu_pop_close(w); w->pxdirty = 1; return 1; }
        w->md = 0;
        for (int k = 0; k < 8; k++) w->mp[k] = -1;
        if (hit >= 0) {
            w->md = 1; w->mp[0] = hit;
            int i = lg_menu_pop_hit(w, x, y);
            w->mp[1] = i >= 0 ? i : 0;             /* opened by the keyboard, the first row is the start */
        }
        path_sync(w);
        return 1;
    }
    int it, lev = w->md > 0 ? pop_hit(w, x, y, &it) : -1;
    if (lev < 0) { menu_pop_close(w); return 0; }  /* a click outside closes it */
    if (lev < w->md - 1) {                         /* a click on an outer popup: trim back to it */
        w->md = lev + 1; w->mp[w->md] = it; path_sync(w);
        return 1;
    }
    hmenu *p = open_menu(w);
    if (p->i[it].sub) {                           /* a submenu item: open the child popup */
        if (w->md >= 8) return 1;
        w->mp[lev + 1] = it;                      /* the item that opened it stays lit */
        w->md++;
        w->mp[w->md] = 0;                         /* the child's first row starts lit */
        path_sync(w);
        return 1;
    }
    menu_pop_close(w);
    if (p->i[it].id) lg_post((uint64_t)w, 0x0111, (uint64_t)p->i[it].id, 0);   /* WM_COMMAND */
    return 1;
}
/* ---- the keyboard on the menu ---------------------------------------------------------------
 * Once a popup is open Windows hands the arrow keys and Escape to the menu, and the program gets
 * no WM_KEYDOWN for them: Left/Right walk the bar (and switch which popup is open), Up/Down walk
 * the open popup's rows, Escape closes everything, Return/Enter activates the lit row exactly as
 * a click on it would (one path to WM_COMMAND, the same id). A bar closed by Escape keeps the
 * focus, so the next Alt+letter or click starts from the bar again. */
static void pop_move(lgwin *w, int step) {
    hmenu *p = open_menu(w);
    if (!p) return;
    int i = w->mp[w->md];
    for (int k = 0; k < p->n; k++) {                 /* skip separators, wrap around */
        i = (i + step + p->n) % p->n;
        if (p->i[i].str || p->i[i].sub) break;
    }
    w->mp[w->md] = i; path_sync(w);
}
/* Return on a submenu item opens the child popup (the same path a click takes); on a command it
 * posts WM_COMMAND with the item's id, which is the single path a program's commands come by. */
static void pop_activate(lgwin *w) {
    hmenu *p = open_menu(w);
    int i = w->mp[w->md];
    if (!p || i < 0 || i >= p->n) return;
    if (p->i[i].sub) {
        if (w->md >= 8) return;
        w->mp[w->md + 1] = i; w->md++; w->mp[w->md] = 0; path_sync(w);
        return;
    }
    int id = p->i[i].id;
    menu_pop_close(w);
    if (id) lg_post((uint64_t)w, 0x0111, (uint64_t)id, 0);
}
/* Alt+letter: the mnemonic is the letter after the label's '&', which Windows does not draw
 * ("&File" shows "File" and answers to F).  A label with no '&' answers to nothing, exactly as
 * on Windows, and the match is case-insensitive so "&Open" answers o and O alike.  Returns the
 * bar item whose label carries the mnemonic, or -1. */
static int menu_alt(hmenu *m, int32_t c) {
    if (c >= 'A' && c <= 'Z') c += 32;
    for (int i = 0; i < m->n; i++) {
        const uint16_t *s = m->i[i].str;
        if (!s) continue;
        for (int k = 0; s[k]; k++) {
            if (s[k] != '&') continue;
            int32_t a = s[k + 1];
            if (!a) break;
            if (a >= 'A' && a <= 'Z') a += 32;
            if (a == c) return i;
            break;
        }
    }
    return -1;
}
int lg_menu_key(lgwin *w, uint32_t vk) {
    hmenu *m = win_menu(w);
    if (!m || w->mh <= 0) return 0;
    /* Alt+letter is checked before the switch: VK_MENU is 0x12 and the letters are their own
     * codes, so the pair arrives as two keydowns and the menu reads the second one. */
    if (g_lp_down[0x12] && ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9'))) {
        int hit = menu_alt(m, (int32_t)vk);
        if (hit < 0) return 0;
        w->md = 1; w->mp[0] = hit; w->mp[1] = 0; w->mhot = hit;
        path_sync(w);
        return 1;
    }
    switch (vk) {
    case 0x1b:                                      /* Escape: close one level, then leave the bar */
        if (w->md > 1) { w->md--; path_sync(w); return 1; }
        if (w->md == 1) { menu_pop_close(w); return 1; }
        if (w->mopen >= 0) { w->mopen = -1; w->pxdirty = 1; return 1; }
        return 0;
    case 0x27: case 0x25:                            /* Right / Left */
        if (w->md <= 0) return 0;
        if (vk == 0x27) {                           /* Right on a submenu row opens it, as on Windows */
            hmenu *p = open_menu(w);
            int i = w->mp[w->md];
            if (p && i >= 0 && i < p->n && p->i[i].sub) { pop_activate(w); return 1; }
        }
        w->mp[0] = (w->mp[0] + (vk == 0x27 ? 1 : m->n - 1)) % m->n;
        w->md = 1; w->mp[1] = 0; w->mhot = w->mp[0]; path_sync(w);
        return 1;
    case 0x28: case 0x26:                            /* Down / Up inside the deepest popup */
        if (w->md <= 0) return 0;
        pop_move(w, vk == 0x28 ? 1 : -1);
        return 1;
    case 0x0d:                                      /* Return: activate the lit row */
        if (w->md <= 0) return 0;
        pop_activate(w);
        return 1;
    }
    return 0;
}
U(GetMenuItemID, uint32_t, void *h, int pos) { hmenu *m = HM(h); if (!m || pos < 0 || pos >= m->n) return 0xffffffffu; return m->i[pos].sub ? 0xffffffffu : m->i[pos].id; }
U(GetMenuState, uint32_t, void *h, uint32_t id, uint32_t flags) {
    hmenu *m = HM(h);
    if (!m) return 0xffffffffu;
    for (int i = 0; i < m->n; i++) if ((flags & 0x400 ? (uint32_t)i : m->i[i].id) == id && !m->i[i].sub)
        return m->i[i].state | (m->i[i].type << 8);
    return 0xffffffffu;
}
/* MENUITEMINFOW on x64: cbSize 0, fMask 4, fType 8, fState 12, wID 16 (a UINT, so the struct
 * pads to the next pointer), hSubMenu 24, hbmpChecked 32, hbmpUnchecked 40, dwItemData 48,
 * dwTypeData 56, cch 64, hbmpItem 72.  The MIIM_* bits are fMask's: STATE 1, ID 2, SUBMENU 4,
 * CHECKMARKS 8, TYPE 0x10, DATA 0x20, STRING 0x40, BITMAP 0x80, FTYPE 0x100.  TYPE is the old
 * combined field (it means fType *and* dwTypeData), which is why it is handled with STRING below. */
#define MIIM_STATE 0x1u
#define MIIM_ID 0x2u
#define MIIM_SUBMENU 0x4u
#define MIIM_CHECKMARKS 0x8u
#define MIIM_TYPE 0x10u
#define MIIM_DATA 0x20u
#define MIIM_STRING 0x40u
#define MIIM_BITMAP 0x80u
#define MIIM_FTYPE 0x100u
static uint32_t rd32(const uint8_t *p, int off) { uint32_t v; memcpy(&v, p + off, 4); return v; }
static void *rdptr(const uint8_t *p, int off) { void *v; memcpy(&v, p + off, 8); return v; }
static void wr32(uint8_t *p, int off, uint32_t v) { memcpy(p + off, &v, 4); }
static void wrptr(uint8_t *p, int off, void *v) { memcpy(p + off, &v, 8); }
/* the menu a change was made to may be on screen: repaint the bar and any open popup */
static void mdirty(hmenu *m) {
    for (lgwin *w = g_all; w; w = w->allnext) if (win_menu(w) == m || (w->menu && w->mopen >= 0)) { w->ncdirty = 1; lp_menu_update(w); }
}
/* copy a MENUITEMINFOW into an item, or an item into a MENUITEMINFOW.  `wide` picks the string
 * form: MENUITEMINFOA's dwTypeData is a char pointer, so a set from it is converted. */
static int msetinfo(hmenu *m, mitem *x, const uint8_t *p, int wide) {
    uint32_t mk = rd32(p, 4);
    if (mk & (MIIM_TYPE | MIIM_FTYPE)) x->type = rd32(p, 8) & 0xfffffffb;   /* MF_BITMAP is not a type here */
    if (mk & MIIM_STATE) x->state = rd32(p, 12) & 0xff;
    if (mk & MIIM_ID) x->id = rd32(p, 16);
    if (mk & MIIM_SUBMENU) x->sub = HM(rdptr(p, 24));
    if (mk & MIIM_DATA) memcpy(&x->data, p + 48, 8);
    if (mk & MIIM_BITMAP) x->bmp = rdptr(p, 72);
    /* TYPE carries the string too, but only when the item is a text item (not a bitmap or owner-draw one) */
    int wantstr = (mk & MIIM_STRING) || ((mk & MIIM_TYPE) && !(rd32(p, 8) & (0x80 | 0x4)));
    if (wantstr) {
        const void *s = rdptr(p, 56);
        if (s && (uintptr_t)s > 0x10000) {
            free(x->str); x->str = 0;
            if (wide) { int k = u16_len(s); x->str = malloc((size_t)(k + 1) * 2); memcpy(x->str, s, (size_t)(k + 1) * 2); }
            else { const char *a = s; int k = (int)strlen(a); x->str = malloc((size_t)(k + 1) * 2);
                   for (int i = 0; i <= k; i++) x->str[i] = (uint8_t)a[i]; }
        }
    }
    mdirty(m);
    return 1;
}
/* the item at a position, or the first one with an id; NULL when there is none */
static mitem *mfind(hmenu *m, uint32_t p, int bypos) {
    if (!m) return 0;
    if (bypos) return (int)p >= 0 && (int)p < m->n ? &m->i[p] : 0;
    for (int i = 0; i < m->n; i++) if (m->i[i].id == p) return &m->i[i];
    return 0;
}
/* a slot at `ix`, shifted in: ix < 0 or past the end appends */
static mitem *mins(hmenu *m, int ix) {
    mitem *x = madd(m);
    if (ix >= 0 && ix < m->n - 1) {
        memmove(&m->i[ix + 1], &m->i[ix], (size_t)(m->n - 1 - ix) * sizeof(mitem));
        memset(&m->i[ix], 0, sizeof(mitem));
        x = &m->i[ix];
    }
    return x;
}
U(GetMenuItemInfoW, int, void *h, uint32_t id, int bypos, uint8_t *mi) {
    hmenu *m = HM(h);
    if (!m || !mi) return 0;
    mitem *x = mfind(m, id, bypos);
    if (!x) return 0;
    uint32_t mask = rd32(mi, 4);
    if (mask & (MIIM_TYPE | MIIM_FTYPE)) wr32(mi, 8, x->type);
    if (mask & MIIM_STATE) wr32(mi, 12, x->state);
    if (mask & MIIM_ID) wr32(mi, 16, x->id);
    if (mask & MIIM_SUBMENU) wrptr(mi, 24, x->sub);
    if (mask & MIIM_DATA) memcpy(mi + 48, &x->data, 8);
    if (mask & MIIM_BITMAP) wrptr(mi, 72, x->bmp);
    if (mask & (MIIM_STRING | MIIM_TYPE)) {
        int k = x->str ? u16_len(x->str) : 0;
        uint16_t *dst = rdptr(mi, 56);
        uint32_t cch = rd32(mi, 64);
        if (dst && cch) { int n = k > (int)cch - 1 ? (int)cch - 1 : k; if (n) memcpy(dst, x->str, (size_t)n * 2); dst[n] = 0; }
        wr32(mi, 64, (uint32_t)k);      /* always the full length, as Windows reports it */
    }
    return 1;
}
U(GetMenuItemInfoA, int, void *h, uint32_t id, int bypos, uint8_t *mi) { return w_user32_GetMenuItemInfoW(h, id, bypos, mi); }
U(InsertMenuItemW, int, void *h, uint32_t p, int bypos, const uint8_t *i) {
    hmenu *m = HM(h);
    if (!m || !i) return 0;
    int ix = -1;
    if (bypos) ix = (int)p >= 0 && (int)p <= m->n ? (int)p : -1;
    else { mitem *at = mfind(m, p, 0); if (at) ix = (int)(at - m->i); }
    return msetinfo(m, mins(m, ix), i, 1);
}
U(InsertMenuItemA, int, void *h, uint32_t p, int bypos, const uint8_t *i) {
    hmenu *m = HM(h);
    if (!m || !i) return 0;
    int ix = -1;
    if (bypos) ix = (int)p >= 0 && (int)p <= m->n ? (int)p : -1;
    else { mitem *at = mfind(m, p, 0); if (at) ix = (int)(at - m->i); }
    return msetinfo(m, mins(m, ix), i, 0);
}
U(SetMenuItemInfoW, int, void *h, uint32_t p, int bypos, const uint8_t *i) {
    hmenu *m = HM(h);
    if (!m || !i) return 0;
    mitem *x = mfind(m, p, bypos);
    return x ? msetinfo(m, x, i, 1) : 0;
}
U(SetMenuItemInfoA, int, void *h, uint32_t p, int bypos, const uint8_t *i) {
    hmenu *m = HM(h);
    if (!m || !i) return 0;
    mitem *x = mfind(m, p, bypos);
    return x ? msetinfo(m, x, i, 0) : 0;
}
/* the state mutators: each takes MF_BYPOSITION 0x400 to address an item by position instead of id,
 * and returns the previous state, or 0xffffffff when there is no such item */
static uint32_t mstate(void *h, uint32_t id, uint32_t f, uint32_t set, uint32_t clear) {
    hmenu *m = HM(h);
    mitem *x = mfind(m, id, (f & 0x400) != 0);
    if (!x) return 0xffffffffu;
    uint32_t was = x->state;
    x->state = (x->state & ~clear) | set;
    mdirty(m);
    return was;
}
U(EnableMenuItem, uint32_t, void *h, uint32_t id, uint32_t f) {
    /* MF_ENABLED 0, MF_GRAYED 1, MF_DISABLED 2: the enable bits are the low two */
    return mstate(h, id, f, f & 3, 3);
}
U(CheckMenuItem, uint32_t, void *h, uint32_t id, uint32_t f) {
    /* MF_CHECKED 8, MF_UNCHECKED 0: one bit */
    return mstate(h, id, f, f & 8, 8);
}
U(CheckMenuRadioItem, int, void *h, uint32_t first, uint32_t last, uint32_t check, uint32_t f) {
    hmenu *m = HM(h);
    if (!m) return 0;
    int bypos = (f & 0x400) != 0, found = 0;
    for (uint32_t id = first; ; id++) {
        mitem *x = mfind(m, id, bypos);
        if (x) { x->state &= ~0x8u; x->state |= x == mfind(m, check, bypos) ? 0x8u : 0u; x->type = (x->type & ~0x200u) | (x == mfind(m, check, bypos) ? 0x200u : 0u); if (x == mfind(m, check, bypos)) found = 1; }
        if (id == last) break;
        if (bypos ? id > last : 0) break;
    }
    mdirty(m);
    return found;
}
U(RemoveMenu, int, void *h, uint32_t id, uint32_t f) {
    hmenu *m = HM(h);
    if (!m) return 0;
    int bypos = (f & 0x400) != 0, k = -1;
    for (int i = 0; i < m->n; i++) if (bypos ? (uint32_t)i == id : m->i[i].id == id) { k = i; break; }
    if (k < 0) return 0;
    /* MF_BYPOSITION aside, RemoveMenu leaves a submenu's handle alive for its owner, and
     * DeleteMenu (which is this plus DestroyMenu on a popup) is the one that frees it */
    free(m->i[k].str);
    memmove(&m->i[k], &m->i[k + 1], (size_t)(m->n - k - 1) * sizeof(mitem));
    m->n--;
    mdirty(m);
    return 1;
}
U(DeleteMenu, int, void *h, uint32_t id, uint32_t f) {
    hmenu *m = HM(h);
    if (!m) return 0;
    int bypos = (f & 0x400) != 0;
    for (int i = 0; i < m->n; i++) if (bypos ? (uint32_t)i == id : m->i[i].id == id) {
        if (m->i[i].sub) w_user32_DestroyMenu(m->i[i].sub);
        return w_user32_RemoveMenu(h, id, f);
    }
    return 0;
}
U(DrawMenuBar, int, void *h) { lgwin *w = lg_win(h); if (!w) return 0; w->ncdirty = 1; lp_menu_update(w); return 1; }

/* ---- accelerators ---------------------------------------------------------------------------------
 * An HACCEL is the RT_ACCELERATOR table: an array of ACCEL {fVirt, key, cmd}.  TranslateAcceleratorW
 * walks it for the key in the message and, on a hit, sends WM_COMMAND (or WM_SYSCOMMAND) to the
 * window and answers 1 - which is how a menu's keyboard shortcuts reach the program at all.
 * FVIRTKEY means `key` is a virtual key; without it, key is a character and the message must be a
 * WM_CHAR of that character. */
U(LoadAcceleratorsW, void *, void *inst, const uint16_t *name) {
    uint32_t len = 0;
    const uint8_t *p = rres(inst, 9, (uint32_t)(uintptr_t)name, &len);      /* RT_ACCELERATOR */
    return p ? (void *)p : 0;                     /* the table is read-only image data: the handle is the pointer */
}
static void *g_acc[64]; static int g_nacc;   /* the tables CreateAcceleratorTableW allocated */
/* An accelerator table is an array of 8-byte entries - WORD fVirt, WORD key, WORD cmd, WORD pad -
 * whose LAST entry has FLASTKEY (0x80) set; there is no zero sentinel. The modifier bits are
 * FSHIFT 0x04, FCONTROL 0x08 and FALT 0x10 (FVIRTKEY 0x01 and FNOINVERT 0x02 are the others), and
 * a key only matches when its modifiers match EXACTLY - a table entry for plain F1 must not fire on
 * Ctrl+F1. Reading 6-byte entries walked every entry after the first out of alignment, which is
 * how 7zFM's Alt+F12 ("Folders History") never arrived. */
U(CreateAcceleratorTableW, void *, const uint8_t *p, int n) {
    if (!p || n <= 0) return 0;
    uint16_t *t = calloc((size_t)n * 4, 2);
    if (!t) return 0;
    for (int i = 0; i < n; i++) {                     /* ACCEL is 6 bytes: BYTE fVirt; WORD key, cmd */
        t[i * 4 + 0] = (uint16_t)(p[i * 6] | (i == n - 1 ? 0x80 : 0));   /* the last one carries FLASTKEY */
        memcpy(&t[i * 4 + 1], p + i * 6 + 2, 4);      /* key and cmd, the two WORDs */
    }
    if (g_nacc < 64) g_acc[g_nacc++] = t;
    return t;
}
U(DestroyAcceleratorTable, int, void *acc) {
    /* LoadAcceleratorsW answers the RT_ACCELERATOR image itself - the handle is read-only
     * resource data - so there is nothing to free for it; a table from
     * CreateAcceleratorTableW is freed. Both are the same kind of handle, so this can only
     * tell them apart by remembering what it allocated. */
    if (!acc) return 0;
    for (int i = 0; i < g_nacc; i++) if (g_acc[i] == acc) { free(acc); g_acc[i] = g_acc[--g_nacc]; return 1; }
    return 1;                                    /* a resource table: DestroyAcceleratorTable on Windows frees nothing else either */
}
U(CopyAcceleratorTableW, int, void *acc, uint8_t *o, int n) {
    if (!acc || !o) return 0;
    const uint16_t *t = acc; int k = 0;
    for (;;) {
        uint16_t f = t[k * 4];
        if (k < n) { o[k * 6] = (uint8_t)(f & 0xff); memcpy(o + k * 6 + 2, &t[k * 4 + 1], 4); }
        k++;
        if (f & 0x80) break;
    }
    return k;
}
static int acc_mods_ok(uint16_t f) {
    int shift = g_lp_down[0x10] != 0, ctrl = g_lp_down[0x11] != 0, alt = g_lp_down[0x12] != 0;
    return shift == !!(f & 0x04) && ctrl == !!(f & 0x08) && alt == !!(f & 0x10);
}
U(TranslateAcceleratorW, int, void *h, void *acc, msg64 *msg) {
    lgwin *w = lg_win(h);
    if (!w || !acc || !msg) return 0;
    const uint16_t *t = acc;
    for (int k = 0;; k++) {
        uint16_t f = t[k * 4], key = t[k * 4 + 1], cmd = t[k * 4 + 2];
        int hit;
        if (f & 1) hit = (msg->m == 0x0100 || msg->m == 0x0104) && (uint16_t)msg->w == key && acc_mods_ok(f);
        else hit = (msg->m == 0x0102 || msg->m == 0x0106) && (uint16_t)msg->w == key && acc_mods_ok(f);
        if (hit) {
            /* An accelerator becomes WM_COMMAND with 1 - the accelerator notification - in the
             * high word, exactly as the macOS runtime's TranslateAcceleratorW does it
             * (w64/menu.h). Modifiers decide only whether the entry MATCHES, not which message
             * the program gets: a Ctrl or Alt shortcut is still a command, not a system command. */
            lg_send(w, 0x0111, (uint64_t)cmd | (1ull << 16), 0);
            return 1;
        }
        if (f & 0x80) return 0;                       /* FLASTKEY: the table ends here */
        if (k > 4096) return 0;                       /* a malformed table must not walk memory forever */
    }
}

static lgwin *mkdlg(void *inst, const uint8_t *t, lgwin *own, dlgproc_t f, int64_t lp, int show_now);
static int is_dlg_msg(lgwin *d, msg64 *o);
static int64_t rundlg(void *inst, const uint8_t *t, void *own_h, dlgproc_t f, int64_t lp);

U(CreateDialogIndirectParamW, void *, void *inst, const uint8_t *t, void *parent, void *proc, int64_t param) {
    if (getenv("DAISY_DBG")) fprintf(stderr, "u32: CreateDialogIndirectParamW t %p parent %p proc %p\n", (void *)t, parent, proc);
    return mkdlg(inst, t, lg_win(parent), (dlgproc_t)proc, param, 0);
}
U(CreateDialogIndirectParamA, void *, void *inst, const uint8_t *t, void *parent, void *proc, int64_t param) {
    return mkdlg(inst, t, lg_win(parent), (dlgproc_t)proc, param, 0);
}
U(CreateDialogParamW, void *, void *inst, const uint16_t *tpl, void *parent, void *proc, int64_t param) {
    if (!inst) { if (w64_main) inst = (void *)(uintptr_t)w64_main->base; }
    uint32_t len = 0; const uint8_t *t = rres(inst, 5, (uint32_t)(uintptr_t)tpl, &len);
    return mkdlg(inst, t, lg_win(parent), (dlgproc_t)proc, param, 0);
}
U(CreateDialogParamA, void *, void *inst, const char *tpl, void *parent, void *proc, int64_t param) {
    return w_user32_CreateDialogParamW(inst, (const uint16_t *)(uintptr_t)tpl, parent, proc, param);
}
U(DialogBoxIndirectParamW, int64_t, void *inst, const uint8_t *t, void *parent, void *proc, int64_t param) {
    return rundlg(inst, t, parent, (dlgproc_t)proc, param);
}
U(DialogBoxIndirectParamA, int64_t, void *inst, const uint8_t *t, void *parent, void *proc, int64_t param) {
    return rundlg(inst, t, parent, (dlgproc_t)proc, param);
}
U(DialogBoxParamW, int64_t, void *inst, const uint16_t *tpl, void *parent, void *proc, int64_t param) {
    if (!inst) { if (w64_main) inst = (void *)(uintptr_t)w64_main->base; }
    uint32_t len = 0; const uint8_t *t = rres(inst, 5, (uint32_t)(uintptr_t)tpl, &len);
    return rundlg(inst, t, parent, (dlgproc_t)proc, param);
}
U(DialogBoxParamA, int64_t, void *inst, const char *tpl, void *parent, void *proc, int64_t param) {
    return w_user32_DialogBoxParamW(inst, (const uint16_t *)(uintptr_t)tpl, parent, proc, param);
}
U(EndDialog, int, void *h, int64_t r) {
    lgwin *d = lg_win(h); if (!d) return 0;
    if (wcsicmp_a(d->cls, "#32770") == 0 && d->ctl) {
        dlg_st *ds = d->ctl; ds->ended = 1; ds->res = r;
        w_user32_ShowWindow(d, 0);
        return 1;
    }
    destroy_win(d); return 1;
}
U(GetDlgItem, void *, void *h, int id) {
    lgwin *w = lg_win(h);
    if (getenv("DAISY_DBG")) fprintf(stderr, "u32: GetDlgItem h %p (%s) id %d\n", h, w ? "ok" : "null", id);
    if (!w) return 0;
    for (lgwin *k = w->kids; k; k = k->next) if ((int)(intptr_t)k->menu == id) return k;
    return 0;
}
U(SetDlgItemTextW, int, void *h, int id, const uint16_t *t) { return w_user32_SetWindowTextW(w_user32_GetDlgItem(h, id), t); }
U(SetDlgItemTextA, int, void *h, int id, const char *t) { return w_user32_SetWindowTextA(w_user32_GetDlgItem(h, id), t); }
U(GetDlgItemTextW, uint32_t, void *h, int id, uint16_t *o, int n) { return (uint32_t)w_user32_GetWindowTextW(w_user32_GetDlgItem(h, id), o, n); }
U(GetDlgItemTextA, uint32_t, void *h, int id, char *o, int n) { return (uint32_t)w_user32_GetWindowTextA(w_user32_GetDlgItem(h, id), o, n); }
U(SendDlgItemMessageW, int64_t, void *h, int id, uint32_t m, uint64_t a, int64_t b) { return w_user32_SendMessageW(w_user32_GetDlgItem(h, id), m, a, b); }
U(SendDlgItemMessageA, int64_t, void *h, int id, uint32_t m, uint64_t a, int64_t b) { return w_user32_SendMessageA(w_user32_GetDlgItem(h, id), m, a, b); }
U(CheckDlgButton, int, void *h, int id, uint32_t c) { w_user32_SendDlgItemMessageW(h, id, 0xf1, c, 0); return 1; }
U(IsDlgButtonChecked, uint32_t, void *h, int id) { return (uint32_t)w_user32_SendDlgItemMessageW(h, id, 0xf0, 0, 0); }
U(CheckRadioButton, int, void *h, int first, int last, int check) {
    lgwin *w = lg_win(h); if (!w) return 0;
    for (lgwin *k = w->kids; k; k = k->next) {
        int id = (int)(intptr_t)k->menu;
        if (id >= first && id <= last) lg_send(k, 0xf1, id == check ? 1 : 0, 0);
    }
    return 1;
}
U(SetDlgItemInt, int, void *h, int id, uint32_t v, int sg) {
    char b[16]; snprintf(b, 16, sg ? "%d" : "%u", sg ? (int)v : v);
    return w_user32_SetDlgItemTextA(h, id, b);
}
U(MapDialogRect, int, void *h, int32_t *r) {
    if (!lg_win(h) || !r) return 0;
    int bx = dpi_px(7), by = dpi_px(15);
    r[0] = r[0] * bx / 4; r[2] = r[2] * bx / 4;
    r[1] = r[1] * by / 8; r[3] = r[3] * by / 8;
    return 1;
}
U(GetNextDlgTabItem, void *, void *d, void *c, int back) {
    lgwin *w = lg_win(d); if (!w) return 0;
    lgwin *cur = lg_win(c), *first = 0, *prev = 0, *hit = 0;
    for (lgwin *k = w->kids; k; k = k->next) {
        if (!(k->style & 0x10000) || !(k->style & 0x10000000) || (k->style & 0x08000000)) continue;
        if (!first) first = k;
        if (k == cur) hit = back ? prev : 0;
        else if (prev == cur && !back) hit = k;
        prev = k;
    }
    if (!cur) return first;
    if (!hit) hit = back ? prev : first;
    return hit;
}
U(IsDialogMessageW, int, void *d, msg64 *o) { return is_dlg_msg(lg_win(d), o); }
U(IsDialogMessageA, int, void *d, msg64 *o) { return is_dlg_msg(lg_win(d), o); }

U(CharUpperW, uint16_t *, uint16_t *s) { if ((uintptr_t)s < 0x10000) return (uint16_t *)(uintptr_t)(uint32_t)toupper((int)(uintptr_t)s & 0xff);
    for (uint16_t *p = s; *p; p++) *p = (uint16_t)toupper(*p < 128 ? *p : 'x'); return s; }
U(CharLowerW, uint16_t *, uint16_t *s) { if ((uintptr_t)s < 0x10000) return (uint16_t *)(uintptr_t)(uint32_t)tolower((int)(uintptr_t)s & 0xff);
    for (uint16_t *p = s; *p; p++) *p = (uint16_t)tolower(*p < 128 ? *p : 'x'); return s; }
U(CharUpperA, char *, char *s) { if ((uintptr_t)s < 0x10000) return (char *)(uintptr_t)(uint32_t)toupper((int)(uintptr_t)s & 0xff); for (char *p = s; *p; p++) *p = (char)toupper((uint8_t)*p); return s; }
U(CharLowerA, char *, char *s) { if ((uintptr_t)s < 0x10000) return (char *)(uintptr_t)(uint32_t)tolower((int)(uintptr_t)s & 0xff); for (char *p = s; *p; p++) *p = (char)tolower((uint8_t)*p); return s; }
U(IsCharAlphaW, int, uint16_t c) { return isalpha(c) != 0; }
U(IsCharAlphaNumericW, int, uint16_t c) { return isalnum(c) != 0; }
U(keybd_event, void, uint8_t vk, uint8_t scan, uint32_t flags, uintptr_t extra) { if (vk < 512) g_lp_down[vk] = (flags & 2) ? 0 : 1; }
U(SetRect, int, int32_t *r, int l, int t, int rr, int b) { r[0] = l; r[1] = t; r[2] = rr; r[3] = b; return 1; }
U(OffsetRect, int, int32_t *r, int x, int y) { if (r) { r[0] += x; r[2] += x; r[1] += y; r[3] += y; } return 1; }
U(InflateRect, int, int32_t *r, int x, int y) { if (r) { r[0] -= x; r[1] -= y; r[2] += x; r[3] += y; } return 1; }
U(IntersectRect, int, int32_t *o, const int32_t *a, const int32_t *b) {
    int32_t l = a[0] > b[0] ? a[0] : b[0], t = a[1] > b[1] ? a[1] : b[1];
    int32_t r = a[2] < b[2] ? a[2] : b[2], bo = a[3] < b[3] ? a[3] : b[3];
    if (l >= r || t >= bo) { o[0] = o[1] = o[2] = o[3] = 0; return 0; }
    o[0] = l; o[1] = t; o[2] = r; o[3] = bo; return 1;
}
U(UnionRect, int, int32_t *o, const int32_t *a, const int32_t *b) {
    int ea = a[2] <= a[0] || a[3] <= a[1], eb = b[2] <= b[0] || b[3] <= b[1];
    int32_t r[4] = {a[0] < b[0] ? a[0] : b[0], a[1] < b[1] ? a[1] : b[1], a[2] > b[2] ? a[2] : b[2], a[3] > b[3] ? a[3] : b[3]};
    memcpy(o, ea ? b : eb ? a : r, 16); return !(ea && eb);
}
U(EqualRect, int, const int32_t *a, const int32_t *b) { return !memcmp(a, b, 16); }
U(CopyRect, int, int32_t *a, const int32_t *b) { memcpy(a, b, 16); return 1; }
U(SetRectEmpty, int, int32_t *r) { memset(r, 0, 16); return 1; }
U(IsRectEmpty, int, const int32_t *r) { return r[2] <= r[0] || r[3] <= r[1]; }
U(PtInRect, int, const int32_t *r, int32_t p) { int x = (int16_t)p, y = (int16_t)(p >> 16); return x >= r[0] && y >= r[1] && x < r[2] && y < r[3]; }
U(GetSysColor, uint32_t, int i) { return lg_syscolor(i); }
U(GetSysColorBrush, void *, int i) { return (i >= 0 && i < 31) ? lg_brush(lg_syscolor(i)) : 0; }
U(SystemParametersInfoW, int, uint32_t a, uint32_t b, void *c, uint32_t d) { (void)a; (void)b; (void)c; (void)d; return 1; }
U(SystemParametersInfoA, int, uint32_t a, uint32_t b, void *c, uint32_t d) { return w_user32_SystemParametersInfoW(a, b, c, d); }
U(DrawFocusRect, int, gdc *d, const int32_t *r) {
    if (!d || !r) return 0;
    uint32_t c = lg_syscolor_rgb(13);
    lg_fill_rect(d, r[0], r[1], r[2] - r[0], 1, c);
    lg_fill_rect(d, r[0], r[3] - 1, r[2] - r[0], 1, c);
    lg_fill_rect(d, r[0], r[1], 1, r[3] - r[1], c);
    lg_fill_rect(d, r[2] - 1, r[1], 1, r[3] - r[1], c);
    return 1;
}
U(DrawFrameControl, int, gdc *d, int32_t *r, uint32_t t, uint32_t s) {
    (void)t; (void)s;
    if (!d || !r) return 0;
    uint32_t face = lg_syscolor_rgb(15), edge = lg_syscolor_rgb(6);
    lg_fill_rect(d, r[0], r[1], r[2] - r[0], r[3] - r[1], face);
    lg_fill_rect(d, r[0], r[1], r[2] - r[0], 1, edge);
    lg_fill_rect(d, r[0], r[3] - 1, r[2] - r[0], 1, edge);
    lg_fill_rect(d, r[0], r[1], 1, r[3] - r[1], edge);
    lg_fill_rect(d, r[2] - 1, r[1], 1, r[3] - r[1], edge);
    return 1;
}
U(DrawIcon, int, gdc *d, int x, int y, void *ic) { (void)d; (void)x; (void)y; (void)ic; return 1; }
U(CreateCursor, void *, void *inst, int hx, int hy, int w, int h, const void *and, const void *xor) {
    (void)inst; (void)hx; (void)hy; (void)w; (void)h; (void)and; (void)xor;
    return (void *)32512;
}
U(DestroyCursor, int, void *c) { (void)c; return 1; }
U(TrackPopupMenu, int, void *m, uint32_t f, int x, int y, int z, void *w, void *r) {
    (void)m; (void)f; (void)x; (void)y; (void)z; (void)w; (void)r; return 0;
}
U(SetMenuItemBitmaps, int, void *h, uint32_t p, uint32_t f, void *a, void *b) {
    (void)h; (void)p; (void)f; (void)a; (void)b; return 1;
}
U(GetLastActivePopup, void *, void *h) { return h; }
U(ModifyMenuW, int, void *m, uint32_t p, uint32_t f, uint64_t nid, const uint16_t *s) {
    (void)m; (void)p; (void)f; (void)nid; (void)s; return 1;
}
U(WindowFromPoint, void *, int32_t p) {
    (void)p;
    return lg_top();
}
/* The sizes a program lays its interface out with.  A DAISY window has no Windows frame - the
 * caption, border and edge sizes are 0 - so a program that adds them up gets the client size it
 * asked for.  SM_MENUBARHEIGHT and the scroll bar, icon, cursor, small-icon and double-click sizes
 * are the 96-dpi defaults, because 7-Zip sizes its toolbar and its menu bar from them and a 0 there
 * collapses both. */
U(GetSystemMetrics, int, int i) {
    int dw = 0, dh = 0; lp_desktop(&dw, &dh);
    switch (i) {
    case 0: case 76: case 78: return dw;                              /* screen, virtual screen */
    case 1: case 77: case 79: return dh;
    case 2: case 3: case 20: case 21: return 17;                      /* scroll bar */
    case 4: case 5: return 1;                                         /* caption */
    case 6: case 7: case 8: case 9: case 10: return 0;                /* border, edge: no Windows frame */
    case 11: case 12: case 13: case 14: return 32;                    /* icon, cursor */
    case 15: return 20;                                              /* menu bar height */
    case 16: case 17: return 0;                                       /* full-screen client: no frame */
    case 19: case 75: return 1;                                       /* mouse present, wheel present */
    case 28: case 34: return 136; case 29: case 35: return 39;        /* minimum window */
    case 32: case 33: return 20;                                      /* frame, minimized window */
    case 36: case 37: case 68: case 69: return 4;                     /* double-click and drag rectangles */
    case 38: case 39: return 75;                                      /* icon spacing */
    case 43: return 3;                                               /* mouse buttons */
    case 45: case 46: return 1;                                       /* debug and mouse-window present */
    case 49: case 50: return 16;                                      /* small icon */
    case 54: case 55: return 19;                                      /* menu bar button */
    case 56: return 1; case 57: return dh;                            /* maximize via drag */
    case 59: return dw + 12; case 60: return dh + 12;                 /* maximum tracking size */
    case 61: return dw; case 62: return dh;                           /* maximized */
    case 71: case 72: return 13;                                      /* menu check mark */
    case 80: return 1; case 81: return 1;                             /* one monitor, same display format */
    case 82: return 1; case 83: case 84: return 1;                    /* network, focus border */
    case 87: case 88: return 0;                                       /* pen windows */
    default: return 0;
    }
}
U(NotifyWinEvent, void, uint32_t e, void *w, int o, int c) {}
U(RegisterWindowMessageW, uint32_t, const uint16_t *s) { static uint32_t n = 0xc000; return ++n; }
U(SetForegroundWindowAsync, int, void *h) { return 1; }
U(AllowSetForegroundWindow, int, uint32_t p) { return 1; }
U(SetTimer2, uint64_t, void *h, uint64_t id, uint32_t ms, void *cb) { return lg_set_timer(h, id, ms, cb); }

/* ---- the clipboard, and the three imports a DX11 back end asks by name -------------------------
 * Windows hands text across as an HGLOBAL and a format number; SDL3 hands it across as UTF-8 and
 * has no handle at all.  The table below is the join.  SetClipboardData stores the handle the
 * program passed and publishes CF_UNICODETEXT/CF_TEXT to SDL, GetClipboardData answers from the
 * table and synthesises a handle from SDL when the text came from somewhere else, and
 * EmptyClipboard drops what this process put there.  CF_TEXT is answered with UTF-8 bytes: on this
 * platform there is no ANSI code page, and a caller that treats text as bytes gets what SDL holds.
 *
 * Nothing here posts WM_CLIPBOARDUPDATE to a registered listener: no program on this ladder reads
 * the clipboard except in answer to a keystroke it was given, and a message nobody listens for is
 * a queue entry that would have to be invented.
 */
#define CB_MAX 32
static struct { uint32_t f; void *h; int own; } g_cb[CB_MAX];
static int g_ncb;                       /* live formats, in the order they were set */
static uint32_t g_cbseq = 1;            /* GetClipboardSequenceNumber: moves on every change we make */
static void *cb_alloc(uint64_t n) {
    WINAPI64 void *(*f)(uint32_t, uint64_t) = w64_native_fn("KERNEL32.dll", "GlobalAlloc");
    return f ? f(0x42, n) : calloc(1, n);           /* 0x42 is GPTR: movable-or-not, zeroed */
}
static void cb_free(void *h) {
    WINAPI64 void *(*f)(void *) = w64_native_fn("KERNEL32.dll", "GlobalFree");
    if (h && f) f(h);
}
static void *cb_lock(void *h) {
    WINAPI64 void *(*f)(void *) = w64_native_fn("KERNEL32.dll", "GlobalLock");
    return f ? f(h) : h;
}
/* UTF-16 in, UTF-8 out.  A lone surrogate is passed through as three bytes rather than dropped:
 * the bytes a program receives are then a decoded copy of what it stored, defect for defect. */
static char *cb_utf8(const uint16_t *s, int n) {
    char *o = malloc((uint64_t)3 * n + 1);
    if (!o) return 0;
    int k = 0;
    for (int i = 0; i < n; i++) {
        uint32_t c = s[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < n && s[i + 1] >= 0xdc00 && s[i + 1] < 0xe000)
            c = 0x10000 + ((c - 0xd800) << 10) + (s[++i] - 0xdc00);
        if (c < 0x80) o[k++] = (char)c;
        else if (c < 0x800) { o[k++] = (char)(0xc0 | (c >> 6)); o[k++] = (char)(0x80 | (c & 0x3f)); }
        else if (c < 0x10000) { o[k++] = (char)(0xe0 | (c >> 12)); o[k++] = (char)(0x80 | ((c >> 6) & 0x3f)); o[k++] = (char)(0x80 | (c & 0x3f)); }
        else { o[k++] = (char)(0xf0 | (c >> 18)); o[k++] = (char)(0x80 | ((c >> 12) & 0x3f));
               o[k++] = (char)(0x80 | ((c >> 6) & 0x3f)); o[k++] = (char)(0x80 | (c & 0x3f)); }
    }
    o[k] = 0;
    return o;
}
/* and back.  A truncated sequence at the end of the string stops the copy instead of reading past
 * it, and a stray continuation byte is skipped: the answer is shorter, never wrong. */
static uint16_t *cb_utf16(const char *s, int *out) {
    int64_t n = (int64_t)strlen(s);
    uint16_t *o = malloc(2 * (4 * n + 1));
    if (!o) return 0;
    int k = 0;
    for (int64_t i = 0; i < n;) {
        uint8_t b = (uint8_t)s[i];
        uint32_t c; int m;
        if (b < 0x80) { c = b; m = 0; }
        else if ((b & 0xe0) == 0xc0) { c = b & 0x1fu; m = 1; }
        else if ((b & 0xf0) == 0xe0) { c = b & 0x0fu; m = 2; }
        else if ((b & 0xf8) == 0xf0) { c = b & 0x07u; m = 3; }
        else { i++; continue; }
        if (i + m >= n) break;
        for (int j = 1; j <= m; j++) c = (c << 6) | ((uint8_t)s[i + j] & 0x3fu);
        i += m + 1;
        if (c >= 0x10000) {
            c -= 0x10000;
            o[k++] = (uint16_t)(0xd800 + (c >> 10));
            o[k++] = (uint16_t)(0xdc00 + (c & 0x3ff));
        } else o[k++] = (uint16_t)c;
    }
    o[k] = 0;
    if (out) *out = k;
    return o;
}
static void cb_publish(uint32_t f, void *h) {
    if (f != 13 && f != 1) return;
    if (!SDL_WasInit(SDL_INIT_VIDEO)) SDL_InitSubSystem(SDL_INIT_VIDEO);   /* SDL only owns a clipboard once video is up */
    const void *p = cb_lock(h);
    if (!p) return;
    if (f == 1) { SDL_SetClipboardText((const char *)p); return; }
    char *u = cb_utf8((const uint16_t *)p, u16_len((const uint16_t *)p));
    if (u) { SDL_SetClipboardText(u); free(u); }
}
U(OpenClipboard, int, void *w) { (void)w; return 1; }   /* one client, so the lock is a formality */
U(CloseClipboard, int, void) { return 1; }
U(EmptyClipboard, int, void) {
    for (int i = 0; i < g_ncb; i++) if (g_cb[i].own) cb_free(g_cb[i].h);
    g_ncb = 0;
    g_cbseq++;
    if (!SDL_WasInit(SDL_INIT_VIDEO)) SDL_InitSubSystem(SDL_INIT_VIDEO);
    SDL_SetClipboardText("");
    return 1;
}
U(SetClipboardData, void *, uint32_t f, void *h) {
    if (!h) { return 0; }                               /* NULL is a query for "what is there", not a set */
    if (lg_trace()) fprintf(stderr, "u32: SetClipboardData format %u\n", f);
    for (int i = 0; i < g_ncb; i++) if (g_cb[i].f == f) {
        if (g_cb[i].own) cb_free(g_cb[i].h);
        g_cb[i].h = h;
        g_cb[i].own = 0;
        g_cbseq++;
        cb_publish(f, h);
        return h;
    }
    if (g_ncb == CB_MAX) return 0;
    g_cb[g_ncb].f = f;
    g_cb[g_ncb].h = h;
    g_cb[g_ncb].own = 0;
    g_ncb++;
    g_cbseq++;
    cb_publish(f, h);
    return h;
}
U(GetClipboardData, void *, uint32_t f) {
    for (int i = 0; i < g_ncb; i++) if (g_cb[i].f == f) return g_cb[i].h;
    if (f != 13 && f != 1) return 0;
    char *u = SDL_GetClipboardText();                   /* NULL when no video driver has a clipboard */
    if (!u || !*u) { SDL_free(u); return 0; }
    int n = 0;
    uint16_t *t = cb_utf16(u, &n);
    void *h = 0;
    if (f == 13) {
        h = cb_alloc(2 * (uint64_t)n + 2);
        if (h && t) memcpy(cb_lock(h), t, 2 * (uint64_t)n + 2);
    } else {
        h = cb_alloc((uint64_t)n + 1);
        if (h) memcpy(cb_lock(h), u, (uint64_t)n + 1);
    }
    free(t);
    SDL_free(u);
    if (!h) return 0;
    /* the handle is cached with own=1 so a program that pastes in a loop does not grow the heap;
     * the next Get of the same format frees it and answers from wherever the clipboard is then. */
    int slot = -1;
    for (int i = 0; i < g_ncb; i++) if (g_cb[i].f == f) slot = i;
    if (slot < 0 && g_ncb < CB_MAX) slot = g_ncb++;
    if (slot < 0) return h;
    if (g_cb[slot].own) cb_free(g_cb[slot].h);
    g_cb[slot].f = f;
    g_cb[slot].h = h;
    g_cb[slot].own = 1;
    return h;
}
U(IsClipboardFormatAvailable, int, uint32_t f) {
    for (int i = 0; i < g_ncb; i++) if (g_cb[i].f == f) return 1;
    if (f != 13 && f != 1) return 0;
    char *u = SDL_GetClipboardText();
    int yes = u && *u;
    SDL_free(u);
    return yes;
}
U(GetClipboardSequenceNumber, uint32_t, void) { return g_cbseq; }

/* IsWindowUnicode: every class this layer registers takes a WNDPROC and every message is queued as
 * the W form, so the answer is 1 for a live window and 0 for a handle that is not one - which is
 * what the SDK's "the window is Unicode" test has to mean for the program that asks. */
U(IsWindowUnicode, int, void *w) { return lg_win(w) != 0; }

/* GetKeyboardLayout: the thread's HKL, and the low word of one is a language id. 0x0409 is en-US
 * and the high word is a device handle no keyboard here has, so the answer is the same constant
 * the Mac layer gives and the same one GetKeyboardLayoutNameW spells "00000409". */
U(GetKeyboardLayout, void *, uint32_t t) {
    (void)t;
    if (lg_trace()) fprintf(stderr, "u32: GetKeyboardLayout -> 0x04090409\n");
    return (void *)0x04090409;
}

/* IsIconic: "is this window minimised?"  Nothing on this host minimises a window - the frame is
 * presented to an image and the window manager is not consulted - so it answers the state the
 * last ShowWindow asked for, which for a normal run is never iconic.  Dear ImGui's Win32 back end
 * asks once per frame to decide whether to keep polling the mouse. */
U(IsIconic, int32_t, void *w) {
    lgwin *x = lg_win(w);
    return x && x->iconic;
}

/* ShellExecuteW is shell32, not user32: a program that asks the shell to open a URL or a file gets
 * E_FAIL, sign-extended so that the INT_PTR a caller compares against 32 is negative and the call
 * reads as the failure it is.  A small error code would be "success, HINSTANCE 2" to half the
 * programs that check, and a silent one is how a missing shell became a crash elsewhere. */
W64(shell32, ShellExecuteW, int64_t, void *w, const uint16_t *op, const uint16_t *file,
    const uint16_t *params, const uint16_t *dir, int32_t show) {
    char f[512] = "", o[64] = "";
    if (op) w64_wide(op, o, sizeof o);
    if (file) w64_wide(file, f, sizeof f);
    if (lg_trace()) fprintf(stderr, "u32: ShellExecuteW %s \"%s\" -> E_FAIL (no shell on this host)\n",
                            o[0] ? o : "open", f);
    (void)w; (void)params; (void)dir; (void)show;
    return (int64_t)(int32_t)0x80004005;                /* E_FAIL, as an INT_PTR: <= 32, so a failure */
}

/* ---- standard controls --------------------------------------------------------------------------
 * The Linux window layer registered no control classes, so a program's SysListView32 was a plain
 * window that ignored every LVM_ message. This is the list view 7-Zip's panel drives, ported from
 * the macOS implementation in w64/ctl.h: the item and column arrays, the messages it sends, and
 * the GDI drawing. Image lists, scrollbars and drag are not here yet. */
typedef struct { uint16_t **s; int *cb; int img, st; int64_t lp; } lvi;
typedef struct { uint16_t *s; int w, fmt; } lvc;
typedef struct { lvi *i; int n, cap, top, ih, focus, mark; lvc c[64]; int nc; uint32_t bk, fg, exs;
                 void *il_normal, *il_small, *il_state; int ilhdr; } lview;
static uint32_t l32(const void *p, int o) { uint32_t v = 0; if (p) memcpy(&v, (const char *)p + o, 4); return v; }
static uint64_t l64(const void *p, int o) { uint64_t v = 0; if (p) memcpy(&v, (const char *)p + o, 8); return v; }
static int imax_(int a, int b) { return a > b ? a : b; }
static int imin_(int a, int b) { return a < b ? a : b; }
static uint64_t lvid(lgwin *w) { return (uint64_t)(uintptr_t)w->menu; }
static int64_t lvntf(lgwin *w, int code, uint8_t *b) {
    if (!w->parent) return 0;
    if (b) { *(void **)b = w; *(uint64_t *)(b + 8) = lvid(w); *(uint32_t *)(b + 16) = (uint32_t)code; }
    return lg_send(w->parent, 0x4e, lvid(w), (int64_t)(uintptr_t)b);      /* WM_NOTIFY */
}
/* A cell whose text is LPSTR_TEXTCALLBACK keeps none of its own: the program is asked for it with
   LVN_GETDISPINFOW, exactly as on Windows, and may answer with the buffer or a string of its own.
   7-Zip's file panel is all callbacks, so without this it painted rows with no text. */
static uint16_t *lvtext(lgwin *w, int i, int sub, uint16_t *buf, int n) {
    lview *t = w->ctl;
    if (!t || i < 0 || i >= t->n) return 0;
    if (t->i[i].s && sub >= 0 && sub < 64 && t->i[i].s[sub]) return t->i[i].s[sub];
    if (!t->i[i].cb || sub < 0 || sub >= 64 || !(t->i[i].cb[sub] || (sub && t->i[i].cb[0]))) return 0;
    uint8_t b[128] = {0};
    *(uint32_t *)(b + 24) = 1;                                  /* LVIF_TEXT */
    *(int *)(b + 28) = i; *(int *)(b + 32) = sub;
    *(uint32_t *)(b + 36) = (uint32_t)t->i[i].st;               /* the item's own state, image and lParam:
    *(int *)(b + 60) = t->i[i].img;                              * a program finds its data through them */
    *(int64_t *)(b + 64) = t->i[i].lp;
    *(uint64_t *)(b + 48) = (uint64_t)(uintptr_t)buf;
    *(int *)(b + 56) = n;
    if (n > 0) buf[0] = 0;
    lvntf(w, -177, b);                                          /* LVN_GETDISPINFOW */
    uint16_t *o = (uint16_t *)(uintptr_t)*(uint64_t *)(b + 48);
    return o ? o : (n > 0 ? buf : 0);
}
/* An item's icon: its own index, or - when it was set to I_IMAGECALLBACK (-1) - whatever the
 * program answers to LVN_GETDISPINFOW with LVIF_IMAGE (2).  The callback is the normal case for a
 * file panel, which does not know a row's icon until the row is painted. */
static int lvimg(lgwin *w, int i) {
    lview *t = w->ctl;
    if (!t || i < 0 || i >= t->n) return -1;
    if (t->i[i].img >= 0) return t->i[i].img;
    if (t->i[i].img != -1) return -1;
    uint8_t b[128] = {0};
    *(uint32_t *)(b + 24) = 2;                                  /* LVIF_IMAGE */
    *(int *)(b + 28) = i; *(int *)(b + 32) = 0;
    *(uint32_t *)(b + 36) = (uint32_t)t->i[i].st;
    *(int *)(b + 60) = t->i[i].img;
    *(int64_t *)(b + 64) = t->i[i].lp;
    lvntf(w, -177, b);                                          /* LVN_GETDISPINFOW */
    return *(int *)(b + 60);
}
/* The small icon list, drawn at (x, y) into the DC.  ImageList_Draw is comctl32's, so it is
 * reached by name; when it is absent nothing is drawn and the caller keeps its text position.
 * The pointer MUST be ms_abi (WINAPI64): every W64 export is, and calling it as SysV passes the
 * arguments in the wrong registers - the handle arrived as 4 and the draw read past it. */
static int lvdrawimg(lgwin *w, gdc *d, void *il, int idx, int x, int y) {
    if (!il || idx < 0) return 0;
    int (WINAPI64 *draw)(void *, int, void *, int, int, uint32_t) = w64_native_fn("COMCTL32.dll", "ImageList_Draw");
    if (!draw) return 0;
    return draw(il, idx, d, x, y, 0) != 0;                      /* ILD_NORMAL */
}
/* The item's icon from the list a report-mode row uses, drawn at (x, y).  Windows draws LVSIL_NORMAL
 * (the large list) when one is set, else LVSIL_SMALL - a row is one line tall, so a 32x32 icon is
 * clipped to the row exactly as Windows clips it.  Returns the width the text must move right by,
 * 0 when nothing was drawn, so the caller keeps its text position. */
static int lvicon(lgwin *w, gdc *d, void *il, int idx, int x, int y) {
    if (!il || idx < 0) return 0;
    liml *l = il;
    if (l->kind < 0 || l->cx <= 0) return 0;
    if (!lvdrawimg(w, d, il, idx, x, y)) return 0;
    return l->cx + 2;
}
/* ---- sorting ----------------------------------------------------------------------------------
 * LVM_SORTITEMS hands the list view the program's own comparator and a context value; the
 * comparator is Windows code (ms_abi) and sees each item's lParam - LVM_SORTITEMSEX gives it item
 * indices instead. The host qsort sorts an index array through a thunk, and the items are permuted
 * once at the end, so the comparator always sees the list as it was when the sort began: 7-Zip's
 * comparator calls back into the list view (LVM_GETITEMTEXTW) to read the text it compares, and a
 * half-permuted list would answer it from the wrong row. */
static __thread WINAPI64 int (*g_lvcmp)(int64_t, int64_t, int64_t);
static __thread int64_t g_lvsortp;
static __thread int g_lvsortex;
static __thread const lvi *g_lvitems;
static int lvcmp_thunk(const void *a, const void *b) {
    int ia = *(const int *)a, ib = *(const int *)b;
    int64_t x = g_lvsortex ? ia : g_lvitems[ia].lp;
    int64_t y = g_lvsortex ? ib : g_lvitems[ib].lp;
    return g_lvcmp(x, y, g_lvsortp);
}
static int lvsort(lgwin *w, lview *t, int ex, int64_t ctx, void *fn) {
    if (!t->n || !fn) return 0;
    int *ord = malloc(sizeof(int) * (size_t)t->n);
    lvi *nw = malloc(sizeof(lvi) * (size_t)t->n);
    if (!ord || !nw) { free(ord); free(nw); return 0; }
    for (int k = 0; k < t->n; k++) ord[k] = k;
    int of = t->focus, om = t->mark;
    g_lvcmp = (WINAPI64 int (*)(int64_t, int64_t, int64_t))fn; g_lvsortp = ctx; g_lvsortex = ex; g_lvitems = t->i;
    qsort(ord, (size_t)t->n, sizeof(int), lvcmp_thunk);
    g_lvcmp = 0; g_lvitems = 0;
    for (int k = 0; k < t->n; k++) nw[k] = t->i[ord[k]];
    memcpy(t->i, nw, sizeof(lvi) * (size_t)t->n);
    free(nw);
    /* the focused and marked items are identities, not positions: follow them to their new index */
    t->focus = t->mark = -1;
    for (int k = 0; k < t->n; k++) { if (ord[k] == of) t->focus = k; if (ord[k] == om) t->mark = k; }
    free(ord);
    lg_invalidate(w, 0, 0);
    return 1;
}
static void lvneed(lview *t, int n) {
    if (n > t->cap) { int o = t->cap; t->cap = n * 2 + 16; t->i = realloc(t->i, sizeof(lvi) * t->cap); memset(t->i + o, 0, sizeof(lvi) * (size_t)(t->cap - o)); }
}
static void lvset(lvi *x, const uint8_t *p, int wide) {
    int mk = (int)l32(p, 0), sub = (int)l32(p, 8);
    if ((mk & 1) && sub >= 0 && sub < 64) {
        if (!x->s) { x->s = calloc(64, sizeof(void *)); x->cb = calloc(64, sizeof(int)); }
        void *s = (void *)(uintptr_t)l64(p, 24);
        free(x->s[sub]); x->s[sub] = 0; x->cb[sub] = 0;
        if ((int64_t)(uintptr_t)s == -1) x->cb[sub] = 1;          /* LPSTR_TEXTCALLBACK */
        else if (s) { if (wide) x->s[sub] = u16dup(s); else { uint16_t b[2048]; u16_from_a(b, s, 2048); x->s[sub] = u16dup(b); } }
    }
    if (!sub) { if (mk & 2) x->img = (int)l32(p, 36); if (mk & 4) x->lp = (int64_t)l64(p, 40); }
}
static void lvitem_free(lvi *x) {
    if (x->s) { for (int k = 0; k < 64; k++) free(x->s[k]); free(x->s); }
    free(x->cb); memset(x, 0, sizeof *x);
}
static int lvrep(lgwin *w) { return (w->style & 3) == 1; }         /* LVS_REPORT */
static int lvhead(lview *t) { return t->nc ? t->ih : 0; }
static void lvchg(lgwin *w, lview *t, int i, int st, int mask) {
    if (i < 0 || i >= t->n) return;
    int o = t->i[i].st, n = (o & ~mask) | (st & mask);
    if (o == n) return;
    uint8_t b[72] = {0}; *(int *)(b + 24) = i; *(int *)(b + 32) = n; *(int *)(b + 36) = o; *(int *)(b + 40) = 8;
    memcpy(b + 56, &t->i[i].lp, 8);
    if (lvntf(w, -100, b)) return;                             /* LVN_ITEMCHANGING */
    t->i[i].st = n; if (n & 1) t->focus = i;
    lvntf(w, -101, b);                                         /* LVN_ITEMCHANGED */
    lg_invalidate(w, 0, 0);
}
static void lvone(lgwin *w, lview *t, int i) {
    for (int k = 0; k < t->n; k++) if (k != i && (t->i[k].st & 3)) lvchg(w, t, k, 0, 3);
    lvchg(w, t, i, 3, 3); t->mark = i;
}
static int lvhit(lgwin *w, lview *t, int x, int y, int *sub) {
    int h = lvhead(t); if (sub) *sub = 0;
    if (y < h) return -1;
    int i = t->top + (y - h) / t->ih;
    if (i >= t->n) return -1;
    if (lvrep(w)) { int X = 0, k = 0; for (; k < t->nc; k++) { if (x < X + t->c[k].w) break; X += t->c[k].w; } if (sub) *sub = imin_(k, t->nc - 1); }
    return i;
}
static int64_t WINAPI64 lv_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp) {
    lgwin *w = hw;
    lview *t = w->ctl; int i;
    if (!t) { if (m == 0x81) { t = w->ctl = calloc(1, sizeof *t); t->ih = 18; t->focus = t->mark = -1; t->bk = lg_syscolor(5); t->fg = lg_syscolor(8); } else return lg_defp(w, m, wp, lp); }
    int hd = lvhead(t);
    switch (m) {
    case 0x82:                                                          /* WM_NCDESTROY */
        for (i = 0; i < t->n; i++) lvitem_free(&t->i[i]);
        for (i = 0; i < t->nc; i++) free(t->c[i].s);
        free(t->i); free(t); break;
    case 0x14: return 1;                                                /* WM_ERASEBKGND */
    case 0x5: lg_invalidate(w, 0, 1); return 0;                          /* WM_SIZE */
    case 0x30: return 0;                                                 /* WM_SETFONT */
    case 0x2005: return 1;                                               /* CCM_SETUNICODEFORMAT */
    case 0x1000: return t->bk;                                           /* LVM_GETBKCOLOR */
    case 0x1001: t->bk = (uint32_t)lp; lg_invalidate(w, 0, 1); return 1;
    case 0x1024: t->fg = (uint32_t)lp; lg_invalidate(w, 0, 1); return 1;  /* LVM_SETTEXTCOLOR */
    case 0x1023: return t->fg;
    case 0x1002: {                                                      /* LVM_GETIMAGELIST */
        /* LVSIL_NORMAL 0 is the large list, LVSIL_SMALL 1 the one small icons and report rows
         * use, LVSIL_STATE 2 the state overlay. A program sets the small one and then draws its
         * rows with LVM_GETIMAGELIST(LVSIL_SMALL), so both directions have to answer the handle
         * it gave. */
        switch ((int)wp) {
        case 0: return (int64_t)t->il_normal;
        case 1: return (int64_t)t->il_small;
        case 2: return (int64_t)t->il_state;
        case 3: return (int64_t)t->ilhdr;
        default: return 0;
        }
    }
    case 0x1003: {                                                      /* LVM_SETIMAGELIST */
        void *o = 0;
        switch ((int)wp) {
        case 0: o = t->il_normal; t->il_normal = (void *)lp; break;
        case 1: o = t->il_small; t->il_small = (void *)lp; break;
        case 2: o = t->il_state; t->il_state = (void *)lp; break;
        case 3: o = (void *)t->ilhdr; t->ilhdr = (int)lp; break;
        default: return 0;
        }
        lg_invalidate(w, 0, 1);
        return (int64_t)o;
    }
    case 0x1036: { uint32_t o = t->exs; t->exs = wp ? (o & ~(uint32_t)wp) | ((uint32_t)lp & (uint32_t)wp) : (uint32_t)lp;
                   lg_invalidate(w, 0, 1); return o; }                    /* LVM_SETEXTENDEDLISTVIEWSTYLE */
    case 0x1037: return t->exs;
    case 0x1030:                                                       /* LVM_SORTITEMS */
        /* wParam is lParamSort and lParam the comparator - the message form is (WPARAM)ctx,
         * (LPARAM)pfnCompare, the reverse of the C macro's argument order */
        return lvsort(w, t, 0, (int64_t)wp, (void *)(uintptr_t)lp);
    case 0x1051:                                                       /* LVM_SORTITEMSEX */
        return lvsort(w, t, 1, (int64_t)wp, (void *)(uintptr_t)lp);
    case 0x1004: return t->n;                                           /* LVM_GETITEMCOUNT */
    case 0x102f: lvneed(t, (int)wp);                                   /* LVM_SETITEMCOUNT */
                 /* Not the item count for an ordinary list view: Windows only pre-allocates
                    there, and a program's inserts after it are counted on their own. It is the
                    count for a virtual one (LVS_OWNERDATA), whose items are never inserted. */
                 if (w->style & 0x1000) { t->n = (int)wp; if (t->focus >= t->n) t->focus = -1; lg_invalidate(w, 0, 1); }
                 return 1;
    case 0x1007: case 0x104d: {                                         /* LVM_INSERTITEMW */
        const uint8_t *p = (const uint8_t *)(uintptr_t)lp;
        int at = imax_(0, imin_((int)l32(p, 4), t->n));
        lvneed(t, t->n + 1);
        memmove(t->i + at + 1, t->i + at, sizeof(lvi) * (size_t)(t->n - at));
        memset(&t->i[at], 0, sizeof(lvi)); t->n++;
        if (t->focus >= at) t->focus++;
        lvset(&t->i[at], p, m == 0x104d);
        if (l32(p, 0) & 8) lvchg(w, t, at, (int)l32(p, 12), (int)l32(p, 16));
        lg_invalidate(w, 0, 1);
        return at; }
    case 0x1006: case 0x104c:                                           /* LVM_SETITEMW */
        i = (int)l32((void *)(uintptr_t)lp, 4); if (i < 0 || i >= t->n) return 0;
        lvset(&t->i[i], (const uint8_t *)(uintptr_t)lp, m == 0x104c);
        if (l32((void *)(uintptr_t)lp, 0) & 8) lvchg(w, t, i, (int)l32((void *)(uintptr_t)lp, 12), (int)l32((void *)(uintptr_t)lp, 16));
        lg_invalidate(w, 0, 0); return 1;
    case 0x102e: case 0x1074:                                           /* LVM_SETITEMTEXTW */
        if (wp < (uint64_t)t->n) { uint8_t q[72]; memcpy(q, (void *)(uintptr_t)lp, 48); *(int *)q = 1; lvset(&t->i[wp], q, m == 0x1074); lg_invalidate(w, 0, 0); }
        return 1;
    case 0x1005: case 0x104b: {                                         /* LVM_GETITEMW */
        uint8_t *p = (uint8_t *)(uintptr_t)lp; i = (int)l32(p, 4); if (i < 0 || i >= t->n) return 0;
        int mk = (int)l32(p, 0), sub = (int)l32(p, 8);
        if ((mk & 1) && l64(p, 24)) {
            uint16_t *s = t->i[i].s && sub < 64 ? t->i[i].s[sub] : 0;
            uint16_t *dst = (uint16_t *)(uintptr_t)l64(p, 24); int n = (int)l32(p, 32);
            int k = s ? imin_(u16_len(s), n - 1) : 0; if (k > 0) memcpy(dst, s, (size_t)k * 2); if (n > 0) dst[k] = 0;
        }
        if (mk & 2) *(int *)(p + 36) = t->i[i].img;
        if (mk & 4) memcpy(p + 40, &t->i[i].lp, 8);
        if (mk & 8) *(int *)(p + 12) = t->i[i].st & (int)l32(p, 16);
        return 1; }
    case 0x102d: case 0x1073: {                                         /* LVM_GETITEMTEXTW */
        if (wp >= (uint64_t)t->n) return 0;
        uint8_t *p = (uint8_t *)(uintptr_t)lp; int sub = (int)l32(p, 8);
        uint16_t *dst = (uint16_t *)(uintptr_t)l64(p, 24); int n = (int)l32(p, 32);
        uint16_t tb[1024]; uint16_t *s = lvtext(w, (int)wp, sub, tb, n > 0 && n < 1024 ? n : 1024);
        int k = s ? imin_(u16_len(s), n - 1) : 0; if (k > 0) memcpy(dst, s, (size_t)k * 2); if (n > 0) dst[k] = 0;
        return k; }
    case 0x1008:                                                       /* LVM_DELETEITEM */
        i = (int)wp; if (i < 0 || i >= t->n) return 0;
        lvitem_free(&t->i[i]);
        memmove(t->i + i, t->i + i + 1, sizeof(lvi) * (size_t)(t->n - i - 1)); t->n--;
        if (t->focus == i) t->focus = -1; else if (t->focus > i) t->focus--;
        lg_invalidate(w, 0, 1); return 1;
    case 0x1009:                                                       /* LVM_DELETEALLITEMS */
        for (i = 0; i < t->n; i++) lvitem_free(&t->i[i]);
        t->n = t->top = 0; t->focus = -1; lg_invalidate(w, 0, 1); return 1;
    case 0x100c: for (i = (int)wp + 1; i < t->n; i++) { if ((lp & 2) && !(t->i[i].st & 2)) continue; if ((lp & 1) && !(t->i[i].st & 1)) continue; return i; } return -1;
    case 0x1032: { int k = 0; for (i = 0; i < t->n; i++) k += (t->i[i].st & 2) != 0; return k; }
    case 0x1042: return t->mark; case 0x1043: { int o = t->mark; t->mark = (int)lp; return o; }
    case 0x100e: case 0x1038: {                                         /* LVM_GETITEMRECT / SUBITEMRECT */
        int32_t *q = (int32_t *)(uintptr_t)lp;
        if (!q || wp >= (uint64_t)t->n) return 0;
        int sub = m == 0x1038 ? q[1] : 0; int X = 0;
        for (int k = 0; k < sub && k < t->nc; k++) X += t->c[k].w;
        int y = hd + ((int)wp - t->top) * t->ih;
        q[0] = X; q[1] = y;
        q[2] = lvrep(w) ? (sub < t->nc ? X + t->c[sub].w : X) : w->cw;
        q[3] = y + t->ih; return 1; }
    case 0x1012: case 0x1039: {                                         /* LVM_HITTEST */
        int32_t *q = (int32_t *)(uintptr_t)lp; int sub;
        i = lvhit(w, t, q[0], q[1], &sub); q[2] = 0; q[3] = i; if (m == 0x1039) q[4] = sub; return i; }
    case 0x1013: return 1; case 0x1014: lg_invalidate(w, 0, 0); return 1;
    case 0x1027: return t->top; case 0x1028: return imax_(1, (w->ch - hd) / t->ih);
    case 0x102b:                                                       /* LVM_SETITEMSTATE */
        if ((int)wp == -1) for (i = 0; i < t->n; i++) lvchg(w, t, i, (int)l32((void *)(uintptr_t)lp, 12), (int)l32((void *)(uintptr_t)lp, 16));
        else lvchg(w, t, (int)wp, (int)l32((void *)(uintptr_t)lp, 12), (int)l32((void *)(uintptr_t)lp, 16));
        return 1;
    case 0x102c: return wp < (uint64_t)t->n ? t->i[wp].st & (int)lp : 0;
    case 0x101f: return 0;                                              /* LVM_GETHEADER */
    case 0x1011: case 0x1057: {                                          /* LVM_GETSTRINGWIDTHW */
        if (m == 0x1011) { uint16_t b[1024]; u16_from_a(b, (const char *)(uintptr_t)lp, 1024); i = u16_len(b); return (int64_t)i * 7; }
        return (int64_t)u16_len((const uint16_t *)(uintptr_t)lp) * 7; }
    case 0x101b: case 0x1061: {                                         /* LVM_INSERTCOLUMNW */
        if (t->nc >= 64) return -1;
        const uint8_t *p = (const uint8_t *)(uintptr_t)lp;
        int at = imax_(0, imin_((int)wp, t->nc));
        memmove(t->c + at + 1, t->c + at, sizeof(lvc) * (size_t)(t->nc - at));
        lvc *c = &t->c[at]; memset(c, 0, sizeof *c);
        int mk = (int)l32(p, 0);
        c->w = (mk & 2) ? (int)l32(p, 8) : 100; if (mk & 1) c->fmt = (int)l32(p, 4);
        if ((mk & 4) && l64(p, 16)) { if (m == 0x1061) c->s = u16dup((const uint16_t *)(uintptr_t)l64(p, 16)); else { uint16_t b[512]; u16_from_a(b, (const char *)(uintptr_t)l64(p, 16), 512); c->s = u16dup(b); } }
        t->nc++; lg_invalidate(w, 0, 1); return at; }
    case 0x101a: case 0x1060: {                                         /* LVM_SETCOLUMNW */
        if (wp >= (uint64_t)t->nc) return 0;
        const uint8_t *p = (const uint8_t *)(uintptr_t)lp; lvc *c = &t->c[wp]; int mk = (int)l32(p, 0);
        if (mk & 2) c->w = (int)l32(p, 8); if (mk & 1) c->fmt = (int)l32(p, 4);
        if ((mk & 4) && l64(p, 16)) { free(c->s); c->s = m == 0x1060 ? u16dup((const uint16_t *)(uintptr_t)l64(p, 16)) : 0; }
        lg_invalidate(w, 0, 1); return 1; }
    case 0x1019: case 0x105f: {                                         /* LVM_GETCOLUMNW */
        if (wp >= (uint64_t)t->nc) return 0;
        uint8_t *p = (uint8_t *)(uintptr_t)lp; lvc *c = &t->c[wp]; int mk = (int)l32(p, 0);
        if (mk & 2) *(int *)(p + 8) = c->w; if (mk & 1) *(int *)(p + 4) = c->fmt; if (mk & 8) *(int *)(p + 28) = (int)wp;
        /* LVCF_ORDER (0x20): iOrder is the column's own index, at offset 36 (0x24) on x64. A
         * program that saves its column layout asks for LVCF_WIDTH | LVCF_ORDER and reads both
         * fields back; leaving iOrder unwritten hands it whatever was on its stack. */
        if (mk & 0x20) *(int *)(p + 36) = (int)wp;
        if ((mk & 4) && l64(p, 16) && m == 0x105f && c->s) { uint16_t *dst = (uint16_t *)(uintptr_t)l64(p, 16); int k = imin_(u16_len(c->s), (int)l32(p, 24) - 1); if (k > 0) memcpy(dst, c->s, (size_t)k * 2); dst[k] = 0; }
        return 1; }
    case 0x101c: if (wp < (uint64_t)t->nc) { free(t->c[wp].s); memmove(t->c + wp, t->c + wp + 1, sizeof(lvc) * (size_t)(t->nc - wp - 1)); t->nc--; lg_invalidate(w, 0, 1); } return 1;
    case 0x101d: return wp < (uint64_t)t->nc ? t->c[wp].w : 0;
    case 0x101e: if (wp < (uint64_t)t->nc) { int v = (int)(int16_t)lp; t->c[wp].w = v < 0 ? 100 : v; lg_invalidate(w, 0, 1); } return 1;
    case 0x100: {                                                      /* WM_KEYDOWN */
        int vis = imax_(1, (w->ch - hd) / t->ih); i = t->focus;
        /* The parent hears about every key first (LVN_KEYDOWN), and VK_RETURN is the "activate"
         * key for a list view: NM_RETURN is what 7-Zip's panel opens a folder or an archive with. */
        uint8_t kb[32] = {0}; *(uint16_t *)(kb + 24) = (uint16_t)wp;   /* NMLVKEYDOWN: hdr, wVKey, flags */
        lvntf(w, -155, kb);                                         /* LVN_KEYDOWN */
        if (wp == 0x0d) { uint8_t rb[24] = {0}; lvntf(w, -4, rb); return 0; }   /* NM_RETURN */
        if (wp == 0x26) i--; else if (wp == 0x28) i++; else if (wp == 0x21) i -= vis; else if (wp == 0x22) i += vis;
        else if (wp == 0x24) i = 0; else if (wp == 0x23) i = t->n - 1; else return 0;
        i = imax_(0, imin_(i, t->n - 1));
        if (t->n) { lvone(w, t, i); if (i < t->top) t->top = i; if (i >= t->top + vis) t->top = i - vis + 1; lg_invalidate(w, 0, 0); }
        return 0; }
    case 0x201: case 0x203: case 0x204: {                               /* clicks */
        int sub, x = (int16_t)lp, y = (int16_t)(lp >> 16);
        i = lvhit(w, t, x, y, &sub);
        /* a click on the header row is the header's, not an item's: y < hd is above the first
         * row, and lvhit answers -1 there. The program gets LVN_COLUMNCLICK with the column the
         * x falls in, which is how a header sorts a list. */
        if (i < 0 && y < hd && t->nc) {
            int X = 0, col = t->nc - 1;
            for (int k = 0; k < t->nc; k++) { if (x < X + t->c[k].w) { col = k; break; } X += t->c[k].w; }
            uint8_t hb[72] = {0}; *(int *)(hb + 24) = -1; *(int *)(hb + 28) = col; *(int *)(hb + 44) = x; *(int *)(hb + 48) = y;
            lvntf(w, -108, hb);                                     /* LVN_COLUMNCLICK */
            return 0;
        }
        if (i < 0) { for (int k = 0; k < t->n; k++) lvchg(w, t, k, 0, 2); }
        else lvone(w, t, i);
        uint8_t b[72] = {0}; *(int *)(b + 24) = i; *(int *)(b + 28) = sub; *(int *)(b + 44) = x; *(int *)(b + 48) = y;
        /* NMITEMACTIVATE.lParam (offset 56 on 64-bit: NMHDR is 24, then the ints, POINT ptAction at
         * 44, and lParam 8-aligned at 56) is the item's own lParam - it is how a program that keeps
         * its data behind the rows knows which one was clicked. */
        if (i >= 0 && i < t->n) *(int64_t *)(b + 56) = t->i[i].lp;
        lvntf(w, m == 0x201 ? -2 : m == 0x203 ? -3 : -5, b);
        return 0; }
    case 0xf: {                                                        /* WM_PAINT */
        uint8_t ps[72]; gdc *d = w_user32_BeginPaint(w, ps);
        if (!d) return 0;
        lg_dc_font(d, lg_font(-12, 400, 0, 0));   /* nothing selected a font: gdi draws no text without one */
        int32_t cr[4]; w_user32_GetClientRect(w, cr); int W = cr[2], H = cr[3];
        uint32_t win = lg_cref_rgb(t->bk), txt = lg_cref_rgb(t->fg);
        uint32_t face = lg_syscolor_rgb(15), ink = lg_syscolor_rgb(18), edge = lg_syscolor_rgb(6);
        uint32_t hi = lg_syscolor_rgb(13), hit = lg_syscolor_rgb(14);
        lg_fill_rect(d, 0, 0, W, H, win);
        if (hd) {
            lg_fill_rect(d, 0, 0, W, hd, face);
            lg_fill_rect(d, 0, hd - 1, W, 1, edge);
            lg_text_colors(d, ink, face);
            int X = 0;
            for (int k = 0; k < t->nc; k++) {
                if (t->c[k].s) lg_text(d, X + PAD_UI, 2, t->c[k].s, -1);
                X += t->c[k].w; lg_fill_rect(d, X - 1, 0, 1, hd, edge);
            }
        }
        for (i = t->top; i < t->n; i++) {
            int y = hd + (i - t->top) * t->ih; if (y >= H) break;
            int on = t->i[i].st & 2;
            if (on) { lg_fill_rect(d, 0, y, W, t->ih, hi); lg_text_colors(d, hit, hi); }
            else lg_text_colors(d, txt, win);
            int X = 0;
            int img = lvimg(w, i);
            for (int k = 0; k < t->nc; k++) {
                uint16_t tb[512];
                uint16_t *s = lvtext(w, i, k, tb, 512);
                /* DAISY_LVDUMP=1: the rows as the list view itself resolved them - the text of a
                 * callback item only exists here, inside the control, so this is how a run of a
                 * real program (7zFM's panel) can be checked from the outside. */
                if (s && getenv("DAISY_LVDUMP")) { char a[256]; u16_to_a(a, s, 256);
                    fprintf(stderr, "u32: lv %p row %d col %d img %d '%s'\n", (void *)w, i, k, img, a); }
                int x = X + PAD_UI;
                /* the item's image, from the large list (LVSIL_NORMAL) when it has one, else the
                   small one: a row in report mode is one line tall, so a 32x32 icon is clipped to
                   the row exactly as Windows clips it. The index came from lvimg, so an item
                   inserted with I_IMAGECALLBACK uses what the program answered. */
                void *il = k ? 0 : (t->il_normal ? t->il_normal : t->il_small);
                if (il && (uint64_t)il > 0x10000 && img >= 0) x += lvicon(w, d, il, img, x, y + 1);
                if (s) lg_text(d, x, y + 1, s, -1);
                X += t->c[k].w;
            }
        }
        w_user32_EndPaint(w, ps); return 0; }
    }
    return m >= 0x400 ? 0 : lg_defp(w, m, wp, lp);
}
/* ---- the system control classes comctl32 asks user32 for ----
 * ComboBoxEx32 creates a "combobox" (lowercase) child, and the combo creates an edit child for a
 * CBS_DROPDOWN.  These are user32's own classes on Windows, so comctl32 expects user32 to have
 * registered them; without them the combo's CreateWindowExW failed and ComboBoxEx32 tore itself
 * down (WM_CREATE answered -1), taking 7zFM's path bar with it.  Each keeps one state struct in
 * w->ctl and paints its own client area, the same shape lv_proc has. */
typedef struct { uint16_t **it; int n, cap, cur, drop, drop_h, shown_drop; uint16_t *text; } cmb_st;
typedef struct { uint16_t *t; int cap, a, b, scroll; } edt_st;

static int u16starts(const uint16_t *s, const uint16_t *pre) {
    for (int i = 0; pre[i]; i++) if (!s[i] || (s[i] | 32) != (pre[i] | 32)) return 0;
    return 1;
}

static int64_t WINAPI64 combo_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp) {
    lgwin *w = hw;
    cmb_st *c = w->ctl;
    if (!c) {
        if (m == 0x81) {                                              /* WM_CREATE */
            c = w->ctl = calloc(1, sizeof *c);
            c->cur = -1; c->cap = 8; c->it = calloc((size_t)c->cap, sizeof(void *));
            /* The window text a combo is created with is its initial edit content. */
            if (w->title[0]) { c->text = u16dup(w->title); }
            return 1;
        }
        return lg_defp(w, m, wp, lp);
    }
    switch (m) {
    case 0x82:                                                        /* WM_NCDESTROY */
        for (int i = 0; i < c->n; i++) free(c->it[i]);
        free(c->it); free(c->text); free(c); return 0;
    case 0x14: return 1;                                               /* WM_ERASEBKGND */
    /* A combo box is not as tall as you ask it to be: cy is the height of the DROPPED list, and
     * the window itself stays one item high. Without this a ComboBoxEx32 in a rebar band grew to
     * the band's whole height (740x520), the rebar then reported that as RB_GETBARHEIGHT, and
     * 7zFM sized its file panel from it - the list view was squeezed to 768x1. */
    case 0x46: {                                                      /* WM_WINDOWPOSCHANGING */
        uint8_t *wpos = (uint8_t *)(uintptr_t)lp;                      /* WINDOWPOS: hwnd, after, x, y, cx, cy, flags */
        int32_t req = *(int32_t *)(wpos + 28);                          /* cy as asked */
        if (req > 0) c->drop_h = req;
        *(int32_t *)(wpos + 28) = CB_CLOSED_H;                          /* the closed height: one item plus the border */
        return 0; }
    case 0xc:                                                          /* WM_SETTEXT */
        /* setting the text replaces what the combo shows, so the selection no longer stands:
         * WM_GETTEXT answers with the selected item first, and would ignore this otherwise */
        free(c->text); c->text = u16dup((const uint16_t *)(uintptr_t)lp);
        c->cur = -1;
        lg_invalidate(w, 0, 1); return 1;
    case 0xd: {                                                        /* WM_GETTEXT */
        const uint16_t *s = c->cur >= 0 && c->cur < c->n ? c->it[c->cur] : c->text;
        int n = (int)wp, k = u16_len(s);
        if (n <= 0) return 0;
        if (k > n - 1) k = n - 1;
        if (k) memcpy((void *)(uintptr_t)lp, s, (size_t)k * 2);
        ((uint16_t *)(uintptr_t)lp)[k] = 0;
        return k;
    }
    case 0xe: {                                                        /* WM_GETTEXTLENGTH */
        const uint16_t *s = c->cur >= 0 && c->cur < c->n ? c->it[c->cur] : c->text;
        return u16_len(s);
    }
    case 0x143: {                                                      /* CB_ADDSTRING */
        if (c->n == c->cap) { c->cap = c->cap * 2 + 8; c->it = realloc(c->it, sizeof(void *) * (size_t)c->cap); }
        c->it[c->n] = u16dup((const uint16_t *)(uintptr_t)lp);
        lg_invalidate(w, 0, 1);
        return c->n++;
    }
    case 0x144: {                                                      /* CB_DELETESTRING */
        int i = (int)wp;
        if (i < 0 || i >= c->n) return -1;
        free(c->it[i]);
        memmove(c->it + i, c->it + i + 1, sizeof(void *) * (size_t)(c->n - i - 1));
        c->n--;
        if (c->cur == i) c->cur = -1; else if (c->cur > i) c->cur--;
        lg_invalidate(w, 0, 1);
        return c->n;
    }
    case 0x146: case 0x14b:                                            /* CB_RESETCONTENT, CB_SETCURSEL */
        if (m == 0x146) {
            for (int i = 0; i < c->n; i++) free(c->it[i]);
            c->n = 0; c->cur = -1;
        } else c->cur = (int)wp < c->n ? (int)wp : -1;
        lg_invalidate(w, 0, 1);
        return m == 0x14b && c->cur >= 0 ? c->cur : 0;
    case 0x147: return c->cur;                                         /* CB_GETCURSEL */
    case 0x148: return c->n;                                           /* CB_GETCOUNT */
    case 0x149: {                                                     /* CB_GETLBTEXT */
        int i = (int)wp;
        if (i < 0 || i >= c->n || !lp) return 0;
        int k = u16_len(c->it[i]);
        memcpy((void *)(uintptr_t)lp, c->it[i], (size_t)(k + 1) * 2);
        return k;
    }
    case 0x14a: return wp < (uint64_t)c->n ? u16_len(c->it[wp]) : 0;    /* CB_GETLBTEXTLEN */
    case 0x156: return c->shown_drop;                                  /* CB_GETDROPPEDSTATE */
    case 0x157: c->shown_drop = (int)wp; lg_invalidate(w, 0, 1); return 0;   /* CB_SHOWDROPDOWN */
    case 0x14f: return c->shown_drop ? 1 : 0;                          /* CB_GETDROPPEDCONTROLRECT-ex */
    case 0x168: return 0;                                              /* CB_GETDROPPEDWIDTH */
    case 0x169: return (int64_t)wp;                                    /* CB_SETDROPPEDWIDTH */
    case 0x15f: return c->drop;                                        /* CB_GETMINVISIBLE */
    case 0x160: c->drop = (int)wp; return 1;                           /* CB_SETMINVISIBLE */
    case 0x158: return 0;                                              /* CB_SETITEMHEIGHT */
    case 0x159: return CB_ITEM_H;                                      /* CB_GETITEMHEIGHT */
    case 0x170: case 0x171: return 0;                                  /* CB_SET/GETEXTENDEDUI */
    case 0x152: return 0;                                              /* CB_GETEDITCONTROL: no separate edit */
    case 0x153: return -1;                                             /* CB_GETCOMBOBOXINFO: nothing to report */
    case 0x201: case 0x203: {                                          /* WM_LBUTTONDOWN/UP: pick a row */
        int i = (int)((lp & 0xffff0000) >> 16) / CB_ITEM_H;             /* rows are CB_ITEM_H high, what CB_GETITEMHEIGHT reports */
        if (i >= 0 && i < c->n) {
            c->cur = i;
            if (w->parent) lg_send(w->parent, 0x111, (uint64_t)(m == 0x201 ? 1 : 9) << 16 | ((uint64_t)(uint16_t)w_user32_GetDlgCtrlID(w) & 0xffff), (int64_t)w);
        } else if (c->n > 0 && !c->shown_drop) c->shown_drop = 1;
        lg_invalidate(w, 0, 1);
        return 0; }
    case 0x100: {                                                     /* WM_KEYDOWN */
        int k = (int)wp, n = c->n;
        if (k == 0x28 && n) c->cur = (c->cur + 1) % n;                  /* VK_DOWN */
        else if (k == 0x26 && n) c->cur = c->cur <= 0 ? n - 1 : c->cur - 1;   /* VK_UP */
        else if (k == 0x0d && c->shown_drop) c->shown_drop = 0;         /* VK_RETURN */
        else return lg_defp(w, m, wp, lp);
        lg_invalidate(w, 0, 1);
        return 0; }
    case 0xf: {                                                       /* WM_PAINT */
        uint8_t ps[72]; gdc *d = w_user32_BeginPaint(w, ps);
        if (!d) return 0;
        lg_dc_font(d, lg_font(-12, 400, 0, 0));
        int32_t cr[4]; w_user32_GetClientRect(w, cr);
        int W = cr[2], H = cr[3], bh = CB_ITEM_H;
        uint32_t win = lg_syscolor_rgb(5), txt = lg_syscolor_rgb(8), edge = lg_syscolor_rgb(6);
        uint32_t face = lg_syscolor_rgb(15), hi = lg_syscolor_rgb(13), hit = lg_syscolor_rgb(14);
        lg_fill_rect(d, 0, 0, W, bh, win);
        lg_fill_rect(d, 0, 0, W, 1, edge); lg_fill_rect(d, 0, bh - 1, W, 1, edge);
        lg_fill_rect(d, 0, 1, 1, bh - 2, edge); lg_fill_rect(d, W - 1, 1, 1, bh - 2, edge);
        lg_text_colors(d, txt, win);
        const uint16_t *s = c->cur >= 0 && c->cur < c->n ? c->it[c->cur] : c->text;
        if (s) lg_text(d, PAD_UI, 2, s, -1);
        /* the drop button: flat face, 1px theme border, a triangle so a combo is still a combo */
        lg_fill_rect(d, W - 17, 1, 16, bh - 2, face);
        lg_fill_rect(d, W - 17, 1, 1, bh - 2, edge);
        { int cx = W - 9, cy = bh / 2;
          for (int i = 0; i < 4; i++) lg_fill_rect(d, cx - i, cy - 2 + i, 1 + 2 * i, 1, txt); }
        if (c->shown_drop) {
            int y = bh, rows = c->n < (c->drop > 0 ? c->drop : 8) ? c->n : (c->drop > 0 ? c->drop : 8);
            int h = rows * bh + 2;
            lg_fill_rect(d, 0, y, W, h, win);
            lg_fill_rect(d, 0, y, W, 1, edge); lg_fill_rect(d, 0, y + h - 1, W, 1, edge);
            for (int i = 0; i < rows; i++) {
                int ry = y + 1 + i * bh;
                if (i == c->cur) { lg_fill_rect(d, 1, ry, W - 2, bh, hi); lg_text_colors(d, hit, hi); }
                else lg_text_colors(d, txt, win);
                if (c->it[i]) lg_text(d, PAD_UI, ry + 2, c->it[i], -1);
            }
        }
        w_user32_EndPaint(w, ps);
        return 0; }
    }
    return m >= 0x400 ? 0 : lg_defp(w, m, wp, lp);
}

static int64_t WINAPI64 edit_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp) {
    lgwin *w = hw;
    edt_st *e = w->ctl;
    if (!e) {
        if (m == 0x81) {
            e = w->ctl = calloc(1, sizeof *e);
            e->cap = 64; e->t = calloc((size_t)e->cap, 2);
            if (w->title[0]) { e->t = u16dup(w->title); e->cap = u16_len(w->title) + 1; e->b = u16_len(w->title); }
            return 1;
        }
        return lg_defp(w, m, wp, lp);
    }
    switch (m) {
    case 0x82: free(e->t); free(e); return 0;                           /* WM_NCDESTROY */
    case 0x14: return 1;                                               /* WM_ERASEBKGND */
    case 0xc: {                                                       /* WM_SETTEXT */
        free(e->t); e->t = u16dup((const uint16_t *)(uintptr_t)lp);
        e->cap = u16_len(e->t) + 1; e->a = e->b = u16_len(e->t); e->scroll = 0;
        lg_invalidate(w, 0, 1); return 1; }
    case 0xd: {                                                       /* WM_GETTEXT */
        int n = (int)wp, k = u16_len(e->t);
        if (n <= 0) return 0;
        if (k > n - 1) k = n - 1;
        if (k) memcpy((void *)(uintptr_t)lp, e->t, (size_t)k * 2);
        ((uint16_t *)(uintptr_t)lp)[k] = 0;
        return k; }
    case 0xe: return u16_len(e->t);                                    /* WM_GETTEXTLENGTH */
    case 0xb1: { int n = (int)wp - 1, k = u16_len(e->t);              /* EM_SETSEL */
        if (n < 0 || n > k) n = k;
        e->a = n; e->b = lp < 0 ? k : ((int)lp > k ? k : (int)lp);
        if (e->b < e->a) { int t = e->a; e->a = e->b; e->b = t; }
        lg_invalidate(w, 0, 1); return 0; }
    case 0xb0: { int32_t *r = (int32_t *)(uintptr_t)lp;                /* EM_GETSEL */
        if (r) { r[0] = e->a; r[1] = e->b; }
        return (int)((e->a & 0xffff) | (e->b << 16)); }
    case 0xc5: { int k = u16_len(e->t);                                /* EM_REPLACESEL */
        const uint16_t *s = (const uint16_t *)(uintptr_t)lp;
        int sn = u16_len(s), keep = k - (e->b - e->a) + sn + 1;
        uint16_t *nt = calloc((size_t)keep, 2);
        memcpy(nt, e->t, (size_t)e->a * 2);
        memcpy(nt + e->a, s, (size_t)sn * 2);
        memcpy(nt + e->a + sn, e->t + e->b, (size_t)(k - e->b) * 2);
        free(e->t); e->t = nt; e->cap = keep; e->a = e->b = e->a + sn;
        lg_invalidate(w, 0, 1); return 0; }
    case 0x185: e->cap = (int)wp; return 1;                            /* EM_SETLIMITTEXT */
    case 0x182: return 0;                                             /* EM_SETREADONLY */
    case 0x30: return 0;                                              /* WM_SETFONT */
    case 0x100: {                                                     /* WM_KEYDOWN */
        int k = u16_len(e->t);
        if (wp == 8 && e->a > 0) {                                     /* VK_BACK */
            memmove(e->t + e->a - 1, e->t + e->a, (size_t)(k - e->a + 1) * 2);
            e->a--; e->b = e->a; lg_invalidate(w, 0, 1); return 0;
        }
        if (wp == 0x25) { if (e->a > 0) e->a--; e->b = e->a; lg_invalidate(w, 0, 1); return 0; }   /* VK_LEFT */
        if (wp == 0x27) { if (e->a < k) e->a++; e->b = e->a; lg_invalidate(w, 0, 1); return 0; }   /* VK_RIGHT */
        return lg_defp(w, m, wp, lp); }
    case 0x102: {                                                     /* WM_CHAR */
        int ch = (int)wp, k = u16_len(e->t);
        if (ch == 8) return lg_send(w, 0x100, 8, 0);
        if (ch < 32) return lg_defp(w, m, wp, lp);
        if (k + 2 > e->cap) { e->cap = (k + 2) * 2; e->t = realloc(e->t, (size_t)e->cap * 2); }
        memmove(e->t + e->a + 1, e->t + e->a, (size_t)(k - e->a + 1) * 2);
        e->t[e->a++] = (uint16_t)ch; e->b = e->a;
        lg_invalidate(w, 0, 1);
        return 0; }
    case 0xf: {                                                       /* WM_PAINT */
        uint8_t ps[72]; gdc *d = w_user32_BeginPaint(w, ps);
        if (!d) return 0;
        lg_dc_font(d, lg_font(-12, 400, 0, 0));
        int32_t cr[4]; w_user32_GetClientRect(w, cr);
        int W = cr[2], H = cr[3];
        uint32_t win = lg_syscolor_rgb(5), txt = lg_syscolor_rgb(8);
        lg_fill_rect(d, 0, 0, W, H, win);
        lg_text_colors(d, txt, win);
        if (e->t) lg_text(d, PAD_UI - e->scroll, 2, e->t, -1);
        if ((int64_t)(lg_now() / 500) % 2 == 0) {                      /* the caret, blinking at half a second */
            int cx = PAD_UI - e->scroll;
            for (int i = 0; i < e->a && e->t && e->t[i]; i++) { int32_t sz[2] = {0, 0}; lg_text_size(d, e->t + i, 1, sz); cx += sz[0]; }
            lg_fill_rect(d, cx, 2, 1, H - 4, txt);
        }
        w_user32_EndPaint(w, ps);
        return 0; }
    }
    return m >= 0x400 ? 0 : lg_defp(w, m, wp, lp);
}

/* ---- ToolbarWindow32
 * Converted comctl32.dll paints the toolbar through ImageList_Draw + BitBlt SRCAND/SRCPAINT, and
 * after COLOR_BTNFACE went dark the light-grey Add/Extract glyphs vanished (the band was a solid
 * $T_BTNFACE rectangle).  This native toolbar uses the same ImageList cells SysListView32 draws,
 * flat theme chrome, and 8 px pad.  7zFM creates it through CreateToolbarEx. */
typedef struct { int img, cmd; uint8_t st, sty; uint16_t *s; int w; } tbbtn;
typedef struct { tbbtn *b; int n, cap, bw, bh, iw, ih, down, hot; limg *il; } tbar;
static void tbrect(lgwin *w, tbar *t, int i, int *x0, int *y0, int *x1, int *y1) {
    (void)w;
    int x = PAD_UI / 2, y = 0;
    for (int k = 0; k <= i && k < t->n; k++) {
        tbbtn *b = &t->b[k];
        if (b->st & 8) { if (k == i) { *x0 = *x1 = x; *y0 = *y1 = y; } continue; }
        int bw = (b->sty & 1) ? 8 : (b->w ? b->w : t->bw);
        if (k == i) { *x0 = x; *y0 = y; *x1 = x + bw; *y1 = y + t->bh; }
        x += bw;
    }
}
static int tbhit(lgwin *w, tbar *t, int x, int y) {
    for (int i = 0; i < t->n; i++) {
        int a, b, c, d; tbrect(w, t, i, &a, &b, &c, &d);
        if (x >= a && x < c && y >= b && y < d && !(t->b[i].st & 8) && !(t->b[i].sty & 1)) return i;
    }
    return -1;
}
static int tbcmd_i(tbar *t, int c) { for (int i = 0; i < t->n; i++) if (t->b[i].cmd == c) return i; return -1; }
static int tb_add_buttons(lgwin *w, tbar *t, int n, const uint8_t *p, int wide) {
    if (!p || n < 1) return 0;
    for (int i = 0; i < n; i++, p += 32) {
        if (t->n == t->cap) t->b = realloc(t->b, sizeof(tbbtn) * (t->cap = t->cap * 2 + 8));
        tbbtn *b = &t->b[t->n++];
        memset(b, 0, sizeof *b);
        memcpy(&b->img, p, 4); memcpy(&b->cmd, p + 4, 4);
        b->st = p[8]; b->sty = p[9];
        uint64_t s = 0; memcpy(&s, p + 24, 8);
        if (s > 0x10000) b->s = wide ? u16dup((const uint16_t *)(uintptr_t)s) : 0;
        if (b->s) { int32_t sz[2] = {0, 0}; lg_text_size(0, b->s, -1, sz); b->w = t->iw + PAD_UI + (sz[0] > 0 ? sz[0] : 0) + PAD_UI; }
        /* 7zFM 18.05 AddButton stores iBitmap=0 and is meant to LoadBitmap + AddMasked first;
         * that LoadBitmapW IAT never reaches this layer, so the 24x24 list stays empty.  The
         * EXE's own RT_BITMAP 150..156 (small) / 100..106 (large) are those glyphs. */
        if (t->il && t->il->kind == 11 && !(b->sty & 1) && !(b->st & 8) && b->img >= 0) {
            int need = 0;
            for (int k = 0; k < t->n; k++)
                if (!(t->b[k].sty & 1) && !(t->b[k].st & 8)) need++;
            if (t->il->n == need - 1) {
                void *mainb = w64_main ? (void *)(uintptr_t)w64_main->base : 0;
                void *inst = w && w->inst ? w->inst : mainb;
                uint32_t id0 = (uint32_t)((t->ih >= 28 ? 100 : 150) + t->il->n);
                uint32_t id1 = (uint32_t)((t->ih >= 28 ? 150 : 100) + t->il->n);
                lbmp *bm = w_user32_LoadBitmapW(inst, (const uint16_t *)(uintptr_t)id0);
                if ((!bm || (uint64_t)bm <= 0x10000) && inst != mainb && mainb)
                    bm = w_user32_LoadBitmapW(mainb, (const uint16_t *)(uintptr_t)id0);
                if (!bm || (uint64_t)bm <= 0x10000)
                    bm = w_user32_LoadBitmapW(inst, (const uint16_t *)(uintptr_t)id1);
                if ((!bm || (uint64_t)bm <= 0x10000) && inst != mainb && mainb)
                    bm = w_user32_LoadBitmapW(mainb, (const uint16_t *)(uintptr_t)id1);
                if (bm && (uint64_t)bm > 0x10000)
                    w_comctl32_ImageList_AddMasked(t->il, bm, 0x00ff00ff);
                if (t->il->n > need - 1) b->img = t->il->n - 1;
            }
        }
        if (lg_trace()) fprintf(stderr, "toolbar: add btn img %d cmd %d st %02x sty %02x il n %d\n", b->img, b->cmd, b->st, b->sty, t->il && t->il->kind == 11 ? t->il->n : -1);
    }
    return 1;
}
static int tb_add_bitmap(lgwin *w, tbar *t, int n, const uint8_t *p) {
    if (!p || n < 1) return -1;
    int64_t hi = 0; uint64_t id = 0;
    memcpy(&hi, p, 8); memcpy(&id, p + 8, 8);
    if (!t->il) {
        limg *l = calloc(1, sizeof *l); l->kind = 11; l->cx = t->iw ? t->iw : 16; l->cy = t->ih ? t->ih : 16;
        t->il = l; t->iw = l->cx; t->ih = l->cy;
    }
    lbmp *bm = 0;
    if (!hi) bm = (lbmp *)(uintptr_t)id;
    else if (hi != -1 && id < 0x10000) bm = w_user32_LoadBitmapW((void *)(uintptr_t)hi, (const uint16_t *)(uintptr_t)id);
    int first = t->il->n;
    if (bm && (uint64_t)bm > 0x10000 && bm->px)
        w_comctl32_ImageList_AddMasked(t->il, bm, 0x00ff00ff);          /* magenta, the Win32 toolbar key */
    while (t->il->n < first + n) {
        lbmp *o = calloc(1, sizeof *o); o->kind = 8; o->w = t->il->cx; o->h = t->il->cy;
        o->px = calloc((size_t)t->il->cx * t->il->cy, 4);
        imadd_cell(t->il, o);
    }
    lg_invalidate(w, 0, 1);
    return first;
}
static int64_t WINAPI64 tb_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp) {
    lgwin *w = hw;
    tbar *t = w->ctl;
    if (!t) {
        if (m == 0x81) {                                                 /* WM_NCCREATE */
            t = w->ctl = calloc(1, sizeof *t);
            t->iw = t->ih = 16; t->bw = 16 + PAD_UI; t->bh = 16 + PAD_UI; t->down = t->hot = -1;
            if (lg_trace()) fprintf(stderr, "toolbar: create %p\n", (void *)w);
            return 1;
        }
        return lg_defp(w, m, wp, lp);
    }
    switch (m) {
    case 0x82:                                                            /* WM_NCDESTROY */
        for (int i = 0; i < t->n; i++) free(t->b[i].s);
        free(t->b); free(t); return 0;
    case 0x14: return 1;                                                  /* WM_ERASEBKGND */
    case 0x41e: return 0;                                                 /* TB_BUTTONSTRUCTSIZE */
    case 0x41f: {                                                         /* TB_SETBUTTONSIZE: lParam = MAKELONG(cx, cy) */
        int64_t v = lp ? lp : (int64_t)wp;
        int x = (int)(v & 0xffff), y = (int)((v >> 16) & 0xffff);
        if (x > 0) t->bw = x; if (y > 0) t->bh = y;
        if (t->bw < t->iw + 4) t->bw = t->iw + PAD_UI;
        if (t->bh < t->ih + 4) t->bh = t->ih + PAD_UI;
        lg_invalidate(w, 0, 1); return 1; }
    case 0x420: {                                                         /* TB_SETBITMAPSIZE */
        int x = (int)(lp & 0xffff), y = (int)((lp >> 16) & 0xffff);
        if (x > 0) t->iw = x; if (y > 0) t->ih = y;
        t->bw = t->iw + PAD_UI; t->bh = t->ih + PAD_UI;
        return 1; }
    case 0x43a: return ((uint32_t)t->bh << 16) | (uint16_t)t->bw;         /* TB_GETBUTTONSIZE */
    case 0x430: { limg *o = t->il; t->il = (limg *)(uintptr_t)lp;          /* TB_SETIMAGELIST */
        if (t->il && t->il->kind == 11) { t->iw = t->il->cx; t->ih = t->il->cy; t->bw = t->iw + PAD_UI; t->bh = t->ih + PAD_UI; }
        if (lg_trace()) fprintf(stderr, "toolbar: setimagelist %p kind %d n %d\n", (void *)t->il,
            t->il && (uint64_t)t->il > 0x10000 ? t->il->kind : -1, t->il && t->il->kind == 11 ? t->il->n : -1);
        lg_invalidate(w, 0, 1); return (int64_t)(uintptr_t)o; }
    case 0x431: return (int64_t)(uintptr_t)t->il;                         /* TB_GETIMAGELIST */
    case 0x413: return tb_add_bitmap(w, t, (int)wp, (const uint8_t *)(uintptr_t)lp);
    case 0x414: case 0x444:                                               /* TB_ADDBUTTONS / W */
        if (!tb_add_buttons(w, t, (int)wp, (const uint8_t *)(uintptr_t)lp, m == 0x444)) return 0;
        lg_invalidate(w, 0, 1); return 1;
    case 0x418: return t->n;                                              /* TB_BUTTONCOUNT */
    case 0x401: { int i = tbcmd_i(t, (int)wp); if (i >= 0) { if (lp) t->b[i].st |= 4; else t->b[i].st &= ~4; lg_invalidate(w, 0, 1); } return 1; }
    case 0x46: {                                                          /* WM_WINDOWPOSCHANGING: keep the button row's height */
        if (lp && !(w->style & 4)) {
            uint32_t flags = 0; memcpy(&flags, (char *)(uintptr_t)lp + 32, 4);
            if (!(flags & 1)) { int cy = t->bh + 2; memcpy((char *)(uintptr_t)lp + 28, &cy, 4); }
        }
        return 0; }
    case 0x421:                                                           /* TB_AUTOSIZE */
        if (w->parent && !(w->style & 4)) {
            int cw = w->parent->cw, ch = t->bh + 2;
            if (cw < 1) cw = w->cw;
            w_user32_SetWindowPos(w, 0, w->x, w->y, cw, ch, 0x14);
        }
        lg_invalidate(w, 0, 1); return 0;
    case 5: lg_invalidate(w, 0, 1); return 0;                             /* WM_SIZE */
    case 0x200: { int i = tbhit(w, t, (int)(int16_t)lp, (int)(lp >> 16)); if (i != t->hot) { t->hot = i; lg_invalidate(w, 0, 1); } return 0; }
    case 0x2a3: t->hot = -1; lg_invalidate(w, 0, 1); return 0;
    case 0x201: { int i = tbhit(w, t, (int)(int16_t)lp, (int)(lp >> 16));
        if (i >= 0 && (t->b[i].st & 4)) { t->down = i; lg_capture_set(w); lg_invalidate(w, 0, 1); } return 0; }
    case 0x202: if (lg_capture_get() == w) { lg_capture_set(0); int i = tbhit(w, t, (int)(int16_t)lp, (int)(lp >> 16));
        int dn = t->down; t->down = -1; lg_invalidate(w, 0, 1);
        if (i == dn && i >= 0 && w->parent) lg_send(w->parent, 0x111, (uint64_t)(uint16_t)t->b[i].cmd, (int64_t)(uintptr_t)w); }
        return 0;
    case 0xf: {                                                           /* WM_PAINT */
        uint8_t ps[72]; gdc *d = w_user32_BeginPaint(w, ps);
        int W = w->cw, H = w->ch;
        uint32_t face = lg_syscolor_rgb(15), ink = lg_syscolor_rgb(18), edge = lg_syscolor_rgb(6);
        uint32_t hi = lg_syscolor_rgb(13);
        lg_fill_rect(d, 0, 0, W, H, face);
        if (lg_trace()) fprintf(stderr, "toolbar: paint %p %dx%d buttons %d il n %d\n",
            (void *)w, W, H, t->n, t->il && t->il->kind == 11 ? t->il->n : -1);
        for (int i = 0; i < t->n; i++) {
            tbbtn *b = &t->b[i];
            if (b->st & 8) continue;
            int x0, y0, x1, y1; tbrect(w, t, i, &x0, &y0, &x1, &y1);
            if (b->sty & 1) { lg_fill_rect(d, (x0 + x1) / 2, y0 + 3, 1, (y1 - y0) - 6, edge); continue; }
            int en = b->st & 4, on = t->down == i || (t->hot == i && en);
            if (on) lg_fill_rect(d, x0, y0, x1 - x0, y1 - y0, hi);
            int ix = x0 + (x1 - x0 - t->iw) / 2, iy = y0 + (y1 - y0 - t->ih) / 2;
            if (b->s) ix = x0 + PAD_UI / 2;
            if (t->il && t->il->kind == 11 && b->img >= 0)
                limdraw(t->il, b->img & 0xffff, d, ix, iy);
            if (b->s) { lg_text_colors(d, on ? lg_syscolor_rgb(14) : ink, on ? hi : face); lg_text(d, ix + t->iw + 4, iy, b->s, -1); }
        }
        w_user32_EndPaint(w, ps); return 0; }
    }
    return m >= 0x400 ? 0 : lg_defp(w, m, wp, lp);
}

/* ---- Button / Static / dialog / SysTabControl32 ---------------------------------------------- */
typedef struct { int chk, push, hot, cap; void *img; } lbtn_st;
static int64_t WINAPI64 button_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp) {
    lgwin *w = hw; lbtn_st *b = w->ctl; int ty = w->style & 15;
    if (!b) {
        if (m == 0x81) { b = w->ctl = calloc(1, sizeof *b); }
        return lg_defp(w, m, wp, lp);
    }
    switch (m) {
    case 0x82: free(b); w->ctl = 0; return 0;
    case 0x30: lg_invalidate(w, 0, 1); return 0;
    case 0x31: return 0;
    case 0xc: lg_defp(w, m, wp, lp); lg_invalidate(w, 0, 1); return 1;
    case 0x87: return ty == 0 ? 0x2020 : ty == 1 ? 0x2010 : ty == 7 ? 0x100 : (ty == 4 || ty == 9) ? 0x2040 : 0x2000;
    case 0xf4: w->style = (w->style & ~0xffffu) | ((uint32_t)wp & 0xffffu); lg_invalidate(w, 0, 1); return 0;
    case 0xf0: return b->chk;
    case 0xf1: if (b->chk != (int)wp) { b->chk = (int)wp; lg_invalidate(w, 0, 1); } return 0;
    case 0xf2: return (b->push ? 4 : 0) | b->chk | (lg_focus_get() == w ? 8 : 0);
    case 0xf3: b->push = (int)wp; lg_invalidate(w, 0, 1); return 0;
    case 0xf7: { void *o = b->img; b->img = (void *)(uintptr_t)lp; lg_invalidate(w, 0, 1); return (int64_t)(uintptr_t)o; }
    case 0xf6: return (int64_t)(uintptr_t)b->img;
    case 7: case 8: lg_invalidate(w, 0, 0); return 0;
    case 0xa: lg_invalidate(w, 0, 1); return 0;
    case 0x14: return 1;
    case 0x84: return ty == 7 ? -1 : 1;
    case 0x215:
        if (b->cap || b->push) { b->cap = 0; b->push = 0; lg_invalidate(w, 0, 0); }
        return 0;
    case 0x201: case 0x203:
        if (w->style & 0x08000000u) return 0;
        b->cap = 1; b->push = 1; g_cap = w; lg_focus_set(w); lg_invalidate(w, 0, 0); return 0;
    case 0x200: {
        int lx = (int)(int16_t)lp, ly = (int)(int16_t)(lp >> 16);
        if (b->cap) {
            int in = lx >= 0 && ly >= 0 && lx < w->cw && ly < w->ch;
            if (in != b->push) { b->push = in; lg_invalidate(w, 0, 0); }
        } else if (!b->hot) { b->hot = 1; w->trk = 1; lg_invalidate(w, 0, 0); }
        return 0; }
    case 0x2a3: b->hot = 0; lg_invalidate(w, 0, 0); return 0;
    case 0x202: {
        if (!b->cap) return 0;
        b->cap = 0;
        if (g_cap == w) g_cap = 0;
        int lx = (int)(int16_t)lp, ly = (int)(int16_t)(lp >> 16);
        int inside = b->push || (lx >= 0 && ly >= 0 && lx < w->cw && ly < w->ch);
        b->push = 0; lg_invalidate(w, 0, 0);
        if (!inside || (w->style & 0x08000000u)) return 0;
        /* fall through */ }
    case 0xf5: {
        if (m == 0xf5 && (w->style & 0x08000000u)) return 0;
        if (ty == 3) b->chk = !b->chk;
        else if (ty == 6) b->chk = (b->chk + 1) % 3;
        else if (ty == 9) {
            b->chk = 1;
            if (w->parent) {
                for (lgwin *k = w->parent->kids; k; k = k->next)
                    if (k != w && !wcsicmp_a(k->cls, "Button") && (k->style & 15) == 9)
                        lg_send(k, 0xf1, 0, 0);
            }
        }
        lg_invalidate(w, 0, 0);
        if (w->parent) lg_send(w->parent, 0x111, (uint64_t)(uint16_t)w_user32_GetDlgCtrlID(w), (int64_t)(uintptr_t)w);
        return 0; }
    case 0x100: if (wp == 0x20 && !(w->style & 0x08000000u)) lg_send(w, 0xf5, 0, 0); return 0;
    case 0xf: {
        uint8_t ps[72]; gdc *d = w_user32_BeginPaint(w, ps);
        if (!d) return 0;
        lg_dc_font(d, ui_font());
        int W = w->cw, H = w->ch, en = !(w->style & 0x08000000u);
        uint16_t lab[256]; int ln = menu_label(w->title, lab, 256);
        uint32_t face = lg_syscolor_rgb(15), ink = en ? lg_syscolor_rgb(18) : lg_syscolor_rgb(17);
        uint32_t edge = lg_syscolor_rgb(6), hi = lg_syscolor_rgb(13), win = lg_syscolor_rgb(5);
        if (ty == 7) {
            lg_fill_rect(d, 0, 0, W, H, face);
            int y0 = dpi_px(7);
            lg_fill_rect(d, 0, y0, W, 1, edge);
            lg_fill_rect(d, 0, H - 1, W, 1, edge);
            lg_fill_rect(d, 0, y0, 1, H - y0, edge);
            lg_fill_rect(d, W - 1, y0, 1, H - y0, edge);
            if (ln > 0) {
                int32_t sz[2] = {0, 0}; lg_text_size(d, lab, ln, sz);
                lg_fill_rect(d, dpi_px(6), 0, sz[0] + dpi_px(6), (sz[1] * 5 + 3) / 4, face);
                lg_text_colors(d, ink, face);
                lg_text(d, dpi_px(9), 0, lab, ln);
            }
        } else if (((ty >= 2 && ty <= 6) || ty == 9) && !(w->style & 0x1000)) {
            lg_fill_rect(d, 0, 0, W, H, face);
            int s = dpi_px(13), y = (H - s) / 2, ins = imax_(2, dpi_px(3));
            lg_fill_rect(d, 0, y, s, s, en ? win : face);
            lg_fill_rect(d, 0, y, s, 1, edge); lg_fill_rect(d, 0, y + s - 1, s, 1, edge);
            lg_fill_rect(d, 0, y, 1, s, edge); lg_fill_rect(d, s - 1, y, 1, s, edge);
            if (b->chk) lg_fill_rect(d, ins, y + ins, s - 2 * ins, s - 2 * ins, hi);
            lg_text_colors(d, ink, face);
            int32_t sz[2] = {0, 0}; lg_text_size(d, lab, ln, sz);
            if (ln > 0) lg_text(d, s + dpi_px(5), (H - sz[1]) / 2, lab, ln);
        } else {
            int on = b->push || b->chk;
            uint32_t bg = on ? hi : (b->hot && en ? lg_syscolor_rgb(29) : face);
            uint32_t bd = (ty == 1 || lg_focus_get() == w) ? hi : edge;
            lg_fill_rect(d, 0, 0, W, H, bg);
            lg_fill_rect(d, 0, 0, W, 1, bd); lg_fill_rect(d, 0, H - 1, W, 1, bd);
            lg_fill_rect(d, 0, 0, 1, H, bd); lg_fill_rect(d, W - 1, 0, 1, H, bd);
            if (ln > 0) {
                int32_t sz[2] = {0, 0}; lg_text_size(d, lab, ln, sz);
                lg_text_colors(d, on ? lg_syscolor_rgb(14) : ink, bg);
                lg_text(d, (W - sz[0]) / 2, (H - sz[1]) / 2, lab, ln);
            }
        }
        w_user32_EndPaint(w, ps); return 0; }
    }
    return lg_defp(w, m, wp, lp);
}

static void static_draw_text(gdc *d, const uint16_t *s, int W, int H, int align, uint32_t col, uint32_t bg) {
    if (!s || !s[0] || W <= 0 || H <= 0) return;
    lg_text_colors(d, col, bg);
    int32_t msz[2] = {0, 0}; lg_text_size(d, (const uint16_t *)u"A", 1, msz);
    int lh = msz[1] > 0 ? (msz[1] * 5 + 3) / 4 : dpi_px(15);
    int y = 0;
    const uint16_t *p = s;
    while (*p && y < H) {
        if (*p == '\r') { p++; continue; }
        if (*p == '\n') { p++; y += lh; continue; }
        int len = 0;
        while (p[len] && p[len] != '\r' && p[len] != '\n') len++;
        int off = 0;
        while (off < len && y < H) {
            int fit = len - off, last_sp = -1;
            int32_t sz[2] = {0, 0};
            for (int k = 1; k <= len - off; k++) {
                if (p[off + k - 1] == ' ') last_sp = k;
                lg_text_size(d, p + off, k, sz);
                if (sz[0] > W && k > 1) { fit = (last_sp > 1) ? last_sp : (k - 1); break; }
            }
            int draw_n = fit;
            while (draw_n > 0 && p[off + draw_n - 1] == ' ') draw_n--;
            lg_text_size(d, p + off, draw_n, sz);
            int x = align == 1 ? (W - sz[0]) / 2 : align == 2 ? (W - sz[0]) : 0;
            if (x < 0) x = 0;
            if (draw_n > 0) lg_text(d, x, y, p + off, draw_n);
            off += fit;
            while (off < len && p[off] == ' ') off++;
            y += lh;
        }
        p += len;
        if (*p == '\r') p++;
        if (*p == '\n') p++;
    }
}
static int64_t WINAPI64 static_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp) {
    lgwin *w = hw; int ty = w->style & 31;
    switch (m) {
    case 0x81: return 1;
    case 0x30: lg_invalidate(w, 0, 1); return 0;
    case 0x31: return 0;
    case 0xc: lg_defp(w, m, wp, lp); lg_invalidate(w, 0, 1); return 1;
    case 0x170: case 0x172: {
        void *o = w->ctl; w->ctl = (void *)(uintptr_t)(m == 0x170 ? wp : lp);
        lg_invalidate(w, 0, 1); return (int64_t)(uintptr_t)o; }
    case 0x171: case 0x173: return (int64_t)(uintptr_t)w->ctl;
    case 0x84: return (w->style & 0x100) ? 1 : -1;
    case 0x87: return 0x100;
    case 0x14: return 1;
    case 0xa: lg_invalidate(w, 0, 1); return 0;
    case 0x201:
        if ((w->style & 0x100) && w->parent)
            lg_send(w->parent, 0x111, (uint64_t)(uint16_t)w_user32_GetDlgCtrlID(w), (int64_t)(uintptr_t)w);
        return 0;
    case 0xf: {
        uint8_t ps[72]; gdc *d = w_user32_BeginPaint(w, ps);
        if (!d) return 0;
        lg_dc_font(d, ui_font());
        int W = w->cw, H = w->ch;
        uint32_t face = lg_syscolor_rgb(15), ink = lg_syscolor_rgb(8);
        if (ty >= 4 && ty <= 6) {
            lg_fill_rect(d, 0, 0, W, H, ty == 4 ? 0 : ty == 5 ? lg_syscolor_rgb(16) : lg_syscolor_rgb(5));
        } else {
            lg_fill_rect(d, 0, 0, W, H, face);
            simg *bm = w->ctl;
            if ((ty == 3 || ty == 14) && (uintptr_t)bm > 0x10000 && (bm->kind == 1 || bm->kind == 8) && bm->px && bm->w > 0 && bm->h > 0) {
                int sh = bm->h < 0 ? -bm->h : bm->h;
                int dw = (ty == 3 && W > 0) ? imin_(W, bm->w) : bm->w;
                int dh = (ty == 3 && H > 0) ? imin_(H, sh) : sh;
                for (int y = 0; y < dh; y++) {
                    int sy = y * sh / dh;
                    for (int x = 0; x < dw; x++) {
                        int sx = x * bm->w / dw;
                        uint32_t c = bm->px[(size_t)sy * bm->w + sx];
                        uint32_t a = c >> 24; if (!a && bm->kind == 8) continue;
                        if (!a) a = 255;
                        uint32_t r = (((c >> 16) & 255) * a + ((face >> 16) & 255) * (255 - a)) / 255;
                        uint32_t g = (((c >> 8) & 255) * a + ((face >> 8) & 255) * (255 - a)) / 255;
                        uint32_t bl = ((c & 255) * a + (face & 255) * (255 - a)) / 255;
                        lg_fill_rect(d, x, y, 1, 1, (r << 16) | (g << 8) | bl);
                    }
                }
            } else {
                uint16_t lab[512];
                const uint16_t *txt = w->title;
                if (!(w->style & 0x80) && txt && txt[0]) { menu_label(txt, lab, 512); txt = lab; }
                static_draw_text(d, txt, W, H, ty == 1 ? 1 : ty == 2 ? 2 : 0,
                                 (w->style & 0x08000000u) ? lg_syscolor_rgb(17) : ink, face);
            }
        }
        w_user32_EndPaint(w, ps); return 0; }
    }
    return lg_defp(w, m, wp, lp);
}

static int64_t WINAPI64 dlg_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp);
static int64_t dlg_def(lgwin *w, uint32_t m, uint64_t wp, int64_t lp) {
    if (!w) return 0;
    dlg_st *s = wcsicmp_a(w->cls, "#32770") == 0 ? w->ctl : 0;
    uint32_t face = lg_syscolor_rgb(15);
    switch (m) {
    case 0x10: {                                                       /* WM_CLOSE */
        lgwin *c = w_user32_GetDlgItem(w, 2);
        if (c && (c->style & 0x08000000u)) return 0;
        lg_send(w, 0x111, 2, (int64_t)(uintptr_t)c);
        if (lg_win(w) && s && !s->ended) w_user32_EndDialog(w, 2);
        else if (lg_win(w) && !s) destroy_win(w);
        return 0; }
    case 0x14: lg_fill_rect((void *)(uintptr_t)wp, 0, 0, w->cw, w->ch, face); return 1;
    case 0xf: {
        uint8_t ps[72]; gdc *d = w_user32_BeginPaint(w, ps);
        if (d) { lg_fill_rect(d, 0, 0, w->cw, w->ch, face); w_user32_EndPaint(w, ps); }
        return 0; }
    case 0x400: return (s && s->defid) ? (0x534b0000 | (s->defid & 0xffff)) : 0;
    case 0x401: if (s) s->defid = (int)(wp & 0xffff); return 1;
    case 7:
        for (lgwin *k = w->kids; k; k = k->next) {
            if ((k->style & 0x10000) && (k->style & 0x10000000) && !(k->style & 0x08000000)) {
                lg_focus_set(k); break;
            }
        }
        return 0;
    }
    return lg_defp(w, m, wp, lp);
}
static int64_t WINAPI64 dlg_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp) {
    lgwin *w = hw;
    if (m == 0x81) { if (!w->ctl) w->ctl = calloc(1, sizeof(dlg_st)); return lg_defp(w, m, wp, lp); }
    if (m == 0x82) { free(w->ctl); w->ctl = 0; return 0; }
    dlg_st *s = w->ctl;
    if (s && s->proc) {
        w->extra[0] = 0;
        int64_t r = WCALL(s->proc, w, m, wp, lp);
        if (!lg_win(w)) return r;
        if ((m >= 0x132 && m <= 0x138) || m == 0x39 || m == 0x2e || m == 0x2f || m == 0x37 || m == 0x110) {
            if (r || m == 0x110) return r;
            return dlg_def(w, m, wp, lp);
        }
        if (r) return (int64_t)w->extra[0];
    }
    return dlg_def(w, m, wp, lp);
}

static const uint8_t *dlg_sz(const uint8_t *p, const uint16_t **s, int *ord) {
    const uint16_t *q = (const uint16_t *)p;
    *ord = 0; *s = 0;
    if (*q == 0) return p + 2;
    if (*q == 0xffff) { *ord = q[1]; return p + 4; }
    *s = q;
    return p + 2 * (size_t)u16_len(q) + 2;
}
static void dlg_base_units(int *bx, int *by) {
    static const uint16_t a[] = u"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    gdc *d = lg_dc(0, 0, 0);
    if (!d) { *bx = dpi_px(7); *by = dpi_px(15); return; }
    lg_dc_font(d, ui_font());
    int32_t sz[2] = {0, 0}; lg_text_size(d, a, 52, sz);
    lg_dc_free(d);
    *bx = sz[0] > 0 ? (sz[0] / 26 + 1) / 2 : dpi_px(7);
    *by = sz[1] > 0 ? (sz[1] * 5 + 3) / 4 : dpi_px(15);
}
static lgwin *mkdlg(void *inst, const uint8_t *t, lgwin *own, dlgproc_t f, int64_t lp, int show_now) {
    if (getenv("DAISY_DBG")) fprintf(stderr, "u32: mkdlg t %p nctl-hdr %s own %p\n", (void *)t, t ? "yes" : "NULL", (void *)own);
    if (!t) return 0;
    if (!inst) { if (w64_main) inst = (void *)(uintptr_t)w64_main->base; }
    const uint8_t *b = t, *p = t;
    int ex = *(const uint16_t *)(p + 2) == 0xffff;
    uint32_t st, xs;
    if (ex) { xs = l32(p, 8); st = l32(p, 12); p += 16; }
    else { st = l32(p, 0); xs = l32(p, 4); p += 8; }
    int n = *(const uint16_t *)p;
    int16_t v[4]; memcpy(v, p + 2, 8); p += 10;
    const uint16_t *mn, *cl, *ti; int mo, co_, to;
    p = dlg_sz(p, &mn, &mo); p = dlg_sz(p, &cl, &co_); p = dlg_sz(p, &ti, &to);
    if (st & 0x40) {
        p += 2;
        if (ex) p += 4;
        const uint16_t *fc = (const uint16_t *)p;
        p += 2 * (size_t)u16_len(fc) + 2;
    }
    int bx, by; dlg_base_units(&bx, &by);
    int x = v[0] * bx / 4, y = v[1] * by / 8, cw = imax_(64, v[2] * bx / 4), ch = imax_(40, v[3] * by / 8);
    int child = (st & 0x40000000u) != 0;
    lgwin *otop = own;
    while (otop && otop->parent) otop = otop->parent;
    uint32_t wst = st & ~0x10000000u;
    if (!child) {
        if (own && !(st & 1)) { int ox = 0, oy = 0; win_client_origin(own, &ox, &oy); x += ox; y += oy; }
        if ((st & 0x1800) || (!v[0] && !v[1])) {
            if (otop) {
                x = otop->x + (otop->ww - cw) / 2; y = otop->y + (otop->wh - ch) / 2;
            } else {
                int dw = 0, dh = 0; lp_desktop(&dw, &dh);
                x = (dw - cw) / 2; y = (dh - ch) / 2;
            }
        }
        if (x < 0) x = 0;
        if (y < 0) y = 0;
    }
    uint16_t def_cls[16]; u16_from_a(def_cls, "#32770", 16);
    const void *cn = cl ? (const void *)cl : (co_ ? (const void *)(uintptr_t)co_ : (const void *)def_cls);
    lgwin *d = create_win(xs, cn, ti ? ti : (const uint16_t *)u"", wst, x, y, cw, ch, child ? own : 0, 0, inst, 0, 0);
    if (!d) return 0;
    if (!d->ctl) d->ctl = calloc(1, sizeof(dlg_st));
    dlg_st *ds = d->ctl;
    ds->proc = f;   /* DWLP_DLGPROC is live before children, as CreateDialogIndirectParam sets it */
    for (int i = 0; i < n; i++) {
        p = b + (((size_t)(p - b) + 3) & ~3);
        uint32_t is, ix, id;
        if (ex) { ix = l32(p, 4); is = l32(p, 8); p += 12; }
        else { is = l32(p, 0); ix = l32(p, 4); p += 8; }
        memcpy(v, p, 8); p += 8;
        if (ex) { id = l32(p, 0); p += 4; }
        else { id = *(const uint16_t *)p; p += 2; }
        const uint16_t *c, *t2; int o1, o2;
        p = dlg_sz(p, &c, &o1); p = dlg_sz(p, &t2, &o2);
        uint16_t xn = *(const uint16_t *)p; p += 2 + xn;
        static const char *on[] = {"Button", "Edit", "Static", "ListBox", "ScrollBar", "ComboBox"};
        uint16_t nm[32]; const void *kcls = c;
        if (o1 >= 0x80 && o1 <= 0x85) { u16_from_a(nm, on[o1 - 0x80], 32); kcls = nm; }
        else if (!c && o1) kcls = (const void *)(uintptr_t)o1;
        int X = v[0] * bx / 4, Y = v[1] * by / 8;
        int W_ = (v[0] + v[2]) * bx / 4 - X, H_ = (v[1] + v[3]) * by / 8 - Y;
        lgwin *k = create_win(ix, kcls, o2 ? (const uint16_t *)u"" : (t2 ? t2 : (const uint16_t *)u""), (is & ~0x10000000u) | 0x40000000u,
                              X, Y, W_, H_, d, (void *)(uintptr_t)id, inst, 0, 0);
        if (!k) continue;
        if (o2 && !wcsicmp_a(k->cls, "Static")) {
            if ((is & 31) == 3) lg_send(k, 0x170, (uint64_t)(uintptr_t)w_user32_LoadImageW(inst, (const uint16_t *)(uintptr_t)o2, 1, imax_(16, imin_(W_, 32)), imax_(16, imin_(H_, 32)), 0), 0);
            else if ((is & 31) == 14) lg_send(k, 0x172, 0, (int64_t)(uintptr_t)w_user32_LoadBitmapW(inst, (const uint16_t *)(uintptr_t)o2));
        }
        if (is & 0x10000000u) { k->style |= 0x10000000u; k->shown = 1; lg_invalidate(k, 0, 1); }
    }
    for (lgwin *k = d->kids; k; k = k->next) {
        if (!wcsicmp_a(k->cls, "Button") && (k->style & 15) == 1) { ds->defid = (int)(intptr_t)k->menu; break; }
    }
    lgwin *fo = 0;
    for (lgwin *k = d->kids; k; k = k->next) {
        if ((k->style & 0x10000) && (k->style & 0x10000000) && !(k->style & 0x08000000)) fo = k;
    }
    int64_t r = (f || d->proc != dlg_proc) ? lg_send(d, 0x110, (uint64_t)(uintptr_t)fo, lp) : 1;
    if (!lg_win(d)) return 0;
    if (r && lg_win(fo) && !child) d->lastf = fo;
    if (!ds->ended && ((st & 0x10000000u) || show_now)) {
        d->style |= 0x10000000u;
        w_user32_ShowWindow(d, 5);
        if (r && lg_win(fo) && !child) lg_focus_set(fo);
    }
    return d;
}
static int is_dlg_msg(lgwin *d, msg64 *o) {
    lgwin *w = lg_win(o->h);
    if (!lg_win(d) || !w) return 0;
    int child = (w == d);
    if (!child) { for (lgwin *k = w; k; k = k->parent) if (k == d) { child = 1; break; } }
    if (!child) return 0;
    if (o->m == 0x100) {
        char ca[32]; u16_to_a(ca, w->cls, 32);
        int dropped = combo_cls(ca) && lg_send(w, 0x156, 0, 0);
        if (o->w == 0x1b && !dropped) {
            lg_send(d, 0x111, 2, (int64_t)(uintptr_t)w_user32_GetDlgItem(d, 2));
            return 1;
        }
        if (o->w == 0x0d && !dropped) {
            int64_t df = lg_send(d, 0x400, 0, 0);
            int id = (df >> 16 == 0x534b) ? (int)(df & 0xffff) : 1;
            lgwin *btn = w_user32_GetDlgItem(d, id);
            if (!btn || !(btn->style & 0x08000000u)) lg_send(d, 0x111, (uint64_t)id, (int64_t)(uintptr_t)btn);
            return 1;
        }
    }
    w_user32_TranslateMessage(o);
    disp(o);
    return 1;
}
static int64_t rundlg(void *inst, const uint8_t *t, void *own_h, dlgproc_t f, int64_t lp) {
    lgwin *own = lg_win(own_h), *otop = own;
    while (otop && otop->parent) otop = otop->parent;
    lgwin *d = mkdlg(inst, t, own, f, lp, 1);
    if (!d) return -1;
    dlg_st *ds = d->ctl;
    int was = 0;
    if (ds && !ds->ended) {
        if (otop && !(otop->style & 0x08000000u)) { was = 1; w_user32_EnableWindow(otop, 0); }
        msg64 q;
        while (lg_win(d) && !ds->ended) {
            int gm = w_user32_GetMessageW(&q, 0, 0, 0);
            if (gm <= 0) { w_user32_PostQuitMessage((int)q.w); break; }
            if (!is_dlg_msg(d, &q)) { w_user32_TranslateMessage(&q); disp(&q); }
        }
    }
    int64_t r = (lg_win(d) && ds) ? ds->res : 0;
    if (was && lg_win(otop)) w_user32_EnableWindow(otop, 1);
    if (lg_win(d)) destroy_win(d);
    if (lg_win(otop) && otop->shown) lg_active(otop, 1);
    return r;
}

typedef struct { uint16_t *s; int img, x, w; uint32_t st; uint8_t data[64]; } tab_item;
typedef struct { tab_item *t; int n, cap, sel, ex; } tab_st;
static int tab_h(void) { return dpi_px(22); }
static void tab_layout(lgwin *w, tab_st *t) {
    (void)w;
    gdc *d = lg_dc(0, 0, 0);
    if (d) lg_dc_font(d, ui_font());
    int x = dpi_px(2);
    for (int i = 0; i < t->n; i++) {
        int tw = 0;
        if (t->t[i].s && t->t[i].s[0] && d) {
            int32_t sz[2] = {0, 0};
            lg_text_size(d, t->t[i].s, -1, sz);
            tw = sz[0];
        }
        t->t[i].x = x;
        t->t[i].w = imax_(dpi_px(36), tw + dpi_px(14));
        x += t->t[i].w;
    }
    if (d) lg_dc_free(d);
}
static void tab_read_item(tab_st *t, tab_item *it, const uint8_t *p, int wide) {
    if (!p) return;
    uint32_t mk = 0;
    memcpy(&mk, p, 4);
    if (mk & 1) {
        const void *sp = 0;
        memcpy(&sp, p + 16, 8);
        free(it->s); it->s = 0;
        if (sp && (uintptr_t)sp > 0x10000) {
            if (wide) it->s = u16dup((const uint16_t *)sp);
            else {
                uint16_t buf[256]; u16_from_a(buf, (const char *)sp, 256);
                it->s = u16dup(buf);
            }
        }
    }
    if (mk & 2) memcpy(&it->img, p + 28, 4);
    if ((mk & 8) && t->ex > 0) memcpy(it->data, p + 32, (size_t)t->ex);
    if (mk & 0x10) memcpy(&it->st, p + 4, 4);
}
static int64_t tab_notify(lgwin *w, int code) {
    if (!w->parent) return 0;
    uint8_t b[24] = {0};
    *(void **)b = w;
    *(uint64_t *)(b + 8) = (uint64_t)(uintptr_t)w->menu;
    *(uint32_t *)(b + 16) = (uint32_t)code;
    return lg_send(w->parent, 0x4e, (uint64_t)(uintptr_t)w->menu, (int64_t)(uintptr_t)b);
}
static int64_t WINAPI64 tab_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp) {
    lgwin *w = hw;
    if (m == 0x81) {
        tab_st *t = calloc(1, sizeof *t);
        if (!t) return 0;
        t->sel = -1; t->ex = 8;
        w->ctl = t;
        return 1;
    }
    if (m == 0x82) {
        tab_st *t = w->ctl;
        if (t) {
            for (int i = 0; i < t->n; i++) free(t->t[i].s);
            free(t->t); free(t); w->ctl = 0;
        }
        return 0;
    }
    tab_st *t = w->ctl;
    if (!t) return lg_defp(w, m, wp, lp);
    switch (m) {
    case 0x1304: return t->n;
    case 0x1307: case 0x133e: {
        int at = imax_(0, imin_((int)wp, t->n));
        if (t->n == t->cap) t->t = realloc(t->t, sizeof(tab_item) * (size_t)(t->cap = t->cap * 2 + 8));
        if (at < t->n) memmove(&t->t[at + 1], &t->t[at], sizeof(tab_item) * (size_t)(t->n - at));
        memset(&t->t[at], 0, sizeof(tab_item));
        t->t[at].img = -1;
        tab_read_item(t, &t->t[at], (const uint8_t *)(uintptr_t)lp, m == 0x133e);
        t->n++;
        if (t->sel < 0) t->sel = 0;
        else if (at <= t->sel) t->sel++;
        lg_invalidate(w, 0, 1);
        return at;
    }
    case 0x1306: case 0x133d:
        if (wp < (uint64_t)t->n) {
            tab_read_item(t, &t->t[wp], (const uint8_t *)(uintptr_t)lp, m == 0x133d);
            lg_invalidate(w, 0, 1);
            return 1;
        }
        return 0;
    case 0x1305: case 0x133c: {
        if (wp >= (uint64_t)t->n || !lp) return 0;
        tab_item *it = &t->t[wp];
        uint8_t *p = (uint8_t *)(uintptr_t)lp;
        uint32_t mk = 0; memcpy(&mk, p, 4);
        if (mk & 1) {
            int cap = 0; memcpy(&cap, p + 24, 4);
            void *dst = 0; memcpy(&dst, p + 16, 8);
            if (dst && cap > 0) {
                if (m == 0x133c) u16copy((uint16_t *)dst, it->s ? it->s : (const uint16_t *)u"", cap);
                else u16_to_a((char *)dst, it->s ? it->s : (const uint16_t *)u"", cap);
            }
        }
        if (mk & 2) memcpy(p + 28, &it->img, 4);
        if ((mk & 8) && t->ex > 0) memcpy(p + 32, it->data, (size_t)t->ex);
        if (mk & 0x10) {
            uint32_t st = it->st | (t->sel == (int)wp ? 1u : 0u);
            memcpy(p + 4, &st, 4);
        }
        return 1;
    }
    case 0x1308:
        if (wp < (uint64_t)t->n) {
            free(t->t[wp].s);
            if ((int)wp + 1 < t->n) memmove(&t->t[wp], &t->t[wp + 1], sizeof(tab_item) * (size_t)(t->n - (int)wp - 1));
            t->n--;
            if (t->sel == (int)wp) t->sel = t->n > 0 ? imin_((int)wp, t->n - 1) : -1;
            else if (t->sel > (int)wp) t->sel--;
            lg_invalidate(w, 0, 1);
            return 1;
        }
        return 0;
    case 0x1309:
        for (int i = 0; i < t->n; i++) free(t->t[i].s);
        t->n = 0; t->sel = -1;
        lg_invalidate(w, 0, 1);
        return 1;
    case 0x130a: {
        if (wp >= (uint64_t)t->n || !lp) return 0;
        tab_layout(w, t);
        int32_t *r = (int32_t *)(uintptr_t)lp;
        r[0] = t->t[wp].x; r[1] = dpi_px(2);
        r[2] = t->t[wp].x + t->t[wp].w; r[3] = dpi_px(2) + tab_h();
        return 1;
    }
    case 0x130b: case 0x132f: return t->sel;
    case 0x130c: case 0x1330: {
        int o = t->sel;
        if ((int)wp >= -1 && (int)wp < t->n) t->sel = (int)wp;
        lg_invalidate(w, 0, 1);
        return m == 0x130c ? o : 0;
    }
    case 0x130d: {
        if (!lp) return -1;
        tab_layout(w, t);
        int32_t *p = (int32_t *)(uintptr_t)lp;
        int hit = -1, top = dpi_px(2), bot = top + tab_h();
        if (p[1] >= 0 && p[1] < bot) {
            for (int i = 0; i < t->n; i++)
                if (p[0] >= t->t[i].x && p[0] < t->t[i].x + t->t[i].w) { hit = i; break; }
        }
        p[2] = hit >= 0 ? 6 : 1;
        return hit;
    }
    case 0x130e: t->ex = imax_(0, imin_(64, (int)wp)); return 1;
    case 0x1328: {
        int32_t *q = (int32_t *)(uintptr_t)lp;
        int h = dpi_px(2) + tab_h(), bdr = dpi_px(4);
        if (q) {
            if (wp) { q[0] -= bdr; q[1] -= h + bdr; q[2] += bdr; q[3] += bdr; }
            else { q[0] += bdr; q[1] += h + bdr; q[2] -= bdr; q[3] -= bdr; }
        }
        return 0;
    }
    case 0x132c: return t->n > 0 ? 1 : 0;
    case 0x1332: case 0x1333: case 0x1334: case 0x1335: return 0;
    case 0x30: lg_invalidate(w, 0, 1); return 0;
    case 0x31: return (int64_t)(uintptr_t)ui_font();
    case 0x201: case 0x203: {
        tab_layout(w, t);
        int x = (int)(int16_t)lp, y = (int)(int16_t)(lp >> 16);
        int bot = dpi_px(2) + tab_h(), hit = -1;
        if (y >= 0 && y < bot) {
            for (int i = 0; i < t->n; i++)
                if (x >= t->t[i].x && x < t->t[i].x + t->t[i].w) { hit = i; break; }
        }
        if (hit >= 0 && hit != t->sel) {
            if (!tab_notify(w, -552)) {
                t->sel = hit;
                lg_invalidate(w, 0, 1);
                tab_notify(w, -551);
            }
        }
        return 0;
    }
    case 0x100:
        if ((wp == 0x25 || wp == 0x27) && t->n > 0) {
            int nxt = t->sel + (wp == 0x27 ? 1 : -1);
            if (nxt >= 0 && nxt < t->n && !tab_notify(w, -552)) {
                t->sel = nxt; lg_invalidate(w, 0, 1); tab_notify(w, -551);
            }
        }
        return 0;
    case 0x14: return 1;
    case 0x0f: {
        uint8_t ps[72]; gdc *d = w_user32_BeginPaint(w, ps);
        if (!d) return 0;
        lg_dc_font(d, ui_font());
        tab_layout(w, t);
        int W = w->cw, H = w->ch, py = dpi_px(2) + tab_h();
        uint32_t face = lg_syscolor_rgb(15), edge = lg_syscolor_rgb(6), ink = lg_syscolor_rgb(8);
        uint32_t hi = lg_syscolor_rgb(13), dim = lg_syscolor_rgb(16);
        lg_fill_rect(d, 0, 0, W, H, face);
        if (H > py + 2 && W > 2) {
            lg_fill_rect(d, 0, py, W, 1, edge);
            lg_fill_rect(d, 0, H - 1, W, 1, edge);
            lg_fill_rect(d, 0, py, 1, H - py, edge);
            lg_fill_rect(d, W - 1, py, 1, H - py, edge);
        }
        for (int pass = 0; pass < 2; pass++) {
            for (int i = 0; i < t->n; i++) {
                if ((i == t->sel) != pass) continue;
                int tx = t->t[i].x, tw = t->t[i].w;
                int ty = pass ? 0 : dpi_px(2), th = (pass ? py + 1 : py - ty);
                if (tx >= W || tw <= 0) continue;
                lg_fill_rect(d, tx, ty, tw, th, pass ? face : dim);
                lg_fill_rect(d, tx, ty, tw, 1, pass ? hi : edge);
                lg_fill_rect(d, tx, ty, 1, th, edge);
                lg_fill_rect(d, tx + tw - 1, ty, 1, th, edge);
                if (!pass) lg_fill_rect(d, tx, py, tw, 1, edge);
                if (t->t[i].s && t->t[i].s[0]) {
                    int32_t sz[2] = {0, 0}; lg_text_size(d, t->t[i].s, -1, sz);
                    lg_text_colors(d, pass ? ink : lg_syscolor_rgb(17), pass ? face : dim);
                    lg_text(d, tx + imax_(dpi_px(4), (tw - sz[0]) / 2), ty + imax_(1, (th - sz[1]) / 2), t->t[i].s, -1);
                }
            }
        }
        w_user32_EndPaint(w, ps);
        return 0;
    }
    }
    return lg_defp(w, m, wp, lp);
}

typedef struct { int lo, hi, pos, step; } pbar_st;
static int64_t WINAPI64 pbar_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp) {
    lgwin *w = hw;
    pbar_st *p = w->ctl;
    if (!p) { if (m == 0x81) { p = w->ctl = calloc(1, sizeof *p); p->hi = 100; p->step = 10; return 1; } return lg_defp(w, m, wp, lp); }
    switch (m) {
    case 0x81: return 1;
    case 0x401: p->lo = (int)(short)lp; p->hi = (int)(short)(lp >> 16); if (p->hi <= p->lo) p->hi = p->lo + 1; lg_invalidate(w, 0, 1); return 1;
    case 0x406: p->lo = (int)wp; p->hi = (int)lp; if (p->hi <= p->lo) p->hi = p->lo + 1; lg_invalidate(w, 0, 1); return 1;
    case 0x402: { int o = p->pos; p->pos = (int)wp; if (p->pos < p->lo) p->pos = p->lo; if (p->pos > p->hi) p->pos = p->hi; lg_invalidate(w, 0, 1); return o; }
    case 0x403: { int o = p->pos; p->pos += (int)wp; if (p->pos < p->lo) p->pos = p->lo; if (p->pos > p->hi) p->pos = p->hi; lg_invalidate(w, 0, 1); return o; }
    case 0x404: { int o = p->step; p->step = (int)wp; return o; }
    case 0x405: { int o = p->pos; p->pos += p->step; if (p->pos > p->hi) p->pos = p->lo; lg_invalidate(w, 0, 1); return o; }
    case 0x407: return (lp ? (p->lo) : p->hi);
    case 0x408: return p->pos;
    case 0xf: {
        uint8_t ps[72]; gdc *d = w_user32_BeginPaint(w, ps);
        if (!d) return 0;
        int W = w->cw, H = w->ch, span = p->hi - p->lo; if (span < 1) span = 1;
        uint32_t face = lg_syscolor_rgb(15), fill = lg_syscolor_rgb(13), edge = lg_syscolor_rgb(6);
        lg_fill_rect(d, 0, 0, W, H, face);
        lg_fill_rect(d, 0, 0, W, 1, edge); lg_fill_rect(d, 0, H - 1, W, 1, edge);
        lg_fill_rect(d, 0, 0, 1, H, edge); lg_fill_rect(d, W - 1, 0, 1, H, edge);
        int fw = (int)((int64_t)(p->pos - p->lo) * (W - 2) / span);
        if (fw > 0) lg_fill_rect(d, 1, 1, fw, H - 2, fill);
        w_user32_EndPaint(w, ps);
        return 0;
    }
    }
    return lg_defp(w, m, wp, lp);
}

static void sys_classes(void) {
    static int once; if (once) return; once = 1;
    uint16_t n[32];
    u16_from_a(n, "SysListView32", 32); reg_cls(n, lv_proc, 8, 0, 0, 0, 0, 0, 0, 0, 1);
    u16_from_a(n, "SysHeader32", 32); reg_cls(n, lv_proc, 8, 0, 0, 0, 0, 0, 0, 0, 1);
    u16_from_a(n, "ToolbarWindow32", 32); reg_cls(n, tb_proc, 8, 0, 0, 0, 0, 0, (void *)16, 0, 1); /* COLOR_BTNFACE */
    u16_from_a(n, "ComboBox", 32); reg_cls(n, combo_proc, 0, 0, 0, 0, 0, 0, (void *)6, 0, 1);   /* COLOR_WINDOW, as Windows registers it */
    u16_from_a(n, "Edit", 32); reg_cls(n, edit_proc, 8, 0, 0, 0, 0, 0, (void *)6, 0, 1);        /* COLOR_WINDOW */
    u16_from_a(n, "Button", 32); reg_cls(n, button_proc, 8, 0, 0, 0, 0, 0, (void *)16, 0, 1);
    u16_from_a(n, "Static", 32); reg_cls(n, static_proc, 8, 0, 0, 0, 0, 0, (void *)16, 0, 1);
    u16_from_a(n, "#32770", 32); reg_cls(n, dlg_proc, 8, 0, 0, 0, 0, 0, (void *)16, 0, 1);
    u16_from_a(n, "SysTabControl32", 32); reg_cls(n, tab_proc, 8, 0, 0, 0, 0, 0, (void *)16, 0, 1);
    u16_from_a(n, "ListBox", 32); reg_cls(n, static_proc, 8, 0, 0, 0, 0, 0, (void *)6, 0, 1);
    u16_from_a(n, "msctls_progress32", 32); reg_cls(n, pbar_proc, 8, 0, 0, 0, 0, 0, (void *)16, 0, 1);
}

/* InitCommonControlsEx only asks for the control classes; the Linux window layer registers them
   itself (sys_classes), so the answer is that they are there. Ordinal 17 (InitCommonControls) is
   the same request with no ICC mask, and resolves by name only. */
W64(comctl32, InitCommonControlsEx, int, const uint8_t *icc) { (void)icc; sys_classes(); return 1; }
W64(comctl32, InitCommonControls, void, void) { sys_classes(); }
/* CreateToolbarEx is what a program that does not send TB_* itself uses.  7zFM builds the bar
 * through CreateWindowEx("ToolbarWindow32") plus TB_SETIMAGELIST, so the class above is the path
 * that paints; this export still has to exist or the IAT of anything that does call it is MISSING. */
W64(comctl32, CreateToolbarEx, void *, void *h, uint32_t st, uint32_t id, int nb, void *inst, uint64_t bid, const uint8_t *b, int n, int dx, int dy, int bx, int by, uint32_t sz_) {
    sys_classes();
    uint16_t cn[32]; u16_from_a(cn, "ToolbarWindow32", 32);
    int hh = dy > 0 ? dy + PAD_UI : 26;
    void *w = w_user32_CreateWindowExW(0, cn, 0, st | 0x40000000u, 0, 0, 100, hh, h, (void *)(uintptr_t)id, inst, 0);
    if (!w) return 0;
    w_user32_SendMessageW(w, 0x41e, sz_ ? sz_ : 32, 0);                   /* TB_BUTTONSTRUCTSIZE */
    if (bx > 0 || by > 0) w_user32_SendMessageW(w, 0x420, 0, (int64_t)(((uint32_t)(by & 0xffff) << 16) | (uint32_t)(bx & 0xffff)));
    if (dx > 0 || dy > 0) w_user32_SendMessageW(w, 0x41f, 0, (int64_t)(((uint32_t)(dy & 0xffff) << 16) | (uint32_t)(dx & 0xffff)));
    if (nb > 0) {
        uint8_t ab[16]; memset(ab, 0, 16);
        memcpy(ab, &inst, 8); memcpy(ab + 8, &bid, 8);
        w_user32_SendMessageW(w, 0x413, (uint64_t)(uint32_t)nb, (int64_t)(uintptr_t)ab);
    }
    if (b && n > 0) w_user32_SendMessageW(w, 0x414, (uint64_t)(uint32_t)n, (int64_t)(uintptr_t)b);
    w_user32_SendMessageW(w, 0x421, 0, 0);                                /* TB_AUTOSIZE */
    return w;
}
