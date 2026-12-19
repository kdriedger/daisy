/* user32 on the Linux platform layer: classes, the window tree, the message queue, painting and
 * input queries. The macOS runtime answers these from Cocoa (user32.m/w32glue.m); here the window
 * objects are lgwin and the platform layer (plat.c) turns SDL events into the messages this file
 * queues. Window procedures are Windows code and are called with the Windows ABI (WCALL).
 */
#include "w64.h"
#include "linux/lgui.h"
#include "linux/chm.h"
#include <SDL3/SDL.h>
#include <sys/wait.h>
#include <unistd.h>
/* A control's metrics that more than one part of this file needs. A combo box is one item tall
 * when closed: the height it is created with describes the DROPPED list, not the window. */
static int dpi_px(int v) { int d = lp_dpi(); return d > 96 ? (v * d + 48) / 96 : v; }
static void *ui_font(void) { return lg_font(-dpi_px(12), 400, 0, 0); }

#define CB_ITEM_H (dpi_px(18))
#define CB_CLOSED_H (CB_ITEM_H + dpi_px(6))   /* one item plus the border */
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

#include <stdarg.h>
#include <ctype.h>
#include <time.h>

static uint32_t l32(const void *p, int o) { uint32_t v = 0; if (p) memcpy(&v, (const char *)p + o, 4); return v; }
static uint64_t l64(const void *p, int o) { uint64_t v = 0; if (p) memcpy(&v, (const char *)p + o, 8); return v; }
static int imax_(int a, int b) { return a > b ? a : b; }
static int imin_(int a, int b) { return a < b ? a : b; }

int w64_wide(const uint16_t *, char *, int);   /* ShellExecuteW's two strings, spelled for a trace */
int w64_hpath(const char *w, char *o, int n);
void *w64_native_fn(const char *, const char *);   /* GlobalAlloc/Lock/Free, as mac/menu.h reaches them */
void *w64_module(const char *), *w64_proc(void *, const char *);   /* the loaded-module table (loader.c) */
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
    lgwin *w = h;
    if (!w || (uintptr_t)h < 0x10000 || (uintptr_t)h >= (uintptr_t)-0x10000) return 0;
    return w->magic == LGW_MAGIC && !w->dead ? w : 0;
}
/* The registry has its own link.  `next` is the parent's child list for a child window and the
 * top-window list for a top one - one field, because a window is one or the other - but the
 * registry holds every window, and sharing `next` with it used to graft each new child onto the
 * global chain: walking the tops reached children, and destroying a parent followed a link into
 * windows that were already freed. */
static lgwin *reg(lgwin *w) { w->allnext = 0; w->magic = LGW_MAGIC; w->tid = (uint64_t)(uintptr_t)pthread_self(); if (!g_all) { g_all = w; return w; }
    lgwin *p = g_all; while (p->allnext) p = p->allnext; p->allnext = w; return w; }
static void unreg(lgwin *w) { lgwin **p = &g_all; while (*p && *p != w) p = &(*p)->allnext; if (*p) *p = w->allnext; w->magic = 0; }

/* ---- the message queue: one process-wide ring, as Windows has one queue per thread ---- */
#define QN 4096
static msg64 g_q[QN]; static uint32_t g_qr, g_qw; static pthread_mutex_t g_qm = PTHREAD_MUTEX_INITIALIZER;
static __thread int g_quit;          /* PostQuitMessage: per-thread, as on Windows */
static __thread int g_quit_code;     /* ...carrying the code, which GetMessage leaves in msg.wParam and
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
    int got = 0;
    uint64_t self = (uint64_t)(uintptr_t)pthread_self();
    pthread_mutex_lock(&g_qm);
    for (uint32_t i = g_qr; i != g_qw; i++) {
        msg64 *m = &g_q[i % QN];
        if (hwnd && m->h != hwnd) continue;
        if (!hwnd && m->h) {
            lgwin *mw = lg_win(m->h);
            if (mw && mw->tid && mw->tid != self) continue;
        }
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
void lg_capture_release(lgwin *w) { if (g_cap == w) { g_cap = 0; if (lg_win(w)) lg_post((uint64_t)w, 0x0215, 0, 0); } }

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
    for (lgwin *q = g_all; q; q = q->allnext) if (q->owner == w) q->owner = 0;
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
 * GetSysColor is the table the rest of the layer reads, and it already swaps BGR to RGB. */
static uint32_t WINAPI64 w_user32_GetSysColor(int i);
static void *WINAPI64 w_user32_SetCursor(void *c);
static int WINAPI64 w_user32_ClientToScreen(void *h, int32_t *p);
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
    case 0x0020: {                                 /* WM_SETCURSOR */
        if (w->parent && lg_send(w->parent, 0x0020, wp, lp)) return 1;
        if ((lp & 0xffff) == 1) { w_user32_SetCursor((void *)32512); return 1; }
        return 0; }
    case 0x0205: {                                 /* WM_RBUTTONUP -> WM_CONTEXTMENU */
        int32_t pt[2] = { (int16_t)lp, (int16_t)(lp >> 16) };
        w_user32_ClientToScreen(w, pt);
        int64_t slp = (int64_t)((uint32_t)(uint16_t)pt[0] | ((uint32_t)(uint16_t)pt[1] << 16));
        lg_send(w, 0x007b, (uint64_t)(uintptr_t)w, slp);
        return 0; }
    case 0x007b:                                   /* WM_CONTEXTMENU bubbles to parent */
        if (w->parent) return lg_send(w->parent, 0x007b, wp, lp);
        return 0;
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
    /* Win32: hWndParent is a child parent ONLY when WS_CHILD (0x40000000) is set.
     * For dialogs/popups (e.g. Qt QDialog), it is the owner window: the window is still
     * top-level (client = 0) and needs its own OS surface. */
    int is_child = parent && (style & 0x40000000u);
    w->parent = is_child ? parent : 0;
    w->owner = (!is_child && parent) ? parent : 0;
    w->menu = menu; w->inst = inst;
    int ci = cls_find(cls);
    if (ci >= 0) { w->proc = g_cls[ci].proc; w->bk = g_cls[ci].bk; if (!w->proc) w->proc = 0; }
    if (is_child) { w->client = 1; w->next = parent->kids; parent->kids = w;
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
    simg *o = im[i]; if (!o->px || o->w <= 0 || o->h <= 0) return;
    int dw = dpi_px(o->w), dh = dpi_px(o->h);
    x += d->ox; y += d->oy;
    for (int Y = 0; Y < dh; Y++) {
        int sy = Y * o->h / dh;
        for (int X = 0; X < dw; X++) {
            int tx = x + X, ty = y + Y;
            if (tx < 0 || ty < 0 || tx >= d->W || ty >= d->H) continue;
            int sx = X * o->w / dw;
            uint32_t c = o->px[(size_t)sy * o->w + sx], a = c >> 24;
            if (!a) continue;
            uint32_t *t = &d->px[(size_t)ty * d->W + tx], b = *t;
            uint32_t r = ((c >> 16 & 255) * a + (b >> 16 & 255) * (255 - a)) / 255;
            uint32_t g = ((c >> 8 & 255) * a + (b >> 8 & 255) * (255 - a)) / 255;
            uint32_t bl = ((c & 255) * a + (b & 255) * (255 - a)) / 255;
            *t = r << 16 | g << 8 | bl;
        }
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
/* ImageList_Draw is the same blend the list view's limdraw does, but on any DC: read the target
 * through the layout a DC has at its head (g32.c's gdc) instead of touching it as a gdc, because
 * this file links no gdi32 header. fStyle is ignored - ILD_NORMAL is what a program that just
 * wants its icon on a surface asks for; a mask/focus/selected style is a later slice. */
typedef struct { int magic; lgwin *w; simg *bmp; uint32_t *px; int W, H, stride, ox, oy; } ddc;
static void ilblend(ddc *d, simg *o, int x, int y) {
    if (!o || o->w <= 0 || o->h <= 0 || !o->px) return;
    int dw = dpi_px(o->w), dh = dpi_px(o->h);
    for (int Y = 0; Y < dh; Y++) {
        int sy = Y * o->h / dh;
        for (int X = 0; X < dw; X++) {
            int tx = x + X, ty = y + Y;
            if (tx < 0 || ty < 0 || tx >= d->W || ty >= d->H) continue;
            int sx = X * o->w / dw;
            uint32_t c = o->px[(size_t)sy * o->w + sx], a = c >> 24;
            if (!a) continue;
            uint32_t *t = &d->px[(size_t)ty * d->W + tx], b = *t;
            uint32_t r = ((c >> 16 & 255) * a + (b >> 16 & 255) * (255 - a)) / 255;
            uint32_t g = ((c >> 8 & 255) * a + (b >> 8 & 255) * (255 - a)) / 255;
            uint32_t bl = ((c & 255) * a + (b & 255) * (255 - a)) / 255;
            *t = r << 16 | g << 8 | bl;
        }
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
    (void)f; (void)n; (void)g; limg *l = calloc(1, sizeof *l); l->kind = 11; l->cx = cx > 0 ? cx : 16; l->cy = cy > 0 ? cy : 16; return l; }
W64(comctl32, ImageList_Destroy, int, limg *l) {
    if (!l || l->kind != 11) return 0;
    for (int i = 0; i < l->n; i++) { free(l->im[i]->px); free(l->im[i]); }
    free(l->im); free(l); return 1; }
W64(comctl32, ImageList_GetImageCount, int, limg *l) { return l && l->kind == 11 ? l->n : 0; }
W64(comctl32, ImageList_Add, int, limg *l, lbmp *b, lbmp *mask) {
    if (!l || l->kind != 11 || (uint64_t)b < 0x10000 || b->kind != 1 || !b->px || b->w <= 0) return -1;
    int bw = b->w, bh = b->h < 0 ? -b->h : b->h;
    if (bh <= 0) return -1;
    int first = l->n, cells = bw / l->cx; if (cells < 1) cells = 1;
    int alpha = 0;
    if (b->bpp == 32) for (int y = 0; y < bh && !alpha; y++) for (int x = 0; x < bw; x++) if (b->px[(size_t)y * bw + x] >> 24) { alpha = 1; break; }
    for (int k = 0; k < cells; k++) {
        lbmp *o = calloc(1, sizeof *o); o->kind = 8; o->w = l->cx; o->h = l->cy;
        o->px = calloc((size_t)l->cx * l->cy, 4);
        for (int y = 0; y < l->cy && y < bh; y++) for (int x = 0; x < l->cx && k * l->cx + x < bw; x++) {
            uint32_t c = b->px[(size_t)y * bw + k * l->cx + x];
            int hide = alpha ? !(c >> 24) : mask && (uint64_t)mask > 0x10000 && mask->px ? (mask->px[(size_t)y * mask->w + k * l->cx + x] & 0xffffff) != 0 : 0;
            o->px[(size_t)y * l->cx + x] = hide ? 0 : alpha ? c : c | 0xff000000;
        }
        lg_glyph_contrast(o->px, l->cx * l->cy, 1);
        imadd_cell(l, o);
    }
    return first;
}
/* ImageList_AddMasked is ImageList_Add with the mask given as a single colour instead of a bitmap:
 * the pixels of that colour are the transparent ones. comctl32 does exactly this internally, and
 * the system image list (w64/pro.c, sys_imagelist) is built with it. */
W64(comctl32, ImageList_AddMasked, int, limg *l, lbmp *b, uint32_t mask) {
    if (!l || l->kind != 11 || (uint64_t)b < 0x10000 || b->kind != 1 || !b->px || b->w <= 0) return -1;
    int bw = b->w, bh = b->h < 0 ? -b->h : b->h;
    if (bh <= 0) return -1;
    int first = l->n, cells = bw / l->cx; if (cells < 1) cells = 1;
    int alpha = 0;
    if (b->bpp == 32) for (int y = 0; y < bh && !alpha; y++) for (int x = 0; x < bw; x++) if (b->px[(size_t)y * bw + x] >> 24) { alpha = 1; break; }
    uint32_t key = (mask == 0xff000000u) ? (b->px[0] & 0xffffffu) : (((mask & 0xffu) << 16) | (mask & 0xff00u) | ((mask >> 16) & 0xffu));
    for (int k = 0; k < cells; k++) {
        lbmp *o = calloc(1, sizeof *o); o->kind = 8; o->w = l->cx; o->h = l->cy;
        o->px = calloc((size_t)l->cx * l->cy, 4);
        for (int y = 0; y < l->cy && y < bh; y++) for (int x = 0; x < l->cx && k * l->cx + x < bw; x++) {
            uint32_t c = b->px[(size_t)y * bw + k * l->cx + x];
            int hide = alpha ? !(c >> 24) : (c & 0xffffffu) == key;
            o->px[(size_t)y * l->cx + x] = hide ? 0 : alpha ? c : c | 0xff000000;
        }
        lg_glyph_contrast(o->px, l->cx * l->cy, 1);
        imadd_cell(l, o);
    }
    return first;
}
W64(comctl32, ImageList_ReplaceIcon, int, limg *l, int i, lbmp *ic) {
    if (!l || l->kind != 11 || (uint64_t)ic < 0x10000 || (ic->kind != 1 && ic->kind != 8) || !ic->px || ic->w <= 0 || ic->h <= 0) return -1;
    int sw = ic->w, sh = ic->h < 0 ? -ic->h : ic->h;
    int alpha = 0;
    for (int y = 0; y < sh && !alpha; y++) for (int x = 0; x < sw; x++) if (ic->px[(size_t)y * sw + x] >> 24) { alpha = 1; break; }
    lbmp *o = calloc(1, sizeof *o);
    if (!o) return -1;
    o->kind = 8; o->w = l->cx; o->h = l->cy; o->bpp = 32; o->stride = l->cx * 4;
    o->px = calloc((size_t)l->cx * l->cy, 4);
    if (!o->px) { free(o); return -1; }
    for (int y = 0; y < l->cy; y++) {
        int sy = y * sh / l->cy;
        for (int x = 0; x < l->cx; x++) {
            int sx = x * sw / l->cx;
            uint32_t c = ic->px[(size_t)sy * sw + sx];
            o->px[(size_t)y * l->cx + x] = alpha ? c : (c | 0xff000000u);
        }
    }
    if (i < 0) return imadd_cell(l, o);
    if (i >= l->n) { free(o->px); free(o); return -1; }
    free(l->im[i]->px); free(l->im[i]);
    l->im[i] = o;
    return i;
}
W64(comctl32, ImageList_GetIcon, void *, limg *l, int i, uint32_t f) {
    (void)f;
    if (!l || l->kind != 11 || i < 0 || i >= l->n || !l->im[i] || !l->im[i]->px) return 0;
    void *(WINAPI64 *cbmp)(int, int, uint32_t, uint32_t, const void *) = w64_native_fn("GDI32.dll", "CreateBitmap");
    if (!cbmp) return 0;
    lbmp *o = cbmp(l->cx, l->cy, 1, 32, 0);
    if (!o || !o->px) return 0;
    memcpy(o->px, l->im[i]->px, (size_t)l->cx * l->cy * 4);
    return o;
}
W64(comctl32, ImageList_SetBkColor, uint32_t, limg *l, uint32_t c) { if (!l || l->kind != 11) return ~0u; uint32_t o = l->bk; l->bk = c; return o; }
W64(comctl32, ImageList_GetBkColor, uint32_t, limg *l) { return l && l->kind == 11 ? l->bk : ~0u; }
W64(comctl32, ImageList_GetIconSize, int, limg *l, int *cx, int *cy) { if (!l || l->kind != 11) return 0; if (cx) *cx = l->cx; if (cy) *cy = l->cy; return 1; }

static int64_t WINAPI64 tbar_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp);
static int64_t WINAPI64 rebar_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp);
static int64_t WINAPI64 comboex_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp);
static int64_t WINAPI64 status_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp);
static int64_t WINAPI64 prog_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp);
static int64_t WINAPI64 tab_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp);

/* comctl32.dll registers its own control classes on demand, the way Windows user32 does: a
 * program that asks for "ToolbarWindow32" before InitCommonControlsEx has run gets the class
 * from the library's own RegisterClassNameW. Without this the window is created with no window
 * procedure at all - a 1x1 zombie that never answers TB_BUTTONSTRUCTSIZE or TB_AUTOSIZE, which
 * is what left 7zFM's toolbar empty. */
static int lazy_reg(const uint16_t *c) {
    wndproc p = 0;
    if (wcsicmp_a(c, "ToolbarWindow32") == 0) p = tbar_proc;
    else if (wcsicmp_a(c, "ReBarWindow32") == 0) p = rebar_proc;
    else if (wcsicmp_a(c, "ComboBoxEx32") == 0) p = comboex_proc;
    else if (wcsicmp_a(c, "msctls_statusbar32") == 0) p = status_proc;
    else if (wcsicmp_a(c, "msctls_progress32") == 0) p = prog_proc;
    else if (wcsicmp_a(c, "SysTabControl32") == 0) p = tab_proc;
    if (p) {
        reg_cls(c, p, 8, 0, 0, 0, 0, 0, (void *)16, 0, 1); /* COLOR_BTNFACE+1 */
        return 1;
    }
    void *m = w64_module("comctl32.dll");
    if (m) {
        int (WINAPI64 *rf)(const uint16_t *) = (int (WINAPI64 *)(const uint16_t *))w64_proc(m, "RegisterClassNameW");
        if (rf) return rf(c) != 0;
    }
    if (lg_trace()) fprintf(stderr, "lazy_reg: comctl32.dll is not loaded\n");
    return 0;
}
static struct { int id; void *f; uint32_t tid; uint64_t seq; } g_hk[64];
static uint64_t g_hkseq;
static pthread_mutex_t g_hkm = PTHREAD_MUTEX_INITIALIZER;
static uint32_t cur_tid(void) {
    uint32_t (WINAPI64 *tf)(void) = (uint32_t (WINAPI64 *)(void))w64_native_fn("KERNEL32.dll", "GetCurrentThreadId");
    return tf ? tf() : 0;
}
static int64_t cbt_call(int code, uint64_t wp, int64_t lp) {
    uint32_t me = cur_tid();
    int64_t (WINAPI64 *f)(int, uint64_t, int64_t) = 0;
    uint64_t best = 0;
    pthread_mutex_lock(&g_hkm);
    for (int i = 0; i < 64; i++) {
        if (g_hk[i].f && g_hk[i].id == 5 && (!g_hk[i].tid || g_hk[i].tid == me) && g_hk[i].seq > best) {
            best = g_hk[i].seq;
            f = (int64_t (WINAPI64 *)(int, uint64_t, int64_t))g_hk[i].f;
        }
    }
    pthread_mutex_unlock(&g_hkm);
    return f ? f(code, wp, lp) : 0;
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
    if (!w->client) { lp_attach(w); if (w->owner) lp_set_owner(w, w->owner, 0); }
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
    { uint64_t cc[2] = {(uint64_t)(uintptr_t)cs, 0};
      if (cbt_call(3, (uint64_t)(uintptr_t)w, (int64_t)(uintptr_t)cc)) { destroy_win(w); return 0; } } /* HCBT_CREATEWND */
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
U(GetParent, void *, void *h) { lgwin *w = lg_win(h); return w ? (w->parent ? w->parent : w->owner) : 0; }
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
    case 4: return w->owner;                                        /* GW_OWNER */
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
    uint32_t (WINAPI64 *tf)(void) = (uint32_t (WINAPI64 *)(void))w64_native_fn("KERNEL32.dll", "GetCurrentThreadId");
    uint32_t (WINAPI64 *pf)(void) = (uint32_t (WINAPI64 *)(void))w64_native_fn("KERNEL32.dll", "GetCurrentProcessId");
    if (pid) *pid = pf ? pf() : 0;
    return tf ? tf() : 0;
}
U(GetDesktopWindow, void *, void) { static lgwin d; d.magic = LGW_MAGIC; d.cw = 1920; d.ch = 1080; return &d; }
U(GetTopWindow, void *, void *h) {
    if (!h) return g_all;
    lgwin *w = lg_win(h);
    return w ? w->kids : 0;
}

static void inval_kids(lgwin *w) {
    for (lgwin *k = w->kids; k; k = k->next)
        if (!k->dead && k->shown) { lg_invalidate(k, 0, 1); inval_kids(k); }
}
U(ShowWindow, int, void *h, int cmd) {
    lgwin *w = lg_win(h); if (!w) return 0;
    int was = w->shown;
    int show = (cmd != 0);   /* only SW_HIDE (0) hides; SW_SHOWNOACTIVATE (4) and SW_SHOWNA (8) show popups/menus */
    /* SW_MAXIMIZE 3 and SW_SHOWMAXIMIZED 3 / SW_MINIMIZE 6 / SW_SHOWMINIMIZED 2 are the states
     * IsZoomed and IsIconic answer about; SW_RESTORE 9 and SW_SHOWNORMAL 1 clear both */
    if (cmd == 3) { w->zoomed = 1; w->iconic = 0; }
    else if (cmd == 2 || cmd == 6 || cmd == 7) { w->iconic = 1; w->zoomed = 0; }
    else if (cmd == 1 || cmd == 9 || cmd == 5 || cmd == 8 || cmd == 10) { w->zoomed = 0; w->iconic = 0; }
    if (w->client) { w->shown = show; }
    else { w->shown = show; lp_show(w, show); if (show) lp_present(w); }
    if (was != show) lg_send(w, 0x0018, show, 0);
    if (show) { if (!w->client) { int cw, ch; lg_client_size(w, &cw, &ch); lg_send(w, 0x0005, 0, (int64_t)(uint32_t)ch << 16 | (uint32_t)cw); } lg_invalidate(w, 0, 1); inval_kids(w); }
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
    if (menu) r[3] += dpi_px(20);   /* MENU_BAR_H: the menu strip this layer draws at the top of the surface */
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
U(GetMonitorInfoW, int, void *m, int32_t *mi) {
    (void)m;
    if (!mi) return 0;
    int dw = 0, dh = 0; lp_desktop(&dw, &dh);
    /* MONITORINFO (40 bytes): +0 cbSize, +4 rcMonitor[4], +20 rcWork[4], +36 dwFlags. */
    mi[1] = 0; mi[2] = 0; mi[3] = dw; mi[4] = dh;      /* rcMonitor */
    mi[5] = 0; mi[6] = 0; mi[7] = dw; mi[8] = dh;      /* rcWork: no taskbar to subtract */
    mi[9] = 1;                                         /* MONITORINFOF_PRIMARY */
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
        if (w->client) { free(w->px); w->px = calloc((size_t)w->cw * w->ch, 4); lg_dc_window_resized(w); } else lp_resize(w);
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

static void menu_pop_close(lgwin *w);
void lg_active(lgwin *w, int on) {
    if (!lg_win(w)) return;
    if (!on && lg_tpm_active()) lg_tpm_cancel(0);
    if (!on && lg_cb_drop_active()) lg_cb_drop_cancel();
    if (!on && (w->md > 0 || w->mopen >= 0 || w->mhot >= 0)) {
        w->mhot = -1;
        menu_pop_close(w);
        lp_present(w);
    }
    if (on) {
        for (lgwin *q = g_all; q; q = q->allnext) {
            if (!q->client && q != w && (q->md > 0 || q->mopen >= 0 || q->mhot >= 0)) {
                q->mhot = -1;
                menu_pop_close(q);
                lp_present(q);
            }
        }
    }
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
U(PostMessageW, int, void *h, uint32_t m, uint64_t wp, int64_t lp) {
    if (h && (uintptr_t)h != 0xffff && !lg_win(h)) return 0;
    lg_post((uint64_t)(uintptr_t)h, m, wp, lp);
    return 1;
}
U(PostThreadMessageW, int, uint32_t tid, uint32_t m, uint64_t wp, int64_t lp) {
    (void)tid;
    lg_post(0, m, wp, lp);
    return 1;
}
U(PostThreadMessageA, int, uint32_t tid, uint32_t m, uint64_t wp, int64_t lp) {
    return w_user32_PostThreadMessageW(tid, m, wp, lp);
}
U(PostMessageA, int, void *h, uint32_t m, uint64_t wp, int64_t lp) { return w_user32_PostMessageW(h, m, wp, lp); }
U(SendNotifyMessageW, int, void *h, uint32_t m, uint64_t a, int64_t b) { lg_send(lg_win(h), m, a, b); return 1; }
U(PostQuitMessage, void, int code) { if (lg_trace()) fprintf(stderr, "u32: PostQuitMessage %d\n", code);
    g_quit = 1; g_quit_code = code; }
U(CallWindowProcW, int64_t, wndproc p, void *h, uint32_t m, uint64_t a, int64_t b) { if (p) return WCALL(p, h, m, a, b); return lg_defp(lg_win(h), m, a, b); }
U(CallWindowProcA, int64_t, wndproc p, void *h, uint32_t m, uint64_t a, int64_t b) { return w_user32_CallWindowProcW(p, h, m, a, b); }
U(DefWindowProcW, int64_t, void *h, uint32_t m, uint64_t a, int64_t b) { return lg_defp(lg_win(h), m, a, b); }
U(DefWindowProcA, int64_t, void *h, uint32_t m, uint64_t a, int64_t b) { return lg_defp(lg_win(h), m, a, b); }
static int64_t dlg_def(lgwin *w, uint32_t m, uint64_t wp, int64_t lp);
U(DefDlgProcW, int64_t, void *h, uint32_t m, uint64_t a, int64_t b) { return dlg_def(lg_win(h), m, a, b); }
U(DefDlgProcA, int64_t, void *h, uint32_t m, uint64_t a, int64_t b) { return dlg_def(lg_win(h), m, a, b); }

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
    uint64_t self = (uint64_t)(uintptr_t)pthread_self();
    for (lgwin *w = list; w; w = w->allnext) {
        if (w->magic != LGW_MAGIC || w->dead || !w->dirty) continue;
        if (hwnd && (void *)w != hwnd) continue;
        if (!hwnd && w->tid && w->tid != self) continue;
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
    /* A timer made with a TIMERPROC is called by the message loop itself; the window
     * procedure never sees WM_TIMER (Windows' DispatchMessage does exactly this). */
    if (m->m == 0x0113 && m->l) {
        void (WINAPI64 *cb)(void *, uint32_t, uint64_t, int64_t) = (void *)(uintptr_t)m->l;
        cb((void *)(uintptr_t)m->h, 0x0113, m->w, m->l);
        return 0;
    }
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
 * The numbers a window keeps for SB_HORZ/SB_VERT. This layer draws no scroll bar (there is no
 * non-client area), so nothing here is painted: what is faithful is the arithmetic and the
 * answers. A SCROLLINFO is {cbSize, fMask, nMin, nMax, nPage, nPos, nTrackPos} of 7 ints, and
 * fMask says which fields the caller owns: SIF_RANGE 1, SIF_PAGE 2, SIF_POS 4, SIF_DISABLENOSCROLL
 * 8, SIF_TRACKPOS 16, SIF_ALL 23. SetScrollInfo returns the position, GetScrollInfo returns
 * non-zero (and sets nTrackPos to the position, which is all this layer can honestly say: a drag
 * has no thumb to track). SB_BOTH (3) is only a bar argument where Win32 documents it - SetScrollInfo,
 * ShowScrollBar and EnableScrollBar - so the getters reject it like Windows does.
 */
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
#define SB_THIN 8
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
    if (!lg_look_omarchy()) return;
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
static void *g_cur_h = (void *)32512;
U(SetCursor, void *, void *c) {
    void *o = g_cur_h; g_cur_h = c;
    int id = ((uintptr_t)c >= 32512 && (uintptr_t)c < 0x10000) ? (int)(uintptr_t)c : 32512;
    lp_set_cursor(id);
    return o;
}
U(GetCursor, void *, void) { return g_cur_h; }
U(LoadCursorW, void *, void *inst, const uint16_t *n) { return (!inst && (uintptr_t)n < 0x10000) ? (void *)(uintptr_t)n : (void *)32512; }
U(LoadCursorA, void *, void *inst, const char *n) { return (!inst && (uintptr_t)n < 0x10000) ? (void *)(uintptr_t)n : (void *)32512; }
/* LoadIconW / LoadIconA / LoadImageW / LoadImageA / CreateIconIndirect / DestroyIcon are further
 * down, where the resource directory and the bitmap objects are in reach. */
U(SetCursorPosRaw, int, int x, int y) { g_lp_mx = x; g_lp_my = y; return 1; }
U(ClipCursor, int, const int32_t *r) { return 1; }
U(SetCapture2, void *, void) { return 0; }

typedef int64_t (WINAPI64 *dlgproc_t)(void *, uint32_t, uint64_t, int64_t);
typedef struct { dlgproc_t proc; int ended; int64_t res; int defid; } dlg_st;

/* ---- window properties ---- */
U(SetWindowLongPtrW, uint64_t, void *h, int idx, uint64_t v) {
    lgwin *w = lg_win(h); if (!w) return 0;
    switch (idx) {
    case -16: { uint64_t o = w->style; w->style = (uint32_t)v; if ((uint32_t)v != o) lg_invalidate(w, 0, 1); return o; }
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
U(GetDialogBaseUnits, uint32_t, void) { return ((uint32_t)dpi_px(16) << 16) | (uint32_t)dpi_px(8); }   /* the system font's average char box */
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
        memset(wc, 0, 72);                       /* WNDCLASSEXW/WNDCLASSW share the leading fields */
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
    (void)mod;
    if (id != 5 || !fn) return (void *)1;
    pthread_mutex_lock(&g_hkm);
    void *h = (void *)1;
    for (int k = 0; k < 64; k++) {
        if (!g_hk[k].f) {
            g_hk[k].id = id; g_hk[k].f = fn; g_hk[k].tid = tid; g_hk[k].seq = ++g_hkseq;
            h = (void *)(uintptr_t)(0x4b00 + k);
            break;
        }
    }
    pthread_mutex_unlock(&g_hkm);
    return h;
}
U(SetWindowsHookExA, void *, int id, void *fn, void *mod, uint32_t tid) { return w_user32_SetWindowsHookExW(id, fn, mod, tid); }
U(UnhookWindowsHookEx, int, void *h) {
    uintptr_t k = (uintptr_t)h - 0x4b00;
    if (k < 64) { pthread_mutex_lock(&g_hkm); g_hk[k].f = 0; pthread_mutex_unlock(&g_hkm); }
    return 1;
}
U(CallNextHookEx, int64_t, void *h, int code, uint64_t wp, int64_t lp) { (void)h; (void)code; (void)wp; (void)lp; return 0; }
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

/* ---- message boxes and common dialogs ---- */
static int msgbox_show(void *own_h, const uint16_t *text, const uint16_t *caption, uint32_t type);
U(MessageBoxW, int, void *h, const uint16_t *t, const uint16_t *c, uint32_t type) {
    char tb[1024] = {0}, cb[2048] = {0};
    for (int i = 0; c && c[i] && i < 1023; i++) cb[i] = c[i] < 128 ? (char)c[i] : '?';
    for (int i = 0; t && t[i] && i < 1023; i++) tb[i] = t[i] < 128 ? (char)t[i] : '?';
    fprintf(stderr, "daisy: message box [%s] %s\n", tb, cb); fflush(stderr);
    return msgbox_show(h, t, c, type);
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
static void res_parse_spec(const uint16_t *p, uint32_t *oid, const uint16_t **ostr) {
    if ((uintptr_t)p < 0x10000) { *oid = (uint32_t)(uintptr_t)p; *ostr = 0; return; }
    if (p[0] == '#') {
        uint32_t v = 0;
        for (int k = 1; p[k] >= '0' && p[k] <= '9'; k++) v = v * 10 + (uint32_t)(p[k] - '0');
        *oid = v; *ostr = 0;
        return;
    }
    *oid = 0; *ostr = p;
}
static int res_str_eq(const uint16_t *dir_str, const uint16_t *q) {
    if (!dir_str || !q) return 0;
    uint16_t n = dir_str[0];
    const uint16_t *s = dir_str + 1;
    if ((uint16_t)u16_len(q) != n) return 0;
    for (uint16_t i = 0; i < n; i++) {
        uint16_t a = s[i], b = q[i];
        if (a >= 'A' && a <= 'Z') a += 32;
        if (b >= 'A' && b <= 'Z') b += 32;
        if (a != b) return 0;
    }
    return 1;
}
U(FindResourceW, void *, void *m, const uint16_t *name, const uint16_t *type) {
    if (!m) { extern const w64_mod *w64_main; if (w64_main) m = (void *)(uintptr_t)w64_main->base; }
    /* An HRSRC is the resource directory entry at the data level - what LoadResource reads a
     * BITMAPINFOHEADER-sized {rva, size} pair out of - so the three levels are walked here. */
    const uint8_t *b = m;
    if (!b || (uintptr_t)b < 0x10000 || *(const uint16_t *)b != 0x5a4d) return 0;
    uint32_t pe = *(const uint32_t *)(b + 0x3c);
    if (*(const uint32_t *)(b + pe) != 0x4550) return 0;
    uint32_t rr = *(const uint32_t *)(b + pe + 24 + 112 + 2 * 8);
    if (!rr) return 0;
    const uint8_t *r = b + rr;
    uint32_t want_id[3] = {0, 0, 0};
    const uint16_t *want_str[3] = {0, 0, 0};
    res_parse_spec(type, &want_id[0], &want_str[0]);
    res_parse_spec(name, &want_id[1], &want_str[1]);
    uint32_t off = 0;
    for (int lvl = 0; lvl < 3; lvl++) {
        const uint8_t *d = r + off;
        int nn = *(const uint16_t *)(d + 12), ni = *(const uint16_t *)(d + 14);
        const uint8_t *hit = 0;
        for (int i = 0; i < nn + ni; i++) {
            const uint8_t *e = d + 16 + 8 * i;
            uint32_t id = *(const uint32_t *)e;
            if (lvl == 2) { hit = e; break; }
            if (want_str[lvl]) {
                if ((id & 0x80000000u) && res_str_eq((const uint16_t *)(r + (id & 0x7fffffffu)), want_str[lvl])) { hit = e; break; }
            } else {
                if (!(id & 0x80000000u) && id == want_id[lvl]) { hit = e; break; }
            }
        }
        if (!hit) return 0;
        off = *(const uint32_t *)(hit + 4);
        if (lvl < 2) { if (!(off & 0x80000000)) return 0; off &= 0x7fffffff; }
    }
    return (void *)(r + off);
}
U(FindResourceA, void *, void *m, const char *name, const char *type) {
    uint16_t wn[256], wt[256];
    const uint16_t *pn = (uintptr_t)name < 0x10000 ? (const uint16_t *)(uintptr_t)name : (u16_from_a(wn, name, 256), wn);
    const uint16_t *pt = (uintptr_t)type < 0x10000 ? (const uint16_t *)(uintptr_t)type : (u16_from_a(wt, type, 256), wt);
    return w_user32_FindResourceW(m, pn, pt);
}
/* LoadResource / SizeofResource / LockResource are KERNEL32's too, and an HRSRC is the data-level
 * directory entry {rva, size, codepage, reserved}: the resource's bytes are the image at that RVA,
 * because a DAISY module is mapped at its base with its sections in place. */
U(LoadResource, void *, void *m, const uint8_t *r) { return r ? (uint8_t *)m + *(const uint32_t *)r : 0; }
U(SizeofResource, uint32_t, void *m, const uint8_t *r) { return r ? *(const uint32_t *)(r + 4) : 0; }
U(LockResource, void *, void *r) { return r; }
/* FreeResource is the 16-bit era's pair for LoadResource: a loaded resource is the image's own
 * bytes, so there is nothing to free, and Windows keeps it as a no-op that returns 0 for success.
 * Programs still import it (7zFM does), so it has to exist and answer "fine". */
U(FreeResource, int, void *h) { (void)h; return 0; }
/* the same five under the DLL a Windows program imports them from */
W64ALIAS(user32, KERNEL32, FindResourceW)
W64ALIAS(user32, KERNEL32, FindResourceA)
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
typedef struct mitem { uint32_t id, type, state; uint16_t *str; void *sub; uint64_t data; void *bmp, *bmp_chk, *bmp_unchk; } mitem;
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
        x->id = id; x->state = f & 0xb; x->type = (f & 0x60) | ((!*s && !(f & 0x10)) ? 0x800u : 0u);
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
    x->id = (uint32_t)id; x->state = flags & 0xb; x->type = (flags & 0x60) | (flags & 0x800u);
    if (flags & 0x10) x->sub = (void *)(uintptr_t)id;
    if (s && *s && !(flags & 0x400) && !(flags & 0x800u)) { int k = u16_len(s); x->str = malloc((size_t)(k + 1) * 2); memcpy(x->str, s, (size_t)(k + 1) * 2); }
    return 1;
}
U(AppendMenuA, int, void *h, uint32_t flags, uint64_t id, const char *s) { uint16_t b[512]; u16_from_a(b, s ? s : "", 512); return w_user32_AppendMenuW(h, flags, id, b); }
/* RT_BITMAP is a DIB with no file header: the resource starts at BITMAPINFOHEADER.  The pixel
 * conversion is gdi32's (w64_bitmap_dib in draw.h), reached through the module's own export so this
 * file does not need the drawing headers. */
U(LoadBitmapW, void *, void *inst, const uint16_t *name) {
    uint32_t len = 0;
    const uint8_t *p = rres(inst, 2, (uint32_t)(uintptr_t)name, &len);       /* RT_BITMAP */
    if (!p) return 0;
    void *(WINAPI64 *dib)(const uint8_t *, uint32_t, uint32_t) = w64_native_fn("GDI32.dll", "CreateDIBitmapFromResource");
    return dib ? dib(p, len, 0) : 0;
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
    for (int y = 0; y < bm.h; y++) for (int x = 0; x < bm.w; x++) px[(size_t)y * bm.w + x] = 0xff000000u | (((uint32_t *)bm.bits)[(size_t)y * bm.w + x] & 0xffffff);
    /* the AND mask sits right after the colour rows; a 1 there means transparent */
    int npal = bpp <= 8 ? 1 << bpp : 0;
    size_t xrw = (size_t)(((iw * (int)bpp + 31) / 32) * 4);
    const uint8_t *m = p + 40 + 4 * npal + xrw * (size_t)ih;
    size_t mrw = (size_t)(((iw + 31) / 32) * 4);
    for (int y = 0; y < ih && y < bm.h; y++) for (int x = 0; x < iw && x < bm.w; x++)
        if ((m[(size_t)y * mrw + x / 8] >> (7 - (x & 7))) & 1) px[(size_t)y * bm.w + x] = 0;
    if (bm.bits) memcpy(bm.bits, px, (size_t)bm.w * bm.h * 4);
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
                void *(WINAPI64 *cp)(void *, uint32_t, int, int, uint32_t) = w64_native_fn("USER32.dll", "CopyImage");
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
#define MENU_BAR_H (dpi_px(20))
int lg_menu_height(lgwin *w) { return w && !w->client && win_menu(w) ? MENU_BAR_H : 0; }

/* A label's drawn text: the '&' of a mnemonic is not painted ("&File" shows "File"), and '&&'
 * is a literal one, as on Windows.  The mnemonic letter is still the one after the '&'. */
static int menu_split_label(const uint16_t *s, uint16_t *lab, int lcap, uint16_t *acc, int acap, int *alen) {
    int n = 0, an = 0, k = 0;
    if (lab && lcap > 0) lab[0] = 0;
    if (acc && acap > 0) acc[0] = 0;
    if (alen) *alen = 0;
    if (!s) return 0;
    for (; s[k] && s[k] != '\t'; k++) {
        if (s[k] == '&' && s[k + 1]) k++;
        if (lab && n < lcap - 1) lab[n++] = s[k];
    }
    if (lab && lcap > 0) lab[n] = 0;
    if (s[k] == '\t') {
        while (s[k] == '\t') k++;
        for (; s[k]; k++) {
            if (s[k] == '\t') continue;
            if (acc && an < acap - 1) acc[an++] = s[k];
        }
        if (acc && acap > 0) acc[an] = 0;
    }
    if (alen) *alen = an;
    return n;
}
static int menu_label(const uint16_t *s, uint16_t *o, int cap) {
    return menu_split_label(s, o, cap, 0, 0, 0);
}
/* item i of the bar, measured the way it is drawn: 8 px (at 96 DPI) of padding around the label */
static int menu_item_rect(hmenu *m, int i, int *x0, int *x1) {
    if (!m || i < 0 || i >= m->n) return 0;
    gdc *d = lg_dc(0, 0, 0);
    if (d) lg_dc_font(d, ui_font());
    int pad = dpi_px(8), minw = dpi_px(20), x = pad;
    for (int k = 0; k < i; k++) {
        int w = 0;
        uint16_t lab[64]; int ln = menu_label(m->i[k].str, lab, 64);
        if (ln && d) { int32_t sz[2] = {0, 0}; lg_text_size(d, lab, ln, sz); w = sz[0]; }
        x += (w ? w : minw) + pad * 2;
    }
    int w = 0;
    uint16_t lab[64]; int ln = menu_label(m->i[i].str, lab, 64);
    if (ln && d) { int32_t sz[2] = {0, 0}; lg_text_size(d, lab, ln, sz); w = sz[0]; }
    if (d) lg_dc_free(d);
    *x0 = x; *x1 = x + (w ? w : minw) + pad * 2;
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
    lg_dc_font(d, ui_font());
    w->mh = MENU_BAR_H;
    /* the bar's face, and the track under the hot item: Windows' own colours (BTNFACE, HIGHLIGHT) */
    int om = lg_look_omarchy();
    uint32_t mbg = om ? lg_syscolor_rgb(30) : 0xd4d0c8;
    uint32_t mhi = om ? lg_syscolor_rgb(29) : 0x0a246a;
    uint32_t mfg = om ? lg_syscolor_rgb(7) : 0x000000;
    uint32_t mhit = om ? lg_syscolor_rgb(14) : 0xffffff;
    lg_fill_rect(d, 0, 0, w->cw, MENU_BAR_H, mbg);
    /* the hot item is lit below the bar, not around it: rows 0..1 stay the bar's edge, so a
     * pointer at surface row 0 or 1 lights nothing and a hit test at the item's top row agrees
     * with the picture. */
    int lit = (w->md > 0 && w->mopen >= 0) ? w->mopen : w->mhot;
    if (lit >= 0 && lit < m->n) {
        int x0, x1;
        if (menu_item_rect(m, lit, &x0, &x1)) lg_fill_rect(d, x0, dpi_px(2), x1 - x0, MENU_BAR_H - dpi_px(2), mhi);
    }
    int asc = 0, pad = dpi_px(8);
    for (int i = 0; i < m->n; i++) {
        int x0, x1;
        if (!menu_item_rect(m, i, &x0, &x1) || !m->i[i].str) continue;
        int hot = i == lit;
        lg_text_colors(d, hot ? mhit : mfg, 0);
        uint16_t lab[64]; int ln = menu_label(m->i[i].str, lab, 64);
        int32_t sz[2] = {0, 0}; lg_text_size(d, lab, ln, sz);
        if (!asc) asc = sz[1];
        lg_text(d, x0 + pad, (MENU_BAR_H - sz[1]) / 2, lab, ln);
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
#define MENU_POP_H (dpi_px(20))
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
/* where the popup at depth d starts: depth 0 drops under the top bar; deeper popups flip out to the side aligned with their parent row */
static int pop_y(lgwin *w, int d) {
    if (d <= 0) return MENU_BAR_H;
    int y0 = pop_y(w, d - 1) + w->mp[d] * MENU_POP_H;
    hmenu *p = menu_at(w, d);
    int ph = p ? p->n * MENU_POP_H : 0;
    int sh = w->ch + w->mh;
    if (sh > ph && y0 + ph > sh) y0 = sh - ph;
    if (y0 < MENU_BAR_H) y0 = MENU_BAR_H;
    return y0;
}
static int pop_width(hmenu *p) {
    int pw = dpi_px(160), maxw = dpi_px(420);
    if (!p) return pw;
    int max_lab = 0, max_acc = 0;
    gdc *d = lg_dc(0, 0, 0);
    if (d) {
        lg_dc_font(d, ui_font());
        for (int i = 0; i < p->n; i++) {
            if (!p->i[i].str || (p->i[i].type & 0x800u)) continue;
            uint16_t lab[128], acc[64];
            int an = 0;
            int ln = menu_split_label(p->i[i].str, lab, 128, acc, 64, &an);
            if (ln) {
                int32_t sz[2] = {0, 0}; lg_text_size(d, lab, ln, sz);
                if (sz[0] > max_lab) max_lab = sz[0];
            }
            if (an) {
                int32_t asz[2] = {0, 0}; lg_text_size(d, acc, an, asz);
                if (asz[0] > max_acc) max_acc = asz[0];
            }
        }
        lg_dc_free(d);
    }
    int need = dpi_px(24) + max_lab + (max_acc > 0 ? dpi_px(24) + max_acc : 0) + dpi_px(18);
    if (need > pw) pw = need;
    return pw > maxw ? maxw : pw;
}
static int pop_x0(lgwin *w, int d) {
    hmenu *m = win_menu(w);
    int x0 = 8, x1;
    if (d < 0 || !m) return x0;
    int pw = pop_width(menu_at(w, d));
    if (d == 0) {
        menu_item_rect(m, w->mp[0], &x0, &x1);
        if (w->cw > pw && x0 + pw > w->cw) x0 = w->cw - pw;
        if (x0 < 0) x0 = 0;
        return x0;
    }
    int px0 = pop_x0(w, d - 1);
    int ppw = pop_width(menu_at(w, d - 1));
    int rx = px0 + ppw - 2;
    int lx = px0 - pw + 2;
    if (rx + pw <= w->cw) return rx;
    if (lx >= 0) return lx;
    if ((w->cw - (px0 + ppw)) >= px0) return imax_(0, w->cw - pw);
    return 0;
}
static int is_sep(const mitem *it) { return !it || (it->type & 0x800u) || ((!it->str || !it->str[0]) && !it->sub); }
/* the item of the popup at depth d under a surface point, or -1 */
static int pop_hit_d(lgwin *w, int d, int x, int y) {
    hmenu *p = menu_at(w, d);
    if (!p) return -1;
    int y0 = pop_y(w, d);
    if (y < y0) return -1;
    int i = (y - y0) / MENU_POP_H;
    if (i < 0 || i >= p->n || is_sep(&p->i[i])) return -1;
    int x0 = pop_x0(w, d), pw = pop_width(p);
    return x >= x0 && x < x0 + pw ? i : -1;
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
static int menu_draw_bmp(gdc *d, void *hbm, int gx, int gy, int gw, int gh, uint32_t bg) {
    if (!hbm || (uintptr_t)hbm < 0x10000 || (intptr_t)hbm < 0) return 0;
    lbmp *bm = hbm;
    if ((bm->kind != 1 && bm->kind != 8) || !bm->px || bm->w <= 0 || bm->h == 0 || gw <= 0 || gh <= 0) return 0;
    int sh = bm->h < 0 ? -bm->h : bm->h;
    int dw = dpi_px(bm->w), dh = dpi_px(sh);
    if (dw > gw) { dh = imax_(1, dh * gw / dw); dw = gw; }
    if (dh > gh) { dw = imax_(1, dw * gh / dh); dh = gh; }
    int ix = gx + (gw - dw) / 2, iy = gy + (gh - dh) / 2;
    int alpha = 0;
    for (int y = 0; y < sh && !alpha; y++)
        for (int x = 0; x < bm->w; x++)
            if (bm->px[(size_t)y * bm->w + x] >> 24) { alpha = 1; break; }
    for (int y = 0; y < dh; y++) {
        int sy = y * sh / dh;
        for (int x = 0; x < dw; x++) {
            int sx = x * bm->w / dw;
            uint32_t c = bm->px[(size_t)sy * bm->w + sx];
            uint32_t a = alpha ? (c >> 24) : 255;
            if (!a) continue;
            uint32_t r = (((c >> 16) & 255) * a + ((bg >> 16) & 255) * (255 - a)) / 255;
            uint32_t g = (((c >> 8) & 255) * a + ((bg >> 8) & 255) * (255 - a)) / 255;
            uint32_t bl = ((c & 255) * a + (bg & 255) * (255 - a)) / 255;
            lg_fill_rect(d, ix + x, iy + y, 1, 1, (r << 16) | (g << 8) | bl);
        }
    }
    return 1;
}
static void pop_paint_box(gdc *d, hmenu *p, int x0, int y0, int pw, int hot) {
    int ph = p->n * MENU_POP_H;
    lg_dc_font(d, ui_font());
    int om = lg_look_omarchy();
    uint32_t pface = om ? lg_syscolor_rgb(4) : 0xd4d0c8;
    uint32_t pedge = om ? lg_syscolor_rgb(6) : 0x808080;
    uint32_t pink = om ? lg_syscolor_rgb(7) : 0x000000;
    uint32_t phi = om ? lg_syscolor_rgb(29) : 0x0a246a;
    uint32_t phit = om ? lg_syscolor_rgb(14) : 0xffffff;
    uint32_t pdim = om ? lg_syscolor_rgb(17) : 0x808080;
    lg_fill_rect(d, x0, y0, pw, ph, pface);
    if (om) {
        lg_fill_rect(d, x0, y0, pw, 1, pedge); lg_fill_rect(d, x0, y0 + ph - 1, pw, 1, pedge);
        lg_fill_rect(d, x0, y0, 1, ph, pedge); lg_fill_rect(d, x0 + pw - 1, y0, 1, ph, pedge);
    } else {
        /* the drop shadow's edge, then the raised border: light top/left, dark bottom/right */
        lg_fill_rect(d, x0 + pw, y0 + 2, 2, ph, 0x404040);
        lg_fill_rect(d, x0 + 2, y0 + ph, pw, 2, 0x404040);
        lg_fill_rect(d, x0, y0, pw, 1, 0xffffff); lg_fill_rect(d, x0, y0, 1, ph, 0xffffff);
        lg_fill_rect(d, x0, y0 + ph - 1, pw, 1, 0x808080); lg_fill_rect(d, x0 + pw - 1, y0, 1, ph, 0x808080);
    }
    for (int i = 0; i < p->n; i++) {
        int y = y0 + i * MENU_POP_H;
        if (is_sep(&p->i[i])) { lg_fill_rect(d, x0 + dpi_px(4), y + MENU_POP_H / 2 - 1, pw - dpi_px(8), 1, pedge); continue; }
        int dis = (p->i[i].state & 3) != 0;
        uint32_t row_bg = (i == hot && !dis) ? phi : pface;
        if (i == hot && !dis) lg_fill_rect(d, x0 + 2, y + 1, pw - 4, MENU_POP_H - 2, phi);
        void *mbmp = p->i[i].bmp ? p->i[i].bmp : ((p->i[i].state & 8) ? p->i[i].bmp_chk : p->i[i].bmp_unchk);
        int drew_bmp = menu_draw_bmp(d, mbmp, x0 + dpi_px(3), y + dpi_px(2), dpi_px(18), MENU_POP_H - dpi_px(4), row_bg);
        if (!drew_bmp && (p->i[i].state & 8)) {
            uint32_t cc = (i == hot && !dis) ? phit : dis ? pdim : pink;
            int cx = x0 + dpi_px(8), cy = y + MENU_POP_H / 2;
            lg_fill_rect(d, cx, cy, 1, 2, cc);
            lg_fill_rect(d, cx + 1, cy + 1, 1, 2, cc);
            lg_fill_rect(d, cx + 2, cy + 2, 1, 2, cc);
            lg_fill_rect(d, cx + 3, cy + 1, 1, 2, cc);
            lg_fill_rect(d, cx + 4, cy, 1, 2, cc);
            lg_fill_rect(d, cx + 5, cy - 1, 1, 2, cc);
            lg_fill_rect(d, cx + 6, cy - 2, 1, 2, cc);
        }
        if (p->i[i].str) {
            uint16_t lab[128], acc[64];
            int an = 0;
            int ln = menu_split_label(p->i[i].str, lab, 128, acc, 64, &an);
            int32_t sz[2] = {0, 0};
            if (ln) {
                int px_l = om ? dpi_px(lg_pad_ui()) : dpi_px(24);
                lg_text_colors(d, (i == hot && !dis) ? phit : dis ? pdim : pink, 0);
                lg_text_size(d, lab, ln, sz);
                lg_text(d, x0 + px_l, y + (MENU_POP_H - sz[1]) / 2, lab, ln);
            }
            if (an > 0) {
                int px_l = om ? dpi_px(lg_pad_ui()) : dpi_px(24);
                int32_t asz[2] = {0, 0}; lg_text_size(d, acc, an, asz);
                int ax = x0 + pw - dpi_px(16) - asz[0];
                ax = imax_(ax, x0 + px_l + sz[0] + dpi_px(8));
                lg_text_colors(d, (i == hot && !dis) ? phit : dis ? pdim : (om ? pdim : 0x606060), 0);
                lg_text(d, ax, y + (MENU_POP_H - asz[1]) / 2, acc, an);
            }
        }
        if (p->i[i].sub) {   /* right-pointing triangle for submenu rows */
            uint32_t ac = (i == hot && !dis) ? phit : dis ? pdim : pink;
            int ar = dpi_px(4);
            for (int k = 0; k < ar; k++) lg_fill_rect(d, x0 + pw - dpi_px(12) + k, y + (MENU_POP_H - (2 * (ar - k) - 1)) / 2, 1, 2 * (ar - k) - 1, ac);
        }
    }
}
static void pop_paint_d(lgwin *w, gdc *d, int dep) {
    hmenu *p = menu_at(w, dep);
    if (!p) return;
    int x0 = pop_x0(w, dep), y0 = pop_y(w, dep), pw = pop_width(p);
    pop_paint_box(d, p, x0, y0, pw, w->mp[dep + 1]);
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
void lg_menu_hover_pop(lgwin *w, int x, int y) {
    int it, lev = pop_hit(w, x, y, &it);
    if (lev < 0) return;
    if (lev + 1 < w->md) {
        if (w->mp[lev + 1] == it) return;
        w->md = lev + 1; w->mp[w->md] = it; path_sync(w);
        lg_invalidate(w, 0, 0);
    } else if (lev + 1 == w->md && w->mp[w->md] != it) {
        w->mp[w->md] = it; path_sync(w);
    }
    if (lev + 1 == w->md && w->md < 8) {
        hmenu *p = menu_at(w, lev);
        if (p && it >= 0 && it < p->n && !is_sep(&p->i[it]) && !(p->i[it].state & 3) && p->i[it].sub) {
            lg_send(w, 0x0117, (uint64_t)(uintptr_t)p->i[it].sub, (int64_t)it);
            w->mp[w->md] = it; w->md++; w->mp[w->md] = -1; path_sync(w);
        }
    }
}
void lg_menu_init_popup(lgwin *w, int bar_idx) {
    hmenu *m = win_menu(w);
    if (!m || bar_idx < 0 || bar_idx >= m->n || !m->i[bar_idx].sub) return;
    lg_send(w, 0x0117, (uint64_t)(uintptr_t)m->i[bar_idx].sub, (int64_t)bar_idx);   /* WM_INITMENUPOPUP */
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
            lg_menu_init_popup(w, hit);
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
        lg_invalidate(w, 0, 0);
        return 1;
    }
    hmenu *p = open_menu(w);
    if (!p || is_sep(&p->i[it]) || (p->i[it].state & 3)) return 1;
    if (p->i[it].sub) {                           /* a submenu item: open the child popup */
        if (w->md >= 8) return 1;
        lg_send(w, 0x0117, (uint64_t)(uintptr_t)p->i[it].sub, (int64_t)it);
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
        if (!is_sep(&p->i[i])) break;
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
        lg_send(w, 0x0117, (uint64_t)(uintptr_t)p->i[i].sub, (int64_t)i);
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
        lg_menu_init_popup(w, hit);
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
        if (vk == 0x25 && w->md > 1) { w->md--; path_sync(w); lg_invalidate(w, 0, 0); return 1; }
        w->mp[0] = (w->mp[0] + (vk == 0x27 ? 1 : m->n - 1)) % m->n;
        w->md = 1; w->mp[1] = 0; w->mhot = w->mp[0];
        lg_menu_init_popup(w, w->mp[0]);
        path_sync(w);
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

/* ---- TrackPopupMenu / TrackPopupMenuEx ---- */
static struct {
    int active, x0, y0, depth, done, result, no_clear;
    uint32_t flags;
    lgwin *top, *owner;
    hmenu *root;
    int sel[8];
    uint32_t *bg;
    int bgw, bgh;
} g_tpm;

static hmenu *tpm_menu_at(int d) {
    hmenu *m = HM(g_tpm.root);
    for (int k = 0; k < d && m; k++) {
        int s = g_tpm.sel[k];
        if (s < 0 || s >= m->n) return 0;
        m = HM(m->i[s].sub);
    }
    return m;
}
static void tpm_rect(int d, int *rx, int *ry, int *rw, int *rh) {
    hmenu *p = tpm_menu_at(d);
    if (!p || !lg_win(g_tpm.top)) { *rx = *ry = *rw = *rh = 0; return; }
    int pw = pop_width(p), ph = p->n * MENU_POP_H;
    int cw = g_tpm.top->cw, sh = g_tpm.top->ch + g_tpm.top->mh;
    int x = 0, y = 0;
    if (d == 0) {
        x = g_tpm.x0; y = g_tpm.y0;
        if (g_tpm.flags & 0x8u) x -= pw;
        else if (g_tpm.flags & 0x4u) x -= pw / 2;
        if (g_tpm.flags & 0x20u) y -= ph;
        else if (g_tpm.flags & 0x10u) y -= ph / 2;
        if (x + pw > cw) x = cw - pw;
        if (x < 0) x = 0;
        if (y + ph > sh) y = sh - ph;
        if (y < 0) y = 0;
    } else {
        int px, py, ppw, pph;
        tpm_rect(d - 1, &px, &py, &ppw, &pph);
        (void)pph;
        y = py + g_tpm.sel[d - 1] * MENU_POP_H;
        if (y + ph > sh) y = sh - ph;
        if (y < 0) y = 0;
        int right_x = px + ppw - 2;
        int left_x = px - pw + 2;
        if (right_x + pw <= cw) x = right_x;
        else if (left_x >= 0) x = left_x;
        else x = imax_(0, cw - pw);
    }
    *rx = x; *ry = y; *rw = pw; *rh = ph;
}
static int tpm_hit(int sx, int sy, int *item) {
    for (int d = g_tpm.depth - 1; d >= 0; d--) {
        hmenu *p = tpm_menu_at(d);
        if (!p) continue;
        int x0, y0, pw, ph;
        tpm_rect(d, &x0, &y0, &pw, &ph);
        if (sx >= x0 && sx < x0 + pw && sy >= y0 && sy < y0 + ph) {
            int i = (sy - y0) / MENU_POP_H;
            if (item) *item = (i >= 0 && i < p->n && !is_sep(&p->i[i])) ? i : -1;
            return d;
        }
    }
    if (item) *item = -1;
    return -1;
}
int lg_tpm_active(void) { return g_tpm.active && !g_tpm.done; }
void lg_tpm_prepaint(lgwin *w) {
    if (!g_tpm.active || g_tpm.top != w || !w->px || !g_tpm.bg) return;
    int sh = w->ch + w->mh;
    if (g_tpm.bgw == w->cw && g_tpm.bgh == sh)
        memcpy(w->px, g_tpm.bg, (size_t)w->cw * sh * 4);
}
void lg_tpm_paint(lgwin *w) {
    if (!g_tpm.active || g_tpm.top != w || !w->px) return;
    gdc *d = lg_dc_window(w);
    if (!d) return;
    for (int dep = 0; dep < g_tpm.depth; dep++) {
        hmenu *p = tpm_menu_at(dep);
        if (!p) break;
        int x0, y0, pw, ph;
        tpm_rect(dep, &x0, &y0, &pw, &ph);
        pop_paint_box(d, p, x0, y0, pw, g_tpm.sel[dep]);
    }
    lg_dc_free(d);
}
void lg_tpm_hover(lgwin *t, int sx, int sy) {
    if (!lg_tpm_active() || t != g_tpm.top) return;
    int it, lev = tpm_hit(sx, sy, &it);
    if (lev < 0) return;
    if (lev < g_tpm.depth - 1) {
        if (g_tpm.sel[lev] == it) return;
        g_tpm.depth = lev + 1;
        for (int k = lev + 1; k < 8; k++) g_tpm.sel[k] = -1;
    }
    if (g_tpm.sel[lev] != it) {
        g_tpm.sel[lev] = it;
        t->pxdirty = 1;
    }
    if (lev == g_tpm.depth - 1 && g_tpm.depth < 8 && it >= 0) {
        hmenu *p = tpm_menu_at(lev);
        if (p && !is_sep(&p->i[it]) && !(p->i[it].state & 3) && p->i[it].sub) {
            if (!(g_tpm.flags & 0x80u) && lg_win(g_tpm.owner))
                lg_send(g_tpm.owner, 0x0117, (uint64_t)(uintptr_t)p->i[it].sub, (int64_t)it);
            if (HM(p->i[it].sub) && HM(p->i[it].sub)->n > 0) {
                g_tpm.sel[g_tpm.depth] = -1;
                g_tpm.depth++;
                t->pxdirty = 1;
            }
        }
    }
}
int lg_tpm_click(lgwin *t, int btn, int down, int sx, int sy) {
    if (!lg_tpm_active() || !down) return 0;
    if (t != g_tpm.top) { g_tpm.result = 0; g_tpm.done = 1; return 1; }
    int it, lev = tpm_hit(sx, sy, &it);
    if (lev < 0) { g_tpm.result = 0; g_tpm.done = 1; return 1; }
    if (btn != SDL_BUTTON_LEFT && !((g_tpm.flags & 0x2u) && btn == SDL_BUTTON_RIGHT)) return 1;
    if (it < 0) return 1;
    hmenu *p = tpm_menu_at(lev);
    if (!p || is_sep(&p->i[it]) || (p->i[it].state & 3)) return 1;
    if (p->i[it].sub) {
        if (lev < g_tpm.depth - 1 && g_tpm.sel[lev] == it) return 1;
        g_tpm.depth = lev + 1;
        g_tpm.sel[lev] = it;
        if (g_tpm.depth < 8) {
            if (!(g_tpm.flags & 0x80u) && lg_win(g_tpm.owner))
                lg_send(g_tpm.owner, 0x0117, (uint64_t)(uintptr_t)p->i[it].sub, (int64_t)it);
            if (HM(p->i[it].sub) && HM(p->i[it].sub)->n > 0) {
                g_tpm.sel[g_tpm.depth] = -1;
                g_tpm.depth++;
            }
        }
        t->pxdirty = 1;
        return 1;
    }
    g_tpm.result = (int)p->i[it].id;
    g_tpm.done = 1;
    return 1;
}
int lg_tpm_key(uint32_t vk) {
    if (!lg_tpm_active()) return 0;
    int d = g_tpm.depth - 1;
    hmenu *p = tpm_menu_at(d);
    switch (vk) {
    case 0x1b:                                      /* VK_ESCAPE */
        if (g_tpm.depth > 1) {
            g_tpm.depth--;
            g_tpm.sel[g_tpm.depth] = -1;
            if (lg_win(g_tpm.top)) g_tpm.top->pxdirty = 1;
        } else {
            g_tpm.result = 0; g_tpm.done = 1;
        }
        return 1;
    case 0x28: case 0x26: {                         /* VK_DOWN / VK_UP */
        if (!p || p->n <= 0) return 1;
        int step = vk == 0x28 ? 1 : -1;
        int cur = g_tpm.sel[d];
        if (cur < 0 || cur >= p->n) cur = (step > 0) ? -1 : 0;
        for (int k = 0; k < p->n; k++) {
            cur = (cur + step + p->n) % p->n;
            if (!is_sep(&p->i[cur])) { g_tpm.sel[d] = cur; break; }
        }
        if (lg_win(g_tpm.top)) g_tpm.top->pxdirty = 1;
        return 1; }
    case 0x25:                                      /* VK_LEFT */
        if (g_tpm.depth > 1) {
            g_tpm.depth--;
            g_tpm.sel[g_tpm.depth] = -1;
            if (lg_win(g_tpm.top)) g_tpm.top->pxdirty = 1;
        }
        return 1;
    case 0x27: case 0x0d: {                         /* VK_RIGHT / VK_RETURN */
        int cur = g_tpm.sel[d];
        if (!p || cur < 0 || cur >= p->n || is_sep(&p->i[cur]) || (p->i[cur].state & 3)) return 1;
        if (p->i[cur].sub) {
            if (g_tpm.depth < 8) {
                if (!(g_tpm.flags & 0x80u) && lg_win(g_tpm.owner))
                    lg_send(g_tpm.owner, 0x0117, (uint64_t)(uintptr_t)p->i[cur].sub, (int64_t)cur);
                if (HM(p->i[cur].sub) && HM(p->i[cur].sub)->n > 0) {
                    g_tpm.sel[g_tpm.depth] = 0;
                    g_tpm.depth++;
                    if (lg_win(g_tpm.top)) g_tpm.top->pxdirty = 1;
                }
            }
            return 1;
        }
        if (vk == 0x0d) { g_tpm.result = (int)p->i[cur].id; g_tpm.done = 1; }
        return 1; }
    }
    return 1;
}
void lg_tpm_cancel(int for_close) {
    if (!g_tpm.active) return;
    g_tpm.result = 0;
    g_tpm.done = 1;
    if (for_close) g_tpm.no_clear = 1;
}
static int track_popup(void *hm, uint32_t flags, int x, int y, void *hwnd) {
    hmenu *m = HM(hm);
    lgwin *owner = lg_win(hwnd);
    if (!m || !owner || g_tpm.active) return 0;
    lgwin *top = owner;
    while (top->parent) top = top->parent;
    if (top->dead || top->dying) return 0;
    if (lg_capture_get()) lg_capture_release(lg_capture_get());
    if (top->md > 0 || top->mopen >= 0 || top->mhot >= 0) {
        top->mhot = -1;
        menu_pop_close(top);
    }
    if (!(flags & 0x80u)) {
        lg_send(owner, 0x0211, 1, 0);               /* WM_ENTERMENULOOP */
        lg_send(owner, 0x0117, (uint64_t)(uintptr_t)m, 0);   /* WM_INITMENUPOPUP */
    }
    if (!HM(hm) || m->n <= 0 || !lg_win(top) || top->dead || top->dying) {
        if (!(flags & 0x80u) && lg_win(owner)) lg_send(owner, 0x0212, 1, 0);
        return 0;
    }
    { msg64 pm; for (int k = 0; k < 32 && paint_msg(&pm, 0); k++) disp(&pm); }
    top->pxdirty = 1;
    lp_present(top);
    int sw = top->cw, sh = top->ch + top->mh;
    uint32_t *snap = 0;
    if (top->px && sw > 0 && sh > 0) {
        snap = malloc((size_t)sw * sh * 4);
        if (snap) memcpy(snap, top->px, (size_t)sw * sh * 4);
    }
    memset(&g_tpm, 0, sizeof g_tpm);
    g_tpm.active = 1;
    g_tpm.x0 = x - top->x;
    g_tpm.y0 = y - top->y;
    g_tpm.depth = 1;
    g_tpm.flags = flags;
    g_tpm.top = top;
    g_tpm.owner = owner;
    g_tpm.root = m;
    g_tpm.bg = snap;
    g_tpm.bgw = snap ? sw : 0;
    g_tpm.bgh = snap ? sh : 0;
    for (int k = 0; k < 8; k++) g_tpm.sel[k] = -1;
    top->pxdirty = 1;
    lp_present(top);
    while (!g_tpm.done && !g_lp_quit && !g_quit && lg_win(top) && !top->dead && !top->dying) {
        msg64 pm;
        if (paint_msg(&pm, 0)) disp(&pm);
        lp_pump(16);
        if (lg_win(top) && top->pxdirty) lp_present(top);
    }
    int res = g_tpm.result;
    int nc = g_tpm.no_clear;
    uint32_t *bg = g_tpm.bg;
    int bgw = g_tpm.bgw, bgh = g_tpm.bgh;
    memset(&g_tpm, 0, sizeof g_tpm);
    if (!nc && bg && lg_win(top) && top->px && bgw == top->cw && bgh == top->ch + top->mh) {
        memcpy(top->px, bg, (size_t)bgw * bgh * 4);
        top->pxdirty = 1;
        lp_present(top);
        lg_invalidate(top, 0, 0);
    }
    free(bg);
    if (!(flags & 0x80u) && lg_win(owner)) lg_send(owner, 0x0212, 1, 0);   /* WM_EXITMENULOOP */
    if (flags & 0x100u) return res;                 /* TPM_RETURNCMD */
    if (res && lg_win(owner)) lg_post((uint64_t)owner, 0x0111, (uint64_t)(uint16_t)res, 0);
    return res != 0;
}
U(TrackPopupMenu, int, void *m, uint32_t f, int x, int y, int z, void *w, void *r) { (void)z; (void)r; return track_popup(m, f, x, y, w); }
U(TrackPopupMenuEx, int, void *m, uint32_t f, int x, int y, void *w, void *r) { (void)r; return track_popup(m, f, x, y, w); }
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
    if (mk & MIIM_CHECKMARKS) { x->bmp_chk = rdptr(p, 32); x->bmp_unchk = rdptr(p, 40); }
    if (mk & MIIM_DATA) memcpy(&x->data, p + 48, 8);
    if (mk & MIIM_BITMAP) x->bmp = rdptr(p, 72);
    /* TYPE carries the string too, but only when the item is a text item (not a bitmap, owner-draw, or separator) */
    if (x->type & 0x800u) { free(x->str); x->str = 0; }
    int wantstr = !(x->type & 0x800u) && ((mk & MIIM_STRING) || ((mk & MIIM_TYPE) && !(rd32(p, 8) & (0x80 | 0x4 | 0x800))));
    if (wantstr) {
        const void *s = rdptr(p, 56);
        if (s && (uintptr_t)s > 0x10000) {
            free(x->str); x->str = 0;
            if (wide) { int k = u16_len(s); if (k > 0) { x->str = malloc((size_t)(k + 1) * 2); memcpy(x->str, s, (size_t)(k + 1) * 2); } }
            else { const char *a = s; int k = (int)strlen(a); if (k > 0) { x->str = malloc((size_t)(k + 1) * 2);
                   for (int i = 0; i <= k; i++) x->str[i] = (uint8_t)a[i]; } }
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
    if (mask & MIIM_CHECKMARKS) { wrptr(mi, 32, x->bmp_chk); wrptr(mi, 40, x->bmp_unchk); }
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
U(SetMenuItemBitmaps, int, void *h, uint32_t p, uint32_t f, void *unchk, void *chk) {
    hmenu *m = HM(h);
    mitem *x = mfind(m, p, (f & 0x400) != 0);
    if (!x) return 0;
    x->bmp_unchk = unchk; x->bmp_chk = chk;
    mdirty(m);
    return 1;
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

/* ---- dialogs and standard Button / Static controls ------------------------------------------------ */
static int64_t WINAPI64 button_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp);
static int64_t WINAPI64 static_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp);
static int64_t WINAPI64 dlg_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp);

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
                lgwin *ord[256];
                int total = 0;
                for (lgwin *k = w->parent->kids; k; k = k->next) total++;
                if (total > 0 && total <= 256) {
                    int idx = total;
                    for (lgwin *k = w->parent->kids; k; k = k->next) ord[--idx] = k;
                    int wi = -1;
                    for (int j = 0; j < total; j++) if (ord[j] == w) { wi = j; break; }
                    if (wi >= 0) {
                        int start = wi;
                        while (start > 0 && !(ord[start]->style & 0x20000u)) start--;
                        for (int j = start; j < total; j++) {
                            if (j > start && (ord[j]->style & 0x20000u)) break;
                            if (ord[j] != w && !wcsicmp_a(ord[j]->cls, "Button") && (ord[j]->style & 15) == 9)
                                lg_send(ord[j], 0xf1, 0, 0);
                        }
                    }
                }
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
        uint32_t tc = en ? 0 : 0x909090;
        if (ty == 7) {
            lg_fill_rect(d, 0, 0, W, H, 0xf0f0f0);
            int y0 = dpi_px(7);
            lg_fill_rect(d, 0, y0, W, 1, 0xd0d0d0);
            lg_fill_rect(d, 0, H - 1, W, 1, 0xd0d0d0);
            lg_fill_rect(d, 0, y0, 1, H - y0, 0xd0d0d0);
            lg_fill_rect(d, W - 1, y0, 1, H - y0, 0xd0d0d0);
            if (ln > 0) {
                int32_t sz[2] = {0, 0}; lg_text_size(d, lab, ln, sz);
                lg_fill_rect(d, dpi_px(6), 0, sz[0] + dpi_px(6), (sz[1] * 5 + 3) / 4, 0xf0f0f0);
                lg_text_colors(d, tc, 0xf0f0f0);
                lg_text(d, dpi_px(9), 0, lab, ln);
            }
        } else if (((ty >= 2 && ty <= 6) || ty == 9) && !(w->style & 0x1000)) {
            lg_fill_rect(d, 0, 0, W, H, 0xf0f0f0);
            int s = dpi_px(13), y = (H - s) / 2, ins = imax_(2, dpi_px(3));
            lg_fill_rect(d, 0, y, s, s, en ? 0xffffff : 0xf0f0f0);
            lg_fill_rect(d, 0, y, s, 1, 0x808080); lg_fill_rect(d, 0, y + s - 1, s, 1, 0x808080);
            lg_fill_rect(d, 0, y, 1, s, 0x808080); lg_fill_rect(d, s - 1, y, 1, s, 0x808080);
            if (b->chk) lg_fill_rect(d, ins, y + ins, s - 2 * ins, s - 2 * ins, 0x0078d7);
            lg_text_colors(d, tc, 0xf0f0f0);
            int32_t sz[2] = {0, 0}; lg_text_size(d, lab, ln, sz);
            if (ln > 0) lg_text(d, s + dpi_px(5), (H - sz[1]) / 2, lab, ln);
        } else {
            int on = b->push || b->chk;
            uint32_t bg = on ? 0xe0e0e0 : (b->hot && en ? 0xe5f1fb : 0xfdfdfd);
            uint32_t bd = (ty == 1 || lg_focus_get() == w) ? 0x0078d7 : 0xadadad;
            lg_fill_rect(d, 0, 0, W, H, bg);
            lg_fill_rect(d, 0, 0, W, 1, bd); lg_fill_rect(d, 0, H - 1, W, 1, bd);
            lg_fill_rect(d, 0, 0, 1, H, bd); lg_fill_rect(d, W - 1, 0, 1, H, bd);
            if (ln > 0) {
                int32_t sz[2] = {0, 0}; lg_text_size(d, lab, ln, sz);
                lg_text_colors(d, tc, bg);
                lg_text(d, (W - sz[0]) / 2, (H - sz[1]) / 2, lab, ln);
            }
        }
        w_user32_EndPaint(w, ps); return 0; }
    }
    return lg_defp(w, m, wp, lp);
}

static void static_draw_text(gdc *d, const uint16_t *s, int W, int H, int align, uint32_t col) {
    if (!s || !s[0] || W <= 0 || H <= 0) return;
    lg_text_colors(d, col, 0xf0f0f0);
    int32_t msz[2] = {0, 0}; lg_text_size(d, u"A", 1, msz);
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
        if (ty >= 4 && ty <= 6) {
            lg_fill_rect(d, 0, 0, W, H, ty == 4 ? 0 : ty == 5 ? 0x808080 : 0xffffff);
        } else {
            lg_fill_rect(d, 0, 0, W, H, 0xf0f0f0);
            lbmp *bm = w->ctl;
            if ((ty == 3 || ty == 14) && (uintptr_t)bm > 0x10000 && (bm->kind == 1 || bm->kind == 8) && bm->px && bm->w > 0 && bm->h > 0) {
                int sh = bm->h < 0 ? -bm->h : bm->h;
                int sw = dpi_px(bm->w), dsh = dpi_px(sh);
                int dw = (ty == 3 && W > 0) ? imin_(W, sw) : sw;
                int dh = (ty == 3 && H > 0) ? imin_(H, dsh) : dsh;
                int alpha = 0;
                for (int y = 0; y < sh && !alpha; y++) for (int x = 0; x < bm->w; x++) if (bm->px[(size_t)y * bm->w + x] >> 24) { alpha = 1; break; }
                for (int y = 0; y < dh; y++) {
                    int sy = y * sh / dh;
                    for (int x = 0; x < dw; x++) {
                        int sx = x * bm->w / dw;
                        uint32_t c = bm->px[(size_t)sy * bm->w + sx];
                        uint32_t a = alpha ? (c >> 24) : 255;
                        if (!a) continue;
                        uint32_t bg = 0xf0f0f0;
                        uint32_t r = (((c >> 16) & 255) * a + ((bg >> 16) & 255) * (255 - a)) / 255;
                        uint32_t g = (((c >> 8) & 255) * a + ((bg >> 8) & 255) * (255 - a)) / 255;
                        uint32_t bl = ((c & 255) * a + (bg & 255) * (255 - a)) / 255;
                        lg_fill_rect(d, x, y, 1, 1, (r << 16) | (g << 8) | bl);
                    }
                }
            } else {
                uint16_t lab[512];
                const uint16_t *txt = w->title;
                if (!(w->style & 0x80) && txt && txt[0]) { menu_label(txt, lab, 512); txt = lab; }
                static_draw_text(d, txt, W, H, ty == 1 ? 1 : ty == 2 ? 2 : 0, (w->style & 0x08000000u) ? 0x909090 : 0);
            }
        }
        w_user32_EndPaint(w, ps); return 0; }
    }
    return lg_defp(w, m, wp, lp);
}

static WINAPI64 void *w_user32_GetDlgItem(void *h, int id);
static WINAPI64 int w_user32_EndDialog(void *h, int64_t r);

static int64_t dlg_def(lgwin *w, uint32_t m, uint64_t wp, int64_t lp) {
    if (!w) return 0;
    dlg_st *s = wcsicmp_a(w->cls, "#32770") == 0 ? w->ctl : 0;
    switch (m) {
    case 0x10: {                                                       /* WM_CLOSE */
        lgwin *c = w_user32_GetDlgItem(w, 2);
        if (c && (c->style & 0x08000000u)) return 0;
        lg_send(w, 0x111, 2, (int64_t)(uintptr_t)c);
        if (lg_win(w) && s && !s->ended) w_user32_EndDialog(w, 2);
        else if (lg_win(w) && !s) destroy_win(w);
        return 0; }
    case 0x14: lg_fill_rect((void *)(uintptr_t)wp, 0, 0, w->cw, w->ch, 0xf0f0f0); return 1;
    case 0xf: {
        uint8_t ps[72]; gdc *d = w_user32_BeginPaint(w, ps);
        if (d) { lg_fill_rect(d, 0, 0, w->cw, w->ch, lg_look_omarchy() ? lg_syscolor_rgb(15) : 0xf0f0f0); w_user32_EndPaint(w, ps); }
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
static lgwin *mkdlg_ex(void *inst, const uint8_t *t, lgwin *own, dlgproc_t f, int64_t lp, int show_now,
                       int force_child, int px, int py, int pw, int ph) {
    if (!t) return 0;
    if (!inst) { extern const w64_mod *w64_main; if (w64_main) inst = (void *)(uintptr_t)w64_main->base; }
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
    int child = force_child || ((st & 0x40000000u) != 0);
    lgwin *otop = own;
    while (otop && otop->parent) otop = otop->parent;
    uint32_t wst = st & ~0x10000000u;
    if (force_child) {
        x = px; y = py; cw = pw; ch = ph;
        wst = (st & ~(0x08000000u | 0x00c00000u | 0x80000000u | 0x00800000u | 0x00400000u | 0x00040000u | 0x00080000u | 0x10000000u)) | 0x40000000u;
    } else if (!child) {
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
    lgwin *d = create_win(xs, cn, ti ? ti : u"", wst, x, y, cw, ch, child ? own : 0, 0, inst, 0, 0);
    if (!d) return 0;
    if (!child && otop) { d->owner = otop; lp_set_owner(d, otop, show_now); }
    if (!d->ctl) d->ctl = calloc(1, sizeof(dlg_st));
    dlg_st *ds = d->ctl;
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
        lgwin *k = create_win(ix, kcls, o2 ? u"" : (t2 ? t2 : u""), (is & ~0x10000000u) | 0x40000000u,
                              X, Y, W_, H_, d, (void *)(uintptr_t)id, inst, 0, 0);
        if (!k) continue;
        if (o2 && !wcsicmp_a(k->cls, "Static")) {
            if ((is & 31) == 3) lg_send(k, 0x170, (uint64_t)(uintptr_t)w_user32_LoadImageW(inst, (const uint16_t *)(uintptr_t)o2, 1, imax_(16, imin_(W_, 32)), imax_(16, imin_(H_, 32)), 0), 0);
            else if ((is & 31) == 14) lg_send(k, 0x172, 0, (int64_t)(uintptr_t)w_user32_LoadBitmapW(inst, (const uint16_t *)(uintptr_t)o2));
        }
        if (is & 0x10000000u) { k->style |= 0x10000000u; k->shown = 1; lg_invalidate(k, 0, 1); }
    }
    ds->proc = f;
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
    if (!ds->ended && (force_child ? show_now : ((st & 0x10000000u) || show_now))) {
        d->style |= 0x10000000u;
        w_user32_ShowWindow(d, 5);
        if (r && lg_win(fo) && !child) lg_focus_set(fo);
    }
    return d;
}
static lgwin *mkdlg(void *inst, const uint8_t *t, lgwin *own, dlgproc_t f, int64_t lp, int show_now) {
    return mkdlg_ex(inst, t, own, f, lp, show_now, 0, 0, 0, 0, 0);
}
static int dlg_tpl_info(const uint8_t *t, int *out_w, int *out_h, uint16_t *out_title, int title_cap) {
    if (!t) return 0;
    const uint8_t *p = t;
    int ex = *(const uint16_t *)(p + 2) == 0xffff;
    int16_t v[4];
    memcpy(v, p + (ex ? 18 : 10), 8);
    p += ex ? 26 : 18;
    const uint16_t *mn, *cl, *ti; int mo, co_, to;
    p = dlg_sz(p, &mn, &mo); p = dlg_sz(p, &cl, &co_); p = dlg_sz(p, &ti, &to);
    int bx, by; dlg_base_units(&bx, &by);
    if (out_w) *out_w = imax_(64, v[2] * bx / 4);
    if (out_h) *out_h = imax_(40, v[3] * by / 8);
    if (out_title && title_cap > 0) {
        int k = ti ? imin_(u16_len(ti), title_cap - 1) : 0;
        if (k > 0) memcpy(out_title, ti, (size_t)k * 2);
        out_title[k] = 0;
    }
    return 1;
}
static int is_dlg_msg(lgwin *d, msg64 *o) {
    lgwin *w = lg_win(o->h);
    if (!lg_win(d) || !w || (w != d && !w_user32_IsChild(d, w))) return 0;
    if (o->m == 0x100) {
        if (o->w == 0x1b && !(combo_w(w) && lg_send(w, 0x156, 0, 0))) {  /* VK_ESCAPE -> IDCANCEL */
            lg_send(d, 0x111, 2, (int64_t)(uintptr_t)w_user32_GetDlgItem(d, 2));
            return 1;
        }
        if (o->w == 0x0d && !(combo_w(w) && lg_send(w, 0x156, 0, 0))) {  /* VK_RETURN -> defid / IDOK */
            int64_t df = lg_send(d, 0x400, 0, 0);
            int id = (df >> 16 == 0x534b) ? (int)(df & 0xffff) : 1;
            lgwin *b = w_user32_GetDlgItem(d, id);
            if (!b || !(b->style & 0x08000000u)) lg_send(d, 0x111, (uint64_t)id, (int64_t)(uintptr_t)b);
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

U(CreateDialogIndirectParamW, void *, void *inst, const uint8_t *t, void *parent, void *proc, int64_t param) {
    return mkdlg(inst, t, lg_win(parent), (dlgproc_t)proc, param, 0);
}
U(CreateDialogIndirectParamA, void *, void *inst, const uint8_t *t, void *parent, void *proc, int64_t param) {
    return mkdlg(inst, t, lg_win(parent), (dlgproc_t)proc, param, 0);
}
U(CreateDialogParamW, void *, void *inst, const uint16_t *tpl, void *parent, void *proc, int64_t param) {
    if (!inst) { extern const w64_mod *w64_main; if (w64_main) inst = (void *)(uintptr_t)w64_main->base; }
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
    if (!inst) { extern const w64_mod *w64_main; if (w64_main) inst = (void *)(uintptr_t)w64_main->base; }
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
    lgwin *w = lg_win(h); if (!w) return 0;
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
U(MapDialogRect, int, void *h, int32_t *r) {
    if (!lg_win(h) || !r) return 0;
    int bx, by; dlg_base_units(&bx, &by);
    r[0] = r[0] * bx / 4; r[2] = r[2] * bx / 4;
    r[1] = r[1] * by / 8; r[3] = r[3] * by / 8;
    return 1;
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
U(GetSysColorBrush, void *, int i) { if (i < 0 || i > 30) return 0; return lg_brush(lg_syscolor(i)); }
static void fill_ui_logfont(uint8_t *lf) {
    memset(lf, 0, 92);
    int32_t h = -12, wt = 400;
    memcpy(lf + 0, &h, 4);
    memcpy(lf + 16, &wt, 4);
    lf[23] = 1;  /* DEFAULT_CHARSET */
    lf[27] = 34; /* FF_SWISS | VARIABLE_PITCH */
    static const uint16_t nm[] = u"Segoe UI";
    memcpy(lf + 28, nm, sizeof nm);
}
U(SystemParametersInfoW, int, uint32_t a, uint32_t b, void *c, uint32_t d) {
    (void)b; (void)d;
    if (a == 48 && c) {                                             /* SPI_GETWORKAREA */
        int dw = 0, dh = 0; lp_desktop(&dw, &dh);
        int32_t *r = c; r[0] = 0; r[1] = 0; r[2] = dw; r[3] = dh;
    } else if (a == 31 && c && b >= 92) {                           /* SPI_GETICONTITLELOGFONT */
        fill_ui_logfont((uint8_t *)c);
    } else if (a == 41 && c && b >= 500) {                          /* SPI_GETNONCLIENTMETRICS */
        uint8_t *p = c;
        uint32_t cb = b;
        memset(p, 0, cb > 504 ? 504 : cb);
        memcpy(p + 0, &cb, 4);
        int32_t one = 1, scroll = 17, capw = 36, caph = 22, menuh = 20;
        memcpy(p + 4, &one, 4);      /* iBorderWidth */
        memcpy(p + 8, &scroll, 4);   /* iScrollWidth */
        memcpy(p + 12, &scroll, 4);  /* iScrollHeight */
        memcpy(p + 16, &capw, 4);    /* iCaptionWidth */
        memcpy(p + 20, &caph, 4);    /* iCaptionHeight */
        fill_ui_logfont(p + 24);     /* lfCaptionFont */
        memcpy(p + 116, &capw, 4);   /* iSmCaptionWidth */
        memcpy(p + 120, &caph, 4);   /* iSmCaptionHeight */
        fill_ui_logfont(p + 124);    /* lfSmCaptionFont */
        memcpy(p + 216, &menuh, 4);  /* iMenuWidth */
        memcpy(p + 220, &menuh, 4);  /* iMenuHeight */
        fill_ui_logfont(p + 224);    /* lfMenuFont */
        fill_ui_logfont(p + 316);    /* lfStatusFont */
        fill_ui_logfont(p + 408);    /* lfMessageFont */
    }
    return 1;
}
U(SystemParametersInfoA, int, uint32_t a, uint32_t b, void *c, uint32_t d) {
    return w_user32_SystemParametersInfoW(a, b, c, d);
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
    case 2: case 3: case 20: case 21: return dpi_px(17);             /* scroll bar */
    case 4: case 5: return 1;                                         /* caption */
    case 6: case 7: case 8: case 9: case 10: return 0;                /* border, edge: no Windows frame */
    case 11: case 12: case 13: case 14: return dpi_px(32);            /* icon, cursor */
    case 15: return MENU_BAR_H;                                       /* menu bar height */
    case 16: case 17: return 0;                                       /* full-screen client: no frame */
    case 19: case 75: return 1;                                       /* mouse present, wheel present */
    case 28: case 34: return dpi_px(136); case 29: case 35: return dpi_px(39);  /* minimum window */
    case 32: case 33: return dpi_px(20);                              /* frame, minimized window */
    case 36: case 37: case 68: case 69: return 4;                     /* double-click and drag rectangles */
    case 38: case 39: return dpi_px(75);                              /* icon spacing */
    case 43: return 3;                                               /* mouse buttons */
    case 45: case 46: return 1;                                       /* debug and mouse-window present */
    case 49: case 50: return dpi_px(16);                              /* small icon */
    case 54: case 55: return dpi_px(19);                              /* menu bar button */
    case 56: return 1; case 57: return dh;                            /* maximize via drag */
    case 59: return dw + 12; case 60: return dh + 12;                 /* maximum tracking size */
    case 61: return dw; case 62: return dh;                           /* maximized */
    case 71: case 72: return dpi_px(13);                              /* menu check mark */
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
static int is_url_scheme(const char *s) {
    return !strncasecmp(s, "http://", 7) || !strncasecmp(s, "https://", 8) ||
           !strncasecmp(s, "mailto:", 7) || !strncasecmp(s, "file://", 7);
}
static int linux_shell_open(const char *target) {
    if (!target || !*target) return 0;
    const char *sl = getenv("DAISY_SHELL_LOG");
    if (sl && *sl) {
        FILE *f = fopen(sl, "ab");
        if (f) { fprintf(f, "%s\n", target); fclose(f); }
        return 1;
    }
    const char *drv = getenv("SDL_VIDEODRIVER");
    if ((drv && (!strcmp(drv, "offscreen") || !strcmp(drv, "dummy"))) || getenv("DAISY_NO_OPEN") ||
        (!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY")))
        return 0;
    pid_t p = fork();
    if (p < 0) return 0;
    if (p == 0) {
        pid_t g = fork();
        if (g == 0) {
            setsid();
            FILE *dn = fopen("/dev/null", "r+");
            if (dn) { int fd = fileno(dn); dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); if (fd > 2) fclose(dn); }
            execlp("xdg-open", "xdg-open", target, (char *)0);
            _exit(127);
        }
        _exit(0);
    }
    int st = 0;
    while (waitpid(p, &st, 0) < 0 && errno == EINTR) {}
    return 1;
}
W64(shell32, ShellExecuteW, int64_t, void *w, const uint16_t *op, const uint16_t *file,
    const uint16_t *params, const uint16_t *dir, int32_t show) {
    char f[1024] = "", o[64] = "", hp[1024] = "";
    if (op) w64_wide(op, o, sizeof o);
    if (file) w64_wide(file, f, sizeof f);
    const char *target = f[0] ? (is_url_scheme(f) ? f : (w64_hpath(f, hp, sizeof hp) ? hp : f)) : "";
    if (linux_shell_open(target)) {
        if (lg_trace()) fprintf(stderr, "u32: ShellExecuteW %s \"%s\" -> xdg-open\n", o[0] ? o : "open", target);
        return 42;
    }
    if (lg_trace()) fprintf(stderr, "u32: ShellExecuteW %s \"%s\" -> E_FAIL (headless/no shell)\n", o[0] ? o : "open", f);
    (void)w; (void)params; (void)dir; (void)show;
    return (int64_t)(int32_t)0x80004005;                /* E_FAIL, as an INT_PTR: <= 32, so a failure */
}

/* CommandLineToArgvW is shell32 too, and VLC cannot start without it: it parses its command line
 * before anything else.  Microsoft's rules: the program name ends at the first space or tab, or at
 * the closing quote when it starts with one; then, for each argument, 2n backslashes before a quote
 * are n backslashes and a quote that toggles quoting, 2n+1 are n backslashes and a literal quote,
 * and backslashes not before a quote are literal.  One block, as Windows returns it: the pointer
 * array followed by the strings, so a caller's LocalFree(argv) frees everything (LocalFree is free
 * here, which is what LocalAlloc's blocks are too). */
W64(shell32, CommandLineToArgvW, uint16_t **, const uint16_t *cmd, int32_t *argc) {
    if (!cmd || !argc) return 0;                        /* ERROR_INVALID_PARAMETER */
    size_t n = 0; while (cmd[n]) n++;
    uint16_t *buf = malloc(2 * (n + 2));
    size_t cap = 16, k = 0;
    uint64_t *starts = malloc(cap * sizeof *starts);
    if (!buf || !starts) { free(buf); free(starts); return 0; }
    uint16_t *o = buf; size_t i = 0;
    /* the program name */
    starts[k++] = 0;
    if (cmd[i] == '"') { i++; while (i < n && cmd[i] != '"') *o++ = cmd[i++]; if (i < n) i++; }
    else while (i < n && cmd[i] != ' ' && cmd[i] != '\t') *o++ = cmd[i++];
    *o++ = 0;
    for (;;) {
        while (i < n && (cmd[i] == ' ' || cmd[i] == '\t')) i++;
        if (i >= n) break;
        if (k == cap) {
            cap *= 2; uint64_t *g = realloc(starts, cap * sizeof *g);
            if (!g) { free(buf); free(starts); return 0; }
            starts = g;
        }
        starts[k++] = (uint64_t)(o - buf);
        int q = 0;
        while (i < n && (q || (cmd[i] != ' ' && cmd[i] != '\t'))) {
            if (cmd[i] == '\\') {
                size_t b = 0; while (i < n && cmd[i] == '\\') { b++; i++; }
                if (i < n && cmd[i] == '"') {
                    for (size_t j = 0; j < b / 2; j++) *o++ = '\\';
                    if (b & 1) *o++ = cmd[i++];
                } else for (size_t j = 0; j < b; j++) *o++ = '\\';
            } else if (cmd[i] == '"') {
                i++;
                if (q && i < n && cmd[i] == '"') *o++ = cmd[i++];   /* "" inside quotes is one quote */
                else q = !q;
            } else *o++ = cmd[i++];
        }
        *o++ = 0;
    }
    size_t chars = (size_t)(o - buf);
    uint16_t **v = malloc(k * sizeof *v + 2 * chars);
    if (!v) { free(buf); free(starts); return 0; }
    uint16_t *str = (uint16_t *)(v + k);
    memcpy(str, buf, 2 * chars);
    for (size_t j = 0; j < k; j++) v[j] = str + starts[j];
    *argc = (int32_t)k;
    free(buf); free(starts);
    return v;
}

static WINAPI64 void *w_hhctrl_HtmlHelpW(void *hwnd, const uint16_t *pszFile, uint32_t uCommand, uint64_t dwData) {
    (void)hwnd;
    if (!pszFile) return 0;
    char spec[1024] = "", chm[1024] = "", hchm[1024] = "", topic[512] = "", url[1536] = "";
    if (!w64_wide(pszFile, spec, sizeof spec) || !spec[0]) return 0;
    char *sep = strstr(spec, "::");
    if (sep) {
        size_t cl = (size_t)(sep - spec); if (cl >= sizeof chm) cl = sizeof chm - 1;
        memcpy(chm, spec, cl); chm[cl] = 0;
        const char *tp = sep + 2; while (*tp == '/' || *tp == '\\') tp++;
        snprintf(topic, sizeof topic, "%s", tp);
    } else {
        snprintf(chm, sizeof chm, "%s", spec);
        if (uCommand == 0 && dwData > 0x10000) w64_wide((const uint16_t *)(uintptr_t)dwData, topic, sizeof topic);
    }
    if (!w64_hpath(chm, hchm, sizeof hchm)) snprintf(hchm, sizeof hchm, "%s", chm);
    if (!chm_extract_and_resolve(hchm, topic, url, sizeof url)) return 0;
    return linux_shell_open(url) ? (void *)1 : 0;
}
static WINAPI64 void *w_hhctrl_HtmlHelpA(void *hwnd, const char *pszFile, uint32_t uCommand, uint64_t dwData) {
    if (!pszFile) return 0;
    uint16_t wf[512]; u16_from_a(wf, pszFile, 512);
    return w_hhctrl_HtmlHelpW(hwnd, wf, uCommand, uCommand == 0 ? 0 : dwData);
}
__attribute__((used, section(W64NAT_SEC))) static const w64_native r_hhctrl_HtmlHelpW = {"hhctrl.ocx", "HtmlHelpW", (void *)w_hhctrl_HtmlHelpW};
__attribute__((used, section(W64NAT_SEC))) static const w64_native r_hhctrl_HtmlHelpA = {"hhctrl.ocx", "HtmlHelpA", (void *)w_hhctrl_HtmlHelpA};
__attribute__((used, section(W64NAT_SEC))) static const w64_native r_hhctrl_ord14 = {"hhctrl.ocx", "#14", (void *)w_hhctrl_HtmlHelpA};
__attribute__((used, section(W64NAT_SEC))) static const w64_native r_hhctrl_ord15 = {"hhctrl.ocx", "#15", (void *)w_hhctrl_HtmlHelpW};

/* ---- standard controls --------------------------------------------------------------------------
 * The Linux window layer registered no control classes, so a program's SysListView32 was a plain
 * window that ignored every LVM_ message. This is the list view 7-Zip's panel drives, ported from
 * the macOS implementation in w64/ctl.h: the item and column arrays, the messages it sends, and
 * the GDI drawing. Image lists, scrollbars and drag are not here yet. */
typedef struct { uint16_t **s; int *cb; int img, st; int64_t lp; } lvi;
typedef struct { uint16_t *s; int w, fmt; uint32_t hdf; } lvc;
typedef struct { lvi *i; int n, cap, top, ih, focus, mark; lvc c[64]; int nc; uint32_t bk, fg, exs;
                 void *il_normal, *il_small, *il_state; int ilhdr; lgwin *hdr;
                 int drag_col, drag_x0, drag_w0; } lview;
static uint16_t *u16dup(const uint16_t *s) { if (!s) return 0; int n = u16_len(s); uint16_t *o = malloc((size_t)(n + 1) * 2); if (o) memcpy(o, s, (size_t)(n + 1) * 2); return o; }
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
    return dpi_px(l->cx) + dpi_px(2);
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
static int lvview(lgwin *w) { return (int)(w->style & 3); }        /* 0=ICON, 1=REPORT, 2=SMALLICON, 3=LIST */
static int lvrep(lgwin *w) { return lvview(w) == 1; }              /* LVS_REPORT */
static int lvhead(lgwin *w, lview *t) { return (lvrep(w) && t->nc && !(w->style & 0x4000)) ? t->ih : 0; }
static void lv_draw_text(gdc *d, const uint16_t *s, int x0, int y, int x1, int y1, int align) {
    if (!s || !s[0] || x1 <= x0 || y1 <= y) return;
    int avail = x1 - x0;
    int32_t clip[4] = {x0, y, x1, y1};
    int n = u16_len(s);
    int32_t sz[2] = {0, 0};
    lg_text_size(d, s, n, sz);
    if (sz[0] <= avail) {
        int tx = (align == 1) ? (x1 - sz[0]) : (align == 2) ? (x0 + (avail - sz[0]) / 2) : x0;
        lg_text_clip(d, tx, y, s, n, clip);
        return;
    }
    static const uint16_t ell[] = u"...";
    int32_t esz[2] = {0, 0};
    lg_text_size(d, ell, 3, esz);
    if (avail <= esz[0]) {
        lg_text_clip(d, x0, y, s, n, clip);
        return;
    }
    int lo = 0, hi = n;
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        int32_t msz[2] = {0, 0};
        lg_text_size(d, s, mid, msz);
        if (msz[0] + esz[0] <= avail) lo = mid;
        else hi = mid - 1;
    }
    if (lo > 512) lo = 512;
    uint16_t out[520];
    if (lo > 0) memcpy(out, s, (size_t)lo * 2);
    memcpy(out + lo, ell, 6);
    out[lo + 3] = 0;
    lg_text_clip(d, x0, y, out, lo + 3, clip);
}
static int64_t WINAPI64 hdr_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp) {
    lgwin *w = hw;
    lgwin *lv = lg_win(w->ctl);
    lview *t = lv ? lv->ctl : 0;
    switch (m) {
    case 0x1200: return t ? t->nc : 0;                                  /* HDM_GETITEMCOUNT */
    case 0x1203: case 0x120b: {                                         /* HDM_GETITEMA/W */
        if (!t || wp >= (uint64_t)t->nc || !lp) return 0;
        uint8_t *p = (uint8_t *)(uintptr_t)lp;
        uint32_t mk = l32(p, 0);
        lvc *c = &t->c[wp];
        if (mk & 1) *(int *)(p + 4) = c->w;
        if ((mk & 2) && l64(p, 8)) {
            int maxc = (int)l32(p, 24);
            if (m == 0x120b) {
                uint16_t *dst = (uint16_t *)(uintptr_t)l64(p, 8);
                int k = (c->s && maxc > 0) ? imin_(u16_len(c->s), maxc - 1) : 0;
                if (k > 0) memcpy(dst, c->s, (size_t)k * 2);
                if (maxc > 0) dst[k] = 0;
            } else {
                char *dst = (char *)(uintptr_t)l64(p, 8);
                if (c->s && maxc > 0) u16_to_a(dst, c->s, maxc);
                else if (maxc > 0) dst[0] = 0;
            }
        }
        if (mk & 4) *(uint32_t *)(p + 28) = c->hdf | (uint32_t)(c->fmt & 3);
        if (mk & 0x80) *(int *)(p + 44) = (int)wp;
        return 1; }
    case 0x1204: case 0x120c: {                                         /* HDM_SETITEMA/W */
        if (!t || wp >= (uint64_t)t->nc || !lp) return 0;
        const uint8_t *p = (const uint8_t *)(uintptr_t)lp;
        uint32_t mk = l32(p, 0);
        lvc *c = &t->c[wp];
        if (mk & 1) c->w = (int)l32(p, 4);
        if ((mk & 2) && l64(p, 8)) {
            free(c->s);
            if (m == 0x120c) c->s = u16dup((const uint16_t *)(uintptr_t)l64(p, 8));
            else { uint16_t b[512]; u16_from_a(b, (const char *)(uintptr_t)l64(p, 8), 512); c->s = u16dup(b); }
        }
        if (mk & 4) c->hdf = l32(p, 28);
        lg_invalidate(lv, 0, 1);
        return 1; }
    case 0x1207: {                                                      /* HDM_GETITEMRECT */
        if (!t || wp >= (uint64_t)t->nc || !lp) return 0;
        int32_t *r = (int32_t *)(uintptr_t)lp;
        int X = 0;
        for (int k = 0; k < (int)wp; k++) X += t->c[k].w;
        r[0] = X; r[1] = 0; r[2] = X + t->c[wp].w; r[3] = lvhead(lv, t);
        return 1; }
    }
    return m >= 0x400 ? 0 : lg_defp(w, m, wp, lp);
}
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
static void lv_cell_geom(lgwin *w, lview *t, int *out_cw, int *out_ch, int *out_cols, int *out_rows) {
    int W = imax_(1, w->cw), H = imax_(1, w->ch - lvhead(w, t)), vm = lvview(w);
    int cw = W, ch = imax_(1, t->ih), cols = 1, rows = imax_(1, H / ch);
    if (vm == 0) {
        liml *il = (liml *)(t->il_normal ? t->il_normal : t->il_small);
        int iw = (il && (uint64_t)il > 0x10000 && il->cx > 0) ? dpi_px(il->cx) : dpi_px(32);
        int ih = (il && (uint64_t)il > 0x10000 && il->cy > 0) ? dpi_px(il->cy) : dpi_px(32);
        cw = imax_(iw + dpi_px(36), dpi_px(76));
        ch = ih + dpi_px(28);
        cols = imax_(1, W / cw);
        rows = imax_(1, H / ch);
    } else if (vm == 2) {
        cw = W < dpi_px(160) ? W : dpi_px(160);
        ch = imax_(t->ih, dpi_px(20));
        cols = imax_(1, W / imax_(1, cw));
        rows = imax_(1, H / ch);
    } else if (vm == 3) {
        rows = imax_(1, H / ch);
        cw = W < dpi_px(180) ? W : dpi_px(180);
        cols = imax_(1, W / imax_(1, cw));
    }
    if (out_cw) *out_cw = cw;
    if (out_ch) *out_ch = ch;
    if (out_cols) *out_cols = cols;
    if (out_rows) *out_rows = rows;
}
static void lv_item_pos(lgwin *w, lview *t, int i, int cw, int ch, int cols, int rows, int *rx, int *ry) {
    int vm = lvview(w), hd = lvhead(w, t), k = i - t->top;
    if (vm == 1) { *rx = 0; *ry = hd + k * ch; }
    else if (vm == 3) {
        int col = k >= 0 ? (k / rows) : -((-k + rows - 1) / rows);
        int row = k - col * rows;
        *rx = col * cw; *ry = row * ch;
    } else {
        int row = k >= 0 ? (k / cols) : -((-k + cols - 1) / cols);
        int col = k - row * cols;
        *rx = col * cw; *ry = row * ch;
    }
}
static int lvhit(lgwin *w, lview *t, int x, int y, int *sub) {
    int h = lvhead(w, t); if (sub) *sub = 0;
    if (y < h) return -1;
    int cw, ch, cols, rows; lv_cell_geom(w, t, &cw, &ch, &cols, &rows);
    int vm = lvview(w), i = -1;
    if (vm == 1) {
        i = t->top + (y - h) / ch;
        if (i < 0 || i >= t->n) return -1;
        int X = 0, k = 0; for (; k < t->nc; k++) { if (x < X + t->c[k].w) break; X += t->c[k].w; }
        if (sub) *sub = imin_(k, imax_(0, t->nc - 1));
    } else if (vm == 3) {
        if (x < 0) return -1;
        int col = x / cw, row = (y - h) / ch;
        if (row < 0 || row >= rows) return -1;
        i = t->top + col * rows + row;
    } else {
        if (x < 0) return -1;
        int col = x / cw, row = (y - h) / ch;
        if (col < 0 || col >= cols) return -1;
        i = t->top + row * cols + col;
    }
    return (i >= 0 && i < t->n) ? i : -1;
}
static int lv_div_hit(lview *t, int x) {
    int X = 0, tol = dpi_px(4);
    for (int k = 0; k < t->nc; k++) {
        X += t->c[k].w;
        if (x >= X - tol && x <= X + tol) return k;
    }
    return -1;
}
static void lv_autofit_col(lgwin *w, lview *t, int col) {
    if (!t || col < 0 || col >= t->nc) return;
    gdc *d = lg_dc(0, 0, 0);
    if (!d) return;
    lg_dc_font(d, ui_font());
    int best = dpi_px(24);
    if (t->c[col].s) {
        int32_t sz[2] = {0, 0};
        lg_text_size(d, t->c[col].s, -1, sz);
        best = imax_(best, sz[0] + dpi_px(20));
    }
    int pad = dpi_px(12);
    if (col == 0) {
        if (t->exs & 4) pad += dpi_px(17);
        liml *il = (liml *)(lvrep(w) ? (t->il_small ? t->il_small : t->il_normal) : (t->il_normal ? t->il_normal : t->il_small));
        if (il && (uint64_t)il > 0x10000 && il->cx > 0) pad += dpi_px(il->cx) + dpi_px(2);
    }
    int limit = imin_(t->n, 200);
    for (int r = 0; r < limit; r++) {
        uint16_t tb[512];
        uint16_t *s = lvtext(w, r, col, tb, 512);
        if (s && s[0]) {
            int32_t sz[2] = {0, 0};
            lg_text_size(d, s, -1, sz);
            best = imax_(best, sz[0] + pad);
        }
    }
    lg_dc_free(d);
    int maxw = imax_(dpi_px(600), w->cw);
    t->c[col].w = imax_(dpi_px(24), imin_(best, maxw));
    if (t->nc == 1 && (w->style & 0x4000) && w->cw > 0 && t->c[0].w < w->cw - dpi_px(4))
        t->c[0].w = imax_(dpi_px(24), w->cw - dpi_px(4));
    lg_invalidate(w, 0, 1);
}
static int64_t WINAPI64 lv_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp) {
    lgwin *w = hw;
    lview *t = w->ctl; int i;
    if (!t) { if (m == 0x81) { t = w->ctl = calloc(1, sizeof *t); t->ih = dpi_px(18); t->focus = t->mark = -1; t->drag_col = -1; t->bk = 0xffffff; } else return lg_defp(w, m, wp, lp); }
    int hd = lvhead(w, t);
    switch (m) {
    case 0x82:                                                          /* WM_NCDESTROY */
        for (i = 0; i < t->n; i++) lvitem_free(&t->i[i]);
        for (i = 0; i < t->nc; i++) free(t->c[i].s);
        t->hdr = 0;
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
        if (!lvrep(w)) {
            int cw, ch, cols, rows, rx, ry;
            lv_cell_geom(w, t, &cw, &ch, &cols, &rows);
            lv_item_pos(w, t, (int)wp, cw, ch, cols, rows, &rx, &ry);
            q[0] = rx; q[1] = ry; q[2] = rx + cw; q[3] = ry + ch;
            return 1;
        }
        int sub = m == 0x1038 ? q[1] : 0; int X = 0;
        for (int k = 0; k < sub && k < t->nc; k++) X += t->c[k].w;
        int y = hd + ((int)wp - t->top) * t->ih;
        q[0] = X; q[1] = y;
        q[2] = (sub < t->nc ? X + t->c[sub].w : X);
        q[3] = y + t->ih; return 1; }
    case 0x1012: case 0x1039: {                                         /* LVM_HITTEST */
        int32_t *q = (int32_t *)(uintptr_t)lp; int sub;
        i = lvhit(w, t, q[0], q[1], &sub); q[2] = 0; q[3] = i; if (m == 0x1039) q[4] = sub; return i; }
    case 0x1013: return 1; case 0x1014: lg_invalidate(w, 0, 0); return 1;
    case 0x1027: return t->top;
    case 0x1028: { int cw, ch, cols, rows; lv_cell_geom(w, t, &cw, &ch, &cols, &rows); (void)cw; (void)ch; return rows * cols; }
    case 0x108e:                                                       /* LVM_SETVIEW */
        if (wp > 4) return -1;
        w->style = (w->style & ~3u) | (wp == 4 ? 0u : (uint32_t)(wp & 3));
        t->top = 0; lg_invalidate(w, 0, 1); return 1;
    case 0x108f: return (int64_t)(w->style & 3);                       /* LVM_GETVIEW */
    case 0x102b:                                                       /* LVM_SETITEMSTATE */
        if ((int)wp == -1) for (i = 0; i < t->n; i++) lvchg(w, t, i, (int)l32((void *)(uintptr_t)lp, 12), (int)l32((void *)(uintptr_t)lp, 16));
        else lvchg(w, t, (int)wp, (int)l32((void *)(uintptr_t)lp, 12), (int)l32((void *)(uintptr_t)lp, 16));
        return 1;
    case 0x102c: return wp < (uint64_t)t->n ? t->i[wp].st & (int)lp : 0;
    case 0x101f: {                                                      /* LVM_GETHEADER */
        if (!t->hdr) {
            uint16_t hc[32]; u16_from_a(hc, "SysHeader32", 32);
            t->hdr = create_win(0, hc, u"", 0x40000000u, 0, 0, w->cw, t->ih, w, 0, w->inst, 0, 0);
            if (t->hdr) t->hdr->ctl = w;
        }
        return (int64_t)(uintptr_t)t->hdr; }
    case 0x1011: case 0x1057: {                                          /* LVM_GETSTRINGWIDTHW */
        if (m == 0x1011) { uint16_t b[1024]; u16_from_a(b, (const char *)(uintptr_t)lp, 1024); i = u16_len(b); return (int64_t)i * dpi_px(7); }
        return (int64_t)u16_len((const uint16_t *)(uintptr_t)lp) * dpi_px(7); }
    case 0x101b: case 0x1061: {                                         /* LVM_INSERTCOLUMNW */
        if (t->nc >= 64) return -1;
        const uint8_t *p = (const uint8_t *)(uintptr_t)lp;
        int at = imax_(0, imin_((int)wp, t->nc));
        memmove(t->c + at + 1, t->c + at, sizeof(lvc) * (size_t)(t->nc - at));
        lvc *c = &t->c[at]; memset(c, 0, sizeof *c);
        int mk = (int)l32(p, 0);
        c->w = (mk & 2) ? (int)l32(p, 8) : dpi_px(100);
        if (c->w < 0) c->w = imax_(dpi_px(100), w->cw - dpi_px(4));
        if (mk & 1) { c->fmt = (int)l32(p, 4); c->hdf = (uint32_t)(c->fmt & 3); }
        if ((mk & 4) && l64(p, 16)) { if (m == 0x1061) c->s = u16dup((const uint16_t *)(uintptr_t)l64(p, 16)); else { uint16_t b[512]; u16_from_a(b, (const char *)(uintptr_t)l64(p, 16), 512); c->s = u16dup(b); } }
        t->nc++; lg_invalidate(w, 0, 1); return at; }
    case 0x101a: case 0x1060: {                                         /* LVM_SETCOLUMNW */
        if (wp >= (uint64_t)t->nc) return 0;
        const uint8_t *p = (const uint8_t *)(uintptr_t)lp; lvc *c = &t->c[wp]; int mk = (int)l32(p, 0);
        if (mk & 2) c->w = (int)l32(p, 8);
        if (mk & 1) { c->fmt = (int)l32(p, 4); c->hdf = (c->hdf & ~3u) | (uint32_t)(c->fmt & 3); }
        if ((mk & 4) && l64(p, 16)) {
            free(c->s);
            if (m == 0x1060) c->s = u16dup((const uint16_t *)(uintptr_t)l64(p, 16));
            else { uint16_t b[512]; u16_from_a(b, (const char *)(uintptr_t)l64(p, 16), 512); c->s = u16dup(b); }
        }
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
    case 0x101e:
        if (wp < (uint64_t)t->nc) {
            int v = (int)(int16_t)lp;
            if (v == -1 || v == -2) {
                lv_autofit_col(w, t, (int)wp);
                if (v == -2 && (int)wp == t->nc - 1 && w->cw > 0) {
                    int px = 0; for (int k = 0; k < (int)wp; k++) px += t->c[k].w;
                    if (t->c[wp].w < w->cw - px - dpi_px(4))
                        t->c[wp].w = imax_(dpi_px(24), w->cw - px - dpi_px(4));
                }
            } else {
                t->c[wp].w = v < 0 ? dpi_px(100) : v;
                lg_invalidate(w, 0, 1);
            }
        }
        return 1;
    case 0x100: {                                                      /* WM_KEYDOWN */
        int cw, ch, cols, rows; lv_cell_geom(w, t, &cw, &ch, &cols, &rows);
        (void)cw; (void)ch;
        int vm = lvview(w), page = rows * cols; i = t->focus;
        /* The parent hears about every key first (LVN_KEYDOWN), and VK_RETURN is the "activate"
         * key for a list view: NM_RETURN and LVN_ITEMACTIVATE (-114) open folders/archives. */
        uint8_t kb[32] = {0}; *(uint16_t *)(kb + 24) = (uint16_t)wp;   /* NMLVKEYDOWN: hdr, wVKey, flags */
        lvntf(w, -155, kb);                                         /* LVN_KEYDOWN */
        if (wp == 0x0d) {
            uint8_t rb[24] = {0}; lvntf(w, -4, rb);                 /* NM_RETURN */
            if (t->focus >= 0 && t->focus < t->n) {
                uint8_t ab[72] = {0}; *(int *)(ab + 24) = t->focus; *(int64_t *)(ab + 56) = t->i[t->focus].lp;
                lvntf(w, -114, ab);                                 /* LVN_ITEMACTIVATE */
            }
            return 0;
        }
        if (wp == 0x20 && (t->exs & 4) && t->focus >= 0 && t->focus < t->n) {
            int next = ((t->i[t->focus].st >> 12) & 15) == 2 ? 0x1000 : 0x2000;
            lvchg(w, t, t->focus, next, 0xf000);
            return 0;
        }
        if (vm == 1) {
            if (wp == 0x26) i--; else if (wp == 0x28) i++; else if (wp == 0x21) i -= page; else if (wp == 0x22) i += page;
            else if (wp == 0x24) i = 0; else if (wp == 0x23) i = t->n - 1; else return 0;
        } else if (vm == 3) {
            if (wp == 0x26) i--; else if (wp == 0x28) i++; else if (wp == 0x25) i -= rows; else if (wp == 0x27) i += rows;
            else if (wp == 0x21) i -= page; else if (wp == 0x22) i += page;
            else if (wp == 0x24) i = 0; else if (wp == 0x23) i = t->n - 1; else return 0;
        } else {
            if (wp == 0x25) i--; else if (wp == 0x27) i++; else if (wp == 0x26) i -= cols; else if (wp == 0x28) i += cols;
            else if (wp == 0x21) i -= page; else if (wp == 0x22) i += page;
            else if (wp == 0x24) i = 0; else if (wp == 0x23) i = t->n - 1; else return 0;
        }
        i = imax_(0, imin_(i, t->n - 1));
        if (t->n) {
            lvone(w, t, i);
            int step = (vm == 3) ? rows : cols;
            if (i < t->top) t->top = (i / step) * step;
            if (i >= t->top + page) t->top = ((i - page + step) / step) * step;
            lg_invalidate(w, 0, 0);
        }
        return 0; }
    case 0x20a: {                                                      /* WM_MOUSEWHEEL */
        int delta = (int16_t)(wp >> 16);
        int cw, ch, cols, rows; lv_cell_geom(w, t, &cw, &ch, &cols, &rows);
        (void)cw; (void)ch;
        int vm = lvview(w), page = rows * cols;
        int step = (vm == 1) ? 3 : (vm == 3) ? rows : cols;
        int maxtop = imax_(0, t->n - page);
        t->top = imax_(0, imin_(maxtop, t->top + (delta > 0 ? -step : step)));
        lg_invalidate(w, 0, 0);
        return 0; }
    case 0x0020: {                                                     /* WM_SETCURSOR */
        int32_t pt[2] = { g_lp_mx, g_lp_my };
        w_user32_ScreenToClient(w, pt);
        if (t->drag_col >= 0 || (hd && pt[1] >= 0 && pt[1] < hd && lv_div_hit(t, pt[0]) >= 0)) {
            w_user32_SetCursor((void *)32644);                         /* IDC_SIZEWE */
            return 1;
        }
        return lg_defp(w, m, wp, lp); }
    case 0x200: {                                                      /* WM_MOUSEMOVE */
        if (t->drag_col >= 0 && t->drag_col < t->nc) {
            int x = (int16_t)lp;
            int nw = imax_(20, t->drag_w0 + (x - t->drag_x0));
            if (nw != t->c[t->drag_col].w) { t->c[t->drag_col].w = nw; lg_invalidate(w, 0, 1); }
            w_user32_SetCursor((void *)32644);
            return 0;
        }
        return lg_defp(w, m, wp, lp); }
    case 0x202:                                                        /* WM_LBUTTONUP */
        if (t->drag_col >= 0) {
            t->drag_col = -1;
            if (lg_capture_get() == w) lg_capture_release(w);
            lg_send(w, 0x0020, (uint64_t)(uintptr_t)w, (int64_t)(1u | (0x0200u << 16)));
            return 0;
        }
        return lg_defp(w, m, wp, lp);
    case 0x215:                                                        /* WM_CAPTURECHANGED */
        t->drag_col = -1;
        return 0;
    case 0x201: case 0x203: case 0x204: {                               /* clicks */
        int sub, x = (int16_t)lp, y = (int16_t)(lp >> 16);
        i = lvhit(w, t, x, y, &sub);
        /* a click on the header row is the header's, not an item's: y < hd is above the first
         * row, and lvhit answers -1 there. The program gets LVN_COLUMNCLICK with the column the
         * x falls in, which is how a header sorts a list. */
        if (i < 0 && y < hd && t->nc) {
            int div = (m == 0x201 || m == 0x203) ? lv_div_hit(t, x) : -1;
            if (div >= 0) {
                if (m == 0x203) { lv_autofit_col(w, t, div); return 0; }
                t->drag_col = div; t->drag_x0 = x; t->drag_w0 = t->c[div].w;
                lg_capture_set(w);
                return 0;
            }
            if ((m == 0x201 || m == 0x203) && !(w->style & 0x8000)) {
                int X = 0, col = t->nc - 1;
                for (int k = 0; k < t->nc; k++) { if (x < X + t->c[k].w) { col = k; break; } X += t->c[k].w; }
                uint8_t hb[72] = {0}; *(int *)(hb + 24) = -1; *(int *)(hb + 28) = col; *(int *)(hb + 44) = x; *(int *)(hb + 48) = y;
                lvntf(w, -108, hb);                                 /* LVN_COLUMNCLICK */
            }
            return 0;
        }
        if (i < 0) { for (int k = 0; k < t->n; k++) lvchg(w, t, k, 0, 2); }
        else if (m != 0x204 || !(t->i[i].st & 2)) lvone(w, t, i);
        else { t->focus = i; t->mark = i; lg_invalidate(w, 0, 0); }
        if (m == 0x201 && i >= 0 && (t->exs & 4) && x >= 4 && x < 20) {
            int next = ((t->i[i].st >> 12) & 15) == 2 ? 0x1000 : 0x2000;
            lvchg(w, t, i, next, 0xf000);
        }
        uint8_t b[72] = {0}; *(int *)(b + 24) = i; *(int *)(b + 28) = sub; *(int *)(b + 44) = x; *(int *)(b + 48) = y;
        /* NMITEMACTIVATE.lParam (offset 56 on 64-bit: NMHDR is 24, then the ints, POINT ptAction at
         * 44, and lParam 8-aligned at 56) is the item's own lParam - it is how a program that keeps
         * its data behind the rows knows which one was clicked. */
        if (i >= 0 && i < t->n) *(int64_t *)(b + 56) = t->i[i].lp;
        lvntf(w, m == 0x201 ? -2 : m == 0x203 ? -3 : -5, b);
        if (m == 0x203 && i >= 0 && i < t->n) lvntf(w, -114, b);    /* LVN_ITEMACTIVATE */
        return 0; }
    case 0x205: {                                                      /* WM_RBUTTONUP */
        int x = (int16_t)lp, y = (int16_t)(lp >> 16);
        int32_t pt[2] = { x, y };
        w_user32_ClientToScreen(w, pt);
        lgwin *src = (hd && y >= 0 && y < hd && t->hdr) ? t->hdr : w;
        int64_t slp = (int64_t)((uint32_t)(uint16_t)pt[0] | ((uint32_t)(uint16_t)pt[1] << 16));
        lg_send(src, 0x007b, (uint64_t)(uintptr_t)src, slp);           /* WM_CONTEXTMENU */
        return 0; }
    case 0xf: {                                                        /* WM_PAINT */
        uint8_t ps[72]; gdc *d = w_user32_BeginPaint(w, ps);
        if (!d) return 0;
        lg_dc_font(d, ui_font());   /* nothing selected a font: gdi draws no text without one */
        int32_t cr[4]; w_user32_GetClientRect(w, cr); int W = cr[2], H = cr[3];
        int om = lg_look_omarchy();
        uint32_t lvwin = om ? lg_syscolor_rgb(5) : t->bk;
        uint32_t lvtxt = om ? lg_syscolor_rgb(8) : t->fg;
        uint32_t lvface = om ? lg_syscolor_rgb(15) : 0xf0f0f0;
        uint32_t lvedge = om ? lg_syscolor_rgb(6) : 0xc0c0c0;
        uint32_t lvhi = om ? lg_syscolor_rgb(13) : 0x0078d7;
        uint32_t lvhit = om ? lg_syscolor_rgb(14) : 0xffffff;
        int lvpad = dpi_px(lg_pad_ui());
        lg_fill_rect(d, 0, 0, W, H, lvwin);
        if (hd) {
            lg_fill_rect(d, 0, 0, W, hd, lvface);
            lg_fill_rect(d, 0, hd - 1, W, 1, lvedge);
            lg_text_colors(d, om ? lvtxt : 0x202020, lvface);
            int X = 0;
            for (int k = 0; k < t->nc; k++) {
                int cw = t->c[k].w;
                int sort = (t->c[k].hdf & 0x0400) ? 1 : (t->c[k].hdf & 0x0200) ? -1 : 0;
                int aw = sort ? dpi_px(12) : 0;
                if (t->c[k].s) lv_draw_text(d, t->c[k].s, X + lvpad, 2, X + cw - dpi_px(4) - aw, hd - 1, t->c[k].fmt & 3);
                if (sort && cw >= dpi_px(14)) {
                    int ax = X + cw - dpi_px(9), ay = hd / 2, sh_ = imax_(3, dpi_px(4));
                    for (int r = 0; r < sh_; r++) {
                        int hw_ = sort > 0 ? r : (sh_ - 1 - r);
                        lg_fill_rect(d, ax - hw_, ay - sh_ / 2 + r, 1 + 2 * hw_, 1, om ? lvtxt : 0x404040);
                    }
                }
                X += cw; lg_fill_rect(d, X - 1, 0, 1, hd, lvedge);
            }
        }
        int vm = lvview(w);
        if (vm != 1) {
            int cw, ch, cols, rows;
            lv_cell_geom(w, t, &cw, &ch, &cols, &rows);
            void *il = (vm == 0) ? (t->il_normal ? t->il_normal : t->il_small)
                                 : (t->il_small ? t->il_small : t->il_normal);
            liml *iml = (liml *)il;
            int iw = (iml && (uint64_t)iml > 0x10000 && iml->cx > 0) ? dpi_px(iml->cx) : dpi_px(vm == 0 ? 32 : 16);
            int ih = (iml && (uint64_t)iml > 0x10000 && iml->cy > 0) ? dpi_px(iml->cy) : dpi_px(vm == 0 ? 32 : 16);
            for (i = t->top; i < t->n; i++) {
                int x, y; lv_item_pos(w, t, i, cw, ch, cols, rows, &x, &y);
                if (vm != 3 && y >= H) break;
                if (vm == 3 && x >= W) break;
                int on = t->i[i].st & 2, img = lvimg(w, i);
                uint16_t tb[512]; uint16_t *s = lvtext(w, i, 0, tb, 512);
                if (vm == 0) {
                    int ix = x + imax_(0, (cw - iw) / 2), iy = y + dpi_px(4);
                    if (on) {
                        lg_fill_rect(d, ix - 2, iy - 2, iw + 4, 1, 0x0078d7);
                        lg_fill_rect(d, ix - 2, iy + ih + 1, iw + 4, 1, 0x0078d7);
                        lg_fill_rect(d, ix - 2, iy - 2, 1, ih + 4, 0x0078d7);
                        lg_fill_rect(d, ix + iw + 1, iy - 2, 1, ih + 4, 0x0078d7);
                    }
                    if (il && (uint64_t)il > 0x10000 && img >= 0) lvdrawimg(w, d, il, img, ix, iy);
                    int ly = iy + ih + dpi_px(2), lh = ch - ih - dpi_px(8);
                    if (on) { lg_fill_rect(d, x + 2, ly, cw - 4, lh, 0x0078d7); lg_text_colors(d, 0xffffff, 0x0078d7); }
                    else lg_text_colors(d, t->fg, t->bk);
                    if (s) lv_draw_text(d, s, x + dpi_px(4), ly + 1, x + cw - dpi_px(4), ly + lh, 2);
                } else {
                    if (on) { lg_fill_rect(d, x + 1, y + 1, cw - 2, ch - 2, 0x0078d7); lg_text_colors(d, 0xffffff, 0x0078d7); }
                    else lg_text_colors(d, t->fg, t->bk);
                    int tx = x + dpi_px(4);
                    if (t->exs & 4) {
                        int cs = dpi_px(13), cy = y + (ch - cs) / 2, ins = imax_(2, dpi_px(3));
                        lg_fill_rect(d, tx, cy, cs, cs, 0xffffff);
                        lg_fill_rect(d, tx, cy, cs, 1, 0x808080); lg_fill_rect(d, tx, cy + cs - 1, cs, 1, 0x808080);
                        lg_fill_rect(d, tx, cy, 1, cs, 0x808080); lg_fill_rect(d, tx + cs - 1, cy, 1, cs, 0x808080);
                        if (((t->i[i].st >> 12) & 15) == 2) lg_fill_rect(d, tx + ins, cy + ins, cs - 2 * ins, cs - 2 * ins, 0x0078d7);
                        tx += cs + dpi_px(4);
                    }
                    if (il && (uint64_t)il > 0x10000 && img >= 0 && tx < x + cw - dpi_px(4))
                        tx += lvicon(w, d, il, img, tx, y + imax_(1, (ch - ih) / 2));
                    if (s) lv_draw_text(d, s, tx, y + 1, x + cw - dpi_px(4), y + ch - 1, 0);
                }
            }
        } else {
            int nc = t->nc > 0 ? t->nc : 1;
            for (i = t->top; i < t->n; i++) {
                int y = hd + (i - t->top) * t->ih; if (y >= H) break;
                int on = t->i[i].st & 2;
                if (on) { lg_fill_rect(d, 0, y, W, t->ih, lvhi); lg_text_colors(d, lvhit, lvhi); }
                else lg_text_colors(d, lvtxt, lvwin);
                int X = 0, img = lvimg(w, i);
                for (int k = 0; k < nc; k++) {
                    int cw = (k < t->nc) ? t->c[k].w : W;
                    uint16_t tb[512];
                    uint16_t *s = lvtext(w, i, k, tb, 512);
                    if (s && getenv("DAISY_LVDUMP")) { char a[256]; u16_to_a(a, s, 256);
                        fprintf(stderr, "u32: lv %p row %d col %d img %d '%s'\n", (void *)w, i, k, img, a); }
                    int x = X + lvpad;
                    if (k == 0 && (t->exs & 4)) {
                        int cs = dpi_px(13), cy = y + (t->ih - cs) / 2, ins = imax_(2, dpi_px(3));
                        lg_fill_rect(d, x, cy, cs, cs, lvwin);
                        lg_fill_rect(d, x, cy, cs, 1, lvedge); lg_fill_rect(d, x, cy + cs - 1, cs, 1, lvedge);
                        lg_fill_rect(d, x, cy, 1, cs, lvedge); lg_fill_rect(d, x + cs - 1, cy, 1, cs, lvedge);
                        if (((t->i[i].st >> 12) & 15) == 2) lg_fill_rect(d, x + ins, cy + ins, cs - 2 * ins, cs - 2 * ins, lvhi);
                        x += cs + dpi_px(4);
                    }
                    void *il = k ? 0 : (t->il_small ? t->il_small : t->il_normal);
                    if (il && (uint64_t)il > 0x10000 && img >= 0 && x < X + cw - 2) x += lvicon(w, d, il, img, x, y + 1);
                    if (s) lv_draw_text(d, s, x, y + 1, X + cw - dpi_px(4), y + t->ih - 1, (k < t->nc) ? (t->c[k].fmt & 3) : 0);
                    X += cw;
                }
                if (!om) lg_fill_rect(d, 0, y + t->ih - 1, W, 1, 0xe8e8e8);
            }
        }
        if (w->style & 0x00800000u) {
            lg_fill_rect(d, 0, 0, W, 1, 0xa0a0a0); lg_fill_rect(d, 0, H - 1, W, 1, 0xa0a0a0);
            lg_fill_rect(d, 0, 0, 1, H, 0xa0a0a0); lg_fill_rect(d, W - 1, 0, 1, H, 0xa0a0a0);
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
typedef struct { uint16_t **it; int64_t *data; int n, cap, cur, drop, drop_h, shown_drop, hot, top, ed_a, ed_b; uint16_t *text; } cmb_st;
typedef struct { uint16_t *t; int cap, a, b, scroll; } edt_st;

static int u16starts(const uint16_t *s, const uint16_t *pre) {
    for (int i = 0; pre[i]; i++) if (!s[i] || (s[i] | 32) != (pre[i] | 32)) return 0;
    return 1;
}

static int combo_editable(lgwin *w) { return w && ((w->style & 3) != 3); }

static void combo_ensure_text(cmb_st *c) {
    if (c->cur >= 0 && c->cur < c->n && c->it[c->cur]) {
        free(c->text);
        c->text = u16dup(c->it[c->cur]);
        c->cur = -1;
    } else if (!c->text) {
        c->text = u16dup(u"");
    }
    int k = u16_len(c->text);
    if (c->ed_a < 0) c->ed_a = 0;
    if (c->ed_b < 0) c->ed_b = 0;
    if (c->ed_a > k) c->ed_a = k;
    if (c->ed_b > k) c->ed_b = k;
}

static void combo_replace_sel(lgwin *w, cmb_st *c, const uint16_t *ins, int ins_len) {
    combo_ensure_text(c);
    int k = u16_len(c->text);
    int a = imin_(c->ed_a, c->ed_b), b = imax_(c->ed_a, c->ed_b);
    if (a < 0) a = 0;
    if (b > k) b = k;
    int nk = k - (b - a) + ins_len;
    uint16_t *nt = calloc((size_t)(nk + 1), 2);
    if (!nt) return;
    if (a > 0) memcpy(nt, c->text, (size_t)a * 2);
    if (ins_len > 0 && ins) memcpy(nt + a, ins, (size_t)ins_len * 2);
    if (k > b) memcpy(nt + a + ins_len, c->text + b, (size_t)(k - b) * 2);
    nt[nk] = 0;
    free(c->text);
    c->text = nt;
    c->cur = -1;
    c->ed_a = c->ed_b = a + ins_len;
    lg_invalidate(w, 0, 1);
    if (w->parent) lg_send(w->parent, 0x111, (5ULL << 16) | (uint16_t)w_user32_GetDlgCtrlID(w), (int64_t)(uintptr_t)w);
}

static int caret_hit_x(const uint16_t *s, int x0, int px) {
    if (!s || !s[0] || px <= x0) return 0;
    int k = u16_len(s), best = 0, prev_x = x0;
    gdc *d = lg_dc(0, 0, 0);
    if (!d) return k;
    lg_dc_font(d, ui_font());
    for (int i = 1; i <= k; i++) {
        int32_t sz[2] = {0, 0};
        lg_text_size(d, s, i, sz);
        int cx = x0 + sz[0];
        if (px < (prev_x + cx) / 2) { best = i - 1; lg_dc_free(d); return best; }
        prev_x = cx;
        best = i;
    }
    lg_dc_free(d);
    return best;
}

static void combo_set_drop(lgwin *w, cmb_st *c, int open) {
    if (open) {
        if (c->shown_drop) return;
        if (w->parent) lg_send(w->parent, 0x111, ((uint64_t)7 << 16) | (uint16_t)w_user32_GetDlgCtrlID(w), (int64_t)(uintptr_t)w);
        if (!lg_win(w)) return;
        c = w->ctl;
        if (!c || c->n <= 0 || c->shown_drop) return;
        c->shown_drop = 1;
        if (w->parent && w->parent->kids && w->parent->kids != w) {
            lgwin **pp = &w->parent->kids;
            while (*pp && *pp != w) pp = &(*pp)->next;
            if (*pp == w) { *pp = w->next; w->next = w->parent->kids; w->parent->kids = w; }
        }
        int maxr = c->drop > 0 ? c->drop : 12;
        int rows = imin_(c->n, maxr);
        int dh = CB_ITEM_H + rows * CB_ITEM_H + 2;
        if (w->parent && w->parent->ch > CB_ITEM_H * 2 + 2 && w->y + dh > w->parent->ch)
            dh = imax_(CB_ITEM_H * 2 + 2, w->parent->ch - w->y);
        rows = imin_(c->n, imax_(1, (dh - CB_ITEM_H - 2) / CB_ITEM_H));
        c->hot = c->cur;
        if (c->cur >= 0 && c->cur < c->n) {
            if (c->cur < c->top) c->top = c->cur;
            if (c->cur >= c->top + rows) c->top = c->cur - rows + 1;
        }
        int maxtop = imax_(0, c->n - rows);
        if (c->top < 0) c->top = 0;
        if (c->top > maxtop) c->top = maxtop;
        /* SetWindowPos clamps ComboBox height to CB_CLOSED_H unless g_cb_drop is non-zero. */
        g_cb_drop = 1;
        w_user32_SetWindowPos(w, 0, w->x, w->y, w->cw, dh, 0x16);
        g_cb_drop = 0;
        lg_focus_set(w);
        if (w->parent) lg_invalidate(w->parent, 0, 1);
    } else {
        if (!c->shown_drop) return;
        c->shown_drop = 0;
        c->hot = -1;
        w_user32_SetWindowPos(w, 0, w->x, w->y, w->cw, CB_CLOSED_H, 0x16);
        if (w->parent) lg_invalidate(w->parent, 0, 1);
        if (w->parent) lg_send(w->parent, 0x111, ((uint64_t)8 << 16) | (uint16_t)w_user32_GetDlgCtrlID(w), (int64_t)(uintptr_t)w);
    }
    if (lg_win(w)) lg_invalidate(w, 0, 1);
}

static int64_t WINAPI64 combo_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp) {
    lgwin *w = hw;
    cmb_st *c = w->ctl;
    if (!c) {
        if (m == 0x81) {                                              /* WM_CREATE */
            c = w->ctl = calloc(1, sizeof *c);
            c->cur = -1; c->hot = -1; c->cap = 8; c->it = calloc((size_t)c->cap, sizeof(void *)); c->data = calloc((size_t)c->cap, sizeof(int64_t));
            /* The window text a combo is created with is its initial edit content. */
            if (w->title[0]) { c->text = u16dup(w->title); c->ed_a = c->ed_b = u16_len(c->text); }
            return 1;
        }
        return lg_defp(w, m, wp, lp);
    }
    switch (m) {
    case 0x82:                                                        /* WM_NCDESTROY */
        for (int i = 0; i < c->n; i++) free(c->it[i]);
        free(c->it); free(c->data); free(c->text); free(c); return 0;
    case 0x14: return 1;                                               /* WM_ERASEBKGND */
    /* A combo box is not as tall as you ask it to be: cy is the height of the DROPPED list, and
     * the window itself stays one item high. Without this a ComboBoxEx32 in a rebar band grew to
     * the band's whole height (740x520), the rebar then reported that as RB_GETBARHEIGHT, and
     * 7zFM sized its file panel from it - the list view was squeezed to 768x1. */
    case 0x46: {                                                      /* WM_WINDOWPOSCHANGING */
        uint8_t *wpos = (uint8_t *)(uintptr_t)lp;                      /* WINDOWPOS: hwnd, after, x, y, cx, cy, flags */
        int32_t req = *(int32_t *)(wpos + 28);                          /* cy as asked */
        if (req > 0) c->drop_h = req;
        if (!c->shown_drop) *(int32_t *)(wpos + 28) = CB_CLOSED_H;      /* keep closed height unless dropdown is open */
        return 0; }
    case 0x0007:                                                       /* WM_SETFOCUS */
        if (combo_editable(w)) {
            const uint16_t *s = c->cur >= 0 && c->cur < c->n ? c->it[c->cur] : c->text;
            int k = u16_len(s);
            if (k > 0) { c->ed_a = 0; c->ed_b = k; }
            lg_invalidate(w, 0, 0);
        }
        return 0;
    case 0x8:                                                          /* WM_KILLFOCUS */
        combo_set_drop(w, c, 0);
        lg_invalidate(w, 0, 0);
        return 0;
    case 0xc:                                                          /* WM_SETTEXT */
        /* setting the text replaces what the combo shows, so the selection no longer stands:
         * WM_GETTEXT answers with the selected item first, and would ignore this otherwise */
        free(c->text); c->text = u16dup((const uint16_t *)(uintptr_t)lp);
        c->cur = -1;
        c->ed_a = c->ed_b = u16_len(c->text);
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
        if (c->n == c->cap) { c->cap = c->cap * 2 + 8; c->it = realloc(c->it, sizeof(void *) * (size_t)c->cap); c->data = realloc(c->data, sizeof(int64_t) * (size_t)c->cap); }
        c->it[c->n] = u16dup((const uint16_t *)(uintptr_t)lp);
        c->data[c->n] = 0;
        lg_invalidate(w, 0, 1);
        return c->n++;
    }
    case 0x144: {                                                      /* CB_DELETESTRING */
        int i = (int)wp;
        if (i < 0 || i >= c->n) return -1;
        free(c->it[i]);
        memmove(c->it + i, c->it + i + 1, sizeof(void *) * (size_t)(c->n - i - 1));
        memmove(c->data + i, c->data + i + 1, sizeof(int64_t) * (size_t)(c->n - i - 1));
        c->n--;
        if (c->cur == i) c->cur = -1; else if (c->cur > i) c->cur--;
        lg_invalidate(w, 0, 1);
        return c->n;
    }
    case 0x146: case 0x14b:                                            /* CB_RESETCONTENT, e13 CB_SETCURSEL */
        if (m == 0x146) {
            for (int i = 0; i < c->n; i++) free(c->it[i]);
            c->n = 0; c->cur = -1;
        } else c->cur = (int)wp >= 0 && (int)wp < c->n ? (int)wp : -1;
        lg_invalidate(w, 0, 1);
        return m == 0x14b && c->cur >= 0 ? c->cur : 0;
    case 0x14e:                                                        /* Win32 CB_SETCURSEL */
        c->cur = ((int)wp >= 0 && (int)wp < c->n) ? (int)wp : -1;
        lg_invalidate(w, 0, 1);
        return c->cur;
    case 0x147: return c->cur;                                         /* CB_GETCURSEL */
    case 0x148: {                                                      /* CB_GETCOUNT (!lp) / CB_GETLBTEXT */
        if (!lp) return c->n;
        int i = (int)wp;
        if (i < 0 || i >= c->n) return -1;
        int k = u16_len(c->it[i]);
        memcpy((void *)(uintptr_t)lp, c->it[i], (size_t)(k + 1) * 2);
        return k; }
    case 0x149: {                                                     /* CB_GETLBTEXT / CB_GETLBTEXTLEN */
        int i = (int)wp;
        if (i < 0 || i >= c->n || !lp) return 0;
        int k = u16_len(c->it[i]);
        memcpy((void *)(uintptr_t)lp, c->it[i], (size_t)(k + 1) * 2);
        return k;
    }
    case 0x14a: return wp < (uint64_t)c->n ? u16_len(c->it[wp]) : 0;    /* CB_GETLBTEXTLEN */
    case 0x150: return wp < (uint64_t)c->n ? c->data[wp] : -1;         /* CB_GETITEMDATA */
    case 0x151: if (wp < (uint64_t)c->n) { c->data[wp] = lp; return 0; } return -1; /* CB_SETITEMDATA */
    case 0x156: return c->shown_drop;                                  /* CB_GETDROPPEDSTATE */
    case 0x157: combo_set_drop(w, c, wp != 0); return 0;               /* CB_SHOWDROPDOWN */
    case 0x14f:                                                        /* CB_SHOWDROPDOWN (Win32) / dropped state */
        if (wp == 0 || wp == 1) { combo_set_drop(w, c, (int)wp); return 1; }
        return c->shown_drop ? 1 : 0;
    case 0x168: return 0;                                              /* CB_GETDROPPEDWIDTH */
    case 0x169: return (int64_t)wp;                                    /* CB_SETDROPPEDWIDTH */
    case 0x15f: return c->drop;                                        /* CB_GETMINVISIBLE */
    case 0x160: c->drop = (int)wp; return 1;                           /* CB_SETMINVISIBLE */
    case 0x158: return 0;                                              /* CB_SETITEMHEIGHT */
    case 0x159: return CB_ITEM_H;                                      /* CB_GETITEMHEIGHT */
    case 0x170: case 0x171: return 0;                                  /* CB_SET/GETEXTENDEDUI */
    case 0x140: {                                                      /* CB_GETEDITSEL */
        const uint16_t *s = c->cur >= 0 && c->cur < c->n ? c->it[c->cur] : c->text;
        int k = u16_len(s), a = imin_(c->ed_a, k), b = imin_(c->ed_b, k);
        if (a > b) { int t_ = a; a = b; b = t_; }
        if (wp) *(uint32_t *)(uintptr_t)wp = (uint32_t)a;
        if (lp) *(uint32_t *)(uintptr_t)lp = (uint32_t)b;
        return (int64_t)((uint32_t)(a & 0xffff) | ((uint32_t)b << 16)); }
    case 0x142: {                                                      /* CB_SETEDITSEL */
        const uint16_t *s = c->cur >= 0 && c->cur < c->n ? c->it[c->cur] : c->text;
        int k = u16_len(s), a = (int16_t)lp, b = (int16_t)(lp >> 16);
        if (a < 0) { c->ed_a = c->ed_b = k; }
        else { c->ed_a = imin_(a, k); c->ed_b = (b < 0 || b > k) ? k : b; }
        lg_invalidate(w, 0, 0);
        return 1; }
    case 0x152: return 0;                                              /* CB_GETEDITCONTROL: no separate edit */
    case 0x153: return -1;                                             /* CB_GETCOMBOBOXINFO: nothing to report */
    case 0x0020: {                                                     /* WM_SETCURSOR */
        if (combo_editable(w) && !c->shown_drop) {
            int32_t pt[2] = { g_lp_mx, g_lp_my };
            w_user32_ScreenToClient(w, pt);
            if (pt[0] >= 0 && pt[0] < w->cw - dpi_px(18)) {
                w_user32_SetCursor((void *)32513);                     /* IDC_IBEAM */
                return 1;
            }
        }
        return lg_defp(w, m, wp, lp); }
    case 0x200:                                                        /* WM_MOUSEMOVE */
        if (c->shown_drop) {
            int y = (int16_t)(lp >> 16);
            int nh = -1;
            if (y >= CB_ITEM_H) {
                int idx = c->top + (y - CB_ITEM_H) / CB_ITEM_H;
                if (idx >= 0 && idx < c->n) nh = idx;
            }
            if (nh != c->hot) { c->hot = nh; lg_invalidate(w, 0, 0); }
        }
        return lg_defp(w, m, wp, lp);
    case 0x20a:                                                        /* WM_MOUSEWHEEL */
        if (c->shown_drop) {
            int rows = imin_(c->n, imax_(1, (w->ch - CB_ITEM_H - 2) / CB_ITEM_H));
            int maxtop = imax_(0, c->n - rows);
            int delta = (int16_t)(wp >> 16);
            int nt = imax_(0, imin_(maxtop, c->top + (delta > 0 ? -3 : 3)));
            if (nt != c->top) { c->top = nt; lg_invalidate(w, 0, 1); }
            return 0;
        }
        return lg_defp(w, m, wp, lp);
    case 0x201: case 0x203: {                                          /* WM_LBUTTONDOWN/DBLCLK */
        int x = (int16_t)lp, y = (int16_t)(lp >> 16);
        int bw = dpi_px(18);
        if (combo_editable(w) && !c->shown_drop && x < w->cw - bw) {
            lg_focus_set(w);
            combo_ensure_text(c);
            int k = u16_len(c->text);
            if (m == 0x203) { c->ed_a = 0; c->ed_b = k; }
            else { c->ed_a = c->ed_b = caret_hit_x(c->text, dpi_px(4), x); }
            lg_invalidate(w, 0, 0);
            return 0;
        }
        if (!c->shown_drop) {
            combo_set_drop(w, c, 1);
        } else if (y < CB_ITEM_H) {
            combo_set_drop(w, c, 0);
        } else {
            int i = c->top + (y - CB_ITEM_H) / CB_ITEM_H;
            if (i >= 0 && i < c->n) {
                c->cur = i;
                combo_set_drop(w, c, 0);
                c->ed_a = 0; c->ed_b = u16_len(c->it[i]);
                if (w->parent) lg_send(w->parent, 0x111, ((uint64_t)1 << 16) | (uint16_t)w_user32_GetDlgCtrlID(w), (int64_t)(uintptr_t)w);
            } else {
                combo_set_drop(w, c, 0);
            }
        }
        return 0; }
    case 0x100: {                                                     /* WM_KEYDOWN */
        int k = (int)wp, n = c->n;
        if (combo_editable(w) && !c->shown_drop) {
            combo_ensure_text(c);
            int len = u16_len(c->text);
            if (k == 8) {                                              /* VK_BACK */
                if (c->ed_a != c->ed_b) combo_replace_sel(w, c, 0, 0);
                else if (c->ed_a > 0) { c->ed_a--; combo_replace_sel(w, c, 0, 0); }
                return 0;
            }
            if (k == 0x2e) {                                           /* VK_DELETE */
                if (c->ed_a != c->ed_b) combo_replace_sel(w, c, 0, 0);
                else if (c->ed_a < len) { c->ed_b = c->ed_a + 1; combo_replace_sel(w, c, 0, 0); }
                return 0;
            }
            if (k == 0x25) { c->ed_a = c->ed_b = (c->ed_a != c->ed_b) ? imin_(c->ed_a, c->ed_b) : imax_(0, c->ed_a - 1); lg_invalidate(w, 0, 0); return 0; }
            if (k == 0x27) { c->ed_a = c->ed_b = (c->ed_a != c->ed_b) ? imax_(c->ed_a, c->ed_b) : imin_(len, c->ed_b + 1); lg_invalidate(w, 0, 0); return 0; }
            if (k == 0x24) { c->ed_a = c->ed_b = 0; lg_invalidate(w, 0, 0); return 0; }   /* VK_HOME */
            if (k == 0x23) { c->ed_a = c->ed_b = len; lg_invalidate(w, 0, 0); return 0; } /* VK_END */
            if (g_lp_down[0x11] && k == 'A') { c->ed_a = 0; c->ed_b = len; lg_invalidate(w, 0, 0); return 0; }
            if (g_lp_down[0x11] && k == 'V') {
                void *ch = w_user32_GetClipboardData(13);
                const uint16_t *cp = ch ? cb_lock(ch) : 0;
                if (cp) combo_replace_sel(w, c, cp, u16_len(cp));
                return 0;
            }
        }
        if ((k == 0x28 || k == 0x26) && n) {
            c->cur = (k == 0x28) ? ((c->cur + 1) % n) : (c->cur <= 0 ? n - 1 : c->cur - 1);
            c->hot = c->cur;
            if (c->shown_drop) {
                int rows = imin_(c->n, imax_(1, (w->ch - CB_ITEM_H - 2) / CB_ITEM_H));
                if (c->cur < c->top) c->top = c->cur;
                if (c->cur >= c->top + rows) c->top = c->cur - rows + 1;
            }
            lg_invalidate(w, 0, 1);
            if (w->parent) lg_send(w->parent, 0x111, ((uint64_t)1 << 16) | (uint16_t)w_user32_GetDlgCtrlID(w), (int64_t)(uintptr_t)w);
            return 0;
        }
        if ((k == 0x0d || k == 0x1b) && c->shown_drop) { combo_set_drop(w, c, 0); return 0; }
        return lg_defp(w, m, wp, lp); }
    case 0x102: {                                                      /* WM_CHAR */
        if (!combo_editable(w)) return 0;
        int ch = (int)wp;
        if (ch == 8) return lg_send(w, 0x100, 8, 0);
        if (ch < 32 || ch == 127) return 0;
        uint16_t buf[2] = { (uint16_t)ch, 0 };
        combo_replace_sel(w, c, buf, 1);
        return 0; }
    case 0xf: {                                                       /* WM_PAINT */
        uint8_t ps[72]; gdc *d = w_user32_BeginPaint(w, ps);
        if (!d) return 0;
        lg_dc_font(d, ui_font());
        int32_t cr[4]; w_user32_GetClientRect(w, cr);
        int om = lg_look_omarchy();
        uint32_t cwin = om ? lg_syscolor_rgb(5) : 0xffffff;
        uint32_t ctxt = om ? lg_syscolor_rgb(8) : 0;
        uint32_t cedge = om ? lg_syscolor_rgb(6) : 0x808080;
        uint32_t cface = om ? lg_syscolor_rgb(15) : 0xd4d0c8;
        uint32_t chi = om ? lg_syscolor_rgb(13) : 0x0078d7;
        uint32_t chit = om ? lg_syscolor_rgb(14) : 0xffffff;
        int W = cr[2], H = cr[3], bh = CB_ITEM_H, bw = dpi_px(17), pad = dpi_px(lg_pad_ui());
        lg_fill_rect(d, 0, 0, W, H, om ? cface : 0xf0f0f0);
        lg_fill_rect(d, 0, 0, W, bh, cwin);
        lg_fill_rect(d, 0, 0, W, 1, cedge); lg_fill_rect(d, 0, bh - 1, W, 1, cedge);
        lg_fill_rect(d, 0, 1, 1, bh - 2, cedge); lg_fill_rect(d, W - 1, 1, 1, bh - 2, cedge);
        lg_text_colors(d, ctxt, cwin);
        const uint16_t *s = c->cur >= 0 && c->cur < c->n ? c->it[c->cur] : c->text;
        int focused = (lg_focus_get() == w);
        int tr_top = imax_(pad, W - bw - 2);
        if (combo_editable(w) && focused && s) {
            int len = u16_len(s);
            int sa = imin_(imin_(c->ed_a, c->ed_b), len), sb = imin_(imax_(c->ed_a, c->ed_b), len);
            if (sa < 0) sa = 0;
            if (sb < 0) sb = 0;
            if (sa < sb) {
                int32_t sz0[2] = {0, 0}, sz1[2] = {0, 0};
                if (sa > 0) lg_text_size(d, s, sa, sz0);
                lg_text_size(d, s, sb, sz1);
                int hx0 = imax_(pad, pad + sz0[0]), hx1 = imin_(tr_top, pad + sz1[0]);
                if (hx1 > hx0) lg_fill_rect(d, hx0, 2, hx1 - hx0, bh - 4, 0xcce8ff);
            }
        }
        if (s) { int32_t cl[4] = {pad, 1, tr_top, bh - 1}; lg_text_clip(d, pad, dpi_px(2), s, -1, cl); }
        if (combo_editable(w) && focused && !c->shown_drop && ((int64_t)(lg_now() / 500) % 2 == 0)) {
            int pos = s ? imin_(imax_(0, c->ed_b), u16_len(s)) : 0;
            int cx = pad;
            if (s && pos > 0) { int32_t sz[2] = {0, 0}; lg_text_size(d, s, pos, sz); cx += sz[0]; }
            if (cx >= 2 && cx < tr_top) lg_fill_rect(d, cx, 3, 1, bh - 6, 0);
        }
        /* the drop button: flat in omarchy mode, raised bevel in native mode */
        lg_fill_rect(d, W - bw, 1, bw - 1, bh - 2, cface);
        lg_fill_rect(d, W - bw, 1, 1, bh - 2, om ? cedge : 0xffffff);
        { int cx = W - bw / 2, cy = bh / 2, asz = dpi_px(4);
          for (int i = 0; i < asz; i++) lg_fill_rect(d, cx - (asz - 1 - i), cy - asz / 2 + i, 1 + 2 * (asz - 1 - i), 1, ctxt); }
        if (c->shown_drop) {
            int y = bh, rows = imin_(c->n, imax_(0, (H - bh - 2) / bh));
            int h = rows * bh + 2;
            int has_sb = (rows > 0 && c->n > rows && W > 14);
            int tr = has_sb ? W - 9 : W - 4;
            int hl = (c->hot >= 0 && c->hot < c->n) ? c->hot : c->cur;
            lg_fill_rect(d, 0, y, W, h, cwin);
            lg_fill_rect(d, 0, y, W, 1, cedge); lg_fill_rect(d, 0, y + h - 1, W, 1, cedge);
            lg_fill_rect(d, 0, y, 1, h, cedge); lg_fill_rect(d, W - 1, y, 1, h, cedge);
            for (int r = 0; r < rows && c->top + r < c->n; r++) {
                int i = c->top + r;
                int ry = y + 1 + r * bh;
                if (i == hl) { lg_fill_rect(d, 1, ry, (has_sb ? W - 8 : W - 2), bh, chi); lg_text_colors(d, chit, chi); }
                else lg_text_colors(d, ctxt, cwin);
                if (c->it[i]) { int32_t rc[4] = {pad, ry + 1, imax_(pad, tr), ry + bh}; lg_text_clip(d, pad, ry + dpi_px(2), c->it[i], -1, rc); }
            }
            if (has_sb) {
                int th = h - 2;
                int bh2 = imax_(10, th * rows / c->n);
                int by = y + 1 + (th - bh2) * c->top / imax_(1, c->n - rows);
                lg_fill_rect(d, W - 7, y + 1, 6, th, 0xf0f0f0);
                lg_fill_rect(d, W - 6, by, 4, bh2, 0xa0a0a0);
            }
        }
        w_user32_EndPaint(w, ps);
        return 0; }
    }
    return m >= 0x400 ? 0 : lg_defp(w, m, wp, lp);
}

static void cex_end_edit(lgwin *w, int why);
static void cex_toggle_drop(lgwin *w);

static void edit_ensure_caret(lgwin *w, edt_st *e) {
    if (!e || !e->t) return;
    int vis_w = imax_(1, w->cw - 6), k = u16_len(e->t), pos = imin_(imax_(0, e->b), k);
    gdc *d = lg_dc(0, 0, 0);
    if (!d) return;
    lg_dc_font(d, ui_font());
    int32_t tot[2] = {0, 0}, cs[2] = {0, 0};
    if (k > 0) lg_text_size(d, e->t, k, tot);
    if (pos > 0) lg_text_size(d, e->t, pos, cs);
    lg_dc_free(d);
    if (tot[0] <= vis_w) { e->scroll = 0; return; }
    if (cs[0] - e->scroll > vis_w) e->scroll = cs[0] - vis_w;
    if (cs[0] - e->scroll < 0) e->scroll = cs[0];
    if (e->scroll < 0) e->scroll = 0;
}

static void edit_replace_sel(lgwin *w, edt_st *e, const uint16_t *ins, int ins_len) {
    if (!e->t) { e->cap = 64; e->t = calloc((size_t)e->cap, 2); }
    int k = u16_len(e->t);
    int a = imin_(e->a, e->b), b = imax_(e->a, e->b);
    if (a < 0) a = 0;
    if (b > k) b = k;
    int nk = k - (b - a) + ins_len;
    if (nk + 1 > e->cap) { e->cap = (nk + 8) * 2; e->t = realloc(e->t, (size_t)e->cap * 2); }
    memmove(e->t + a + ins_len, e->t + b, (size_t)(k - b + 1) * 2);
    if (ins_len > 0 && ins) memcpy(e->t + a, ins, (size_t)ins_len * 2);
    e->a = e->b = a + ins_len;
    edit_ensure_caret(w, e);
    lg_invalidate(w, 0, 1);
    if (w->parent) lg_send(w->parent, 0x111, (0x0300ULL << 16) | (uint16_t)w_user32_GetDlgCtrlID(w), (int64_t)(uintptr_t)w);
}

static int64_t WINAPI64 edit_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp) {
    lgwin *w = hw;
    edt_st *e = w->ctl;
    if (!e) {
        if (m == 0x81) {
            e = w->ctl = calloc(1, sizeof *e);
            e->cap = 64; e->t = calloc((size_t)e->cap, 2);
            if (w->title[0]) { e->t = u16dup(w->title); e->cap = u16_len(w->title) + 1; e->a = e->b = u16_len(w->title); }
            return 1;
        }
        return lg_defp(w, m, wp, lp);
    }
    switch (m) {
    case 0x82: free(e->t); free(e); return 0;                           /* WM_NCDESTROY */
    case 0x14: return 1;                                               /* WM_ERASEBKGND */
    case 0x20: w_user32_SetCursor((void *)32513); return 1;            /* WM_SETCURSOR -> IDC_IBEAM */
    case 0x7:                                                          /* WM_SETFOCUS */
        lg_invalidate(w, 0, 0);
        if (w->parent) lg_send(w->parent, 0x111, (0x0100ULL << 16) | (uint16_t)w_user32_GetDlgCtrlID(w), (int64_t)(uintptr_t)w);
        return 0;
    case 0x8:                                                          /* WM_KILLFOCUS */
        lg_invalidate(w, 0, 0);
        if (w->parent) lg_send(w->parent, 0x111, (0x0200ULL << 16) | (uint16_t)w_user32_GetDlgCtrlID(w), (int64_t)(uintptr_t)w);
        return 0;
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
    case 0xb1: { int a = (int)wp, b = (int)lp, k = u16_len(e->t);      /* EM_SETSEL */
        if (a < 0) { e->a = e->b = k; }
        else { e->a = imin_(a, k); e->b = (b < 0 || b > k) ? k : b; if (e->b < e->a) { int t = e->a; e->a = e->b; e->b = t; } }
        edit_ensure_caret(w, e);
        lg_invalidate(w, 0, 1); return 0; }
    case 0xb0: { int32_t *r = (int32_t *)(uintptr_t)lp;                /* EM_GETSEL */
        if (r) { r[0] = e->a; r[1] = e->b; }
        return (int)((e->a & 0xffff) | (e->b << 16)); }
    case 0xc5: case 0xc2: {                                            /* EM_SETLIMITTEXT / EM_REPLACESEL */
        if (m == 0xc5 && !lp) { e->cap = (int)wp; return 1; }
        const uint16_t *s = (const uint16_t *)(uintptr_t)lp;
        edit_replace_sel(w, e, s, u16_len(s));
        return 0; }
    case 0x185: e->cap = (int)wp; return 1;
    case 0x182: return 0;                                             /* EM_SETREADONLY */
    case 0x30: return 0;                                              /* WM_SETFONT */
    case 0x201: case 0x203: {                                         /* WM_LBUTTONDOWN / DBLCLK */
        lg_focus_set(w);
        if (m == 0x203) { e->a = 0; e->b = u16_len(e->t); }
        else { int x = (int16_t)lp; e->a = e->b = caret_hit_x(e->t, 2 - e->scroll, x); edit_ensure_caret(w, e); }
        lg_invalidate(w, 0, 0);
        return 0; }
    case 0x100: {                                                     /* WM_KEYDOWN */
        int k = u16_len(e->t);
        if (w->parent && wcsicmp_a(w->parent->cls, "ComboBoxEx32") == 0) {
            if (wp == 0x0d) { cex_end_edit(w->parent, 2); return 0; }
            if (wp == 0x1b) { cex_end_edit(w->parent, 3); return 0; }
            if (wp == 0x73) { cex_toggle_drop(w->parent); return 0; }
        }
        if (wp == 8) {                                                 /* VK_BACK */
            if (e->a != e->b) edit_replace_sel(w, e, 0, 0);
            else if (e->a > 0) { e->a--; edit_replace_sel(w, e, 0, 0); }
            return 0;
        }
        if (wp == 0x2e) {                                              /* VK_DELETE */
            if (e->a != e->b) edit_replace_sel(w, e, 0, 0);
            else if (e->a < k) { e->b = e->a + 1; edit_replace_sel(w, e, 0, 0); }
            return 0;
        }
        if (wp == 0x25) { e->a = e->b = (e->a != e->b) ? imin_(e->a, e->b) : imax_(0, e->a - 1); edit_ensure_caret(w, e); lg_invalidate(w, 0, 0); return 0; }
        if (wp == 0x27) { e->a = e->b = (e->a != e->b) ? imax_(e->a, e->b) : imin_(k, e->b + 1); edit_ensure_caret(w, e); lg_invalidate(w, 0, 0); return 0; }
        if (wp == 0x24) { e->a = e->b = 0; edit_ensure_caret(w, e); lg_invalidate(w, 0, 0); return 0; }
        if (wp == 0x23) { e->a = e->b = k; edit_ensure_caret(w, e); lg_invalidate(w, 0, 0); return 0; }
        if (g_lp_down[0x11] && wp == 'A') { e->a = 0; e->b = k; lg_invalidate(w, 0, 0); return 0; }
        if (g_lp_down[0x11] && wp == 'V') {
            void *ch = w_user32_GetClipboardData(13);
            const uint16_t *cp = ch ? cb_lock(ch) : 0;
            if (cp) edit_replace_sel(w, e, cp, u16_len(cp));
            return 0;
        }
        return lg_defp(w, m, wp, lp); }
    case 0x102: {                                                     /* WM_CHAR */
        int ch = (int)wp;
        if ((ch == 0x0d || ch == 0x1b) && w->parent && wcsicmp_a(w->parent->cls, "ComboBoxEx32") == 0) return 0;
        if (ch == 8) return lg_send(w, 0x100, 8, 0);
        if (ch < 32 || ch == 127) return lg_defp(w, m, wp, lp);
        uint16_t buf[2] = { (uint16_t)ch, 0 };
        edit_replace_sel(w, e, buf, 1);
        return 0; }
    case 0xf: {                                                       /* WM_PAINT */
        uint8_t ps[72]; gdc *d = w_user32_BeginPaint(w, ps);
        if (!d) return 0;
        lg_dc_font(d, ui_font());
        int32_t cr[4]; w_user32_GetClientRect(w, cr);
        int W = cr[2], H = cr[3], k = u16_len(e->t);
        lg_fill_rect(d, 0, 0, W, H, 0xffffff);
        int focused = (lg_focus_get() == w);
        if (focused && e->t && e->a != e->b) {
            int sa = imin_(imin_(e->a, e->b), k), sb = imin_(imax_(e->a, e->b), k);
            int32_t sz0[2] = {0, 0}, sz1[2] = {0, 0};
            if (sa > 0) lg_text_size(d, e->t, sa, sz0);
            lg_text_size(d, e->t, sb, sz1);
            int hx0 = imax_(2, 2 - e->scroll + sz0[0]), hx1 = imin_(W - 2, 2 - e->scroll + sz1[0]);
            if (hx1 > hx0) lg_fill_rect(d, hx0, 1, hx1 - hx0, imax_(1, H - 2), 0xcce8ff);
        }
        int eom = lg_look_omarchy();
        uint32_t ewin = eom ? lg_syscolor_rgb(5) : 0xffffff;
        uint32_t etxt = eom ? lg_syscolor_rgb(8) : 0;
        int epad = eom ? dpi_px(lg_pad_ui()) : 2;
        if (eom) lg_fill_rect(d, 0, 0, W, H, ewin);
        lg_text_colors(d, etxt, ewin);
        if (e->t) { int32_t cl[4] = {epad, 1, W - 2, H - 1}; lg_text_clip(d, epad - e->scroll, dpi_px(2), e->t, -1, cl); }
        if (focused && (int64_t)(lg_now() / 500) % 2 == 0) {           /* the caret, blinking at half a second */
            int cx = epad - e->scroll, pos = imin_(imax_(0, e->b), k);
            if (e->t && pos > 0) { int32_t sz[2] = {0, 0}; lg_text_size(d, e->t, pos, sz); cx += sz[0]; }
            if (cx >= 1 && cx < W - 1) lg_fill_rect(d, cx, 2, 1, H - 4, etxt);
        }
        if (w->style & 0x00800000u) {
            lg_fill_rect(d, 0, 0, W, 1, 0xa0a0a0); lg_fill_rect(d, 0, H - 1, W, 1, 0xa0a0a0);
            lg_fill_rect(d, 0, 0, 1, H, 0xa0a0a0); lg_fill_rect(d, W - 1, 0, 1, H, 0xa0a0a0);
        }
        w_user32_EndPaint(w, ps);
        return 0; }
    }
    return m >= 0x400 ? 0 : lg_defp(w, m, wp, lp);
}

typedef struct { int min, max, pos, step; } prog_st;
static int64_t WINAPI64 prog_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp) {
    lgwin *w = hw;
    if (m == 0x81) {
        prog_st *s = calloc(1, sizeof *s);
        if (!s) return 0;
        s->max = 100; s->step = 10;
        w->ctl = s;
        return 1;
    }
    if (m == 0x82) { free(w->ctl); w->ctl = 0; return 0; }
    prog_st *s = w->ctl;
    if (!s) return lg_defp(w, m, wp, lp);
    switch (m) {
    case 0x401: s->min = (int)(uint16_t)lp; s->max = (int)(uint16_t)(lp >> 16); lg_invalidate(w, 0, 0); return 0; /* PBM_SETRANGE */
    case 0x406: s->min = (int)wp; s->max = (int)lp; lg_invalidate(w, 0, 0); return 0;                         /* PBM_SETRANGE32 */
    case 0x402: { int o = s->pos; s->pos = (int)wp; lg_invalidate(w, 0, 0); return o; }                        /* PBM_SETPOS */
    case 0x403: { int o = s->pos; s->pos += (int)wp; lg_invalidate(w, 0, 0); return o; }                       /* PBM_DELTAPOS */
    case 0x404: { int o = s->step; s->step = (int)wp; return o; }                                              /* PBM_SETSTEP */
    case 0x405: {                                                                                              /* PBM_STEPIT */
        int o = s->pos;
        s->pos += s->step ? s->step : 10;
        if (s->max > s->min && s->pos > s->max) s->pos = s->min;
        lg_invalidate(w, 0, 0);
        return o;
    }
    case 0x407: {                                                                                              /* PBM_GETRANGE */
        if (lp) { int32_t *r = (int32_t *)(uintptr_t)lp; r[0] = s->min; r[1] = s->max; }
        return wp ? s->min : s->max;
    }
    case 0x408: return s->pos;                                                                                 /* PBM_GETPOS */
    case 0x14: return 1;                                                                                       /* WM_ERASEBKGND */
    case 0x0f: {                                                                                               /* WM_PAINT */
        uint8_t ps[72]; gdc *d = w_user32_BeginPaint(w, ps);
        if (!d) return 0;
        int W = w->cw, H = w->ch;
        lg_fill_rect(d, 0, 0, W, H, 0xe6e6e6);
        lg_fill_rect(d, 0, 0, W, 1, 0xacacac); lg_fill_rect(d, 0, H - 1, W, 1, 0xacacac);
        lg_fill_rect(d, 0, 0, 1, H, 0xacacac); lg_fill_rect(d, W - 1, 0, 1, H, 0xacacac);
        int span = s->max - s->min;
        if (span > 0 && W > 2 && H > 2) {
            int cur = imax_(0, imin_(s->pos - s->min, span));
            int fw = (int)((int64_t)(W - 2) * cur / span);
            if (fw > 0) lg_fill_rect(d, 1, 1, fw, H - 2, 0x06b025);
        }
        w_user32_EndPaint(w, ps);
        return 0;
    }
    }
    return lg_defp(w, m, wp, lp);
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
    case 0x1304: return t->n;                                                                     /* TCM_GETITEMCOUNT */
    case 0x1307: case 0x133e: {                                                                 /* TCM_INSERTITEMA / W */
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
    case 0x1306: case 0x133d:                                                                   /* TCM_SETITEMA / W */
        if (wp < (uint64_t)t->n) {
            tab_read_item(t, &t->t[wp], (const uint8_t *)(uintptr_t)lp, m == 0x133d);
            lg_invalidate(w, 0, 1);
            return 1;
        }
        return 0;
    case 0x1305: case 0x133c: {                                                                 /* TCM_GETITEMA / W */
        if (wp >= (uint64_t)t->n || !lp) return 0;
        tab_item *it = &t->t[wp];
        uint8_t *p = (uint8_t *)(uintptr_t)lp;
        uint32_t mk = 0; memcpy(&mk, p, 4);
        if (mk & 1) {
            int cap = 0; memcpy(&cap, p + 24, 4);
            void *dst = 0; memcpy(&dst, p + 16, 8);
            if (dst && cap > 0) {
                if (m == 0x133c) u16copy((uint16_t *)dst, it->s ? it->s : u"", cap);
                else u16_to_a((char *)dst, it->s ? it->s : u"", cap);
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
    case 0x1308:                                                                                /* TCM_DELETEITEM */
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
    case 0x1309:                                                                                /* TCM_DELETEALLITEMS */
        for (int i = 0; i < t->n; i++) free(t->t[i].s);
        t->n = 0; t->sel = -1;
        lg_invalidate(w, 0, 1);
        return 1;
    case 0x130a: {                                                                              /* TCM_GETITEMRECT */
        if (wp >= (uint64_t)t->n || !lp) return 0;
        tab_layout(w, t);
        int32_t *r = (int32_t *)(uintptr_t)lp;
        r[0] = t->t[wp].x; r[1] = dpi_px(2);
        r[2] = t->t[wp].x + t->t[wp].w; r[3] = dpi_px(2) + tab_h();
        return 1;
    }
    case 0x130b: case 0x132f: return t->sel;                                                    /* TCM_GETCURSEL / FOCUS */
    case 0x130c: case 0x1330: {                                                                 /* TCM_SETCURSEL / FOCUS */
        int o = t->sel;
        if ((int)wp >= -1 && (int)wp < t->n) t->sel = (int)wp;
        lg_invalidate(w, 0, 1);
        return m == 0x130c ? o : 0;
    }
    case 0x130d: {                                                                              /* TCM_HITTEST */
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
    case 0x130e: t->ex = imax_(0, imin_(64, (int)wp)); return 1;                               /* TCM_SETITEMEXTRA */
    case 0x1328: {                                                                              /* TCM_ADJUSTRECT */
        int32_t *q = (int32_t *)(uintptr_t)lp;
        int h = dpi_px(2) + tab_h(), b = dpi_px(4);
        if (q) {
            if (wp) { q[0] -= b; q[1] -= h + b; q[2] += b; q[3] += b; }
            else { q[0] += b; q[1] += h + b; q[2] -= b; q[3] -= b; }
        }
        return 0;
    }
    case 0x132c: return t->n > 0 ? 1 : 0;                                                       /* TCM_GETROWCOUNT */
    case 0x1332: case 0x1333: case 0x1334: case 0x1335: return 0;
    case 0x30: lg_invalidate(w, 0, 1); return 0;
    case 0x31: return (int64_t)(uintptr_t)ui_font();
    case 0x201: case 0x203: {                                                                   /* WM_LBUTTONDOWN / DBLCLK */
        tab_layout(w, t);
        int x = (int)(int16_t)lp, y = (int)(int16_t)(lp >> 16);
        int bot = dpi_px(2) + tab_h(), hit = -1;
        if (y >= 0 && y < bot) {
            for (int i = 0; i < t->n; i++)
                if (x >= t->t[i].x && x < t->t[i].x + t->t[i].w) { hit = i; break; }
        }
        if (hit >= 0 && hit != t->sel) {
            if (!tab_notify(w, -552)) {                                                         /* TCN_SELCHANGING */
                t->sel = hit;
                lg_invalidate(w, 0, 1);
                tab_notify(w, -551);                                                            /* TCN_SELCHANGE */
            }
        }
        return 0;
    }
    case 0x100:                                                                                 /* WM_KEYDOWN */
        if ((wp == 0x25 || wp == 0x27) && t->n > 0) {
            int nxt = t->sel + (wp == 0x27 ? 1 : -1);
            if (nxt >= 0 && nxt < t->n && !tab_notify(w, -552)) {
                t->sel = nxt; lg_invalidate(w, 0, 1); tab_notify(w, -551);
            }
        }
        return 0;
    case 0x14: return 1;                                                                        /* WM_ERASEBKGND */
    case 0x0f: {                                                                                /* WM_PAINT */
        uint8_t ps[72]; gdc *d = w_user32_BeginPaint(w, ps);
        if (!d) return 0;
        lg_dc_font(d, ui_font());
        tab_layout(w, t);
        int W = w->cw, H = w->ch, py = dpi_px(2) + tab_h();
        lg_fill_rect(d, 0, 0, W, H, 0xf0f0f0);
        if (H > py + 2 && W > 2) {
            lg_fill_rect(d, 0, py, W, 1, 0xacacac);
            lg_fill_rect(d, 0, H - 1, W, 1, 0xacacac);
            lg_fill_rect(d, 0, py, 1, H - py, 0xacacac);
            lg_fill_rect(d, W - 1, py, 1, H - py, 0xacacac);
        }
        for (int pass = 0; pass < 2; pass++) {
            for (int i = 0; i < t->n; i++) {
                if ((i == t->sel) != pass) continue;
                int tx = t->t[i].x, tw = t->t[i].w;
                int ty = pass ? 0 : dpi_px(2), th = (pass ? py + 1 : py - ty);
                if (tx >= W || tw <= 0) continue;
                lg_fill_rect(d, tx, ty, tw, th, pass ? 0xf0f0f0 : 0xe1e1e1);
                lg_fill_rect(d, tx, ty, tw, 1, 0xacacac);
                lg_fill_rect(d, tx, ty, 1, th, 0xacacac);
                lg_fill_rect(d, tx + tw - 1, ty, 1, th, 0xacacac);
                if (!pass) lg_fill_rect(d, tx, py, tw, 1, 0xacacac);
                if (t->t[i].s && t->t[i].s[0]) {
                    int32_t sz[2] = {0, 0}; lg_text_size(d, t->t[i].s, -1, sz);
                    lg_text_colors(d, 0x000000, 0);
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
static int64_t WINAPI64 psheet_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp);
static int64_t WINAPI64 msgbox_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp);

static void sys_classes(void) {
    static int once; if (once) return; once = 1;
    uint16_t n[32];
    u16_from_a(n, "SysListView32", 32); reg_cls(n, lv_proc, 8, 0, 0, 0, 0, 0, 0, 0, 1);
    u16_from_a(n, "SysHeader32", 32); reg_cls(n, hdr_proc, 8, 0, 0, 0, 0, 0, 0, 0, 1);
    u16_from_a(n, "ComboBox", 32); reg_cls(n, combo_proc, 0, 0, 0, 0, 0, 0, (void *)6, 0, 1);   /* COLOR_WINDOW, as Windows registers it */
    u16_from_a(n, "Edit", 32); reg_cls(n, edit_proc, 8, 0, 0, 0, 0, 0, (void *)6, 0, 1);        /* COLOR_WINDOW */
    u16_from_a(n, "Button", 32); reg_cls(n, button_proc, 8, 0, 0, 0, 0, 0, (void *)16, 0, 1);  /* COLOR_BTNFACE+1 */
    u16_from_a(n, "Static", 32); reg_cls(n, static_proc, 8, 0, 0, 0, 0, 0, (void *)16, 0, 1);  /* COLOR_BTNFACE+1 */
    u16_from_a(n, "#32770", 32); reg_cls(n, dlg_proc, 8, 0, 0, 0, 0, 0, (void *)16, 0, 1);     /* dialog box */
    u16_from_a(n, "#daisy_psheet", 32); reg_cls(n, psheet_proc, 8, 0, 0, 0, 0, 0, (void *)16, 0, 1);
    u16_from_a(n, "#daisy_msgbox", 32); reg_cls(n, msgbox_proc, 8, 0, 0, 0, 0, 0, (void *)16, 0, 1);
    u16_from_a(n, "msctls_progress32", 32); reg_cls(n, prog_proc, 8, 0, 0, 0, 0, 0, (void *)16, 0, 1);
    u16_from_a(n, "SysTabControl32", 32); reg_cls(n, tab_proc, 8, 0, 0, 0, 0, 0, (void *)16, 0, 1);
}

/* InitCommonControlsEx only asks for the control classes; the Linux window layer registers them
   itself (sys_classes), so the answer is that they are there. Ordinal 17 (InitCommonControls) is
   the same request with no ICC mask, and resolves by name only. */
W64(comctl32, InitCommonControlsEx, int, const uint8_t *icc) { (void)icc; sys_classes(); return 1; }
W64(comctl32, InitCommonControls, void, void) { sys_classes(); }
W64(comctl32, DllGetVersion, uint32_t, uint32_t *dvi) {
    if (!dvi || dvi[0] < 20) return 0x80070057u;
    dvi[1] = 6; dvi[2] = 10; dvi[3] = 0; dvi[4] = 2; /* comctl32 6.10, NT */
    return 0;
}

/* ---- native fallback controls for comctl32 classes (used when no Windows comctl32.dll is present) ---- */
static void ctl_box(gdc *d, int l, int t, int r, int b, uint32_t bg, uint32_t bd) {
    if (r <= l || b <= t) return;
    lg_fill_rect(d, l, t, r - l, b - t, bg);
    lg_fill_rect(d, l, t, r - l, 1, bd);
    lg_fill_rect(d, l, b - 1, r - l, 1, bd);
    lg_fill_rect(d, l, t, 1, b - t, bd);
    lg_fill_rect(d, r - 1, t, 1, b - t, bd);
}
static void ctl_arrow(gdc *d, int cx, int cy, uint32_t col) {
    for (int i = 0; i < 4; i++) lg_fill_rect(d, cx - 3 + i, cy - 1 + i, 7 - 2 * i, 1, col);
}

typedef struct { int img, cmd; uint8_t st, sty; int64_t data; uint16_t *s; int w; } ltbb;
typedef struct { ltbb *b; int n, cap, bw, bh, iw, ih, down, hot, rows, pad, maxrows; limg *il, *dis, *hotl; void *tip; } ltbar;

static void tb_rect(lgwin *w, ltbar *t, int i, int32_t *r) {
    int x = 0, y = 0, W_ = w->cw;
    for (int k = 0; k <= i; k++) {
        ltbb *b = &t->b[k];
        if (b->st & 8) { if (k == i) memset(r, 0, 16); continue; }
        int bw = (b->sty & 1) ? (b->img > 0 && b->img < 200 ? b->img : 8) : (b->w ? b->w : t->bw);
        if (b->sty & 8) bw += 12;
        if ((w->style & 0x200) && x + bw > W_ && x) { x = 0; y += t->bh; }
        if (k == i) { r[0] = x; r[1] = y; r[2] = x + bw; r[3] = y + t->bh; }
        x += bw;
    }
}
static int tb_hit(lgwin *w, ltbar *t, int x, int y) {
    for (int i = 0; i < t->n; i++) {
        if (t->b[i].st & 8) continue;
        int32_t r[4]; tb_rect(w, t, i, r);
        if (x >= r[0] && x < r[2] && y >= r[1] && y < r[3]) return i;
    }
    return -1;
}
static int tb_cmd(ltbar *t, int c) { for (int i = 0; i < t->n; i++) if (t->b[i].cmd == c) return i; return -1; }
static int tb_wid(lgwin *w, ltbar *t) {
    int x = 0;
    for (int i = 0; i < t->n; i++) { int32_t r[4]; tb_rect(w, t, i, r); if (!(t->b[i].st & 8)) x = imax_(x, r[2]); }
    return x;
}
static void tb_set(lgwin *w, ltbar *t, int c, int bit, int on) {
    int i = tb_cmd(t, c); if (i < 0) return;
    uint8_t o = t->b[i].st;
    if (on) t->b[i].st |= (uint8_t)bit; else t->b[i].st &= (uint8_t)~bit;
    if (o != t->b[i].st) lg_invalidate(w, 0, 1);
}
static int tb_text_w(const uint16_t *s) {
    if (!s || !s[0]) return 0;
    gdc *d = lg_dc(0, 0, 0); if (!d) return u16_len(s) * dpi_px(7);
    lg_dc_font(d, ui_font());
    int32_t sz[2] = {0, 0}; lg_text_size(d, s, -1, sz); lg_dc_free(d);
    return sz[0];
}
static void tb_recalc(lgwin *w, ltbar *t) {
    int show_txt = t->maxrows != 0, has_txt = 0, list = (w->style & 0x1000) != 0;
    int iw = dpi_px(t->iw), ih = dpi_px(t->ih);
    for (int i = 0; i < t->n; i++) if (!(t->b[i].sty & 1) && t->b[i].s && t->b[i].s[0]) { has_txt = 1; break; }
    if (show_txt && has_txt && !list) {
        t->bh = imax_(ih + dpi_px(18), dpi_px(38));
        for (int i = 0; i < t->n; i++) {
            ltbb *b = &t->b[i];
            if (b->sty & 1) continue;
            b->w = imax_(imax_(dpi_px(t->bw), iw + dpi_px(12)), (b->s && b->s[0]) ? tb_text_w(b->s) + dpi_px(12) : 0);
        }
    } else if (show_txt && has_txt && list) {
        t->bh = imax_(ih + dpi_px(6), dpi_px(22));
        for (int i = 0; i < t->n; i++) {
            ltbb *b = &t->b[i];
            if (b->sty & 1) continue;
            b->w = (b->s && b->s[0]) ? tb_text_w(b->s) + (b->img >= 0 ? iw + dpi_px(14) : dpi_px(12)) : 0;
        }
    } else {
        t->bh = imax_(ih + dpi_px(6), dpi_px(22));
        for (int i = 0; i < t->n; i++) if (!(t->b[i].sty & 1)) t->b[i].w = 0;
    }
}
static int64_t WINAPI64 tbar_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp) {
    lgwin *w = hw; ltbar *t = w->ctl; int i; int32_t r[4];
    if (!t) {
        if (m == 0x81) {
            t = w->ctl = calloc(1, sizeof *t);
            t->bw = 24; t->bh = 22; t->iw = t->ih = 16; t->down = t->hot = -1; t->rows = 1; t->maxrows = 1;
        }
        return lg_defp(w, m, wp, lp);
    }
    switch (m) {
    case 0x82:
        for (i = 0; i < t->n; i++) free(t->b[i].s);
        free(t->b); free(t); return 0;
    case 0x41e: return 0;                                              /* TB_BUTTONSTRUCTSIZE */
    case 0x41f:                                                        /* TB_SETBUTTONSIZE */
        t->bw = imax_((int)(int16_t)lp, t->iw + 7); t->bh = imax_((int)(int16_t)(lp >> 16), t->ih + 6);
        tb_recalc(w, t); lg_invalidate(w, 0, 1); return 1;
    case 0x420:                                                        /* TB_SETBITMAPSIZE */
        t->iw = (int)(int16_t)lp; t->ih = (int)(int16_t)(lp >> 16);
        t->bw = imax_(t->bw, t->iw + 7); tb_recalc(w, t); return 1;
    case 0x43a: return ((int64_t)t->bh << 16) | (uint16_t)t->bw;       /* TB_GETBUTTONSIZE */
    case 0x43c:                                                        /* TB_SETMAXTEXTROWS */
        t->maxrows = (int)wp; tb_recalc(w, t); lg_invalidate(w, 0, 1); return 1;
    case 0x430: {                                                      /* TB_SETIMAGELIST */
        limg *o = t->il; t->il = (limg *)(uintptr_t)lp;
        if (t->il && t->il->kind == 11) {
            t->iw = t->il->cx; t->ih = t->il->cy;
            t->bw = imax_(t->bw, t->iw + 7);
        }
        tb_recalc(w, t); lg_invalidate(w, 0, 1); return (int64_t)(uintptr_t)o; }
    case 0x431: return (int64_t)(uintptr_t)t->il;
    case 0x434: { limg *o = t->hotl; t->hotl = (limg *)(uintptr_t)lp; return (int64_t)(uintptr_t)o; }
    case 0x435: return (int64_t)(uintptr_t)t->hotl;
    case 0x436: { limg *o = t->dis; t->dis = (limg *)(uintptr_t)lp; lg_invalidate(w, 0, 1); return (int64_t)(uintptr_t)o; }
    case 0x437: return (int64_t)(uintptr_t)t->dis;
    case 0x414: case 0x444: case 0x415: case 0x443: {                  /* TB_ADDBUTTONS / INSERTBUTTON */
        int n = (m == 0x414 || m == 0x444) ? (int)wp : 1;
        int at = (m == 0x414 || m == 0x444) ? t->n : imin_((int)wp, t->n);
        if (at < 0) at = t->n;
        const uint8_t *p = (const uint8_t *)(uintptr_t)lp;
        for (i = 0; p && i < n; i++, p += 32) {
            if (t->n == t->cap) t->b = realloc(t->b, sizeof(ltbb) * (size_t)(t->cap = t->cap * 2 + 16));
            memmove(t->b + at + 1, t->b + at, sizeof(ltbb) * (size_t)(t->n - at));
            ltbb *b = &t->b[at++]; memset(b, 0, sizeof *b);
            b->img = (int)l32(p, 0); b->cmd = (int)l32(p, 4); b->st = p[8]; b->sty = p[9];
            b->data = (int64_t)l64(p, 16);
            uint64_t s = l64(p, 24);
            if (s > 0x10000 && (int64_t)s > 0) {
                if (m == 0x444 || m == 0x443) b->s = u16dup((const uint16_t *)(uintptr_t)s);
                else { uint16_t tmp[256]; u16_from_a(tmp, (const char *)(uintptr_t)s, 256); b->s = u16dup(tmp); }
            }
            t->n++;
        }
        tb_recalc(w, t); lg_invalidate(w, 0, 1); return 1; }
    case 0x413: {                                                      /* TB_ADDBITMAP */
        const uint8_t *p = (const uint8_t *)(uintptr_t)lp; if (!p || (int)wp < 1) return -1;
        int64_t hi = (int64_t)l64(p, 0); uint64_t id = l64(p, 8);
        if (!t->il) t->il = w_comctl32_ImageList_Create(t->iw ? t->iw : 16, t->ih ? t->ih : 15, 0x20, 4, 4);
        lbmp *b = !hi ? (lbmp *)(uintptr_t)id : (hi != -1 && id < 0x10000 ? w_user32_LoadBitmapW((void *)(uintptr_t)hi, (const uint16_t *)(uintptr_t)id) : 0);
        int first = b ? w_comctl32_ImageList_Add(t->il, b, 0) : -1;
        if (first < 0) first = t->il->n;
        while (t->il->n < first + (int)wp) {
            lbmp *cell = calloc(1, sizeof *cell); cell->kind = 8; cell->w = t->il->cx; cell->h = t->il->cy;
            cell->px = calloc((size_t)t->il->cx * t->il->cy, 4);
            imadd_cell(t->il, cell);
        }
        if (hi == -1 && first + 8 < t->il->n) {
            /* HINST_COMMCTRL system bitmap: synthesize VIEW_PARENTFOLDER (index 8) up-folder icon */
            lbmp *up = t->il->im[first + 8];
            int uw = up->w, uh = up->h;
            for (int yy = 4; yy < uh - 2 && yy < 13; yy++) for (int xx = 2; xx < uw - 2 && xx < 14; xx++) {
                if (yy == 4 && xx > 7) continue;
                int edge = (yy == 4 || yy == 12 || xx == 2 || xx == 13 || (yy == 5 && xx >= 7));
                up->px[(size_t)yy * uw + xx] = edge ? 0xff806010u : 0xfff0c848u;
            }
            for (int yy = 2; yy < uh - 3 && yy < 11; yy++) up->px[(size_t)yy * uw + 8] = 0xff105820u;
            if (uw > 10 && uh > 5) {
                up->px[(size_t)3 * uw + 7] = 0xff105820u; up->px[(size_t)3 * uw + 9] = 0xff105820u;
                up->px[(size_t)4 * uw + 6] = 0xff105820u; up->px[(size_t)4 * uw + 10] = 0xff105820u;
            }
        }
        lg_invalidate(w, 0, 1); return first; }
    case 0x44d: case 0x41c: return 0;                                  /* TB_ADDSTRINGW / A */
    case 0x416:                                                        /* TB_DELETEBUTTON */
        if (wp < (uint64_t)t->n) { free(t->b[wp].s); memmove(t->b + wp, t->b + wp + 1, sizeof(ltbb) * (size_t)(t->n - wp - 1)); t->n--; lg_invalidate(w, 0, 1); }
        return 1;
    case 0x417:                                                        /* TB_GETBUTTON */
        if (wp < (uint64_t)t->n && lp) {
            uint8_t *p = (uint8_t *)(uintptr_t)lp; memset(p, 0, 32);
            *(int *)(p + 0) = t->b[wp].img; *(int *)(p + 4) = t->b[wp].cmd; p[8] = t->b[wp].st; p[9] = t->b[wp].sty;
            memcpy(p + 16, &t->b[wp].data, 8); return 1;
        }
        return 0;
    case 0x418: return t->n;                                           /* TB_BUTTONCOUNT */
    case 0x419: return tb_cmd(t, (int)wp);                             /* TB_COMMANDTOINDEX */
    case 0x401: tb_set(w, t, (int)wp, 4, (int)(int16_t)lp); return 1;
    case 0x402: tb_set(w, t, (int)wp, 1, (int)(int16_t)lp); return 1;
    case 0x403: tb_set(w, t, (int)wp, 2, (int)(int16_t)lp); return 1;
    case 0x404: tb_set(w, t, (int)wp, 8, (int)(int16_t)lp); return 1;
    case 0x409: i = tb_cmd(t, (int)wp); return i >= 0 && (t->b[i].st & 4);
    case 0x40a: i = tb_cmd(t, (int)wp); return i >= 0 && (t->b[i].st & 1);
    case 0x40c: i = tb_cmd(t, (int)wp); return i >= 0 && (t->b[i].st & 8);
    case 0x411: i = tb_cmd(t, (int)wp); if (i >= 0) { t->b[i].st = (uint8_t)lp; lg_invalidate(w, 0, 1); } return 1;
    case 0x412: i = tb_cmd(t, (int)wp); return i >= 0 ? t->b[i].st : -1;
    case 0x41d: if (wp < (uint64_t)t->n && lp) { tb_rect(w, t, (int)wp, (int32_t *)(uintptr_t)lp); return 1; } return 0;
    case 0x433: i = tb_cmd(t, (int)wp); if (i < 0 || !lp) return 0; tb_rect(w, t, i, (int32_t *)(uintptr_t)lp); return 1;
    case 0x42b: i = tb_cmd(t, (int)wp); if (i >= 0) t->b[i].img = (int)lp; lg_invalidate(w, 0, 1); return 1;
    case 0x42c: i = tb_cmd(t, (int)wp); return i >= 0 ? t->b[i].img : -1;
    case 0x43f: case 0x440: case 0x441: case 0x442: {                  /* TB_GET/SETBUTTONINFO */
        uint8_t *p = (uint8_t *)(uintptr_t)lp; if (!p) return -1;
        uint32_t mk = l32(p, 4);
        i = (mk & 0x80000000u) ? (int)wp : tb_cmd(t, (int)wp);
        if (i < 0 || i >= t->n) return -1;
        ltbb *b = &t->b[i];
        if (m == 0x440 || m == 0x442) {
            if (mk & 0x20) b->cmd = (int)l32(p, 8);
            if (mk & 1) b->img = (int)l32(p, 12);
            if (mk & 4) b->st = p[16];
            if (mk & 8) b->sty = p[17];
            if (mk & 0x40) b->w = *(uint16_t *)(p + 18);
            if (mk & 0x10) b->data = (int64_t)l64(p, 24);
            if ((mk & 2) && l64(p, 32)) {
                free(b->s);
                if (m == 0x440) b->s = u16dup((const uint16_t *)(uintptr_t)l64(p, 32));
                else { uint16_t tmp[256]; u16_from_a(tmp, (const char *)(uintptr_t)l64(p, 32), 256); b->s = u16dup(tmp); }
                if (!(mk & 0x40)) tb_recalc(w, t);
            }
            lg_invalidate(w, 0, 1);
            return 1;
        } else {
            if (mk & 0x20) *(int *)(p + 8) = b->cmd;
            if (mk & 1) *(int *)(p + 12) = b->img;
            if (mk & 4) p[16] = b->st;
            if (mk & 8) p[17] = b->sty;
            if (mk & 0x40) *(uint16_t *)(p + 18) = (uint16_t)(b->w ? b->w : t->bw);
            if (mk & 0x10) memcpy(p + 24, &b->data, 8);
            return i;
        } }
    case 0x46:                                                         /* WM_WINDOWPOSCHANGING */
        if (!(w->style & 4) && lp) {
            uint32_t fl = l32((const void *)(uintptr_t)lp, 32);
            int32_t *cy = (int32_t *)((uint8_t *)(uintptr_t)lp + 28);
            int in_rb = w->parent && wcsicmp_a(w->parent->cls, "ReBarWindow32") == 0;
            int min_h = in_rb ? (t->bh + 2) : imax_(t->bh, 32);
            if (!(fl & 1) && (*cy <= 1 || (!in_rb && *cy < min_h))) *cy = min_h;
        }
        return 0;
    case 0x421: case 5:                                                /* TB_AUTOSIZE / WM_SIZE */
        if (m == 0x421 && w->parent && !(w->style & 0xc)) {
            int in_rb = wcsicmp_a(w->parent->cls, "ReBarWindow32") == 0;
            int h = in_rb ? (t->bh + 2) : imax_(t->bh, 32);
            w_user32_SetWindowPos(w, 0, 0, 0, w->parent->cw, h, 6);
        }
        lg_invalidate(w, 0, 1); return 0;
    case 0x453: case 0x463:                                            /* TB_GETMAXSIZE / GETIDEALSIZE */
        if (lp) { ((int32_t *)(uintptr_t)lp)[0] = tb_wid(w, t); ((int32_t *)(uintptr_t)lp)[1] = t->bh; }
        return 1;
    case 0x445: { const int32_t *p = (const int32_t *)(uintptr_t)lp; return p ? tb_hit(w, t, p[0], p[1]) : -1; }
    case 0x428: return 1;
    case 0x423: return (int64_t)(uintptr_t)t->tip;
    case 0x424: t->tip = (void *)(uintptr_t)wp; return 0;
    case 0x447: return t->hot;
    case 0x454: case 0x455: case 0x457: case 0x456: return 0;
    case 0x30: return 0;
    case 0x14: return 1;
    case 0x200: {
        int lx = (int)(int16_t)lp, ly = (int)(int16_t)(lp >> 16);
        i = tb_hit(w, t, lx, ly);
        if (i != t->hot) { t->hot = i; w->trk = 1; lg_invalidate(w, 0, 1); }
        return 0; }
    case 0x2a3: t->hot = -1; lg_invalidate(w, 0, 1); return 0;
    case 0x201: case 0x203: {
        int lx = (int)(int16_t)lp, ly = (int)(int16_t)(lp >> 16);
        i = tb_hit(w, t, lx, ly);
        if (i >= 0 && (t->b[i].st & 4) && !(t->b[i].sty & 1)) {
            tb_rect(w, t, i, r);
            if ((t->b[i].sty & 0x80) || ((t->b[i].sty & 8) && lx >= r[2] - 12)) {
                uint8_t nb[80] = {0}; *(int *)(nb + 24) = t->b[i].cmd;
                lvntf(w, -710, nb); return 0;                          /* TBN_DROPDOWN */
            }
            t->down = i; g_cap = w; lg_invalidate(w, 0, 1);
        }
        return 0; }
    case 0x202:
        if (t->down >= 0) {
            if (g_cap == w) g_cap = 0;
            int lx = (int)(int16_t)lp, ly = (int)(int16_t)(lp >> 16);
            i = tb_hit(w, t, lx, ly); int dn = t->down; t->down = -1; lg_invalidate(w, 0, 1);
            if (i == dn && i >= 0) {
                ltbb *b = &t->b[i];
                if ((b->sty & 6) == 2) b->st ^= 1;
                else if ((b->sty & 6) == 6) b->st |= 1;
                if (w->parent) lg_send(w->parent, 0x111, (uint64_t)(uint16_t)b->cmd, (int64_t)(uintptr_t)w);
            }
        }
        return 0;
    case 0x205: lvntf(w, -5, (uint8_t[32]){0}); return 0;
    case 0xf: {
        uint8_t ps[72]; gdc *d = w_user32_BeginPaint(w, ps);
        if (!d) return 0;
        lg_dc_font(d, ui_font());
        int om = lg_look_omarchy();
        uint32_t tbface = om ? lg_syscolor_rgb(15) : 0xf0f0f0;
        uint32_t tbedge = om ? lg_syscolor_rgb(6) : 0xc8c8c8;
        uint32_t tbtxt = om ? lg_syscolor_rgb(18) : 0;
        uint32_t tbdim = om ? lg_syscolor_rgb(17) : 0x909090;
        uint32_t tbhi = om ? lg_syscolor_rgb(13) : 0xf7e4cc;
        uint32_t tbhit = om ? lg_syscolor_rgb(14) : 0;
        lg_fill_rect(d, 0, 0, w->cw, w->ch, tbface);
        int list = (w->style & 0x1000) != 0, iw = dpi_px(t->iw), ih = dpi_px(t->ih);
        for (i = 0; i < t->n; i++) {
            ltbb *b = &t->b[i]; if (b->st & 8) continue;
            tb_rect(w, t, i, r);
            if (b->sty & 1) { lg_fill_rect(d, (r[0] + r[2]) / 2, r[1] + 3, 1, r[3] - r[1] - 6, tbedge); continue; }
            int en = b->st & 4, on = (b->st & 3) || t->down == i;
            int lit = on || (t->hot == i && en);
            uint32_t bg = lit ? (om ? (on ? tbhi : lg_syscolor_rgb(5)) : (on ? 0xf7e4cc : 0xfbf1e5)) : tbface;
            if (lit) ctl_box(d, r[0], r[1], r[2], r[3], bg, om ? (on ? tbhi : tbedge) : (on ? 0xe8b27a : 0xf0d5b8));
            int has_txt = t->maxrows != 0 && b->s && b->s[0] && b->w;
            int under = has_txt && b->img >= 0 && !list;
            int x = under ? r[0] + (r[2] - r[0] - iw) / 2
                          : r[0] + (has_txt ? dpi_px(4) : (r[2] - r[0] - ((b->sty & 8) ? dpi_px(12) : 0) - iw) / 2);
            int y = under ? r[1] + 2 : r[1] + (r[3] - r[1] - ih) / 2;
            limg *l = (!en && t->dis) ? t->dis : t->il;
            if (l && b->img >= 0) limdraw(l, b->img & 0xffff, d, x, y);
            if (has_txt) {
                uint32_t fg = (om && on) ? tbhit : (en ? tbtxt : tbdim);
                lg_text_colors(d, fg, bg);
                if (under) {
                    int tw = tb_text_w(b->s);
                    lg_text(d, r[0] + imax_(2, (r[2] - r[0] - tw) / 2), y + ih + 2, b->s, -1);
                } else {
                    lg_text(d, b->img >= 0 ? x + iw + dpi_px(4) : r[0] + dpi_px(4), r[1] + imax_(2, (r[3] - r[1] - dpi_px(12)) / 2), b->s, -1);
                }
            }
            if (b->sty & 8) ctl_arrow(d, r[2] - dpi_px(7), (r[1] + r[3]) / 2, om ? (on ? tbhit : tbtxt) : 0x404040);
        }
        w_user32_EndPaint(w, ps); return 0; }
    }
    return m >= 0x400 ? 0 : lg_defp(w, m, wp, lp);
}

typedef struct { int st, cx, cyc, minx, miny, id, ideal; lgwin *k; int64_t data; int x, y, w, h; } lrbb;
typedef struct { lrbb b[64]; int n, h, in_lay; } lrbar;

static void rb_lay(lgwin *w, lrbar *t, int tell) {
    if (t->in_lay) return;
    t->in_lay = 1;
    int W_ = w->cw, x = 0, y = 0, rh = 0;
    for (int i = 0; i < t->n; i++) {
        lrbb *b = &t->b[i];
        if (b->st & 8) { if (b->k && (b->k->style & 0x10000000)) w_user32_ShowWindow(b->k, 0); continue; }
        int minb = dpi_px(22), minh = dpi_px(24);
        int eff_miny = b->miny > 0 ? b->miny : (lg_win(b->k) ? imax_(b->k->wh, minb) : minb);
        int h = imax_(imax_(eff_miny, b->cyc), minh), wd = imax_(b->cx, b->minx) + 8;
        if ((b->st & 1) && x) { x = 0; y += rh; rh = 0; }
        rh = imax_(rh, h); b->x = x; b->y = y; b->h = h;
        int last = 1;
        for (int j = i + 1; j < t->n; j++) if (!(t->b[j].st & 8)) { last = (t->b[j].st & 1) != 0; break; }
        b->w = last ? imax_(0, W_ - x) : wd;
        x += b->w;
    }
    int h = y + rh + 2;
    for (int i = 0; i < t->n; i++) {
        lrbb *b = &t->b[i];
        if ((b->st & 8) || !lg_win(b->k)) continue;
        if (!(b->k->style & 0x10000000)) w_user32_ShowWindow(b->k, 5);
        int eff_miny = b->miny > 0 ? b->miny : imax_(b->k->wh, dpi_px(22));
        int kh = imin_(eff_miny, b->h);
        w_user32_SetWindowPos(b->k, 0, b->x + 4, b->y + (b->h - kh) / 2, imax_(0, b->w - 6), kh, 4);
    }
    if (h != t->h) {
        t->h = h;
        if (tell) {
            if (!(w->style & 8) && w->parent) w_user32_SetWindowPos(w, 0, 0, 0, W_, h, 6);
            uint8_t nb[32] = {0}; lvntf(w, -831, nb);                   /* RBN_HEIGHTCHANGE */
        }
    }
    t->in_lay = 0;
    lg_invalidate(w, 0, 1);
}
static void rb_get(lrbb *b, const uint8_t *p) {
    uint32_t mk = l32(p, 4);
    if (mk & 1) b->st = (int)l32(p, 8);
    if (mk & 0x10) b->k = lg_win((void *)(uintptr_t)l64(p, 40));
    if (mk & 0x20) {
        b->minx = (int)l32(p, 48); b->miny = (int)l32(p, 52);
        if (l32(p, 0) >= 92) b->cyc = imax_(0, (b->st & 0x40) ? (int)l32(p, 76) : 0);
    }
    if (mk & 0x40) b->cx = (int)l32(p, 56);
    if (mk & 0x100) b->id = (int)l32(p, 72);
    if (mk & 0x200) b->ideal = (int)l32(p, 88);
    if (mk & 0x400) b->data = (int64_t)l64(p, 96);
}
static int64_t WINAPI64 rebar_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp) {
    lgwin *w = hw; lrbar *t = w->ctl;
    if (!t) { if (m == 0x81) w->ctl = calloc(1, sizeof *t); return lg_defp(w, m, wp, lp); }
    switch (m) {
    case 0x82: free(t); return 0;
    case 0x401: case 0x40a:                                            /* RB_INSERTBANDA / W */
        if (t->n < 64 && lp) {
            int at = ((int)wp < 0 || (int)wp > t->n) ? t->n : (int)wp;
            memmove(t->b + at + 1, t->b + at, sizeof(lrbb) * (size_t)(t->n - at));
            memset(&t->b[at], 0, sizeof(lrbb));
            rb_get(&t->b[at], (const uint8_t *)(uintptr_t)lp);
            if (t->b[at].k && t->b[at].k->parent != w) w_user32_SetParent(t->b[at].k, w);
            t->n++; rb_lay(w, t, 1);
        }
        return 1;
    case 0x402:                                                        /* RB_DELETEBAND */
        if (wp < (uint64_t)t->n) {
            memmove(t->b + wp, t->b + wp + 1, sizeof(lrbb) * (size_t)(t->n - wp - 1));
            t->n--; rb_lay(w, t, 1);
        }
        return 1;
    case 0x406: case 0x40b:                                            /* RB_SETBANDINFOA / W */
        if (wp < (uint64_t)t->n && lp) { rb_get(&t->b[wp], (const uint8_t *)(uintptr_t)lp); rb_lay(w, t, 1); }
        return 1;
    case 0x41c: case 0x41d:                                            /* RB_GETBANDINFOW / A */
        if (wp < (uint64_t)t->n && lp) {
            lrbb *b = &t->b[wp]; uint8_t *p = (uint8_t *)(uintptr_t)lp; uint32_t mk = l32(p, 4);
            if (mk & 1) *(int *)(p + 8) = b->st;
            if (mk & 0x10) *(void **)(p + 40) = b->k;
            if (mk & 0x20) { *(int *)(p + 48) = b->minx; *(int *)(p + 52) = b->miny; }
            if (mk & 0x40) *(int *)(p + 56) = b->w;
            if (mk & 0x100) *(int *)(p + 72) = b->id;
            if (mk & 0x200) *(int *)(p + 88) = b->ideal;
        }
        return 1;
    case 0x40c: return t->n;                                           /* RB_GETBANDCOUNT */
    case 0x40d: return 1;                                              /* RB_GETROWCOUNT */
    case 0x40e: case 0x41b: return t->h;                               /* RB_GETROWHEIGHT / RB_GETBARHEIGHT */
    case 0x409:                                                        /* RB_GETRECT */
        if (wp < (uint64_t)t->n && lp) {
            lrbb *b = &t->b[wp]; int32_t *r = (int32_t *)(uintptr_t)lp;
            r[0] = b->x; r[1] = b->y; r[2] = b->x + b->w; r[3] = b->y + b->h;
        }
        return 1;
    case 0x410: for (int i = 0; i < t->n; i++) if (t->b[i].id == (int)wp) return i; return -1;
    case 0x423:                                                        /* RB_SHOWBAND */
        if (wp < (uint64_t)t->n) { if (lp) t->b[wp].st &= ~8; else t->b[wp].st |= 8; rb_lay(w, t, 1); }
        return 1;
    case 0x422: if (lp) { int32_t *r = (int32_t *)(uintptr_t)lp; r[0] = 8; r[1] = 0; r[2] = 2; r[3] = 0; } return 0;
    case 0x417: { const int32_t *r = (const int32_t *)(uintptr_t)lp; if (r) w_user32_SetWindowPos(w, 0, r[0], r[1], r[2] - r[0], t->h > 0 ? t->h : r[3] - r[1], 4); return 1; }
    case 0x404: case 0x403: case 0x427: case 0x41e: case 0x41f: return 1;
    case 5: rb_lay(w, t, 1); return 0;
    case 0x46:
        if (!(w->style & 4) && lp) {
            uint32_t fl = l32((const void *)(uintptr_t)lp, 32);
            if (!(fl & 1) && t->h > 0) *(int32_t *)((uint8_t *)(uintptr_t)lp + 28) = t->h;
        }
        return 0;
    case 0x4e: case 0x111: case 0x2b: case 0x133: case 0x134: case 0x138:
        return w->parent ? lg_send(w->parent, m, wp, lp) : 0;
    case 0x14: return 1;
    case 0xf: {
        uint8_t ps[72]; gdc *d = w_user32_BeginPaint(w, ps);
        if (!d) return 0;
        lg_fill_rect(d, 0, 0, w->cw, w->ch, lg_look_omarchy() ? lg_syscolor_rgb(15) : 0xf0f0f0);
        w_user32_EndPaint(w, ps); return 0; }
    }
    return m >= 0x400 ? 0 : lg_defp(w, m, wp, lp);
}

typedef struct {
    uint16_t **it; int64_t *data; int *img, *indent;
    int n, cap, cur, drop, drop_h, shown_drop, hot, top, edit_changed;
    uint16_t *text; lgwin *ed; limg *il; uint32_t exs;
} cex_st;

static lgwin *g_cex_drop;

static void cex_sync_ed(cex_st *c, const uint16_t *s) {
    free(c->text); c->text = u16dup(s ? s : u"");
    c->edit_changed = 0;
    if (c->ed) lg_send(c->ed, 0xc, 0, (int64_t)(uintptr_t)(c->text ? c->text : u""));
}
static int cex_insert(cex_st *c, int at, const uint16_t *s, int64_t data, int img, int indent) {
    if (at < 0 || at > c->n) at = c->n;
    if (c->n == c->cap) {
        c->cap = c->cap * 2 + 8;
        c->it = realloc(c->it, sizeof(void *) * (size_t)c->cap);
        c->data = realloc(c->data, sizeof(int64_t) * (size_t)c->cap);
        c->img = realloc(c->img, sizeof(int) * (size_t)c->cap);
        c->indent = realloc(c->indent, sizeof(int) * (size_t)c->cap);
    }
    memmove(c->it + at + 1, c->it + at, sizeof(void *) * (size_t)(c->n - at));
    memmove(c->data + at + 1, c->data + at, sizeof(int64_t) * (size_t)(c->n - at));
    memmove(c->img + at + 1, c->img + at, sizeof(int) * (size_t)(c->n - at));
    memmove(c->indent + at + 1, c->indent + at, sizeof(int) * (size_t)(c->n - at));
    c->it[at] = u16dup(s ? s : u""); c->data[at] = data; c->img[at] = img; c->indent[at] = indent; c->n++;
    if (c->cur >= at) c->cur++;
    return at;
}
static int cex_delete(cex_st *c, int i) {
    if (i < 0 || i >= c->n) return -1;
    free(c->it[i]);
    memmove(c->it + i, c->it + i + 1, sizeof(void *) * (size_t)(c->n - i - 1));
    memmove(c->data + i, c->data + i + 1, sizeof(int64_t) * (size_t)(c->n - i - 1));
    memmove(c->img + i, c->img + i + 1, sizeof(int) * (size_t)(c->n - i - 1));
    memmove(c->indent + i, c->indent + i + 1, sizeof(int) * (size_t)(c->n - i - 1));
    c->n--;
    if (c->cur == i) c->cur = -1; else if (c->cur > i) c->cur--;
    return c->n;
}
static void cex_cmd(lgwin *w, int nc) {
    if (!lg_win(w) || !w->parent) return;
    lg_send(w->parent, 0x111, ((uint64_t)(uint16_t)nc << 16) | (uint16_t)w_user32_GetDlgCtrlID(w), (int64_t)(uintptr_t)w);
}
static void cex_notify_begin_edit(lgwin *w) {
    if (!lg_win(w) || !w->parent) return;
    uint8_t nb[32] = {0};
    int id = w_user32_GetDlgCtrlID(w);
    uint32_t code = (uint32_t)-804; /* CBEN_BEGINEDIT */
    memcpy(nb, &w, 8);
    *(uint64_t *)(nb + 8) = (uint64_t)id;
    memcpy(nb + 16, &code, 4);
    lg_send(w->parent, 0x4e, (uint64_t)id, (int64_t)(uintptr_t)nb);
}
static void cex_end_edit(lgwin *w, int why) {
    if (!lg_win(w) || wcsicmp_a(w->cls, "ComboBoxEx32") != 0) return;
    cex_st *c = w->ctl;
    if (!c) return;
    uint8_t nb[560] = {0};
    int id = w_user32_GetDlgCtrlID(w);
    uint32_t code = (uint32_t)-806; /* CBEN_ENDEDITW */
    memcpy(nb, &w, 8);
    *(uint64_t *)(nb + 8) = (uint64_t)id;
    memcpy(nb + 16, &code, 4);
    int32_t changed = c->edit_changed;
    int32_t sel = c->cur;
    memcpy(nb + 24, &changed, 4);
    memcpy(nb + 28, &sel, 4);
    uint16_t *txt = (uint16_t *)(nb + 32);
    if (c->ed) lg_send(c->ed, 0xd, 260, (int64_t)(uintptr_t)txt);
    else if (c->text) u16copy(txt, c->text, 260);
    int32_t iwhy = why;
    memcpy(nb + 552, &iwhy, 4);
    c->edit_changed = 0;
    if (w->parent) lg_send(w->parent, 0x4e, (uint64_t)id, (int64_t)(uintptr_t)nb);
}
static void cex_drop_geom(lgwin *w, lgwin **out_top, int *rx, int *ry, int *rw, int *rh, int *rows) {
    cex_st *c = w->ctl;
    lgwin *top = w; int ox = 0, oy = 0;
    while (top->parent) { ox += top->x; oy += top->y; top = top->parent; }
    oy += top->mh;
    if (out_top) *out_top = top;
    int x = ox, y = oy + w->ch;
    int W_ = imax_(w->cw, dpi_px(160));
    if (x + W_ > top->cw) W_ = imax_(dpi_px(80), top->cw - x);
    int sh = top->ch + top->mh;
    int avail = imax_(CB_ITEM_H + 2, sh - y - 4);
    int maxr = c->drop > 0 ? c->drop : 16;
    int r = imin_(c->n, imin_(maxr, imax_(1, (avail - 2) / CB_ITEM_H)));
    if (rx) *rx = x;
    if (ry) *ry = y;
    if (rw) *rw = W_;
    if (rh) *rh = r * CB_ITEM_H + 2;
    if (rows) *rows = r;
}
static void cex_close_drop(lgwin *w, int confirmed) {
    if (!lg_win(w)) { g_cex_drop = 0; return; }
    cex_st *c = w->ctl;
    if (!c || !c->shown_drop) { if (g_cex_drop == w) g_cex_drop = 0; return; }
    lgwin *top = 0;
    cex_drop_geom(w, &top, 0, 0, 0, 0, 0);
    c->shown_drop = 0;
    if (g_cex_drop == w) g_cex_drop = 0;
    if (lg_win(top)) { top->pxdirty = 1; lg_invalidate(top, 0, 1); }
    if (confirmed && c->hot >= 0 && c->hot < c->n) {
        c->cur = c->hot;
        cex_sync_ed(c, c->it[c->cur]);
        cex_cmd(w, 9);  /* CBN_SELENDOK */
        if (lg_win(w)) cex_cmd(w, 1);  /* CBN_SELCHANGE */
        if (lg_win(w)) cex_cmd(w, 8);  /* CBN_CLOSEUP */
    } else {
        cex_cmd(w, 10); /* CBN_SELENDCANCEL */
        if (lg_win(w)) cex_cmd(w, 8);  /* CBN_CLOSEUP */
    }
    if (lg_win(w)) lg_invalidate(w, 0, 1);
}
static void cex_open_drop(lgwin *w) {
    if (!lg_win(w)) return;
    cex_st *c = w->ctl;
    if (!c || c->shown_drop) return;
    if (g_cex_drop && g_cex_drop != w) cex_close_drop(g_cex_drop, 0);
    cex_cmd(w, 7); /* CBN_DROPDOWN */
    if (!lg_win(w)) return;
    c = w->ctl;
    if (!c || c->n <= 0 || c->shown_drop) return;
    c->shown_drop = 1;
    g_cex_drop = w;
    c->hot = (c->cur >= 0 && c->cur < c->n) ? c->cur : 0;
    c->top = 0;
    lgwin *top = 0; int rows = 1;
    cex_drop_geom(w, &top, 0, 0, 0, 0, &rows);
    if (c->hot >= rows) c->top = imin_(c->hot - rows + 1, imax_(0, c->n - rows));
    if (lg_win(top)) { top->pxdirty = 1; lg_invalidate(top, 0, 0); }
    lg_invalidate(w, 0, 1);
}
static void cex_toggle_drop(lgwin *w) {
    if (!lg_win(w)) return;
    cex_st *c = w->ctl;
    if (!c) return;
    if (c->shown_drop) cex_close_drop(w, 0);
    else cex_open_drop(w);
}

int lg_cb_drop_active(void) { return lg_win(g_cex_drop) && g_cex_drop->ctl && ((cex_st *)g_cex_drop->ctl)->shown_drop; }
void lg_cb_drop_cancel(void) { if (lg_cb_drop_active()) cex_close_drop(g_cex_drop, 0); }
void lg_cb_drop_paint(lgwin *w) {
    if (!lg_cb_drop_active()) return;
    cex_st *c = g_cex_drop->ctl;
    lgwin *top = 0; int rx = 0, ry = 0, rw = 0, rh = 0, rows = 0;
    cex_drop_geom(g_cex_drop, &top, &rx, &ry, &rw, &rh, &rows);
    if (top != w || rows <= 0) return;
    gdc *d = lg_dc_window(w);
    if (!d) return;
    lg_dc_font(d, ui_font());
    ctl_box(d, rx, ry, rx + rw, ry + rh, 0xffffff, 0x808080);
    int has_sb = (c->n > rows && rw > 14);
    int tr = rx + (has_sb ? rw - 9 : rw - 4);
    int hl = (c->hot >= 0 && c->hot < c->n) ? c->hot : c->cur;
    for (int r = 0; r < rows && c->top + r < c->n; r++) {
        int i = c->top + r;
        int iy = ry + 1 + r * CB_ITEM_H;
        int rw_in = has_sb ? rw - 8 : rw - 2;
        if (i == hl) { lg_fill_rect(d, rx + 1, iy, rw_in, CB_ITEM_H, 0x0078d7); lg_text_colors(d, 0xffffff, 0x0078d7); }
        else lg_text_colors(d, 0, 0xffffff);
        int ind = (c->indent ? c->indent[i] : 0) * dpi_px(10);
        int tx = rx + dpi_px(4) + ind;
        if (c->il && (uint64_t)c->il > 0x10000 && c->il->kind == 11 && c->img && c->img[i] >= 0) {
            int dw = dpi_px(c->il->cx), dh = dpi_px(c->il->cy);
            limdraw(c->il, c->img[i], d, tx, iy + imax_(0, (CB_ITEM_H - dh) / 2));
            tx += dw + dpi_px(4);
        }
        if (c->it[i]) {
            int32_t rc[4] = {tx, iy + 1, imax_(tx, tr), iy + CB_ITEM_H};
            lg_text_clip(d, tx, iy + dpi_px(2), c->it[i], -1, rc);
        }
    }
    if (has_sb) {
        int th = rh - 2;
        int bh2 = imax_(10, th * rows / c->n);
        int by = ry + 1 + (th - bh2) * c->top / imax_(1, c->n - rows);
        lg_fill_rect(d, rx + rw - 7, ry + 1, 6, th, 0xf0f0f0);
        lg_fill_rect(d, rx + rw - 6, by, 4, bh2, 0xa0a0a0);
    }
    lg_dc_free(d);
}
int lg_cb_drop_hover(lgwin *t, int sx, int sy) {
    if (!lg_cb_drop_active()) return 0;
    cex_st *c = g_cex_drop->ctl;
    lgwin *top = 0; int rx = 0, ry = 0, rw = 0, rh = 0, rows = 0;
    cex_drop_geom(g_cex_drop, &top, &rx, &ry, &rw, &rh, &rows);
    if (t != top || sx < rx || sx >= rx + rw || sy < ry || sy >= ry + rh) return 0;
    int r = (sy - (ry + 1)) / CB_ITEM_H;
    if (r >= 0 && r < rows && c->top + r < c->n && c->hot != c->top + r) {
        c->hot = c->top + r;
        top->pxdirty = 1;
    }
    return 1;
}
int lg_cb_drop_click(lgwin *t, int btn, int down, int sx, int sy) {
    (void)btn;
    if (!lg_cb_drop_active() || !down) return 0;
    cex_st *c = g_cex_drop->ctl;
    lgwin *top = 0; int rx = 0, ry = 0, rw = 0, rh = 0, rows = 0;
    cex_drop_geom(g_cex_drop, &top, &rx, &ry, &rw, &rh, &rows);
    if (t != top) { cex_close_drop(g_cex_drop, 0); return 0; }
    if (sx >= rx && sx < rx + rw && sy >= ry && sy < ry + rh) {
        int r = (sy - (ry + 1)) / CB_ITEM_H;
        if (sx >= rx + 1 && sx < rx + rw - 1 && r >= 0 && r < rows && c->top + r < c->n) {
            c->hot = c->top + r;
            cex_close_drop(g_cex_drop, 1);
        }
        return 1;
    }
    if (sx >= rx && sx < rx + g_cex_drop->cw && sy >= ry - g_cex_drop->ch && sy < ry) {
        cex_close_drop(g_cex_drop, 0);
        return 1;
    }
    cex_close_drop(g_cex_drop, 0);
    return 0;
}
int lg_cb_drop_wheel(lgwin *t, int notches) {
    if (!lg_cb_drop_active()) return 0;
    cex_st *c = g_cex_drop->ctl;
    lgwin *top = 0; int rows = 0;
    cex_drop_geom(g_cex_drop, &top, 0, 0, 0, 0, &rows);
    if (t != top) return 0;
    int maxtop = imax_(0, c->n - rows);
    int nt = imax_(0, imin_(maxtop, c->top + (notches > 0 ? -3 : 3)));
    if (nt != c->top) { c->top = nt; top->pxdirty = 1; }
    return 1;
}
int lg_cb_drop_key(uint32_t vk) {
    if (!lg_cb_drop_active()) return 0;
    cex_st *c = g_cex_drop->ctl;
    lgwin *top = 0; int rows = 0;
    cex_drop_geom(g_cex_drop, &top, 0, 0, 0, 0, &rows);
    if (vk == 0x26 || vk == 0x28) {
        int d = (vk == 0x28) ? 1 : -1;
        int nh = c->hot < 0 ? 0 : (c->hot + d + c->n) % c->n;
        c->hot = nh;
        if (c->hot < c->top) c->top = c->hot;
        if (c->hot >= c->top + rows) c->top = c->hot - rows + 1;
        if (lg_win(top)) top->pxdirty = 1;
        return 1;
    }
    if (vk == 0x0d) { cex_close_drop(g_cex_drop, 1); return 1; }
    if (vk == 0x1b || vk == 0x73) { cex_close_drop(g_cex_drop, 0); return 1; }
    return 0;
}

static int64_t WINAPI64 comboex_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp) {
    lgwin *w = hw; cex_st *c = w->ctl;
    if (!c) {
        if (m == 0x81) {
            c = w->ctl = calloc(1, sizeof *c);
            c->cur = -1; c->hot = -1; c->cap = 8;
            c->it = calloc((size_t)c->cap, sizeof(void *));
            c->data = calloc((size_t)c->cap, sizeof(int64_t));
            c->img = calloc((size_t)c->cap, sizeof(int));
            c->indent = calloc((size_t)c->cap, sizeof(int));
            if (w->title[0]) c->text = u16dup(w->title);
            return 1;
        }
        return lg_defp(w, m, wp, lp);
    }
    if (m >= 0x401 && m <= 0x40f) {
        switch (m) {
        case 0x406: return (int64_t)(uintptr_t)w;                         /* CBEM_GETCOMBOCONTROL */
        case 0x407: return (int64_t)(uintptr_t)c->ed;                      /* CBEM_GETEDITCONTROL */
        case 0x402: { limg *o = c->il; c->il = (limg *)(uintptr_t)lp; lg_invalidate(w, 0, 1); return (int64_t)(uintptr_t)o; }
        case 0x403: return (int64_t)(uintptr_t)c->il;
        case 0x404: return cex_delete(c, (int)wp);                         /* CBEM_DELETEITEM */
        case 0x40a: return c->edit_changed;                                /* CBEM_HASEDITCHANGED */
        case 0x40e: { uint32_t o = c->exs; c->exs = wp ? (o & ~(uint32_t)wp) | ((uint32_t)lp & (uint32_t)wp) : (uint32_t)lp; return o; }
        case 0x409: return c->exs;
        case 0x401: case 0x40b: {                                          /* CBEM_INSERTITEMA / W */
            const uint8_t *it = (const uint8_t *)(uintptr_t)lp; if (!it) return -1;
            uint32_t mk = l32(it, 0); int64_t at = (int64_t)l64(it, 8);
            const void *s = (mk & 1) ? (const void *)(uintptr_t)l64(it, 16) : 0;
            if ((uint64_t)s == ~0ull) s = 0;
            int img = (mk & 2) ? (int)l32(it, 28) : -1;
            int ind = (mk & 0x10) ? imax_(0, (int)l32(it, 40)) : 0;
            int64_t dt = (mk & 0x20) ? (int64_t)l64(it, 48) : 0;
            uint16_t tmp[512]; const uint16_t *ws = u"";
            if (s && m == 0x401) { u16_from_a(tmp, s, 512); ws = tmp; } else if (s) ws = s;
            int r = cex_insert(c, (int)at, ws, dt, img, ind);
            lg_invalidate(w, 0, 1); return r; }
        case 0x405: case 0x40c: {                                          /* CBEM_SETITEMA / W */
            const uint8_t *it = (const uint8_t *)(uintptr_t)lp; if (!it) return 0;
            uint32_t mk = l32(it, 0); int64_t at = (int64_t)l64(it, 8);
            const void *s = (mk & 1) ? (const void *)(uintptr_t)l64(it, 16) : 0;
            if ((uint64_t)s == ~0ull) s = 0;
            uint16_t tmp[512]; const uint16_t *ws = 0;
            if (s && m == 0x405) { u16_from_a(tmp, s, 512); ws = tmp; } else if (s) ws = s;
            int k = (at < 0) ? c->cur : (int)at;
            if (at < 0) { if (ws) cex_sync_ed(c, ws); lg_invalidate(w, 0, 1); return 1; }
            if (k >= 0 && k < c->n) {
                if (ws) { free(c->it[k]); c->it[k] = u16dup(ws); }
                if (mk & 2) c->img[k] = (int)l32(it, 28);
                if (mk & 0x10) c->indent[k] = imax_(0, (int)l32(it, 40));
                if (mk & 0x20) c->data[k] = (int64_t)l64(it, 48);
                if (k == c->cur && ws) cex_sync_ed(c, ws);
                lg_invalidate(w, 0, 1); return 1;
            }
            return 0; }
        case 0x40d: {                                                      /* CBEM_GETITEMW */
            uint8_t *it = (uint8_t *)(uintptr_t)lp; if (!it) return 0;
            uint32_t mk = l32(it, 0); int64_t at = (int64_t)l64(it, 8);
            const uint16_t *s = (at >= 0 && at < c->n) ? c->it[at] : c->text;
            if ((mk & 1) && l64(it, 16)) {
                int cap = (int)l32(it, 24), k = u16_len(s);
                if (cap > 0) {
                    if (k > cap - 1) k = cap - 1;
                    if (k > 0) memcpy((void *)(uintptr_t)l64(it, 16), s, (size_t)k * 2);
                    ((uint16_t *)(uintptr_t)l64(it, 16))[k] = 0;
                }
            }
            if ((mk & 2) && at >= 0 && at < c->n) { int32_t iv = c->img[at]; memcpy(it + 28, &iv, 4); }
            if ((mk & 0x10) && at >= 0 && at < c->n) { int32_t idv = c->indent[at]; memcpy(it + 40, &idv, 4); }
            if ((mk & 0x20) && at >= 0 && at < c->n) memcpy(it + 48, &c->data[at], 8);
            return 1; }
        }
        return 0;
    }
    switch (m) {
    case 1:                                                            /* WM_CREATE */
        if ((w->style & 3) != 3) {
            c->ed = create_win(0, "Edit", "", 0x50000080u | (w->style & 0x08000000u),
                               2, 2, imax_(1, w->cw - dpi_px(19)), imax_(1, w->ch - 4), w, (void *)1001, w->inst, 0, 1);
            if (c->ed && c->text) lg_send(c->ed, 0xc, 0, (int64_t)(uintptr_t)c->text);
        }
        return 0;
    case 0x82:
        if (g_cex_drop == w) g_cex_drop = 0;
        for (int i = 0; i < c->n; i++) free(c->it[i]);
        free(c->it); free(c->data); free(c->img); free(c->indent); free(c->text); free(c); return 0;
    case 0x14: return 1;
    case 5:
        if (c->ed) w_user32_SetWindowPos(c->ed, 0, 2, 2, imax_(1, w->cw - dpi_px(19)), imax_(1, w->ch - 4), 4);
        lg_invalidate(w, 0, 1); return 0;
    case 0x46:
        if (lp) {
            uint32_t fl = l32((const void *)(uintptr_t)lp, 32);
            int32_t req = (int32_t)l32((const void *)(uintptr_t)lp, 28);
            if (req > 0) c->drop_h = req;
            if (!(fl & 1)) *(int32_t *)((uint8_t *)(uintptr_t)lp + 28) = CB_CLOSED_H;
        }
        return 0;
    case 0x30: if (c->ed) lg_send(c->ed, m, wp, lp); return 0;
    case 0xa: if (c->ed) w_user32_EnableWindow(c->ed, (int)wp); lg_invalidate(w, 0, 1); return 0;
    case 7: if (c->ed && !c->shown_drop) { lg_focus_set(c->ed); return 0; } break;
    case 8: if (c->shown_drop) cex_close_drop(w, 0); return 0;
    case 0xc:
        c->cur = -1; cex_sync_ed(c, (const uint16_t *)(uintptr_t)lp);
        lg_invalidate(w, 0, 1); return 1;
    case 0xd:
        if (c->ed) return lg_send(c->ed, m, wp, lp);
        { const uint16_t *s = (c->cur >= 0 && c->cur < c->n) ? c->it[c->cur] : c->text;
          int n = (int)wp, k = u16_len(s); if (n <= 0) return 0; if (k > n - 1) k = n - 1;
          if (k > 0) memcpy((void *)(uintptr_t)lp, s, (size_t)k * 2); ((uint16_t *)(uintptr_t)lp)[k] = 0; return k; }
    case 0xe:
        if (c->ed) return lg_send(c->ed, m, wp, lp);
        return u16_len((c->cur >= 0 && c->cur < c->n) ? c->it[c->cur] : c->text);
    case 0x111:
        if (c->ed && lp == (int64_t)(uintptr_t)c->ed) {
            int k = (int)(wp >> 16);
            if (k == 0x300) c->edit_changed = 1;
            int nc = k == 0x300 ? 5 : k == 0x400 ? 6 : k == 0x100 ? 3 : k == 0x200 ? 4 : 0;
            if (nc) cex_cmd(w, nc);
            if (k == 0x100) cex_notify_begin_edit(w);
            else if (k == 0x200 && g_cex_drop != w) cex_end_edit(w, 1);
        }
        return 0;
    case 0x140: case 0x141: case 0x142:
        if (c->ed) {
            if (m == 0x142) return lg_send(c->ed, 0xb1, (uint16_t)lp, (int64_t)(int16_t)(lp >> 16));
            if (m == 0x141) return lg_send(c->ed, 0xc5, wp, 0);
            return lg_send(c->ed, 0xb0, wp, lp);
        }
        return 0;
    case 0x143: { int r = cex_insert(c, -1, (const uint16_t *)(uintptr_t)lp, 0, -1, 0); lg_invalidate(w, 0, 1); return r; }
    case 0x14a: { int r = cex_insert(c, (int)wp, (const uint16_t *)(uintptr_t)lp, 0, -1, 0); lg_invalidate(w, 0, 1); return r; }
    case 0x144: { int r = cex_delete(c, (int)wp); lg_invalidate(w, 0, 1); return r; }
    case 0x146: return c->n;                                           /* CB_GETCOUNT */
    case 0x147: return c->cur;                                         /* CB_GETCURSEL */
    case 0x148: {                                                      /* CB_GETLBTEXT */
        int i = (int)wp; if (i < 0 || i >= c->n || !lp) return -1;
        int k = u16_len(c->it[i]); memcpy((void *)(uintptr_t)lp, c->it[i], (size_t)(k + 1) * 2); return k; }
    case 0x149: return wp < (uint64_t)c->n ? u16_len(c->it[wp]) : -1;  /* CB_GETLBTEXTLEN */
    case 0x14b:                                                        /* CB_RESETCONTENT */
        for (int i = 0; i < c->n; i++) free(c->it[i]);
        c->n = 0; c->cur = -1;
        lg_invalidate(w, 0, 1); return 0;
    case 0x14e:                                                        /* CB_SETCURSEL */
        c->cur = ((int)wp >= 0 && (int)wp < c->n) ? (int)wp : -1;
        if (c->cur >= 0) cex_sync_ed(c, c->it[c->cur]);
        lg_invalidate(w, 0, 1); return c->cur;
    case 0x14c: case 0x14d: case 0x158: {                              /* CB_FINDSTRING / SELECTSTRING / EXACT */
        const uint16_t *s = (const uint16_t *)(uintptr_t)lp; if (!s || !c->n) return -1;
        int k = u16_len(s), start = (int)wp;
        for (int j = 1; j <= c->n; j++) {
            int idx = (start + j) % c->n; if (idx < 0) idx += c->n;
            int eq = (m == 0x158) ? (wcscmp_l(c->it[idx], s) == 0) : u16starts(c->it[idx], s);
            if (eq && (m != 0x158 || u16_len(c->it[idx]) == k)) {
                if (m == 0x14d) { c->cur = idx; cex_sync_ed(c, c->it[idx]); lg_invalidate(w, 0, 1); }
                return idx;
            }
        }
        return -1; }
    case 0x14f: if (wp) cex_open_drop(w); else cex_close_drop(w, 0); return 1;
    case 0x150: return wp < (uint64_t)c->n ? c->data[wp] : -1;
    case 0x151: if (wp < (uint64_t)c->n) { c->data[wp] = lp; return 1; } return -1;
    case 0x152: if (lp) { w_user32_GetWindowRect(w, (int32_t *)(uintptr_t)lp); return 1; } return 0;
    case 0x154: case 0x159: return CB_ITEM_H;
    case 0x157: return c->shown_drop;
    case 0x15f: return c->drop;
    case 0x160: c->drop = (int)wp; return 1;
    case 0x100:
        if (wp == 0x73) { cex_toggle_drop(w); return 0; }
        return lg_defp(w, m, wp, lp);
    case 0x201: case 0x203: {
        int x = (int16_t)lp;
        if (c->ed && x < w->cw - dpi_px(18)) { lg_focus_set(c->ed); return 0; }
        cex_toggle_drop(w);
        return 0; }
    case 0xf: {
        uint8_t ps[72]; gdc *d = w_user32_BeginPaint(w, ps);
        if (!d) return 0;
        lg_dc_font(d, ui_font());
        int W = w->cw, H = w->ch, bh = H > CB_CLOSED_H ? CB_CLOSED_H : H, bw = dpi_px(16);
        int om = lg_look_omarchy();
        uint32_t cwin = om ? lg_syscolor_rgb(5) : 0xffffff;
        uint32_t ctxt = om ? lg_syscolor_rgb(8) : 0;
        uint32_t cedge = om ? lg_syscolor_rgb(6) : 0x808080;
        uint32_t cface = om ? lg_syscolor_rgb(15) : 0xd4d0c8;
        ctl_box(d, 0, 0, W, bh, cwin, cedge);
        if (!c->ed) {
            const uint16_t *s = (c->cur >= 0 && c->cur < c->n) ? c->it[c->cur] : c->text;
            lg_text_colors(d, ctxt, cwin);
            if (s) lg_text(d, dpi_px(lg_pad_ui()), dpi_px(2), s, -1);
        }
        lg_fill_rect(d, W - bw - 1, 1, bw, bh - 2, cface);
        lg_fill_rect(d, W - bw - 1, 1, 1, bh - 2, om ? cedge : 0xffffff);
        ctl_arrow(d, W - bw / 2 - 1, bh / 2, ctxt);
        w_user32_EndPaint(w, ps); return 0; }
    }
    return m >= 0x400 ? 0 : lg_defp(w, m, wp, lp);
}

typedef struct { int p[64], n, minh; uint16_t *s[64]; int fl[64]; } lstb;
static int64_t WINAPI64 status_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp) {
    lgwin *w = hw; lstb *t = w->ctl; int32_t r[4];
    if (!t) {
        if (m == 0x81) {
            t = w->ctl = calloc(1, sizeof *t); t->n = 1; t->p[0] = -1;
            if (w->title[0]) t->s[0] = u16dup(w->title);
        }
        return lg_defp(w, m, wp, lp);
    }
    switch (m) {
    case 0x82:
        for (int i = 0; i < 64; i++) free(t->s[i]);
        free(t); return 0;
    case 1: lg_send(w, 5, 0, 0); return 0;
    case 0x404:                                                        /* SB_SETPARTS */
        t->n = imin_(64, imax_(1, (int)wp));
        if (lp) memcpy(t->p, (const void *)(uintptr_t)lp, 4 * (size_t)t->n);
        lg_invalidate(w, 0, 1); return 1;
    case 0x406:                                                        /* SB_GETPARTS */
        if (lp) for (int i = 0; i < imin_((int)wp, t->n); i++) ((int *)(uintptr_t)lp)[i] = t->p[i];
        return t->n;
    case 0x407: if (lp) { int *o = (int *)(uintptr_t)lp; o[0] = 0; o[1] = 2; o[2] = 2; } return 1;
    case 0x408: t->minh = (int)wp; return 0;                           /* SB_SETMINHEIGHT */
    case 0x40a:                                                        /* SB_GETRECT */
        if (wp >= (uint64_t)t->n || !lp) return 0;
        w_user32_GetClientRect(w, r);
        { int x0 = wp ? t->p[wp - 1] : 0, x1 = t->p[wp] < 0 ? r[2] : t->p[wp];
          int32_t *q = (int32_t *)(uintptr_t)lp; q[0] = x0; q[1] = 2; q[2] = x1; q[3] = r[3]; }
        return 1;
    case 0x401: case 0x40b: {                                          /* SB_SETTEXTA / W */
        int i = (int)(wp & 255); if (i == 255) i = 0; if (i >= 64) return 0;
        free(t->s[i]); t->s[i] = 0;
        if (lp) {
            if (m == 0x40b) t->s[i] = u16dup((const uint16_t *)(uintptr_t)lp);
            else { uint16_t tmp[512]; u16_from_a(tmp, (const char *)(uintptr_t)lp, 512); t->s[i] = u16dup(tmp); }
        }
        t->fl[i] = (int)(wp & 0xff00); lg_invalidate(w, 0, 1); return 1; }
    case 0x40d: {                                                      /* SB_GETTEXTW */
        int i = (int)(wp & 63); const uint16_t *s = t->s[i] ? t->s[i] : u"";
        int k = u16_len(s); if (lp) memcpy((void *)(uintptr_t)lp, s, (size_t)(k + 1) * 2); return k; }
    case 0x40c: case 0x403: { int i = (int)(wp & 63); return t->s[i] ? u16_len(t->s[i]) : 0; }
    case 0xc:
        free(t->s[0]); t->s[0] = lp ? u16dup((const uint16_t *)(uintptr_t)lp) : 0;
        lg_invalidate(w, 0, 1); return 1;
    case 0x409: return 0;
    case 0x30: return 0;
    case 0x14: return 1;
    case 5:
        if (w->parent && !w->extra[0]) {
            w->extra[0] = 1;
            int h = imax_(dpi_px(20), t->minh + dpi_px(4));
            w_user32_SetWindowPos(w, 0, 0, w->parent->ch - h, w->parent->cw, h, 4);
            w->extra[0] = 0;
            lg_invalidate(w, 0, 1);
        }
        return 0;
    case 0x201: case 0x203: case 0x204: {
        uint8_t nb[64] = {0}; int lx = (int)(int16_t)lp, ly = (int)(int16_t)(lp >> 16);
        for (int i = 0; i < t->n; i++) if (t->p[i] < 0 || lx < t->p[i]) { *(int64_t *)(nb + 24) = i; break; }
        *(int *)(nb + 40) = lx; *(int *)(nb + 44) = ly;
        lvntf(w, m == 0x201 ? -2 : m == 0x203 ? -3 : -5, nb); return 0; }
    case 0xf: {
        uint8_t ps[72]; gdc *d = w_user32_BeginPaint(w, ps);
        if (!d) return 0;
        lg_dc_font(d, ui_font());
        int W = w->cw, H = w->ch;
        int om = lg_look_omarchy();
        uint32_t sface = om ? lg_syscolor_rgb(15) : 0xf0f0f0;
        uint32_t sedge = om ? lg_syscolor_rgb(6) : 0xd9d9d9;
        uint32_t stxt = om ? lg_syscolor_rgb(18) : 0;
        lg_fill_rect(d, 0, 0, W, H, sface);
        lg_fill_rect(d, 0, 0, W, 1, sedge);
        int x = 0;
        for (int i = 0; i < t->n; i++) {
            int x1 = t->p[i] < 0 ? W : t->p[i];
            if (t->fl[i] & 0x1000) {
                uint8_t di[64] = {0};
                *(uint32_t *)(di + 0) = 0; *(uint32_t *)(di + 4) = (uint32_t)w_user32_GetDlgCtrlID(w);
                *(uint32_t *)(di + 8) = (uint32_t)i; *(uint32_t *)(di + 12) = 1;
                *(void **)(di + 24) = w; *(void **)(di + 32) = d;
                int32_t rc[4] = {x, 2, x1, H}; memcpy(di + 40, rc, 16);
                memcpy(di + 56, &t->s[i], 8);
                if (w->parent) lg_send(w->parent, 0x2b, (uint64_t)(uint16_t)w_user32_GetDlgCtrlID(w), (int64_t)(uintptr_t)di);
            } else if (t->s[i]) {
                const uint16_t *s = t->s[i];
                while (*s == 9) s++;
                lg_text_colors(d, stxt, sface);
                lg_text(d, x + dpi_px(lg_pad_ui()), dpi_px(3), s, -1);
            }
            if (i < t->n - 1) lg_fill_rect(d, x1 - 1, 4, 1, H - 8, om ? sedge : 0xd0d0d0);
            x = x1;
        }
        w_user32_EndPaint(w, ps); return 0; }
    }
    return m >= 0x400 ? 0 : lg_defp(w, m, wp, lp);
}

W64(comctl32, CreateToolbarEx, void *, void *h, uint32_t st, uint32_t id, int nb, void *inst, uint64_t bid, const uint8_t *b, int n, int dx, int dy, int bx, int by, uint32_t sz_) {
    void *w = create_win(0, "ToolbarWindow32", "", st | 0x40000000u, 0, 0, 100, 26, h, (void *)(uintptr_t)id, inst, 0, 1);
    if (w) {
        lg_send(w, 0x41e, sz_ ? sz_ : 32, 0);
        if (bx > 0 && by > 0) lg_send(w, 0x420, 0, (int64_t)(((uint32_t)by << 16) | (uint16_t)bx));
        if (dx > 0 && dy > 0) lg_send(w, 0x41f, 0, (int64_t)(((uint32_t)dy << 16) | (uint16_t)dx));
        if (bid) { struct { void *inst; uint64_t id; } ab = {inst, bid}; lg_send(w, 0x413, nb > 0 ? (uint64_t)nb : 1, (int64_t)(uintptr_t)&ab); }
        if (b && n > 0) lg_send(w, 0x414, (uint64_t)n, (int64_t)(uintptr_t)b);
        lg_send(w, 0x421, 0, 0);
    }
    return w;
}
W64(comctl32, CreateStatusWindowW, void *, int st, const uint16_t *t, void *h, uint32_t id) {
    uint16_t cls[32]; u16_from_a(cls, "msctls_statusbar32", 32);
    return create_win(0, cls, t, (uint32_t)st | 0x40000000u, 0, 0, 100, 22, h, (void *)(uintptr_t)id, 0, 0, 0);
}
W64(comctl32, CreateStatusWindowA, void *, int st, const char *t, void *h, uint32_t id) {
    return create_win(0, "msctls_statusbar32", t, (uint32_t)st | 0x40000000u, 0, 0, 100, 22, h, (void *)(uintptr_t)id, 0, 0, 1);
}
/* ---- PropertySheet (COMCTL32) ------------------------------------------------------------------
 * Implements modal tabbed property sheets (Options / Properties dialogs) by creating a top-level
 * sheet window hosting a custom-drawn tab bar, bottom OK/Cancel/Apply/Help buttons, and child
 * #32770 pages built lazily with mkdlg_ex(). */
#define PS_MAX_PAGES 32
typedef struct {
    uint8_t raw[128];
    const uint8_t *tpl;
    void *inst;
    dlgproc_t proc;
    uint16_t title[128];
    int tab_x, tab_w;
    lgwin *hwnd;
} ps_page;

typedef struct {
    ps_page pages[PS_MAX_PAGES];
    int npages, cur, ended, applied;
    int64_t res;
    int margin, tab_h, pad, pane_w, pane_h;
    lgwin *btn_ok, *btn_cancel, *btn_apply, *btn_help;
} psheet_st;

static void ps_str_resolve(void *inst, uint64_t val, uint16_t *out, int cap) {
    if (!out || cap <= 0) return;
    out[0] = 0;
    if (!val) return;
    if (val < 0x10000) w_user32_LoadStringW(inst, (uint32_t)val, out, cap);
    else {
        const uint16_t *s = (const uint16_t *)(uintptr_t)val;
        int k = imin_(u16_len(s), cap - 1);
        if (k > 0) memcpy(out, s, (size_t)k * 2);
        out[k] = 0;
    }
}

static int64_t ps_notify(lgwin *sheet, lgwin *page, int code, int64_t lparam) {
    if (!lg_win(page)) return 0;
    uint8_t b[32] = {0};
    *(void **)(b + 0) = sheet;
    *(uint64_t *)(b + 8) = 0;
    *(uint32_t *)(b + 16) = (uint32_t)code;
    *(int64_t *)(b + 24) = lparam;
    return lg_send(page, 0x4e, 0, (int64_t)(uintptr_t)b);
}

static int ps_activate(lgwin *sheet, psheet_st *ps, int idx) {
    if (!ps || idx < 0 || idx >= ps->npages) return 0;
    if (ps->cur == idx && lg_win(ps->pages[idx].hwnd)) return 1;
    if (ps->cur >= 0 && ps->cur < ps->npages && lg_win(ps->pages[ps->cur].hwnd)) {
        if (ps_notify(sheet, ps->pages[ps->cur].hwnd, -201, 0)) return 0;   /* PSN_KILLACTIVE */
    }
    ps_page *np = &ps->pages[idx];
    if (!lg_win(np->hwnd)) {
        int x = ps->margin + ps->pad;
        int y = ps->margin + ps->tab_h + ps->pad;
        int pw = ps->pane_w - 2 * ps->pad;
        int ph = ps->pane_h - 2 * ps->pad;
        np->hwnd = mkdlg_ex(np->inst, np->tpl, sheet, np->proc, (int64_t)(uintptr_t)np->raw, 0, 1, x, y, pw, ph);
    }
    if (ps->cur >= 0 && ps->cur < ps->npages && lg_win(ps->pages[ps->cur].hwnd))
        w_user32_ShowWindow(ps->pages[ps->cur].hwnd, 0);
    ps->cur = idx;
    if (lg_win(np->hwnd)) {
        w_user32_ShowWindow(np->hwnd, 5);
        ps_notify(sheet, np->hwnd, -200, 0);                                /* PSN_SETACTIVE */
        lg_invalidate(np->hwnd, 0, 1);
        for (lgwin *k = np->hwnd->kids; k; k = k->next) if (k->shown) lg_invalidate(k, 0, 1);
    }
    lg_invalidate(sheet, 0, 1);
    return 1;
}

static int ps_do_apply(lgwin *sheet, psheet_st *ps, int is_ok) {
    if (ps->cur >= 0 && ps->cur < ps->npages && lg_win(ps->pages[ps->cur].hwnd)) {
        if (ps_notify(sheet, ps->pages[ps->cur].hwnd, -201, 0)) return 0;   /* PSN_KILLACTIVE */
    }
    for (int i = 0; i < ps->npages; i++) {
        if (!lg_win(ps->pages[i].hwnd)) continue;
        int64_t r = ps_notify(sheet, ps->pages[i].hwnd, -202, is_ok ? 1 : 0);   /* PSN_APPLY */
        if (r == 1 || r == 2) return 0;                                     /* PSNRET_INVALID* */
    }
    if (ps->btn_apply) { w_user32_EnableWindow(ps->btn_apply, 0); lg_invalidate(ps->btn_apply, 0, 1); }
    ps->applied = 1;
    if (is_ok) { ps->ended = 1; ps->res = 1; w_user32_ShowWindow(sheet, 0); }
    return 1;
}

static int64_t WINAPI64 psheet_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp) {
    lgwin *w = hw;
    psheet_st *ps = w->ctl;
    if (!ps) return lg_defp(w, m, wp, lp);
    switch (m) {
    case 0x14: return 1;                                                    /* WM_ERASEBKGND */
    case 0xf: {                                                             /* WM_PAINT */
        uint8_t psb[72]; gdc *d = w_user32_BeginPaint(w, psb);
        if (!d) return 0;
        lg_dc_font(d, ui_font());
        int W = w->cw, H = w->ch;
        lg_fill_rect(d, 0, 0, W, H, 0xf0f0f0);
        int M = ps->margin, th = ps->tab_h, px = M, py = M + th, pw = ps->pane_w, ph = ps->pane_h;
        lg_fill_rect(d, px, py, pw, ph, 0xf0f0f0);
        lg_fill_rect(d, px, py, pw, 1, 0xb0b0b0);
        lg_fill_rect(d, px, py + ph - 1, pw, 1, 0xb0b0b0);
        lg_fill_rect(d, px, py, 1, ph, 0xb0b0b0);
        lg_fill_rect(d, px + pw - 1, py, 1, ph, 0xb0b0b0);
        for (int i = 0; i < ps->npages; i++) {
            int tx = ps->pages[i].tab_x, tw = ps->pages[i].tab_w;
            int act = (i == ps->cur);
            int ty = act ? M : M + 2;
            int bh = act ? th + 1 : th - 2;
            uint32_t bg = act ? 0xf0f0f0 : 0xe2e2e2;
            lg_fill_rect(d, tx, ty, tw, bh, bg);
            lg_fill_rect(d, tx, ty, tw, 1, 0xb0b0b0);
            lg_fill_rect(d, tx, ty, 1, bh, 0xb0b0b0);
            lg_fill_rect(d, tx + tw - 1, ty, 1, bh, 0xb0b0b0);
            if (!act) lg_fill_rect(d, tx, py, tw, 1, 0xb0b0b0);
            int32_t sz[2] = {0, 0};
            const uint16_t *t = ps->pages[i].title;
            int tl = u16_len(t);
            if (tl > 0) {
                lg_text_size(d, t, tl, sz);
                lg_text_colors(d, act ? 0x000000 : 0x303030, bg);
                int lx = tx + imax_(4, (tw - sz[0]) / 2);
                int ly = ty + imax_(2, (th - 2 - sz[1]) / 2);
                int32_t cl[4] = {tx + 2, ty + 1, tx + tw - 2, ty + bh};
                lg_text_clip(d, lx, ly, t, tl, cl);
            }
        }
        w_user32_EndPaint(w, psb);
        return 0; }
    case 0x201: {                                                           /* WM_LBUTTONDOWN */
        int x = (int16_t)lp, y = (int16_t)(lp >> 16);
        if (y >= ps->margin && y < ps->margin + ps->tab_h) {
            for (int i = 0; i < ps->npages; i++) {
                if (x >= ps->pages[i].tab_x && x < ps->pages[i].tab_x + ps->pages[i].tab_w) {
                    ps_activate(w, ps, i);
                    break;
                }
            }
        }
        return 0; }
    case 0x111: {                                                           /* WM_COMMAND */
        int id = (uint16_t)wp;
        if (id == 1) { ps_do_apply(w, ps, 1); return 0; }
        if (id == 0x3021) { ps_do_apply(w, ps, 0); return 0; }
        if (id == 2) {
            for (int i = 0; i < ps->npages; i++) if (lg_win(ps->pages[i].hwnd)) ps_notify(w, ps->pages[i].hwnd, -203, 0);
            ps->ended = 1; ps->res = ps->applied ? 1 : 0; w_user32_ShowWindow(w, 0);
            return 0;
        }
        if (id == 9) {
            if (ps->cur >= 0 && ps->cur < ps->npages && lg_win(ps->pages[ps->cur].hwnd))
                ps_notify(w, ps->pages[ps->cur].hwnd, -205, 0);            /* PSN_HELP */
            return 0;
        }
        return 0; }
    case 0x10:                                                              /* WM_CLOSE */
        for (int i = 0; i < ps->npages; i++) if (lg_win(ps->pages[i].hwnd)) ps_notify(w, ps->pages[i].hwnd, -203, 1);
        ps->ended = 1; ps->res = ps->applied ? 1 : 0; w_user32_ShowWindow(w, 0);
        return 0;
    case 0x465: return ps_activate(w, ps, (int)wp);                         /* PSM_SETCURSEL */
    case 0x468:                                                             /* PSM_CHANGED */
        if (ps->btn_apply) { w_user32_EnableWindow(ps->btn_apply, 1); lg_invalidate(ps->btn_apply, 0, 1); }
        return 0;
    case 0x46d: return 0;                                                   /* PSM_UNCHANGED */
    case 0x46e: return ps_do_apply(w, ps, 0);                               /* PSM_APPLY */
    case 0x46b:                                                             /* PSM_CANCELTOCLOSE */
        if (ps->btn_cancel) w_user32_SetWindowTextW(ps->btn_cancel, u"Close");
        return 0;
    case 0x476:                                                             /* PSM_GETCURRENTPAGEHWND */
        return (int64_t)(uintptr_t)(ps->cur >= 0 && ps->cur < ps->npages ? ps->pages[ps->cur].hwnd : 0);
    case 0x478: {                                                           /* PSM_SETTITLEW */
        uint16_t buf[256];
        ps_str_resolve(0, (uint64_t)lp, buf, 256);
        w_user32_SetWindowTextW(w, buf);
        return 0; }
    case 0x482:                                                             /* PSM_INDEXTOHWND */
        return (wp < (uint64_t)ps->npages) ? (int64_t)(uintptr_t)ps->pages[wp].hwnd : 0;
    case 0x481:                                                             /* PSM_HWNDTOINDEX */
        for (int i = 0; i < ps->npages; i++) if (ps->pages[i].hwnd == (lgwin *)(uintptr_t)wp) return i;
        return -1;
    }
    return lg_defp(w, m, wp, lp);
}

W64(comctl32, CreatePropertySheetPageW, void *, const uint8_t *psp) {
    if (!psp) return 0;
    uint32_t sz = l32(psp, 0);
    if (sz < 72 || sz > 256) sz = 88;
    uint8_t *copy = calloc(1, sz);
    if (!copy) return 0;
    memcpy(copy, psp, sz);
    return copy;
}

W64(comctl32, CreatePropertySheetPageA, void *, const uint8_t *psp) {
    if (!psp) return 0;
    uint32_t sz = l32(psp, 0);
    if (sz < 72 || sz > 256) sz = 88;
    uint32_t flags = l32(psp, 4);
    uint64_t title_v = l64(psp, 32);
    size_t extra = 0;
    uint16_t tbuf[256] = {0};
    if ((flags & 8) && title_v >= 0x10000) {
        u16_from_a(tbuf, (const char *)(uintptr_t)title_v, 256);
        extra = (size_t)(u16_len(tbuf) + 1) * 2;
    }
    uint8_t *copy = calloc(1, sz + extra);
    if (!copy) return 0;
    memcpy(copy, psp, sz);
    if (extra) {
        memcpy(copy + sz, tbuf, extra);
        uint64_t tp = (uint64_t)(uintptr_t)(copy + sz);
        memcpy(copy + 32, &tp, 8);
    }
    return copy;
}

W64(comctl32, DestroyPropertySheetPage, int, void *h) { free(h); return 1; }

W64(comctl32, PropertySheetW, int64_t, void *p) {
    const uint8_t *hdr = p;
    if (!hdr) return -1;
    sys_classes();
    uint32_t flags = l32(hdr, 4);
    lgwin *own = lg_win((void *)(uintptr_t)l64(hdr, 8));
    void *hinst = (void *)(uintptr_t)l64(hdr, 16);
    if (!hinst) { extern const w64_mod *w64_main; if (w64_main) hinst = (void *)(uintptr_t)w64_main->base; }
    uint64_t cap_v = l64(hdr, 32);
    int npages = imin_((int)l32(hdr, 40), PS_MAX_PAGES);
    int start_page = (int)l32(hdr, 48);
    uint64_t ppsp = l64(hdr, 56);
    if (npages <= 0 || !ppsp) return -1;

    psheet_st *ps = calloc(1, sizeof *ps);
    if (!ps) return -1;
    ps->cur = -1;
    ps->margin = dpi_px(10); ps->tab_h = dpi_px(24); ps->pad = dpi_px(8);

    int max_pw = dpi_px(220), max_ph = dpi_px(120), has_help = 0;
    const uint8_t *curp = (const uint8_t *)(uintptr_t)ppsp;
    const uint8_t *const *harr = (const uint8_t *const *)(uintptr_t)ppsp;
    for (int i = 0; i < npages; i++) {
        const uint8_t *src = (flags & 8) ? curp : harr[i];
        if (!src) continue;
        uint32_t psz = l32(src, 0);
        if (psz < 72 || psz > 256) psz = 88;
        ps_page *pg = &ps->pages[ps->npages];
        memcpy(pg->raw, src, imin_((int)psz, (int)sizeof pg->raw));
        if (flags & 8) curp += psz;

        uint32_t pf = l32(pg->raw, 4);
        if (pf & 0x20) has_help = 1;                                        /* PSP_HASHELP */
        void *pinst = (void *)(uintptr_t)l64(pg->raw, 8);
        if (!pinst) pinst = hinst;
        pg->inst = pinst;
        pg->proc = (dlgproc_t)(uintptr_t)l64(pg->raw, 40);
        uint64_t tv = l64(pg->raw, 16);
        if (pf & 1) pg->tpl = (const uint8_t *)(uintptr_t)tv;               /* PSP_DLGINDIRECT */
        else { uint32_t tlen = 0; pg->tpl = rres(pinst, 5, (uint32_t)tv, &tlen); }
        if (!pg->tpl) continue;

        int pw = 0, ph = 0;
        dlg_tpl_info(pg->tpl, &pw, &ph, pg->title, 128);
        if ((pf & 8) && l64(pg->raw, 32))                                   /* PSP_USETITLE */
            ps_str_resolve(pinst, l64(pg->raw, 32), pg->title, 128);
        if (!pg->title[0]) { char tmp[24]; snprintf(tmp, sizeof tmp, "Page %d", ps->npages + 1); u16_from_a(pg->title, tmp, 128); }
        if (pw > max_pw) max_pw = pw;
        if (ph > max_ph) max_ph = ph;
        ps->npages++;
    }
    if (ps->npages == 0) { free(ps); return -1; }

    gdc *d = lg_dc(0, 0, 0);
    if (d) lg_dc_font(d, ui_font());
    int tx = ps->margin, total_tw = 0;
    for (int i = 0; i < ps->npages; i++) {
        int32_t sz[2] = {0, 0};
        if (d) lg_text_size(d, ps->pages[i].title, u16_len(ps->pages[i].title), sz);
        int tw = imax_(dpi_px(52), sz[0] + dpi_px(18));
        ps->pages[i].tab_x = tx; ps->pages[i].tab_w = tw;
        tx += tw; total_tw += tw;
    }
    if (d) lg_dc_free(d);

    int has_apply = !(flags & 0x80);                                        /* PSH_NOAPPLYNOW */
    int nbtns = 2 + (has_apply ? 1 : 0) + (has_help ? 1 : 0);
    int btn_w = dpi_px(76), btn_h = dpi_px(24), btn_gap = dpi_px(8);
    int btns_w = nbtns * btn_w + (nbtns - 1) * btn_gap;
    ps->pane_w = imax_(max_pw + 2 * ps->pad, imax_(total_tw + 8, btns_w));
    ps->pane_h = max_ph + 2 * ps->pad;

    int SW = ps->pane_w + 2 * ps->margin;
    int SH = ps->margin + ps->tab_h + ps->pane_h + dpi_px(10) + btn_h + ps->margin;
    lgwin *otop = own;
    while (otop && otop->parent) otop = otop->parent;
    int sx = 0, sy = 0;
    if (otop) { sx = otop->x + (otop->ww - SW) / 2; sy = otop->y + (otop->wh - SH) / 2; }
    else { int dw = 0, dh = 0; lp_desktop(&dw, &dh); sx = (dw - SW) / 2; sy = (dh - SH) / 2; }
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;

    uint16_t caption[256];
    ps_str_resolve(hinst, cap_v, caption, 256);
    if (!caption[0]) u16_from_a(caption, "Properties", 256);

    uint16_t cls[32]; u16_from_a(cls, "#daisy_psheet", 32);
    lgwin *sheet = create_win(0x00000101u, cls, caption, 0x80c80080u & ~0x10000000u,
                              sx, sy, SW, SH, 0, 0, hinst, 0, 0);
    if (!sheet) { free(ps); return -1; }
    sheet->ctl = ps;
    if (otop) { sheet->owner = otop; lp_set_owner(sheet, otop, 1); }

    uint16_t bcls[16]; u16_from_a(bcls, "Button", 16);
    int by = ps->margin + ps->tab_h + ps->pane_h + dpi_px(10);
    int bx = SW - ps->margin - btns_w;
    uint32_t vis = 0x50010000u;                                             /* WS_CHILD|WS_VISIBLE|WS_TABSTOP */
    ps->btn_ok = create_win(0, bcls, u"OK", vis | 1u, bx, by, btn_w, btn_h, sheet, (void *)1, hinst, 0, 0);
    bx += btn_w + btn_gap;
    ps->btn_cancel = create_win(0, bcls, u"Cancel", vis, bx, by, btn_w, btn_h, sheet, (void *)2, hinst, 0, 0);
    bx += btn_w + btn_gap;
    if (has_apply) {
        ps->btn_apply = create_win(0, bcls, u"Apply", vis | 0x08000000u, bx, by, btn_w, btn_h, sheet, (void *)0x3021, hinst, 0, 0);
        bx += btn_w + btn_gap;
    }
    if (has_help)
        ps->btn_help = create_win(0, bcls, u"Help", vis, bx, by, btn_w, btn_h, sheet, (void *)9, hinst, 0, 0);

    int init_idx = (start_page >= 0 && start_page < ps->npages) ? start_page : 0;
    ps_activate(sheet, ps, init_idx);

    int was = 0;
    if (otop && !(otop->style & 0x08000000u)) { was = 1; w_user32_EnableWindow(otop, 0); }
    w_user32_ShowWindow(sheet, 5);
    if (lg_win(ps->btn_ok)) lg_focus_set(ps->btn_ok);

    msg64 q;
    while (lg_win(sheet) && !ps->ended) {
        int gm = w_user32_GetMessageW(&q, 0, 0, 0);
        if (gm <= 0) { w_user32_PostQuitMessage((int)q.w); break; }
        lgwin *tw = lg_win(q.h);
        if (q.m == 0x100 && tw && (tw == sheet || w_user32_IsChild(sheet, tw))) {
            if (q.w == 0x1b) { lg_send(sheet, 0x111, 2, (int64_t)(uintptr_t)ps->btn_cancel); continue; }
            if (q.w == 0x0d) { lg_send(sheet, 0x111, 1, (int64_t)(uintptr_t)ps->btn_ok); continue; }
        }
        w_user32_TranslateMessage(&q);
        disp(&q);
    }

    int64_t r = ps->res;
    if (was && lg_win(otop)) w_user32_EnableWindow(otop, 1);
    if (lg_win(sheet)) { sheet->ctl = 0; destroy_win(sheet); }
    free(ps);
    if (lg_win(otop) && otop->shown) lg_active(otop, 1);
    return r;
}

W64(comctl32, PropertySheetA, int64_t, void *p) {
    const uint8_t *hdr = p;
    if (!hdr) return -1;
    uint32_t flags = l32(hdr, 4);
    int npages = imin_((int)l32(hdr, 40), PS_MAX_PAGES);
    uint64_t cap_v = l64(hdr, 32);
    uint64_t ppsp = l64(hdr, 56);
    if (npages <= 0 || !ppsp) return -1;

    uint16_t wcap[256] = {0};
    uint8_t whdr[128] = {0};
    memcpy(whdr, hdr, imin_((int)l32(hdr, 0), 96));
    if (cap_v >= 0x10000) {
        u16_from_a(wcap, (const char *)(uintptr_t)cap_v, 256);
        uint64_t cp = (uint64_t)(uintptr_t)wcap;
        memcpy(whdr + 32, &cp, 8);
    }
    void *pages[PS_MAX_PAGES] = {0};
    const uint8_t *curp = (const uint8_t *)(uintptr_t)ppsp;
    const uint8_t *const *harr = (const uint8_t *const *)(uintptr_t)ppsp;
    for (int i = 0; i < npages; i++) {
        const uint8_t *src = (flags & 8) ? curp : harr[i];
        pages[i] = w_comctl32_CreatePropertySheetPageA(src);
        if (flags & 8) { uint32_t psz = src ? l32(src, 0) : 88; curp += (psz >= 72 && psz <= 256) ? psz : 88; }
    }
    uint32_t wf = flags & ~8u;
    memcpy(whdr + 4, &wf, 4);
    uint64_t pp = (uint64_t)(uintptr_t)pages;
    memcpy(whdr + 56, &pp, 8);
    int64_t r = w_comctl32_PropertySheetW(whdr);
    for (int i = 0; i < npages; i++) free(pages[i]);
    return r;
}

typedef struct { int ended, res, cancel_id, def_id, bar_y, nbtns; lgwin *btns[4]; int btn_ids[4]; } msgbox_st;

static int64_t WINAPI64 msgbox_proc(void *hw, uint32_t m, uint64_t wp, int64_t lp) {
    lgwin *w = hw;
    msgbox_st *mb = w->ctl;
    if (!mb) return lg_defp(w, m, wp, lp);
    switch (m) {
    case 0x14: return 1;                                                    /* WM_ERASEBKGND */
    case 0xf: {                                                             /* WM_PAINT */
        uint8_t psb[72]; gdc *d = w_user32_BeginPaint(w, psb);
        if (!d) return 0;
        lg_fill_rect(d, 0, 0, w->cw, w->ch, 0xf0f0f0);
        if (mb->bar_y > 0 && mb->bar_y < w->ch)
            lg_fill_rect(d, 0, mb->bar_y, w->cw, 1, 0xd8d8d8);
        w_user32_EndPaint(w, psb);
        return 0; }
    case 0x111: {                                                           /* WM_COMMAND */
        int id = (int)(wp & 0xffff);
        mb->res = id; mb->ended = 1;
        w_user32_ShowWindow(w, 0);
        return 0; }
    case 0x10:                                                              /* WM_CLOSE */
        mb->res = mb->cancel_id ? mb->cancel_id : mb->def_id;
        mb->ended = 1;
        w_user32_ShowWindow(w, 0);
        return 0;
    }
    return lg_defp(w, m, wp, lp);
}

static void msgbox_measure(const uint16_t *s, int max_w, int *out_w, int *out_h) {
    int mw = dpi_px(180), lh = dpi_px(15), nlines = 0;
    gdc *d = lg_dc(0, 0, 0);
    if (d) {
        lg_dc_font(d, ui_font());
        int32_t msz[2] = {0, 0}; lg_text_size(d, u"A", 1, msz);
        lh = msz[1] > 0 ? (msz[1] * 5 + 3) / 4 : dpi_px(15);
        const uint16_t *p = s ? s : u"";
        while (*p) {
            if (*p == '\r') { p++; continue; }
            if (*p == '\n') { p++; nlines++; continue; }
            int len = 0;
            while (p[len] && p[len] != '\r' && p[len] != '\n') len++;
            int off = 0;
            while (off < len) {
                int fit = len - off, last_sp = -1;
                int32_t sz[2] = {0, 0};
                for (int k = 1; k <= len - off; k++) {
                    if (p[off + k - 1] == ' ') last_sp = k;
                    lg_text_size(d, p + off, k, sz);
                    if (sz[0] > max_w && k > 1) { fit = (last_sp > 1) ? last_sp : (k - 1); break; }
                }
                int draw_n = fit;
                while (draw_n > 0 && p[off + draw_n - 1] == ' ') draw_n--;
                lg_text_size(d, p + off, draw_n, sz);
                if (sz[0] > mw) mw = sz[0];
                off += fit;
                while (off < len && p[off] == ' ') off++;
                nlines++;
            }
            p += len;
            if (*p == '\r') p++;
            if (*p == '\n') p++;
        }
        lg_dc_free(d);
    }
    if (nlines < 1) nlines = 1;
    if (mw > max_w) mw = max_w;
    *out_w = mw;
    *out_h = nlines * lh + dpi_px(4);
}

static int msgbox_show(void *own_h, const uint16_t *text, const uint16_t *caption, uint32_t type) {
    sys_classes();
    static const struct { int id; const uint16_t *lbl; } btn_sets[6][3] = {
        { {1, u"OK"},     {0, 0},        {0, 0} },
        { {1, u"OK"},     {2, u"Cancel"},{0, 0} },
        { {3, u"Abort"},  {4, u"Retry"}, {5, u"Ignore"} },
        { {6, u"Yes"},    {7, u"No"},    {2, u"Cancel"} },
        { {6, u"Yes"},    {7, u"No"},    {0, 0} },
        { {4, u"Retry"},  {2, u"Cancel"},{0, 0} },
    };
    int kind = (int)(type & 0x0f);
    if (kind > 5) kind = 0;
    int nbtns = 0;
    while (nbtns < 3 && btn_sets[kind][nbtns].id) nbtns++;
    int def = (int)((type >> 8) & 3);
    if (def >= nbtns) def = 0;

    int pad = dpi_px(16), btn_w = dpi_px(80), btn_h = dpi_px(26), btn_gap = dpi_px(8), bar_pad = dpi_px(10);
    int tw = 0, th = 0;
    msgbox_measure(text, dpi_px(440), &tw, &th);
    int btns_w = nbtns * btn_w + (nbtns - 1) * btn_gap;
    int cw = imax_(tw + 2 * pad, imax_(btns_w + 2 * pad, dpi_px(240)));
    int bar_y = pad + th + pad;
    int ch = bar_y + bar_pad + btn_h + bar_pad;

    lgwin *own = lg_win(own_h);
    lgwin *otop = own ? own : lg_focus_get();
    while (otop && otop->parent) otop = otop->parent;
    int sx = 0, sy = 0;
    if (otop) { sx = otop->x + (otop->ww - cw) / 2; sy = otop->y + (otop->wh - ch) / 2; }
    else { int dw = 0, dh = 0; lp_desktop(&dw, &dh); sx = (dw - cw) / 2; sy = (dh - ch) / 2; }
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;

    extern const w64_mod *w64_main;
    void *hinst = w64_main ? (void *)(uintptr_t)w64_main->base : 0;
    uint16_t cls[32], scls[16], bcls[16];
    u16_from_a(cls, "#daisy_msgbox", 32);
    u16_from_a(scls, "Static", 16);
    u16_from_a(bcls, "Button", 16);

    msgbox_st *mb = calloc(1, sizeof *mb);
    if (!mb) return 1;
    mb->nbtns = nbtns;
    mb->def_id = btn_sets[kind][def].id;
    mb->cancel_id = (kind == 0) ? 1 : (kind == 1 || kind == 3 || kind == 5) ? 2 : (kind == 4) ? 7 : 0;
    mb->bar_y = bar_y;
    mb->res = mb->def_id;

    lgwin *d = create_win(0x00000101u, cls, caption && caption[0] ? caption : u"Message",
                          0x80c80080u & ~0x10000000u, sx, sy, cw, ch, 0, 0, hinst, 0, 0);
    if (!d) { free(mb); return 1; }
    d->ctl = mb;
    if (otop) { d->owner = otop; lp_set_owner(d, otop, 1); }

    create_win(0, scls, text ? text : u"", 0x50000080u, pad, pad, cw - 2 * pad, th, d, 0, hinst, 0, 0);
    int bx = (cw - btns_w) / 2, by = bar_y + bar_pad;
    for (int i = 0; i < nbtns; i++) {
        mb->btn_ids[i] = btn_sets[kind][i].id;
        uint32_t st = 0x50010000u | (i == def ? 1u : 0u);
        mb->btns[i] = create_win(0, bcls, btn_sets[kind][i].lbl, st, bx, by, btn_w, btn_h,
                                 d, (void *)(intptr_t)mb->btn_ids[i], hinst, 0, 0);
        bx += btn_w + btn_gap;
    }

    int was = 0;
    if (otop && !(otop->style & 0x08000000u)) { was = 1; w_user32_EnableWindow(otop, 0); }
    w_user32_ShowWindow(d, 5);
    if (lg_win(mb->btns[def])) lg_focus_set(mb->btns[def]);
    lg_invalidate(d, 0, 1);

    msg64 q;
    while (lg_win(d) && !mb->ended) {
        int gm = w_user32_GetMessageW(&q, 0, 0, 0);
        if (gm <= 0) { w_user32_PostQuitMessage((int)q.w); break; }
        lgwin *tw = lg_win(q.h);
        if (q.m == 0x100 && tw && (tw == d || w_user32_IsChild(d, tw))) {
            if (q.w == 0x1b && mb->cancel_id) {
                lg_send(d, 0x111, (uint64_t)mb->cancel_id, 0);
                continue;
            }
            if (q.w == 0x0d) {
                lgwin *f = lg_focus_get();
                int hit = mb->def_id;
                for (int i = 0; i < mb->nbtns; i++) if (f == mb->btns[i]) { hit = mb->btn_ids[i]; break; }
                lg_send(d, 0x111, (uint64_t)hit, 0);
                continue;
            }
            if ((q.w == 0x09 || q.w == 0x25 || q.w == 0x27) && mb->nbtns > 1) {
                lgwin *f = lg_focus_get();
                int cur = 0;
                for (int i = 0; i < mb->nbtns; i++) if (f == mb->btns[i]) { cur = i; break; }
                int dir = (q.w == 0x25) ? -1 : 1;
                int nxt = (cur + dir + mb->nbtns) % mb->nbtns;
                if (lg_win(mb->btns[nxt])) lg_focus_set(mb->btns[nxt]);
                continue;
            }
        }
        w_user32_TranslateMessage(&q);
        disp(&q);
    }

    int res = mb->res;
    if (was && lg_win(otop)) w_user32_EnableWindow(otop, 1);
    if (lg_win(d)) { d->ctl = 0; destroy_win(d); }
    free(mb);
    if (lg_win(otop) && otop->shown) lg_active(otop, 1);
    return res;
}

/* ---- file/folder pickers (comdlg32) ---- */
static void host_to_winpath(const char *host, char *out, size_t cap) {
    if (!host || !host[0]) { if (cap) out[0] = 0; return; }
    const char *root = getenv("W64_ROOT");
    char rp[1024] = "", rh[1024] = "";
    const char *hp = host;
    if (realpath(host, rh)) hp = rh;
    if (root && *root && realpath(root, rp)) {
        size_t n = strlen(rp);
        if (!strncmp(hp, rp, n) && (!hp[n] || hp[n] == '/'))
            snprintf(out, cap, "C:\\daisy%s", hp + n);
        else
            snprintf(out, cap, hp[0] == '/' ? "C:%s" : "%s", hp);
    } else {
        snprintf(out, cap, hp[0] == '/' ? "C:%s" : "%s", hp);
    }
    for (char *q = out; *q; q++) if (*q == '/') *q = '\\';
}
static int utf8_to_u16(const char *s, uint16_t *o, int cap) {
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
static int run_zenity_pick(int save, const char *title, const char *init_path, char *out, size_t cap) {
    const char *ov = getenv("DAISY_PICK_FILE");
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
        const char *av[10]; int ai = 0;
        char tflag[300], fflag[1100];
        av[ai++] = "zenity";
        av[ai++] = "--file-selection";
        if (save) { av[ai++] = "--save"; av[ai++] = "--confirm-overwrite"; }
        if (title && *title) { snprintf(tflag, sizeof tflag, "--title=%s", title); av[ai++] = tflag; }
        if (init_path && *init_path) { snprintf(fflag, sizeof fflag, "--filename=%s", init_path); av[ai++] = fflag; }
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
static int ofn_pick(uint8_t *p, int save) {
    if (!p) return 0;
    uint16_t *dst = (uint16_t *)(uintptr_t)l64(p, 48);
    int cap = (int)l32(p, 56);
    if (!dst || cap <= 2) return 0;
    const uint16_t *wdir = (const uint16_t *)(uintptr_t)l64(p, 80);
    const uint16_t *wtit = (const uint16_t *)(uintptr_t)l64(p, 88);
    char tit[256] = "", winit[1024] = "", hinit[1024] = "", pick[1024] = "", wp[1024] = "";
    if (wtit && wtit[0]) w64_wide(wtit, tit, sizeof tit);
    if (wdir && wdir[0] && w64_wide(wdir, winit, sizeof winit)) {
        if (!w64_hpath(winit, hinit, sizeof hinit)) snprintf(hinit, sizeof hinit, "%s", winit);
    } else if (dst[0] && w64_wide(dst, winit, sizeof winit)) {
        if (!w64_hpath(winit, hinit, sizeof hinit)) snprintf(hinit, sizeof hinit, "%s", winit);
    }
    if (!run_zenity_pick(save, tit, hinit, pick, sizeof pick)) return 0;
    host_to_winpath(pick, wp, sizeof wp);
    uint16_t wout[1024];
    int len = utf8_to_u16(wp, wout, 1024);
    if (len + 2 > cap) return 0;
    memcpy(dst, wout, (size_t)(len + 1) * 2);
    dst[len + 1] = 0;
    uint16_t foff = 0, eoff = 0;
    for (int i = 0; i < len; i++) if (wout[i] == '\\' || wout[i] == '/') foff = (uint16_t)(i + 1);
    for (int i = len - 1; i >= foff; i--) if (wout[i] == '.') { eoff = (uint16_t)(i + 1); break; }
    memcpy(p + 100, &foff, 2);
    memcpy(p + 102, &eoff, 2);
    return 1;
}
W64(comdlg32, GetOpenFileNameW, int, uint8_t *p) { return ofn_pick(p, 0); }
W64(comdlg32, GetSaveFileNameW, int, uint8_t *p) { return ofn_pick(p, 1); }
static int ofn_pick_a(uint8_t *p, int save) {
    if (!p) return 0;
    char *dst = (char *)(uintptr_t)l64(p, 48);
    int cap = (int)l32(p, 56);
    if (!dst || cap <= 2) return 0;
    const char *adir = (const char *)(uintptr_t)l64(p, 80);
    const char *atit = (const char *)(uintptr_t)l64(p, 88);
    char hinit[1024] = "", pick[1024] = "", wp[1024] = "";
    if (adir && adir[0] && !w64_hpath(adir, hinit, sizeof hinit)) snprintf(hinit, sizeof hinit, "%s", adir);
    if (!run_zenity_pick(save, atit, hinit, pick, sizeof pick)) return 0;
    host_to_winpath(pick, wp, sizeof wp);
    int len = (int)strlen(wp);
    if (len + 2 > cap) return 0;
    memcpy(dst, wp, (size_t)len + 1);
    dst[len + 1] = 0;
    uint16_t foff = 0, eoff = 0;
    for (int i = 0; i < len; i++) if (wp[i] == '\\' || wp[i] == '/') foff = (uint16_t)(i + 1);
    for (int i = len - 1; i >= foff; i--) if (wp[i] == '.') { eoff = (uint16_t)(i + 1); break; }
    memcpy(p + 100, &foff, 2);
    memcpy(p + 102, &eoff, 2);
    return 1;
}
W64(comdlg32, GetOpenFileNameA, int, uint8_t *p) { return ofn_pick_a(p, 0); }
W64(comdlg32, GetSaveFileNameA, int, uint8_t *p) { return ofn_pick_a(p, 1); }
W64(comdlg32, CommDlgExtendedError, uint32_t, void) { return 0; }

/* --- Minimal User32 / IMM32 / Shell32 / WinMM surface for statically linked Qt5 (VLC) --- */
U(SetLayeredWindowAttributes, int, void *h, uint32_t crKey, uint8_t bAlpha, uint32_t flags) {
    (void)h; (void)crKey; (void)bAlpha; (void)flags;
    return 1;
}
U(UpdateLayeredWindow, int, void *h, void *hdcDst, int32_t *pptDst, int32_t *psize,
  void *hdcSrc, int32_t *pptSrc, uint32_t crKey, void *pblend, uint32_t flags) {
    (void)h; (void)hdcDst; (void)pptDst; (void)psize; (void)hdcSrc;
    (void)pptSrc; (void)crKey; (void)pblend; (void)flags;
    return 1;
}
U(GetAncestor, void *, void *h, uint32_t flags) {
    lgwin *w = lg_win(h);
    if (!w) return 0;
    if (flags == 1) return w->parent ? w->parent : 0;            /* GA_PARENT */
    if (flags == 2) { while (w->parent) w = w->parent; return w; } /* GA_ROOT */
    if (flags == 3) {                                             /* GA_ROOTOWNER */
        while (w->parent || w->owner) w = w->parent ? w->parent : w->owner;
        return w;
    }
    return h;
}
U(GetSystemMenu, void *, void *h, int bRevert) { (void)h; (void)bRevert; return 0; }
U(RealGetWindowClassW, uint32_t, void *h, uint16_t *o, uint32_t n) {
    if (!o || !n) return 0;
    return (uint32_t)w_user32_GetClassNameW(h, o, (int)n);
}
U(ChildWindowFromPointEx, void *, void *h, int64_t pt, uint32_t flags) {
    (void)pt; (void)flags;
    return h;
}
U(EnumDisplayMonitors, int, void *hdc, const int32_t *lprcClip,
  int (*__attribute__((ms_abi)) lpfnEnum)(void *, void *, int32_t *, int64_t), int64_t dwData) {
    if (!lpfnEnum) return 0;
    int dw = 0, dh = 0; lp_desktop(&dw, &dh);
    int32_t rc[4] = {0, 0, dw > 0 ? dw : 1280, dh > 0 ? dh : 720};
    if (lprcClip) {
        if (lprcClip[0] > rc[0]) rc[0] = lprcClip[0];
        if (lprcClip[1] > rc[1]) rc[1] = lprcClip[1];
        if (lprcClip[2] < rc[2]) rc[2] = lprcClip[2];
        if (lprcClip[3] < rc[3]) rc[3] = lprcClip[3];
    }
    return lpfnEnum((void *)1, hdc, rc, dwData);
}
U(EnumWindows, int, int (*__attribute__((ms_abi)) lpfn)(void *, int64_t), int64_t lParam) {
    (void)lpfn; (void)lParam;
    return 1;
}
U(FindWindowW, void *, const uint16_t *cls, const uint16_t *title) {
    (void)cls; (void)title;
    return 0;
}
U(FindWindowExW, void *, void *parent, void *after, const uint16_t *cls, const uint16_t *title) {
    (void)parent; (void)after; (void)cls; (void)title;
    return 0;
}
U(WindowFromPoint, void *, int64_t pt) {
    int32_t px = (int32_t)(uint32_t)pt;
    int32_t py = (int32_t)(uint32_t)((uint64_t)pt >> 32);
    for (lgwin *w = g_all; w; w = w->allnext) {
        if (w->magic != LGW_MAGIC || w->dead || !w->shown || w->client) continue;
        if (px >= w->x && px < w->x + w->ww && py >= w->y && py < w->y + w->wh)
            return w;
    }
    return 0;
}
U(GetQueueStatus, uint32_t, uint32_t flags) {
    lp_pump(0);
    msg64 tmp;
    int has = take_msg(&tmp, 0, 0, 0, 0);
    if (!has) return 0;
    uint32_t m = flags & 0x04ffu; /* QS_ALLINPUT */
    return (m << 16) | m;
}
U(MsgWaitForMultipleObjectsEx, uint32_t, uint32_t count, void *const *handles,
  uint32_t ms, uint32_t wakeMask, uint32_t flags) {
    (void)wakeMask; (void)flags;
    extern void *w64_native_fn(const char *, const char *);
    uint32_t (*__attribute__((ms_abi)) wfmo)(uint32_t, void *const *, int, uint32_t) =
        count && handles ? w64_native_fn("KERNEL32.dll", "WaitForMultipleObjects") : 0;
    uint32_t cap = ms == 0xffffffffu ? 10u : (ms > 10u ? 10u : ms);
    lp_pump(0);
    msg64 tmp;
    if (take_msg(&tmp, 0, 0, 0, 0)) return count; /* WAIT_OBJECT_0 + count */
    if (wfmo) {
        uint32_t r = wfmo(count, handles, 0, 0);
        if (r != 0x102u) return r;
    }
    if (cap) {
        lp_pump((int)cap);
        if (take_msg(&tmp, 0, 0, 0, 0)) return count;
        if (wfmo) {
            uint32_t r = wfmo(count, handles, 0, 0);
            if (r != 0x102u) return r;
        }
    }
    return 0x102u; /* WAIT_TIMEOUT */
}
static struct { uint32_t id; uint16_t name[128]; } g_clip_fmts[64];
static int g_nclip_fmts = 0;
U(RegisterClipboardFormatW, uint32_t, const uint16_t *name) {
    if (!name || !name[0]) return 0;
    for (int i = 0; i < g_nclip_fmts; i++) {
        int j = 0;
        while (g_clip_fmts[i].name[j] && name[j] && g_clip_fmts[i].name[j] == name[j]) j++;
        if (g_clip_fmts[i].name[j] == name[j]) return g_clip_fmts[i].id;
    }
    if (g_nclip_fmts >= 64) return 0;
    int idx = g_nclip_fmts++;
    g_clip_fmts[idx].id = 0xC000u + (uint32_t)idx;
    int j = 0;
    while (j < 127 && name[j]) { g_clip_fmts[idx].name[j] = name[j]; j++; }
    g_clip_fmts[idx].name[j] = 0;
    return g_clip_fmts[idx].id;
}
U(GetClipboardFormatNameW, int, uint32_t fmt, uint16_t *out, int maxc) {
    if (!out || maxc <= 0) return 0;
    for (int i = 0; i < g_nclip_fmts; i++) {
        if (g_clip_fmts[i].id == fmt) {
            int j = 0;
            while (j < maxc - 1 && g_clip_fmts[i].name[j]) { out[j] = g_clip_fmts[i].name[j]; j++; }
            out[j] = 0;
            return j;
        }
    }
    out[0] = 0;
    return 0;
}
U(GetCaretBlinkTime, uint32_t, void) { return 530; }
U(CreateCaret, int, void *h, void *bmp, int w, int ht) { (void)h; (void)bmp; (void)w; (void)ht; return 1; }
U(DestroyCaret, int, void) { return 1; }
U(HideCaret, int, void *h) { (void)h; return 1; }
U(SetCaretPos, int, int x, int y) { (void)x; (void)y; return 1; }
U(CreateCursor, void *, void *inst, int xh, int yh, int w, int h, const void *andp, const void *xorp) {
    (void)inst; (void)xh; (void)yh; (void)w; (void)h; (void)andp; (void)xorp;
    return (void *)0x10001;
}
U(DestroyCursor, int, void *cur) { (void)cur; return 1; }
U(SetWindowRgn, int, void *h, void *rgn, int redraw) { (void)h; (void)rgn; (void)redraw; return 1; }
U(FlashWindowEx, int, void *pfwi) { (void)pfwi; return 0; }
U(GetKeyboardLayoutList, int, int nBuff, void **lpList) {
    if (nBuff > 0 && lpList) lpList[0] = (void *)0x04090409;
    return 1;
}
U(ToUnicode, int, uint32_t vk, uint32_t sc, const uint8_t *ks, uint16_t *buf, int cch, uint32_t flags) {
    (void)sc; (void)ks; (void)flags;
    if (!buf || cch <= 0) return 0;
    if (vk >= 'A' && vk <= 'Z') {
        int shift = ks && (ks[0x10] & 0x80);
        buf[0] = (uint16_t)(shift ? vk : (vk + 32));
        return 1;
    }
    if (vk >= '0' && vk <= '9') { buf[0] = (uint16_t)vk; return 1; }
    if (vk == 0x20 || vk == 0x0d || vk == 0x09 || vk == 0x08) { buf[0] = (uint16_t)vk; return 1; }
    return 0;
}
U(GetIconInfo, int, void *hicon, uint8_t *pinfo) {
    (void)hicon;
    if (!pinfo) return 0;
    memset(pinfo, 0, 32);
    return 0;
}
U(DrawIconEx, int, void *hdc, int x, int y, void *hicon, int cx, int cy, uint32_t step, void *hbr, uint32_t flags) {
    (void)hdc; (void)x; (void)y; (void)hicon; (void)cx; (void)cy; (void)step; (void)hbr; (void)flags;
    return 1;
}
W64(imm32, ImmAssociateContext, void *, void *h, void *imc) { (void)h; (void)imc; return 0; }
W64(imm32, ImmGetContext, void *, void *h) { (void)h; return 0; }
W64(imm32, ImmReleaseContext, int, void *h, void *imc) { (void)h; (void)imc; return 1; }
W64(imm32, ImmGetCompositionStringW, int32_t, void *imc, uint32_t idx, void *buf, uint32_t len) {
    (void)imc; (void)idx; (void)buf; (void)len; return 0;
}
W64(imm32, ImmNotifyIME, int, void *imc, uint32_t act, uint32_t idx, uint32_t val) {
    (void)imc; (void)act; (void)idx; (void)val; return 1;
}
W64(imm32, ImmSetCandidateWindow, int, void *imc, void *cw) { (void)imc; (void)cw; return 1; }
W64(imm32, ImmSetCompositionWindow, int, void *imc, void *cw) { (void)imc; (void)cw; return 1; }
U(AddClipboardFormatListener, int, void *h) { (void)h; return 1; }
U(RemoveClipboardFormatListener, int, void *h) { (void)h; return 1; }
U(RegisterPowerSettingNotification, void *, void *h, const void *guid, uint32_t f) {
    (void)h; (void)guid; (void)f; return (void *)0x50001;
}
U(UnregisterPowerSettingNotification, int, void *h) { (void)h; return 1; }
U(SetCoalescableTimer, uintptr_t, void *h, uintptr_t id, uint32_t ms, void *fn, uint32_t tol) {
    (void)tol;
    extern uintptr_t w_user32_SetTimer(void *, uintptr_t, uint32_t, void *);
    return w_user32_SetTimer(h, id, ms, fn);
}
U(ChangeWindowMessageFilterEx, int, void *h, uint32_t msg, uint32_t action, void *cs) {
    (void)h; (void)msg; (void)action; (void)cs; return 1;
}
U(IsHungAppWindow, int, void *h) { (void)h; return 0; }
U(SendMessageTimeoutW, int64_t, void *h, uint32_t msg, uint64_t wp, int64_t lp,
  uint32_t flags, uint32_t timeout, uint64_t *res) {
    (void)flags; (void)timeout;
    extern int64_t w_user32_SendMessageW(void *, uint32_t, uint64_t, int64_t);
    int64_t r = w_user32_SendMessageW(h, msg, wp, lp);
    if (res) *res = (uint64_t)r;
    return 1;
}
W64(shell32, SHAddToRecentDocs, void, uint32_t f, const void *pv) { (void)f; (void)pv; }
W64(shell32, Shell_NotifyIconW, int, uint32_t msg, void *nid) { (void)msg; (void)nid; return 0; }
W64(shell32, SHGetKnownFolderPath, int32_t, const void *rfid, uint32_t flags, void *tok, uint16_t **out) {
    (void)rfid; (void)flags; (void)tok;
    if (!out) return (int32_t)0x80070057u; /* E_INVALIDARG */
    static const uint16_t def[] = u"C:\\daisy";
    uint16_t *p = malloc(sizeof def);
    if (!p) { *out = 0; return (int32_t)0x8007000eu; }
    memcpy(p, def, sizeof def);
    *out = p;
    return 0; /* S_OK */
}
W64(advapi32, SystemFunction036, uint8_t, void *buf, uint32_t len) {
    if (!buf || !len) return 1;
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f) { memset(buf, 0x42, len); return 1; }
    size_t got = fread(buf, 1, len, f);
    fclose(f);
    return got == len ? 1 : 0;
}
W64(winmm, mciSendCommandW, uint32_t, uint32_t id, uint32_t msg, uintptr_t f, uintptr_t p) {
    (void)id; (void)msg; (void)f; (void)p; return 0;
}
