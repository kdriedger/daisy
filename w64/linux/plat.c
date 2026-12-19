/* The platform layer: SDL3 gives the Linux runtime what Cocoa gives the Mac one - a window, an
 * event source, an audio device, a gamepad. Nothing here knows what a Win32 message means beyond
 * the translation table; user32 (u32.c) owns windows, classes and the queue.
 *
 * Headless runs (tests, CI) set SDL_VIDEODRIVER=offscreen and DAISY_SHOT=frame.png: the same
 * pixels a desktop shows are written to a PNG on exit. DAISY_EVENTS drives keyboard and mouse
 * from a timeline so input can be tested without a hand on the machine:
 *   DAISY_EVENTS="100:move:40,30 150:down:1 200:up:1 250:keydown:0x41 300:keyup:0x41 400:close"
 */
#include "w64.h"
#include "linux/lgui.h"
#include <SDL3/SDL.h>
#include <zlib.h>
#include <stdarg.h>
#include <stdlib.h>
#include <time.h>
#include <pthread.h>

static pthread_mutex_t g_sdl_mu;
static pthread_once_t g_sdl_once = PTHREAD_ONCE_INIT;
static void sdl_mu_init(void) {
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&g_sdl_mu, &a);
    pthread_mutexattr_destroy(&a);
}
static inline void sdl_lock(void) { pthread_once(&g_sdl_once, sdl_mu_init); pthread_mutex_lock(&g_sdl_mu); }
static inline void sdl_unlock(void) { pthread_mutex_unlock(&g_sdl_mu); }

int g_lp_quit, g_lp_down[512], g_lp_mx = 100, g_lp_my = 100, g_lp_running;
static int g_inited;
static SDL_Cursor *g_sdl_cur[SDL_SYSTEM_CURSOR_COUNT];
static int g_cur_id = 32512;
static uint64_t g_t0;
static lgwin *g_tops;               /* the top windows, in creation order (for lp_present_all/lp_dump) */
static void lp_dump_windows(void);   /* DAISY_TRACE_WIN, defined with lp_dump at the bottom */
static int g_ev_ready, g_ev_done;
typedef struct { int at, kind, a, b; } lev;
static lev g_ev[64]; static int g_nev, g_evi;
static int g_closing;               /* DAISY_SHOT taken once */
static uint32_t *g_snap; static int g_snapw, g_snaph;   /* the last frame presented: a program may destroy its window before exiting */

/* ---- which frame a capture is ---------------------------------------------------------------
 * DAISY_SHOT has always meant "whatever frame was presented last", and for a program that animates
 * that is a different frame on every run: a scripted close at 300 ms lands on frame 19 or frame 20
 * depending on how busy the machine was, and those two frames are not the same picture. A gate that
 * compares pixels cannot be built on a moving target.
 *
 * DAISY_SHOT_FRAME=n keeps frame n instead, counted from the first frame presented. The program
 * still runs to its own end; only the one frame the test reads is pinned, so two runs that both
 * reach frame n have the same state in n - what is left is the program's own arithmetic, and a test
 * that still differs there is reporting something real. */
static long g_frame;                       /* frames presented, 1-based */
static long g_pin = -2;
static long pin_frame(void) {
    if (g_pin != -2) return g_pin;
    const char *s = getenv("DAISY_SHOT_FRAME");
    g_pin = s && *s ? strtol(s, 0, 10) : -1;
    return g_pin;
}
static int snap_keep(void) {
    long n = ++g_frame, pin = pin_frame();
    return pin < 0 || n == pin;
}

/* ---- DPI ---------------------------------------------------------------------------------------
 * Windows lets a program declare which ruler its windows are measured in, and the answer is not
 * cosmetic. A DPI-unaware process is handed the desktop as if every screen were 96 dpi: the window
 * is 1276x692 and the compositor stretches the frame it paints onto 1914x1038 of glass, so a 13 px
 * glyph lands on 1.5 pixels and reads as mush. A DPI-aware process is handed 1914x1038 and does its
 * own scaling: the same frame is 1:1 and sharp. Windows draws neither conclusion itself - the
 * program says which ruler it wants, and everything downstream follows.
 *
 * The declaration comes from one of two places: the program's own manifest, which is read before it
 * runs a byte (RT_MANIFEST, below), or one of the SetProcessDpi*Awareness calls. Either way it is
 * one number here, and the two rulers mean:
 *
 *   g_dpi_aware == 0   the client area is logical units - today's behaviour, unchanged, with the
 *                      compositor doing the upscale a DPI-unaware Windows program also gets.
 *   g_dpi_aware != 0   the client area is real pixels: w->cw/ch and w->ww/wh are pixels, the SDL
 *                      window is asked for pixels/scale, WM_SIZE carries pixels, and every SDL
 *                      event is multiplied by the scale on the way in - so GetClientRect, the
 *                      surface, the D3D back buffer and the pointer all agree on one pixel grid.
 *
 * The scale is never assumed: SDL_GetWindowSizeInPixels is the drawable, SDL_GetWindowSize is what
 * the compositor thinks in, and their ratio is the only honest description of the session (a
 * fractional 1.5 session reports 1.501, and 1915 px, not 1914). */
static int g_dpi_aware;
static int g_manifest_read;
void lp_dpi_manifest(void);
static void ensure_dpi_manifest(void) {
    if (!g_manifest_read && !g_dpi_aware) {
        g_manifest_read = 1;
        lp_dpi_manifest();
    }
}

/* DAISY_DPI=<scale>: the scale of a session that cannot report one.
 *
 * SDL's offscreen driver has no output and no compositor, so SDL_GetWindowSizeInPixels equals
 * SDL_GetWindowSize and the ratio below measures 1.000 - an honest answer about a session with no
 * glass. A capture that wants to stand in for the 1.5x screen Kevin actually runs wants the other
 * half of the story: a DPI-aware program told it is on a 144 dpi display. DAISY_DPI=1.5 supplies
 * exactly that number and nothing else - every DPI query (GetDpiForMonitor, GetDpiForWindow,
 * GetDpiForSystem, and the desktop size GetMonitorInfo reports) answers 1.5x96, while geometry
 * keeps using the measured ratio. Since there is no compositor to divide a pixel request by, the
 * window is created at the size the program asked for and the frame is 1:1: a 24 px glyph drawn
 * at 24 px, which is the crisp text an upscaled 16 px glyph is not.
 *
 * Never set it on a real session - there the scale is measured from the drawable, and a declared
 * number would only disagree with the pixels. */
static float g_dpi_sim = -1.0f;
static float dpi_sim(void) {
    if (g_dpi_sim < 0.0f) {
        const char *s = getenv("DAISY_DPI");
        g_dpi_sim = s && *s ? strtof(s, 0) : 0.0f;
        if (!(g_dpi_sim >= 1.0f)) g_dpi_sim = 0.0f;
        else if (g_dpi_sim > 8.0f) g_dpi_sim = 8.0f;
    }
    return g_dpi_sim;
}

static float win_density(lgwin *w) {
    if (!w || !w->sw) return 1.0f;
    int lw = 0, lh = 0, pw = 0, ph = 0;
    if (!SDL_GetWindowSize(w->sw, &lw, &lh) || !SDL_GetWindowSizeInPixels(w->sw, &pw, &ph) || lw < 1) return 1.0f;
    float d = (float)pw / (float)lw;
    return d > 0.0f ? d : 1.0f;
}
/* real scale from drawable/window/display, never DAISY_DPI */
static float real_scale(lgwin *w) {
    float d = win_density(w);
    if (d <= 1.001f && w && w->sw) {
        float wd = SDL_GetWindowDisplayScale(w->sw);
        if (wd > 1.001f) d = wd;
    }
    if (d <= 1.001f) {
        if (!SDL_WasInit(SDL_INIT_VIDEO)) SDL_InitSubSystem(SDL_INIT_VIDEO);
        float dd = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
        if (dd > 1.001f) d = dd;
    }
    return d > 0.0f ? d : 1.0f;
}
/* the scale the program is told it is on: declared by DAISY_DPI, or measured */
static float dpi_scale(lgwin *w) { float s = dpi_sim(); return s > 0.0f ? s : real_scale(w); }

void lp_dpi_set(int level) {
    if (level < 0) level = 0;
    if (level > 3) level = 3;
    g_dpi_aware = level;
    g_manifest_read = 1;
}
int lp_dpi_aware(void) { ensure_dpi_manifest(); return g_dpi_aware; }

/* What GetDpiForWindow answers: 96 for an unaware process (the ruler it is measured in), and the
 * real thing for an aware one. Rounded, because DPI is an integer on Windows and a fractional scale
 * is not: 1.501 * 96 is 144.1 and the program is 144. */
int lp_dpi_of(lgwin *w) {
    ensure_dpi_manifest();
    if (!g_dpi_aware) return 96;
    float d = dpi_scale(w);
    int v = (int)(96.0f * d + 0.5f);
    return v > 0 ? v : 96;
}
int lp_dpi(void) {
    ensure_dpi_manifest();
    if (!g_dpi_aware) return 96;
    for (lgwin *w = g_tops; w; w = w->next) if (!w->client && !w->dead && w->sw) return lp_dpi_of(w);
    /* No window yet - which is when a program asks GetDpiForMonitor to decide how big to make the
     * window it is about to create, i.e. the one question where 96 is most wrong on a 1.5x screen.
     * Answer with the display's own scale: declared by DAISY_DPI, else what SDL knows. */
    float d = dpi_scale(0);
    int v = (int)(96.0f * d + 0.5f);
    return v > 0 ? v : 96;
}

/* The primary display in the same ruler: SDL measures displays in logical units, so a DPI-aware
 * process - whose client areas are pixels - gets them multiplied, and an unaware one gets them as
 * SDL reports. This is what GetMonitorInfo and a program's "fit the screen" arithmetic read. */
void lp_desktop(int *ow, int *oh) {
    ensure_dpi_manifest();
    int dw = 0, dh = 0;
    SDL_Rect r;
    SDL_DisplayID disp = lp_init() ? SDL_GetPrimaryDisplay() : 0;
    if (disp && SDL_GetDisplayBounds(disp, &r)) { dw = r.w; dh = r.h; }
    if (g_dpi_aware) {
        float d = dpi_scale(0);
        if (d > 0.0f) { dw = (int)(dw * d + 0.5f); dh = (int)(dh * d + 0.5f); }
    }
    if (dw < 1 || dh < 1) { dw = 1024; dh = 768; }
    if (ow) *ow = dw;
    if (oh) *oh = dh;
}

/* ---- the manifest, the declaration that arrives before the program runs ------------------------
 * A process that ships <dpiAwareness>PerMonitorV2</dpiAwareness> (or the older <dpiAware>true/pm) in
 * its resources has chosen its ruler before main() is called, and Windows reads it out of the image
 * rather than asking. The Linux runtime maps the same image, resources and all, so the text is here
 * too: walk the resource directory (type 24, name 1, first language) and look at what it says. */
static const uint8_t *pe_res_entry(const uint8_t *b, uint32_t off, uint32_t id) {
    const uint8_t *d = b + off;
    int n = *(const uint16_t *)(d + 12) + *(const uint16_t *)(d + 14);
    for (int i = 0; i < n; i++) {
        const uint8_t *e = d + 16 + 8 * i;
        uint32_t nm = *(const uint32_t *)e;
        if (!(nm >> 31) && nm == id) return e;
    }
    return 0;
}
static int manifest_lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int manifest_ncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) if (manifest_lower(a[i]) != manifest_lower(b[i])) return 1;
    return 0;
}
/* A manifest's tags are never bare. Every spelling of this declaration carries an xmlns - the file
 * says <dpiAwareness xmlns="...2016/WindowsSettings">PerMonitorV2</dpiAwareness> - so a search for
 * "<dpiAwareness>permonitorv2" finds nothing in a manifest that is in fact perfectly correct, and
 * the process stays unaware of a declaration it made loudly. Match the tag by name, allow whatever
 * attributes it carries, then compare its text. */
static const char *manifest_tag(const char *t, const char *tag) {
    size_t n = strlen(tag);
    for (const char *p = t; *p; p++) {
        if (*p != '<') continue;
        if (manifest_ncmp(p + 1, tag, n)) continue;
        char c = p[1 + n];
        if (c != '>' && c != '/' && c != ' ' && c != '\t' && c != '\r' && c != '\n') continue;
        const char *v = strchr(p, '>');
        if (!v || v[-1] == '/') return 0;                       /* not a tag, or <tag/> with no value */
        return v + 1;
    }
    return 0;
}
/* does <tag ...>value</tag> exist and does its value contain needle? */
static int manifest_has(const char *t, const char *tag, const char *needle) {
    const char *v = manifest_tag(t, tag);
    if (!v) return 0;
    const char *e = v;
    while (*e && *e != '<') e++;                               /* the value ends at the closing tag */
    size_t n = strlen(needle), vl = (size_t)(e - v);
    for (size_t i = 0; i + n <= vl; i++) if (!manifest_ncmp(v + i, needle, n)) return 1;
    return 0;
}
void lp_dpi_manifest(void) {
    extern const w64_mod *w64_main;
    if (!w64_main || !w64_main->base) return;
    const uint8_t *m = (const uint8_t *)w64_main->base;
    if (m[0] != 'M' || m[1] != 'Z') return;
    uint32_t lf = *(const uint32_t *)(m + 0x3c);
    const uint8_t *nt = m + lf;
    if (*(const uint16_t *)(nt + 24) != 0x20b) return;         /* a PE32+ image, as the loader only runs those */
    uint32_t rv = *(const uint32_t *)(nt + 24 + 112 + 16), rs = *(const uint32_t *)(nt + 24 + 112 + 20);
    if (!rv || rs < 16) { if (getenv("DAISY_TRACE")) lg_warn("dpi: no manifest"); return; }
    const uint8_t *b = m + rv;
    const uint8_t *e = pe_res_entry(b, 0, 24);                  /* RT_MANIFEST */
    if (!e) { if (getenv("DAISY_TRACE")) lg_warn("dpi: no manifest"); return; }
    e = pe_res_entry(b, *(const uint32_t *)(e + 4) & 0x7fffffff, 1);   /* CREATEPROCESS_MANIFEST_RESOURCE_ID */
    if (!e) return;
    uint32_t o = *(const uint32_t *)(e + 4);
    if (o >> 31) {                                              /* one directory more: the language */
        const uint8_t *d = b + (o & 0x7fffffff);
        int n = *(const uint16_t *)(d + 12) + *(const uint16_t *)(d + 14);
        if (!n) return;
        e = d + 16;
        o = *(const uint32_t *)(e + 4);
    }
    uint32_t rva = *(const uint32_t *)(b + o), size = *(const uint32_t *)(b + o + 4);
    if (!size || size > 65536) return;
    char t[65537]; memcpy(t, m + rva, size); t[size] = 0;
    if (manifest_has(t, "dpiAwareness", "permonitorv2")) g_dpi_aware = 3;
    else if (manifest_has(t, "dpiAwareness", "permonitor")) g_dpi_aware = 2;
    else if (manifest_has(t, "dpiAwareness", "system")) g_dpi_aware = 1;
    else if (manifest_has(t, "dpiAware", "true/pm")) g_dpi_aware = 2;
    else if (manifest_has(t, "dpiAware", "true")) g_dpi_aware = 1;
    if (getenv("DAISY_TRACE")) lg_warn("dpi: manifest -> level %d", g_dpi_aware);
}

uint64_t lg_now(void) { return g_t0 ? SDL_GetTicks() - g_t0 : 0; }

void lg_warn(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    fputs("daisy: ", stderr); vfprintf(stderr, fmt, ap); fputc('\n', stderr);
    va_end(ap);
}

int lp_cursor_get(void) { return g_cur_id; }

void lp_set_cursor(int id) {
    if (id <= 0) id = 32512;
    if (id == g_cur_id) return;
    g_cur_id = id;
    if (!g_inited) return;
    SDL_SystemCursor sc = SDL_SYSTEM_CURSOR_DEFAULT;
    switch (id) {
    case 32513: sc = SDL_SYSTEM_CURSOR_TEXT; break;
    case 32514: sc = SDL_SYSTEM_CURSOR_WAIT; break;
    case 32515: sc = SDL_SYSTEM_CURSOR_CROSSHAIR; break;
    case 32642: sc = SDL_SYSTEM_CURSOR_NWSE_RESIZE; break;
    case 32643: sc = SDL_SYSTEM_CURSOR_NESW_RESIZE; break;
    case 32644: sc = SDL_SYSTEM_CURSOR_EW_RESIZE; break;
    case 32645: sc = SDL_SYSTEM_CURSOR_NS_RESIZE; break;
    case 32646: sc = SDL_SYSTEM_CURSOR_MOVE; break;
    case 32648: sc = SDL_SYSTEM_CURSOR_NOT_ALLOWED; break;
    case 32649: sc = SDL_SYSTEM_CURSOR_POINTER; break;
    case 32650: sc = SDL_SYSTEM_CURSOR_PROGRESS; break;
    default: sc = SDL_SYSTEM_CURSOR_DEFAULT; break;
    }
    if (!g_sdl_cur[sc]) g_sdl_cur[sc] = SDL_CreateSystemCursor(sc);
    if (g_sdl_cur[sc]) SDL_SetCursor(g_sdl_cur[sc]);
}

int lp_init(void) {
    ensure_dpi_manifest();                  /* the program's own declaration, before it makes a window */
    if (g_inited) return 1;
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        lg_warn("SDL_Init: %s", SDL_GetError());
        return 0;
    }
    SDL_SetHint(SDL_HINT_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR, "0");
    if (lg_look_omarchy()) {
        /* Hyprland draws the window border; libdecor / SDL client-side title bars would be a
         * second, fake caption on top of it. Offscreen has no compositor, so this is a no-op. */
        SDL_SetHint("SDL_VIDEO_WAYLAND_ALLOW_LIBDECOR", "0");
        SDL_SetHint("SDL_VIDEO_WAYLAND_PREFER_LIBDECOR", "0");
    }
    g_inited = 1; g_t0 = SDL_GetTicks(); g_lp_running = 1;
    atexit(lp_dump);
    return 1;
}

/* ---- the window's SDL surface ---- */
/* A client surface is 24-bit colour in a 32-bit word: gdi32 writes 0x00RRGGBB every time, so the
 * top byte is 0 everywhere. Uploaded as ARGB8888 that byte is alpha, and a frame arrives at the
 * compositor fully transparent - the window exists, the pixels are right, and it shows black (an
 * offscreen run cannot see it: write_png() stamps alpha 255 into the file, so DAISY_SHOT looked
 * perfect while every real window was blank). XRGB8888 tells SDL the byte is padding, which is what
 * it actually is. Do not "fix" this by or-ing 0xff000000 into the surface: 0x00RRGGBB is the colour
 * format the whole GDI layer and GetPixel() agree on. */
/* The surface is the whole window - client plus the menu bar's rows - because the bar is part of
 * what the window shows: w->ch is the client height and w->mh the bar above it (0 without one). */
static int surf_h(lgwin *w) { return (w->ch > 0 ? w->ch : 1) + (w->mh > 0 ? w->mh : 0); }
static void make_texture(lgwin *w) {
    if (w->tx) SDL_DestroyTexture(w->tx);
    w->tx = SDL_CreateTexture(w->ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, w->cw > 0 ? w->cw : 1, surf_h(w));
    if (!w->tx) lg_warn("texture %dx%d: %s", w->cw, w->ch, SDL_GetError());
    SDL_SetTextureScaleMode(w->tx, SDL_SCALEMODE_NEAREST);
}

void lp_resize(lgwin *w) {
    sdl_lock();
    if (!w->sw) { sdl_unlock(); return; }
    if (w->cw < 1) w->cw = 1; if (w->ch < 1) w->ch = 1;
    free(w->px);
    w->px = calloc((size_t)w->cw * surf_h(w), 4);
    lg_dc_window_resized(w);
    make_texture(w);
    w->dirty = w->pxdirty = w->erase = 1;
    sdl_unlock();
}

/* The desktop position of a window is the compositor's, not the program's. A tiling window manager
 * places windows itself, so a program that asked for (100,100) can be sitting at (0,26) - and
 * GetWindowRect, ClientToScreen and GetCursorPos all have to say so, because that is the number a
 * Windows program reasons from. The read-back happens once at attach and again on every move.
 *
 * DAISY_WIN_ORIGIN=x,y is how a test says "the compositor placed it there": the offscreen driver
 * obeys SetWindowPosition exactly, so a headless lane could never be in the state the bug was
 * reported from - a window that is not where its program asked - without being told to be. */
static void compositor_place(int *x, int *y) {
    const char *f = getenv("DAISY_WIN_ORIGIN");
    if (f && *f) { int a, b; if (sscanf(f, "%d,%d", &a, &b) == 2) { *x = a; *y = b; } }
}

static void refresh_origin(lgwin *w) {
    if (!w->sw) return;
    /* Popup windows created via SDL_CreatePopupWindow use parent-relative SDL coordinates;
     * keep their Win32 screen origin untouched so lp_sync never drifts across repeated calls. */
    if (SDL_GetWindowParent(w->sw)) return;
    int x, y;
    if (SDL_GetWindowPosition(w->sw, &x, &y)) { w->x = x; w->y = y; }
    /* and DAISY_WIN_ORIGIN, if it is set, has the last word: a test that says "the compositor put it
     * there" is standing in for a driver that moves windows on its own, so a read-back that answers
     * something else is the thing being overridden, not a correction to apply */
    compositor_place(&w->x, &w->y);
}

static void utf8_title(const uint16_t *t, char *o, int n) {
    int k = 0;
    for (int i = 0; t && t[i] && k < n - 4; i++) {
        uint32_t c = t[i];
        if (c < 0x80) o[k++] = (char)c;
        else if (c < 0x800) { o[k++] = (char)(0xc0 | (c >> 6)); o[k++] = (char)(0x80 | (c & 0x3f)); }
        else { o[k++] = (char)(0xe0 | (c >> 12)); o[k++] = (char)(0x80 | ((c >> 6) & 0x3f)); o[k++] = (char)(0x80 | (c & 0x3f)); }
    }
    o[k] = 0;
}

static int is_popup_win(const lgwin *w) {
    return w && (w->style & 0x80000000u) && !(w->style & 0x00c00000u); /* WS_POPUP && !WS_CAPTION */
}

static lgwin *popup_parent(const lgwin *w) {
    if (w && w->owner && w->owner->sw && !is_popup_win(w->owner)) return w->owner;
    for (lgwin *p = g_tops; p; p = p->next)
        if (p != w && !p->dead && p->shown && p->sw && !is_popup_win(p)) return p;
    return 0;
}

void lp_attach(lgwin *w) {
    if (w->client) return;
    sdl_lock();
    if (!lp_init()) { sdl_unlock(); return; }
    char title[1024]; utf8_title(w->title, title, sizeof title);
    int pop = is_popup_win(w);
    int lw = w->ww > 0 ? w->ww : 640, lh = w->wh > 0 ? w->wh : 480;
    if (pop) {
        lgwin *par = popup_parent(w);
        if (par && par->sw) {
            w->sw = SDL_CreatePopupWindow(par->sw, w->x - par->x, w->y - par->y, lw, lh,
                                          SDL_WINDOW_HIDDEN | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_POPUP_MENU);
        }
    }
    if (!w->sw) {
        SDL_WindowFlags f = SDL_WINDOW_HIDDEN | SDL_WINDOW_HIGH_PIXEL_DENSITY;
        if (pop) f |= SDL_WINDOW_BORDERLESS | SDL_WINDOW_UTILITY | SDL_WINDOW_ALWAYS_ON_TOP;
        else if ((w->style & 0x00040000) || w->cls[0] != '#') f |= SDL_WINDOW_RESIZABLE;
        if (lg_look_omarchy()) f |= SDL_WINDOW_BORDERLESS;
        w->sw = SDL_CreateWindow(*title ? title : "daisy", lw, lh, f);
    }
    if (!w->sw) { lg_warn("CreateWindow: %s", SDL_GetError()); sdl_unlock(); return; }
    if (pop || lg_look_omarchy()) SDL_SetWindowBordered(w->sw, false);
    if (pop && !SDL_GetWindowParent(w->sw)) SDL_SetWindowFocusable(w->sw, false);
    w->ren = SDL_CreateRenderer(w->sw, NULL);
    if (!w->ren) lg_warn("renderer: %s", SDL_GetError());
    /* Which ruler the size the program passed is in. A DPI-unaware program is measured in the
     * compositor's logical units: ask for precisely that, and let the compositor stretch the frame
     * exactly as a DPI-unaware Windows program is stretched. An aware one asked for pixels, so divvy
     * the request by the scale the session actually has and let the drawable -
     * SDL_GetWindowSizeInPixels - be the client area. GetClientRect then answers 1915x1038, the D3D
     * back buffer is created 1915x1038, and the texture reaches the window 1:1 instead of being
     * blown up from 1276x692. */
    if (g_dpi_aware) {
        float d = real_scale(w);
        int tw = lw, th = lh;
        if (d > 1.001f) { tw = (int)(lw / d + 0.5f); th = (int)(lh / d + 0.5f); }
        if (tw < 1) tw = 1;
        if (th < 1) th = 1;
        if (tw != lw || th != lh) SDL_SetWindowSize(w->sw, tw, th);
        int pw = 0, ph = 0;
        if (SDL_GetWindowSizeInPixels(w->sw, &pw, &ph) && pw > 0 && ph > 0) {
            if (pw == tw && ph == th && d > 1.001f && (tw != lw || th != lh)) { w->cw = lw; w->ch = lh; }
            else { w->cw = pw; w->ch = ph; }
        } else { w->cw = lw; w->ch = lh; }
    } else { w->cw = lw; w->ch = lh; }
    /* The menu bar is non-client, as on Windows: the window is the size the program asked for and
     * the client is what is left below the strip - so a program that lays out against
     * GetClientRect does not have its last row hidden under the bar. */
    w->mh = lg_menu_height(w); w->mhot = -1;
    w->ch -= w->mh; if (w->ch < 1) w->ch = 1;
    w->ww = w->cw; w->wh = w->ch + w->mh;
    lp_resize(w);
    lp_sync(w);                  /* where the program asked, and where the compositor actually put it */
    w->next = g_tops; g_tops = w;
    SDL_StartTextInput(w->sw);
    sdl_unlock();
}

/* The menu bar is non-client and it can arrive after the window exists: SetMenu is called on a
 * window that was created without one (every program that loads its menu from a resource does
 * this), and on Windows the client area shrinks by the bar's height at that moment - the window
 * rect does not change. The same reconciliation runs when a menu is removed. */
void lp_menu_update(lgwin *w) {
    if (!w || w->client) return;
    int mh = lg_menu_height(w);
    if (!mh) w->mhot = -1;
    if (mh != w->mh) {
        w->ch += w->mh - mh;
        if (w->ch < 1) w->ch = 1;
        w->mh = mh;
        w->wh = w->ch + w->mh;
        lp_resize(w);                      /* the surface itself did not move: only its client part */
        lg_post((uint64_t)w, 0x0005, 0, (int64_t)(uint32_t)w->ch << 16 | (uint32_t)w->cw);
    }
    w->pxdirty = 1;                         /* the strip is part of the frame, painted at present */
    lg_invalidate(w, 0, 1);
}

void lp_title(lgwin *w) {
    sdl_lock();
    if (!w->sw) { sdl_unlock(); return; }
    char t[1024]; utf8_title(w->title, t, sizeof t);
    SDL_SetWindowTitle(w->sw, t);
    sdl_unlock();
}

void lp_show(lgwin *w, int show) {
    sdl_lock();
    if (!w->sw) { sdl_unlock(); return; }
    if (show) SDL_ShowWindow(w->sw); else SDL_HideWindow(w->sw);
    if (show) SDL_RaiseWindow(w->sw);
    sdl_unlock();
}
void lp_set_owner(lgwin *w, lgwin *owner, int modal) {
    sdl_lock();
    if (!w || !owner || !w->sw || !owner->sw || w == owner) { sdl_unlock(); return; }
    w->owner = owner;
    SDL_SetWindowParent(w->sw, owner->sw);
    if (modal) SDL_SetWindowModal(w->sw, true);
    sdl_unlock();
}

static lgwin *win_of_sdl(SDL_Window *sw) {
    if (!sw) return 0;
    for (lgwin *w = g_tops; w; w = w->next) if (w->sw == sw) return w;
    return 0;
}

void lp_sync(lgwin *w) {
    if (!w->sw) return;
    sdl_lock();
    int x = w->x, y = w->y; compositor_place(&x, &y);
    SDL_Window *parsw = is_popup_win(w) ? SDL_GetWindowParent(w->sw) : 0;
    if (parsw) {
        lgwin *par = win_of_sdl(parsw);
        int rx = x - (par ? par->x : 0);
        int ry = y - (par ? par->y : 0);
        if (par && par->cw > 0 && surf_h(par) > 0) {
            int lw = 0, lh = 0;
            if (SDL_GetWindowSize(parsw, &lw, &lh) && lw > 0 && lh > 0) {
                int sh = surf_h(par);
                float sx = (float)lw / (float)par->cw;
                float sy = (float)lh / (float)sh;
                float sc = sx < sy ? sx : sy;
                float dw = (float)par->cw * sc, dh = (float)sh * sc;
                float ox = ((float)lw - dw) * 0.5f, oy = ((float)lh - dh) * 0.5f;
                x = (int)(ox + (float)rx * sc + 0.5f);
                y = (int)(oy + (float)ry * sc + 0.5f);
            } else { x = rx; y = ry; }
        } else { x = rx; y = ry; }
    }
    SDL_SetWindowPosition(w->sw, x, y);
    int tw = w->ww > 0 ? w->ww : w->cw, th = w->wh > 0 ? w->wh : surf_h(w);
    if (g_dpi_aware) {               /* w->ww/wh are pixels: ask for pixels, not logical units */
        float d = win_density(w);
        tw = (int)(tw / d + 0.5f); th = (int)(th / d + 0.5f);
    }
    if (tw < 1) tw = 1;
    if (th < 1) th = 1;
    int curw = 0, curh = 0;
    SDL_GetWindowSize(w->sw, &curw, &curh);
    if (curw != tw || curh != th) SDL_SetWindowSize(w->sw, tw, th);
    refresh_origin(w);
    sdl_unlock();
}

/* Children paint into their own surfaces (each lgwin has a px buffer), and a desktop shows one
 * window: the top's. So before the top is uploaded, its children - and theirs - are copied into it
 * at their client-relative origins, clipped to it. Without this every child window was drawn and
 * then never seen. */
static void composite_kids(lgwin *w);
/* mkwin PREPENDS each child to parent->kids, so the list runs newest -> oldest and its head is
 * GW_HWNDFIRST - the TOPMOST window. Painting is bottom-up: the oldest sibling has to be in the
 * buffer before a newer one can cover it. Walking head-to-tail painted the oldest LAST, so a
 * window created earlier (the list view) was drawn over the ones created after it (the rebar and
 * its toolbar) and the toolbar vanished under the list. Recurse to the end of the list and paint
 * on the way back, which is the reverse order. */
static int is_groupbox(lgwin *k) {
    if (!k || (k->style & 15) != 7) return 0;
    static const uint16_t btn[] = u"Button";
    for (int i = 0; ; i++) {
        uint16_t a = k->cls[i], b = btn[i];
        if (a >= 'A' && a <= 'Z') a += 32;
        if (b >= 'A' && b <= 'Z') b += 32;
        if (a != b) return 0;
        if (!a) return 1;
    }
}
static void composite_one(lgwin *w, lgwin *k, int top, int sh, int grp_pass) {
    if (!k) return;                                     /* end of the sibling list */
    composite_one(w, k->next, top, sh, grp_pass);       /* older siblings first */
    if (k->dead || !k->shown || !k->px) return;
    if (is_groupbox(k) != grp_pass) return;
    composite_kids(k);
    lg_sb_paint(k);
    /* 64-bit: a window can carry CW_USEDEFAULT (INT_MIN) or any other extreme
     * coordinate, and the clipping arithmetic must not overflow on it. */
    int64_t ox = k->x, oy = (int64_t)k->y + top;
    int64_t y0 = oy < top ? top - oy : 0, y1 = k->ch; if (oy + y1 > sh) y1 = sh - oy;
    int64_t x0 = ox < 0 ? -ox : 0, x1 = k->cw; if (ox + x1 > w->cw) x1 = w->cw - ox;
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
    if (x1 > k->cw) x1 = k->cw; if (y1 > k->ch) y1 = k->ch;
    for (int64_t y = y0; y < y1; y++)
        if (x1 > x0) memcpy(w->px + (size_t)(oy + y) * w->cw + (size_t)(ox + x0),
                            k->px + (size_t)y * k->cw + (size_t)x0, (size_t)(x1 - x0) * 4);
}
static void composite_kids(lgwin *w) {
    if (!w->px) return;
    /* the client area starts below this window's menu bar, so a child at client y composites at
     * surface y + mh: a child never covers the bar, exactly as it cannot on Windows */
    composite_one(w, w->kids, w->mh, surf_h(w), 1);
    composite_one(w, w->kids, w->mh, surf_h(w), 0);
}

/* Re-entrant by construction: painting the frame uses a DC on the window, and freeing a DC
 * presents the window it drew on - so the menu strip's paint would present the frame it is
 * being painted into, forever. A present already in progress owns the frame; a nested one is a
 * no-op, and the outer present uploads what the inner one painted. */
static __thread int g_in_present;
void lp_present(lgwin *w) {
    lg_theme_poll();
    /* w->dying: a window being torn down must not present. Its children are destroyed mid-frame,
     * and a present from inside destroy_win would overwrite g_snap - the last frame atexit(lp_dump)
     * writes to DAISY_SHOT - with a half-destroyed one. */
    if (!w->sw || !w->tx || !w->px || w->dead || w->dying) return;
    if (!w->pxdirty || g_in_present) return;
    g_in_present = 1;
    if (!w->client) {
        /* the non-client strip is drawn last, over whatever the client painted under it: the
         * program's own paint never touches rows 0..mh, because its DC starts at mh */
        lg_tpm_prepaint(w);
        composite_kids(w);
        lg_cb_drop_paint(w);
        if (w->mh > 0) { lg_menu_paint(w); lg_menu_pop_paint(w); }
        lg_tpm_paint(w);
        lg_sb_paint(w);
    }
    sdl_lock();
    if (!SDL_UpdateTexture(w->tx, NULL, w->px, w->cw * 4)) {
        w->pxdirty = 0; g_in_present = 0; sdl_unlock(); return;
    }
    if (w->ren) {
        SDL_SetRenderDrawColor(w->ren, 0, 0, 0, 255);
        SDL_RenderClear(w->ren);
        int rw = 0, rh = 0;
        SDL_FRect dst;
        const SDL_FRect *pdst = NULL;
        int sh = surf_h(w);
        if (SDL_GetRenderOutputSize(w->ren, &rw, &rh) && rw > 0 && rh > 0 && w->cw > 0 && sh > 0) {
            float sx = (float)rw / (float)w->cw;
            float sy = (float)rh / (float)sh;
            float sc = sx < sy ? sx : sy;
            dst.w = (float)w->cw * sc;
            dst.h = (float)sh * sc;
            dst.x = ((float)rw - dst.w) * 0.5f;
            dst.y = ((float)rh - dst.h) * 0.5f;
            pdst = &dst;
        }
        SDL_RenderTexture(w->ren, w->tx, NULL, pdst);
        SDL_RenderPresent(w->ren);
    }
    sdl_unlock();
    w->pxdirty = 0;
    g_in_present = 0;
    if (getenv("DAISY_SHOT") && !w->client && snap_keep()) {   /* keep the frame the desktop would have seen */
        if (g_snapw != w->cw || g_snaph != surf_h(w)) {
            free(g_snap); g_snap = malloc((size_t)w->cw * surf_h(w) * 4);
            g_snapw = g_snap ? w->cw : 0; g_snaph = g_snap ? surf_h(w) : 0;
        }
        if (g_snap) memcpy(g_snap, w->px, (size_t)w->cw * surf_h(w) * 4);
    }
}

void lp_present_all(void) {
    uint64_t self = (uint64_t)(uintptr_t)pthread_self();
    for (lgwin *w = g_tops; w; w = w->next)
        if (!w->tid || w->tid == self) lp_present(w);
}

/* A Direct3D back buffer, scaled into the client area. Nearest-neighbour only: a D3D program sets its
 * own resolution, and a test that draws a 240x160 triangle wants those pixels, not a bilinear blur.
 * Presenting a D3D frame is also the moment the desktop sees it, so the pixels are uploaded here
 * rather than waiting for the program's message loop to run lp_present_all. */
void lp_frame_argb(lgwin *w, const uint32_t *src, int iw, int ih) {
    if (!w || !w->px || iw <= 0 || ih <= 0) return;
    if (getenv("DAISY_D3D_TRACE")) fprintf(stderr, "d3d9: ---- frame %ld presented to a window\n", g_frame + 1);
    for (int y = 0; y < w->ch; y++) {
        int sy = (int)((int64_t)y * ih / w->ch); if (sy >= ih) sy = ih - 1;
        const uint32_t *s = src + (size_t)sy * iw;
        uint32_t *d = w->px + (size_t)(y + w->mh) * w->cw;
        for (int x = 0; x < w->cw; x++) {
            int sx = (int)((int64_t)x * iw / w->cw); if (sx >= iw) sx = iw - 1;
            d[x] = s[sx] & 0x00ffffffu;
        }
    }
    w->pxdirty = 1;
    lp_present(w);
}

/* A D3D9 device can be created with no window at all - the demo rung does exactly that - and its
 * frames still exist. Present uploads them here so a headless run can read the frame the program
 * drew; write_png() only ever looks at the low 24 bits, which is the same colour a window would get. */
void lp_frame_snap(const uint32_t *argb, int iw, int ih) {
    if (!lp_init()) return;       /* a windowless device may be the first thing that needs the platform:
                                   * this is what registers the shot writer the headless run depends on */
    if (!argb || iw <= 0 || ih <= 0) return;
    if (getenv("DAISY_D3D_TRACE")) fprintf(stderr, "d3d9: ---- frame %ld presented without a window\n", g_frame + 1);
    if (getenv("DAISY_SHOT") && !snap_keep()) return;
    if (g_snapw != iw || g_snaph != ih) {
        free(g_snap); g_snap = malloc((size_t)iw * ih * 4);
        g_snapw = g_snap ? iw : 0; g_snaph = g_snap ? ih : 0;
    }
    if (g_snap) memcpy(g_snap, argb, (size_t)iw * ih * 4);
}

/* the first top-level window: the desktop a program actually has here */
lgwin *lg_top(void) {
    for (lgwin *w = g_tops; w; w = w->next) if (!w->dead && !w->client) return w;
    return 0;
}

void lp_close(lgwin *w) {
    sdl_lock();
    lgwin **p = &g_tops; while (*p && *p != w) p = &(*p)->next; if (*p) *p = w->next;
    if (w->tx) SDL_DestroyTexture(w->tx);
    if (w->ren) SDL_DestroyRenderer(w->ren);
    if (w->sw) { if (w->owner) SDL_SetWindowModal(w->sw, false); SDL_DestroyWindow(w->sw); }
    w->tx = 0; w->ren = 0; w->sw = 0;
    free(w->px); w->px = 0;
    sdl_unlock();
}

/* ---- keys ---- */
static uint32_t vk_of(SDL_Scancode sc) {
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) return 'A' + (sc - SDL_SCANCODE_A);
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) return '1' + (sc - SDL_SCANCODE_1);
    if (sc == SDL_SCANCODE_0) return '0';
    switch (sc) {
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return 0x0d;
    case SDL_SCANCODE_ESCAPE: return 0x1b;
    case SDL_SCANCODE_BACKSPACE: return 0x08;
    case SDL_SCANCODE_TAB: return 0x09;
    case SDL_SCANCODE_SPACE: return 0x20;
    case SDL_SCANCODE_LEFT: return 0x25; case SDL_SCANCODE_UP: return 0x26;
    case SDL_SCANCODE_RIGHT: return 0x27; case SDL_SCANCODE_DOWN: return 0x28;
    case SDL_SCANCODE_DELETE: return 0x2e; case SDL_SCANCODE_INSERT: return 0x2d;
    case SDL_SCANCODE_HOME: return 0x24; case SDL_SCANCODE_END: return 0x23;
    case SDL_SCANCODE_PAGEUP: return 0x21; case SDL_SCANCODE_PAGEDOWN: return 0x22;
    case SDL_SCANCODE_LSHIFT: return 0x10; case SDL_SCANCODE_RSHIFT: return 0x10;
    case SDL_SCANCODE_LCTRL: return 0x11; case SDL_SCANCODE_RCTRL: return 0x11;
    case SDL_SCANCODE_LALT: return 0x12; case SDL_SCANCODE_RALT: return 0x12;
    case SDL_SCANCODE_F1: return 0x70; case SDL_SCANCODE_F2: return 0x71; case SDL_SCANCODE_F3: return 0x72;
    case SDL_SCANCODE_F4: return 0x73; case SDL_SCANCODE_F5: return 0x74; case SDL_SCANCODE_F6: return 0x75;
    case SDL_SCANCODE_F7: return 0x76; case SDL_SCANCODE_F8: return 0x77; case SDL_SCANCODE_F9: return 0x78;
    case SDL_SCANCODE_F10: return 0x79; case SDL_SCANCODE_F11: return 0x7a; case SDL_SCANCODE_F12: return 0x7b;
    case SDL_SCANCODE_MINUS: return 0xbd; case SDL_SCANCODE_EQUALS: return 0xbb;
    case SDL_SCANCODE_LEFTBRACKET: return 0xdb; case SDL_SCANCODE_RIGHTBRACKET: return 0xdd;
    case SDL_SCANCODE_BACKSLASH: return 0xdc; case SDL_SCANCODE_SEMICOLON: return 0xba;
    case SDL_SCANCODE_APOSTROPHE: return 0xde; case SDL_SCANCODE_COMMA: return 0xbc;
    case SDL_SCANCODE_PERIOD: return 0xbe; case SDL_SCANCODE_SLASH: return 0xbf;
    case SDL_SCANCODE_GRAVE: return 0xc0; case SDL_SCANCODE_CAPSLOCK: return 0x14;
    case SDL_SCANCODE_KP_0: return 0x60; case SDL_SCANCODE_KP_1: return 0x61; case SDL_SCANCODE_KP_2: return 0x62;
    case SDL_SCANCODE_KP_3: return 0x63; case SDL_SCANCODE_KP_4: return 0x64; case SDL_SCANCODE_KP_5: return 0x65;
    case SDL_SCANCODE_KP_6: return 0x66; case SDL_SCANCODE_KP_7: return 0x67; case SDL_SCANCODE_KP_8: return 0x68;
    case SDL_SCANCODE_KP_9: return 0x69; case SDL_SCANCODE_KP_MULTIPLY: return 0x6a;
    case SDL_SCANCODE_KP_PLUS: return 0x6b; case SDL_SCANCODE_KP_MINUS: return 0x6d;
    case SDL_SCANCODE_KP_PERIOD: return 0x6e; case SDL_SCANCODE_KP_DIVIDE: return 0x6f;
    default: return 0;
    }
}

/* ---- pointer geometry ------------------------------------------------------------------------
 * SDL hands every pointer event a position inside its own window, and that window IS the client
 * area a Win32 program is given: the same space as GetClientRect, the surface in w->px, and every
 * lParam. It is not the desktop. No window origin may enter that path - the bug this replaces
 * subtracted w->x/w->y from coordinates that had never had them added, so every click landed one
 * window-origin up and to the left of the pixel under the pointer, and anything past
 * (client - origin) was unreachable: the right and bottom of the window went dead, which is
 * exactly what a hand on the machine reported. A window's position belongs to the desktop-facing
 * calls only (GetCursorPos, ScreenToClient, ClientToScreen, GetWindowRect), and it has to be the
 * position the compositor gave the window, not the one the program asked for: a tiling window
 * manager places windows itself. */
static void win_origin(lgwin *w, int *ox, int *oy) {
    int x = 0, y = 0;
    for (lgwin *k = w; k; k = k->parent) { x += k->x; y += k->y; }
    *ox = x; *oy = y;
}

/* w's offset inside t's client area: a child's x/y is relative to its parent's client */
static void rel_origin(lgwin *w, lgwin *t, int *ox, int *oy) {
    int x = 0, y = 0;
    for (lgwin *k = w; k && k != t; k = k->parent) { x += k->x; y += k->y; }
    *ox = x; *oy = y;
}

static lgwin *top_of(lgwin *w) { while (w && w->parent) w = w->parent; return w; }

/* the top window under a desktop point, by the position the compositor reports */
static lgwin *top_at(int x, int y) {
    for (lgwin *w = g_tops; w; w = w->next) {
        if (w->dead || !w->shown) continue;
        int ox, oy; win_origin(w, &ox, &oy);
        if (x >= ox && y >= oy && x < ox + w->ww && y < oy + w->wh) return w;
    }
    return 0;
}

static lgwin *top_focus(void) {
    lgwin *f = lg_focus_get(); while (f && f->parent) f = f->parent;
    if (f && !f->dead) return f;
    for (lgwin *w = g_tops; w; w = w->next) if (!w->dead && w->shown) return w;
    return g_tops;
}

/* The deepest visible child under the point, in that child's client coordinates.  Windows delivers
 * a pointer message to the innermost window that owns the point, and a program's real layout is
 * nested (7zFM: frame -> 7-Zip::Panel -> SysListView32), so stopping at the first level would hand
 * every click in the file panel to the panel instead of the list view inside it. */
static lgwin *child_at(lgwin *t, int x, int y, int *cx, int *cy) {
    for (lgwin *k = t->kids; k; k = k->next)
        if (k->shown && !k->dead && x >= k->x && y >= k->y && x < k->x + k->ww && y < k->y + k->wh)
            return child_at(k, x - k->x, y - k->y, cx, cy);
    *cx = x; *cy = y;
    return t;
}

static int64_t lp_xy(int x, int y) { return (int64_t)((uint32_t)(uint16_t)x | ((uint32_t)(uint16_t)y << 16)); }

/* where a pointer event for exactly this client point goes: the captured window sees every
 * pointer message wherever the pointer is (that is what SetCapture buys a program: a drag keeps
 * tracking outside the window and the button up is never lost, which is what left a stuck button
 * behind), otherwise the window - or child - that owns the point. */
static lgwin *pointer_target(lgwin *t, int x, int y, int *cx, int *cy) {
    lgwin *cap = lg_capture_get();
    if (cap && !cap->dead && top_of(cap) == t) {
        int rx, ry; rel_origin(cap, t, &rx, &ry);
        *cx = x - rx; *cy = y - ry;
        return cap;
    }
    return child_at(t, x, y, cx, cy);
}

/* a desktop point -> the top window it belongs to, and the point in that window's client space.
 * With no window under the point a capture still owns it: that is a drag that has left the frame. */
static lgwin *from_desktop(int x, int y, int *cx, int *cy) {
    lgwin *t = top_at(x, y);
    if (!t) {
        lgwin *cap = lg_capture_get();
        if (!cap || cap->dead) return 0;
        t = top_of(cap);
    }
    int ox, oy; win_origin(t, &ox, &oy);
    *cx = x - ox; *cy = y - oy - t->mh;      /* the client starts below the menu bar */
    return t;
}

/* in the client area, or on the menu bar of the window that has one (rows -mh..-1 of client
 * space): the bar is part of t's own frame, so a pointer over it is still over t - and treating it
 * as outside would send WM_MOUSELEAVE for every move across the bar. */
static int in_client(lgwin *t, int x, int y) {
    return t && x >= 0 && y >= -t->mh && x < t->cw && y < t->ch;
}

/* the desktop point a client point of t is: the only place a window origin is added, and the only
 * reason the origin has to be the compositor's - GetCursorPos answers with what comes out here */
static void cursor_to(lgwin *t, int x, int y) {
    int ox, oy; win_origin(t, &ox, &oy);
    g_lp_mx = ox + x; g_lp_my = oy + t->mh + y;   /* the inverse of from_desktop */
}

/* A program asks to be told when the pointer leaves its client area (TrackMouseEvent with TME_LEAVE;
 * Dear ImGui asks on the first WM_MOUSEMOVE it sees) and the answer is WM_MOUSELEAVE, once. Windows
 * requires the request again after each answer, which is why the flag is cleared on the way out. */
static lgwin *g_hover;                  /* the window the pointer is inside, as of the last event */
static void hover_set(lgwin *now) {
    if (g_hover == now) return;
    lgwin *old = g_hover; g_hover = now;
    if (old && !old->dead && old->trk) { old->trk = 0; lg_post((uint64_t)old, 0x02a3, 0, 0); }
}

/* ---- buttons ---- */
static int g_btn[8];                    /* buttons SDL says are down, by SDL index (1 = left) */
static lgwin *g_implicit;                /* the capture the platform took, not the program */
static int g_tpm_swallow;               /* bitmask of buttons consumed by tracked popup, ignore matching up */

static uint64_t btn_mask(int btn) { return btn == SDL_BUTTON_LEFT ? 1 : btn == SDL_BUTTON_RIGHT ? 2 : 16; }
static int any_button_down(void) { for (int i = 0; i < 8; i++) if (g_btn[i]) return 1; return 0; }

/* A double click is a second press of the same button on the same window, close in time and place.
 * Windows synthesises it (WM_LBUTTONDBLCLK instead of the second WM_LBUTTONDOWN) only for a window
 * whose class asked for it with CS_DBLCLKS, which is why the class style is the gate here: a
 * SysListView32 sets it and an ordinary window does not, so a fixture that clicks twice gets two
 * plain presses unless it registered its class with 0x8. 500 ms and 4 px are the Windows defaults
 * (GetDoubleClickTime, SM_CXDOUBLECLK). */
static struct { lgwin *w; int btn; uint64_t t; int x, y; } g_lastclk;
static int is_dblclk(lgwin *w, int btn, int x, int y) {
    uint64_t now = lg_now();
    int hit = g_lastclk.w == w && g_lastclk.btn == btn && now - g_lastclk.t <= 500 &&
              abs(x - g_lastclk.x) <= 4 && abs(y - g_lastclk.y) <= 4;
    /* a triple click starts over: the third press is not a second double click */
    g_lastclk.w = hit ? 0 : w; g_lastclk.btn = btn; g_lastclk.t = now; g_lastclk.x = x; g_lastclk.y = y;
    return hit;
}
static void btn_at(int btn, int down, lgwin *t, int x, int y) {
    cursor_to(t, x, y);
    int bbit = 1 << (btn & 7);
    if (!down && (g_tpm_swallow & bbit)) {
        g_tpm_swallow &= ~bbit;
        if (btn >= 0 && btn < 8 && g_btn[btn]) g_btn[btn]--;
        return;
    }
    if (lg_tpm_active()) {
        if (down && t && lg_tpm_click(t, btn, down, x, y + t->mh)) {
            g_tpm_swallow |= bbit;
            if (btn >= 0 && btn < 8) g_btn[btn]++;
        }
        return;
    }
    if (lg_cb_drop_active()) {
        if (down && t && lg_cb_drop_click(t, btn, down, x, y + t->mh)) {
            g_tpm_swallow |= bbit;
            if (btn >= 0 && btn < 8) g_btn[btn]++;
            return;
        }
    }
    /* a left click on the menu bar (or on an open popup) is the menu's: it opens the popup or
     * posts WM_COMMAND, and the client never sees it - as on Windows, the bar is non-client.
     * (x,y) is the top window's client point, so the bar is y in [-mh,-1] and the surface point
     * the menu paints at is y+mh. */
    if (down && btn == SDL_BUTTON_LEFT && t && t->mh > 0 && y + t->mh >= 0 && lg_menu_click(t, x, y + t->mh)) return;
    int cx, cy;
    lgwin *w = pointer_target(t, x, y, &cx, &cy);
    if (!w) return;
    uint32_t msg = btn == SDL_BUTTON_LEFT ? (down ? 0x201 : 0x202) :
                   btn == SDL_BUTTON_RIGHT ? (down ? 0x204 : 0x205) : (down ? 0x207 : 0x208);
    /* the second press of a double click is WM_*BUTTONDBLCLK, not another WM_*BUTTONDOWN - but
     * only for a window whose class asked for it (CS_DBLCLKS), which is what makes this invisible
     * to a program that never opted in */
    if (down && (btn == SDL_BUTTON_LEFT || btn == SDL_BUTTON_RIGHT) && lg_cls_dblclks(w) && is_dblclk(w, btn, cx, cy))
        msg += 2;
    uint64_t wp = btn_mask(btn) | (g_lp_down[0x10] ? 8 : 0) | (g_lp_down[0x11] ? 4 : 0) | (g_lp_down[0x12] ? 0x20 : 0);
    if (down) {
        /* Popup menus (WS_POPUP without WS_CAPTION) are shown SW_SHOWNOACTIVATE and must not steal
         * focus from the owner window - sending WM_KILLFOCUS on mouse-down dismisses Qt menus before
         * WM_LBUTTONUP can trigger the clicked action. */
        if (!is_popup_win(w)) lg_focus_set(w);
        /* Windows captures the pointer for the window a button goes down on, so the release is
         * delivered even if the pointer has left the window by then. Without it a drag that ends
         * outside drops its WM_LBUTTONUP and every toolkit shows the widget still held down. */
        if (!lg_capture_get()) { lg_capture_set(w); g_implicit = w; }
        if (btn >= 0 && btn < 8) g_btn[btn]++;
    } else {
        if (btn >= 0 && btn < 8 && g_btn[btn]) g_btn[btn]--;
        /* posted first: the program sees the release, then learns who holds the pointer now */
        lg_post((uint64_t)w, msg, wp, lp_xy(cx, cy));
        if (!any_button_down() && g_implicit && g_implicit == lg_capture_get()) { lgwin *c = g_implicit; g_implicit = 0; lg_capture_release(c); }
        return;
    }
    lg_post((uint64_t)w, msg, wp, lp_xy(cx, cy));
}

/* the menu bar's hot item follows the pointer: the bar is at surface rows 0..mh, the client point
 * is measured from mh down, so a client y of -mh..-1 is over the bar. Only the highlight state
 * changes here - what a click does is the program's business (WM_COMMAND), not the platform's. */
void menu_hover(lgwin *t, int x, int y) {
    if (!t || t->mh <= 0) return;
    int hit = lg_menu_hit(t, x, y + t->mh);
    /* with a popup open, moving along the bar switches which one is open (Windows does this),
     * and moving into the popup lights the row under the pointer */
    if (hit != t->mhot || (t->md > 0 && hit >= 0 && hit != t->mopen)) {
        t->mhot = hit;
        if (t->md > 0 && hit >= 0 && hit != t->mopen) {
            t->md = 1; t->mp[0] = hit; t->mp[1] = 0;
            t->mopen = hit; t->mpop = 0; t->pxdirty = 1;
            lg_menu_init_popup(t, hit);
        }
        t->pxdirty = 1;
    }
    if (t->md <= 0) return;
    /* the deepest popup under the pointer; a row that has a submenu opens it on hover, as a
     * Windows menu does, and a pointer over an outer popup trims the deeper ones back */
    lg_menu_hover_pop(t, x, y + t->mh);
}

/* one motion message, in the client space of the top window it belongs to */
static void move_at(lgwin *t, int x, int y) {
    cursor_to(t, x, y);
    if (lg_tpm_active()) { lg_tpm_hover(t, x, y + t->mh); lp_set_cursor(32512); return; }
    if (lg_cb_drop_active() && lg_cb_drop_hover(t, x, y + t->mh)) { lp_set_cursor(32512); return; }
    menu_hover(t, x, y);
    hover_set(in_client(t, x, y) ? t : 0);
    if (t->md > 0 || y < 0) lp_set_cursor(32512);
    int cx, cy;
    lgwin *w = pointer_target(t, x, y, &cx, &cy);
    if (!w) return;
    if (t->md <= 0 && y >= 0) lg_send(w, 0x0020, (uint64_t)(uintptr_t)w, (int64_t)(1u | (0x0200u << 16)));
    lg_post((uint64_t)w, 0x200, 0, lp_xy(cx, cy));
}

/* A wheel notch is 120 in the high word, positive away from the user, and - unlike every other
 * mouse message - its lParam is the *screen* point, so a program can scroll a window it is not in. */
static void wheel_at(int notches, int sx, int sy) {
    int cx, cy; lgwin *t = from_desktop(sx, sy, &cx, &cy); if (!t) return;
    if (lg_cb_drop_active() && lg_cb_drop_wheel(t, notches)) return;
    hover_set(in_client(t, cx, cy) ? t : 0);
    int wx, wy; lgwin *w = pointer_target(t, cx, cy, &wx, &wy); if (!w) return;
    lg_post((uint64_t)w, 0x020a, (uint64_t)((uint32_t)(uint16_t)(notches * 120) << 16), lp_xy(sx, sy));
}

/* ---- the same three, from SDL: the event names its window, and its x/y are that window's client
 * space - which is the space Win32 calls the client area, so nothing here scales or subtracts ---- */
/* A pointer event arrives in the window's own coordinates, which SDL measures in the compositor's
 * logical units, and has to become a client point in whatever ruler the process declared. For a
 * DPI-aware program that ruler is pixels, so the logical event is multiplied by the same scale the
 * client area was: a click then lands where the widget is, and the g2 hit test lives or dies here.
 * Note what is *not* done: no window origin is subtracted. SDL already speaks the client's space. */
static void ev_pt(lgwin *w, float fx, float fy, int *cx, int *cy) {
    if (w && w->sw && w->cw > 0 && surf_h(w) > 0) {
        int lw = 0, lh = 0;
        if (SDL_GetWindowSize(w->sw, &lw, &lh) && lw > 0 && lh > 0) {
            int sh = surf_h(w);
            float sx = (float)lw / (float)w->cw;
            float sy = (float)lh / (float)sh;
            float sc = sx < sy ? sx : sy;
            float dw = (float)w->cw * sc, dh = (float)sh * sc;
            float ox = ((float)lw - dw) * 0.5f, oy = ((float)lh - dh) * 0.5f;
            *cx = (int)((fx - ox) / sc + 0.5f);
            *cy = (int)((fy - oy) / sc + 0.5f) - w->mh;
            return;
        }
    }
    float d = g_dpi_aware && w ? win_density(w) : 1.0f;
    *cx = (int)(fx * d + 0.5f);
    *cy = (int)(fy * d + 0.5f) - (w ? w->mh : 0);   /* SDL measures the whole surface; the client is below the bar */
}

static lgwin *win_of_id(SDL_WindowID id) {
    for (lgwin *w = g_tops; w; w = w->next) if (w->sw && SDL_GetWindowID(w->sw) == id) return w;
    return 0;
}

static void mouse_btn(int btn, int down, SDL_WindowID id, float fx, float fy) {
    lgwin *t = win_of_id(id); if (!t) return;
    int cx, cy; ev_pt(t, fx, fy, &cx, &cy);
    btn_at(btn, down, t, cx, cy);
}

static void mouse_move(SDL_WindowID id, float fx, float fy) {
    lgwin *t = win_of_id(id); if (!t) return;
    int cx, cy; ev_pt(t, fx, fy, &cx, &cy);
    move_at(t, cx, cy);
}

/* ---- and from the scripted timeline, which is a desktop ---- */
static int g_cx, g_cy;                  /* the last scripted client-space point */

static void script_move(int x, int y) {
    g_lp_mx = x; g_lp_my = y;
    int cx, cy; lgwin *t = from_desktop(x, y, &cx, &cy);
    if (!t) { hover_set(0); return; }
    move_at(t, cx, cy);
}

static void script_btn(int btn, int down) {
    int cx, cy; lgwin *t = from_desktop(g_lp_mx, g_lp_my, &cx, &cy); if (!t) return;
    btn_at(btn, down, t, cx, cy);
}

/* The character a keydown produces when no text input follows it. Real typing is translated by
 * SDL (SDL_EVENT_TEXT_INPUT, which already knows the layout, dead keys and IME), so this table is
 * only for scripted input and for the ASCII keys Windows programs read from WM_CHAR. */
static int vk_char(uint32_t vk) {
    int shift = vk != 0x10 && vk < 512 && g_lp_down[0x10];
    static const char *punct = ")!@#$%^&*(";
    if (vk >= 'A' && vk <= 'Z') return shift ? (int)vk : (int)vk + 32;
    if (vk >= '0' && vk <= '9') return shift ? punct[vk - '0'] : (int)vk;
    switch (vk) {
    case 0x08: return '\b'; case 0x09: return '\t'; case 0x0d: return '\r'; case 0x1b: return 0x1b;
    case 0x20: return ' ';
    case 0xba: return shift ? ':' : ';'; case 0xbb: return shift ? '+' : '=';
    case 0xbc: return shift ? '<' : ','; case 0xbd: return shift ? '_' : '-';
    case 0xbe: return shift ? '>' : '.'; case 0xbf: return shift ? '?' : '/';
    case 0xc0: return shift ? '~' : '`'; case 0xdb: return shift ? '{' : '[';
    case 0xdc: return shift ? '|' : '\\'; case 0xdd: return shift ? '}' : ']';
    case 0xde: return shift ? '"' : '\'';
    case 0x60: case 0x61: case 0x62: case 0x63: case 0x64:
    case 0x65: case 0x66: case 0x67: case 0x68: case 0x69: return (int)vk - 0x60 + '0';
    case 0x6a: return '*'; case 0x6b: return '+'; case 0x6d: return '-'; case 0x6e: return '.'; case 0x6f: return '/';
    default: return 0;
    }
}

static void key_ev(uint32_t vk, int down, int repeat) {
    if (vk < 512 && down && !repeat) { if (!g_lp_down[vk]) { g_lp_down[vk] = 1; } }
    if (vk < 512 && !down) g_lp_down[vk] = 0;
    lgwin *top = top_focus(); if (!top) return;
    if (down && lg_tpm_active() && lg_tpm_key(vk)) return;
    if (down && lg_cb_drop_active() && lg_cb_drop_key(vk)) return;
    /* the menu owns the arrow keys and Escape once it is live (a popup is open): Windows sends
     * the program no WM_KEYDOWN for them, and the menu moves instead */
    if (down && top->mh > 0 && lg_menu_key(top, vk)) { lg_invalidate(top, 0, 0); return; }
    /* Alt or F10 alone opens the bar with its first item lit (Windows' keyboard entry to a
     * menu): the keys after it are for the menu, not for the program. */
    if (down && vk == 0x12 && top->mh > 0) {
        top->md = 1; top->mp[0] = 0; top->mp[1] = 0; top->mhot = 0; top->pxdirty = 1;
        lg_invalidate(top, 0, 0);
        return;
    }
    /* Windows posts a key to the window with the focus, and to the active window only when
     * nothing has it - the top window is the wrong recipient whenever a child took the focus
     * (7zFM's file panel is a list view with the focus, and its VK_RETURN is what opens a folder
     * or an archive). */
    lgwin *w = lg_focus_get();
    if (!w || w->dead) w = top;
    int64_t lp = 1 | ((int64_t)(vk < 512 ? 0 : 0) << 16) | ((int64_t)(repeat ? 1 : 0) << 30);
    /* Alt (or F10) held makes the next key a system key: Windows sends WM_SYSKEYDOWN/UP, not
     * WM_KEYDOWN/UP, and that is the only way a program ever sees Alt+F4 - the frame's default
     * proc closes the window on WM_SYSKEYDOWN with VK_F4.  Posting plain WM_KEYDOWN meant Alt+F4
     * did nothing here.  Bit 29 of lParam is the context code, set exactly when Alt is down. */
    int alt = vk != 0x12 && vk != 0x79 && g_lp_down[0x12];
    if (alt) lp |= (int64_t)1 << 29;
    lg_post((uint64_t)w, down ? (alt ? 0x104 : 0x100) : (alt ? 0x105 : 0x101), vk, lp);
}

static void resized(lgwin *w, int nw, int nh) {
    /* the drawable is the whole window; the client is what is left below the menu bar */
    int ch = nh > 0 ? nh : 1;
    if (w->mh) { ch -= w->mh; if (ch < 1) ch = 1; }
    if (nw == w->cw && ch == w->ch) return;
    w->ww = w->cw = nw > 0 ? nw : 1; w->wh = nh > 0 ? nh : 1; w->ch = ch;
    lp_resize(w);
    lg_post((uint64_t)w, 0x0005, 0, (int64_t)(uint32_t)w->ch << 16 | (uint32_t)w->cw);
    lg_invalidate(w, 0, 1);
}
static void resized_logical(lgwin *w, int nw, int nh) {
    if (g_dpi_aware) { float d = win_density(w); nw = (int)(nw * d + 0.5f); nh = (int)(nh * d + 0.5f); }
    resized(w, nw, nh);
}

/* WM_DPICHANGED: the window moved to a screen with another scale, which on a mixed-DPI desktop is
 * an ordinary event and not a reconfiguration. The client area is re-measured in the new pixels and
 * the program is told, with the rectangle Windows would offer it (the same client area, re-expressed
 * in the new DPI's pixels) so a handler that resizes itself does the right thing. */
static int32_t g_dpirect[4];
static void dpi_changed(lgwin *w) {
    int pw = 0, ph = 0;
    if (!SDL_GetWindowSizeInPixels(w->sw, &pw, &ph) || pw < 1 || ph < 1) { pw = w->cw; ph = w->ch; }
    resized(w, pw, ph);
    int dpi = lp_dpi_of(w);
    g_dpirect[0] = w->x; g_dpirect[1] = w->y;
    g_dpirect[2] = w->x + w->ww; g_dpirect[3] = w->y + w->wh;
    lg_post((uint64_t)w, 0x02e0, ((uint64_t)(uint32_t)dpi << 16) | (uint32_t)dpi, (int64_t)(intptr_t)g_dpirect);
}

/* ---- the event pump ---- */
static void do_event(const SDL_Event *e) {
    switch (e->type) {
    case SDL_EVENT_QUIT:
        g_lp_quit = 1;
        for (lgwin *w = g_tops; w; w = w->next) if (!w->dead) lg_post((uint64_t)w, 0x0010, 0, 0);
        break;
    case SDL_EVENT_WINDOW_EXPOSED:
        for (lgwin *w = g_tops; w; w = w->next) if (w->sw && SDL_GetWindowID(w->sw) == e->window.windowID) lg_invalidate(w, 0, 0);
        break;
    case SDL_EVENT_WINDOW_RESIZED:
        for (lgwin *w = g_tops; w; w = w->next) if (w->sw && SDL_GetWindowID(w->sw) == e->window.windowID) resized_logical(w, e->window.data1, e->window.data2);
        break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        /* the drawable, which for a DPI-aware process is the client area itself: fractional scales
         * do not divide evenly, so this is the number Windows has to see, not logical*scale */
        if (g_dpi_aware)
            for (lgwin *w = g_tops; w; w = w->next) if (w->sw && SDL_GetWindowID(w->sw) == e->window.windowID) resized(w, e->window.data1, e->window.data2);
        break;
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
        if (g_dpi_aware) { lgwin *w = win_of_id(e->window.windowID); if (w) dpi_changed(w); }
        break;
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        for (lgwin *w = g_tops; w; w = w->next) if (w->sw && SDL_GetWindowID(w->sw) == e->window.windowID) lg_post((uint64_t)w, 0x0010, 0, 0);
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        for (lgwin *w = g_tops; w; w = w->next) if (w->sw && SDL_GetWindowID(w->sw) == e->window.windowID) lg_active(w, 1);
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        for (lgwin *w = g_tops; w; w = w->next) if (w->sw && SDL_GetWindowID(w->sw) == e->window.windowID) lg_active(w, 0);
        break;
    case SDL_EVENT_WINDOW_MOVED:
        /* the compositor moved it, or obeyed a move: either way its origin is the answer, not the
         * request - and every desktop-facing coordinate is measured from it */
        { lgwin *w = win_of_id(e->window.windowID); if (w) refresh_origin(w); }
        break;
    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
        { lgwin *t = win_of_id(e->window.windowID); if (t && g_hover == t) hover_set(0); }
        break;
    case SDL_EVENT_KEY_DOWN: { uint32_t vk = vk_of(e->key.scancode); if (vk) key_ev(vk, 1, e->key.repeat); break; }
    case SDL_EVENT_KEY_UP:   { uint32_t vk = vk_of(e->key.scancode); if (vk) key_ev(vk, 0, 0); break; }
    case SDL_EVENT_TEXT_INPUT: {
        lgwin *w = lg_focus_get();
        if (!w || w->dead) w = top_focus();
        if (!w) break;
        const uint8_t *p = (const uint8_t *)e->text.text;
        while (p && *p) {
            uint32_t c = *p++;
            int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;   /* UTF-8 length, one step each: no unsequenced p++ */
            c &= more == 3 ? 7 : more == 2 ? 0xf : more == 1 ? 0x1f : 0xff;
            for (int k = 0; k < more && *p; k++) c = (c << 6) | (*p++ & 0x3f);
            lg_post((uint64_t)w, 0x0102, c, 1);
        }
        break;
    }
    case SDL_EVENT_MOUSE_MOTION: mouse_move(e->motion.windowID, e->motion.x, e->motion.y); break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: mouse_btn(e->button.button, 1, e->button.windowID, e->button.x, e->button.y); break;
    case SDL_EVENT_MOUSE_BUTTON_UP: mouse_btn(e->button.button, 0, e->button.windowID, e->button.x, e->button.y); break;
    case SDL_EVENT_MOUSE_WHEEL: {
        lgwin *t = win_of_id(e->wheel.windowID); if (!t) break;
        int cx, cy; ev_pt(t, e->wheel.mouse_x, e->wheel.mouse_y, &cx, &cy);
        wheel_at((int)e->wheel.y, t->x + cx, t->y + cy);
        break;
    }
    default: break;
    }
}

/* ---- scripted input: what a test cannot do with hands ---- */
static void script_load(void) {
    const char *s = getenv("DAISY_EVENTS"); g_ev_ready = 1;
    if (!s || !*s) return;
    char buf[4096]; snprintf(buf, sizeof buf, "%s", s);
    for (char *tok = strtok(buf, " "); tok && g_nev < 64; tok = strtok(0, " ")) {
        int at, a = 0, b = 0; char kind[32], arg[256] = {0};
        if (sscanf(tok, "%d:%31[^:]:%255s", &at, kind, arg) < 2) continue;
        if (!strcmp(kind, "move") || !strcmp(kind, "resize") || !strcmp(kind, "cmove")) { if (arg[0]) sscanf(arg, "%d,%d", &a, &b); }
        else if (arg[0]) a = (int)strtol(arg, 0, 0);
        lev *e = &g_ev[g_nev++]; e->at = at; e->a = a; e->b = b;
        e->kind = !strcmp(kind, "keydown") ? 1 : !strcmp(kind, "keyup") ? 2 : !strcmp(kind, "char") ? 3 :
                  !strcmp(kind, "move") ? 4 : !strcmp(kind, "down") ? 5 : !strcmp(kind, "up") ? 6 :
                  !strcmp(kind, "close") ? 7 : !strcmp(kind, "resize") ? 8 : !strcmp(kind, "wheel") ? 9 :
                  !strcmp(kind, "cmove") ? 10 : !strcmp(kind, "cdown") ? 11 : !strcmp(kind, "cup") ? 12 : 0;
    }
}

void lp_event_script(void) {
    if (!g_ev_ready) script_load();
    uint64_t now = lg_now();
    while (g_evi < g_nev && (int)now >= g_ev[g_evi].at) {
        lev *e = &g_ev[g_evi++];
        switch (e->kind) {
        case 1: { key_ev((uint32_t)e->a, 1, 0);
                  int ch = vk_char((uint32_t)e->a);          /* no SDL text event behind a scripted key */
                  lgwin *w = ch ? lg_focus_get() : 0;
                  if (ch && (!w || w->dead)) w = top_focus();
                  if (w) lg_post((uint64_t)w, 0x0102, (uint64_t)ch, 1);
                  break; }
        case 2: key_ev((uint32_t)e->a, 0, 0); break;
        /* WM_CHAR follows WM_KEYDOWN to the window that got the key - the focused one, which may be
         * a child - not the top window (a scripted Enter reached the frame instead of the panel). */
        case 3: { lgwin *w = lg_focus_get(); if (!w || w->dead) w = top_focus(); if (w) lg_post((uint64_t)w, 0x0102, (uint64_t)e->a, 1); break; }
        case 4: script_move(e->a, e->b); break;
        case 5: script_btn(e->a ? e->a : SDL_BUTTON_LEFT, 1); break;
        case 6: script_btn(e->a ? e->a : SDL_BUTTON_LEFT, 0); break;
        case 7: lp_dump_windows();   /* before the close: a program tears its windows down on the way out */
                if (lg_cb_drop_active()) lg_cb_drop_cancel();
                if (lg_tpm_active()) lg_tpm_cancel(1);
                for (lgwin *w = g_tops; w; w = w->next) if (!w->dead) lg_post((uint64_t)w, 0x0010, 0, 0); break;
        case 8: { lgwin *w = top_focus(); if (w) resized(w, e->a, e->b); break; }
        case 9: wheel_at(e->a, g_lp_mx, g_lp_my); break;
        /* c-prefixed: the pointer is already in the client's space, which is the space SDL's own mouse
         * events arrive in (see mouse_btn/mouse_move) - a test that wants to stand in for the driver
         * rather than for a hand on the desk says it this way */
        case 10: { lgwin *w = top_focus(); if (!w) w = g_tops; if (w) { g_cx = e->a; g_cy = e->b; move_at(w, e->a, e->b); } break; }
        case 11: case 12: { lgwin *w = top_focus(); if (!w) w = g_tops;
                            if (w) btn_at(e->a ? e->a : SDL_BUTTON_LEFT, e->kind == 11, w, g_cx, g_cy); break; }
        default: break;
        }
    }
}

void lp_pump(int wait_ms) {
    if (!g_inited) { sdl_lock(); if (!g_inited && !lp_init()) { sdl_unlock(); return; } sdl_unlock(); }
    if (wait_ms > 0) {
        SDL_Event e; int got;
        sdl_lock(); got = SDL_WaitEventTimeout(&e, wait_ms); sdl_unlock();
        if (got) do_event(&e);
    }
    for (;;) {
        SDL_Event e; int got;
        sdl_lock(); got = SDL_PollEvent(&e); sdl_unlock();
        if (!got) break;
        do_event(&e);
    }
    lp_event_script();
    lp_present_all();
}

/* ---- PNG capture: the headless judge reads pixels from a file ---- */
static void put32(FILE *f, uint32_t v) { fputc(v >> 24, f); fputc((v >> 16) & 255, f); fputc((v >> 8) & 255, f); fputc(v & 255, f); }
static void chunk(FILE *f, const char *tag, const uint8_t *d, size_t n) {
    uint32_t crc = crc32(0, (const Bytef *)tag, 4);
    if (n) crc = crc32(crc, d, (uInt)n);
    put32(f, (uint32_t)n); fwrite(tag, 1, 4, f); if (n) fwrite(d, 1, n, f); put32(f, crc);
}
/* A real 8-bit RGBA PNG: the surface is 0x00RRGGBB words, so each pixel is split into channels
 * rather than memcpy'd - the file must show the same colours a desktop would, byte for byte. */
static int write_png(const char *path, const uint32_t *px, int W, int H) {
    size_t row = (size_t)W * 4 + 1, raw = row * H;
    uint8_t *b = malloc(raw);
    if (!b) return 0;
    for (int y = 0; y < H; y++) {
        uint8_t *o = b + (size_t)y * row;
        *o++ = 0;
        for (int x = 0; x < W; x++) {
            uint32_t c = px[(size_t)y * W + x];
            *o++ = (uint8_t)(c >> 16); *o++ = (uint8_t)(c >> 8); *o++ = (uint8_t)c; *o++ = 255;
        }
    }
    uLongf zlen = compressBound(raw); uint8_t *z = malloc(zlen);
    if (!z || compress2(z, &zlen, b, raw, 6) != Z_OK) { free(b); free(z); return 0; }
    FILE *f = fopen(path, "wb");
    if (!f) { lg_warn("cannot write %s", path); free(b); free(z); return 0; }
    static const uint8_t sig[8] = {137, 'P', 'N', 'G', 13, 10, 26, 10};
    fwrite(sig, 1, 8, f);
    uint8_t ih[13] = {0};
    ih[0] = W >> 24; ih[1] = W >> 16; ih[2] = W >> 8; ih[3] = W;
    ih[4] = H >> 24; ih[5] = H >> 16; ih[6] = H >> 8; ih[7] = H;
    ih[8] = 8; ih[9] = 6; ih[10] = 0; ih[11] = 0; ih[12] = 0;   /* 8-bit RGBA, deflate, no filter, no interlace */
    chunk(f, "IHDR", ih, 13);
    chunk(f, "IDAT", z, zlen);
    chunk(f, "IEND", 0, 0);
    fclose(f); free(b); free(z);
    return 1;
}

/* DAISY_TRACE_WIN=1 prints every live window - class, title, client size, proc, position - at the
 * moment the program is asked to close, before it tears them down, and again at exit. A window
 * that exists but never paints is invisible in a frame, and a pane missing from a composite is
 * either never created or created and not painted: this is the trace that tells those apart. */
static void lp_dump_windows(void) {
    if (!getenv("DAISY_TRACE_WIN")) return;
    char ca[64], ta[64];
    for (lgwin *q = u_all_windows(); q; q = q->allnext) {
        u16_to_a(ca, q->cls, 64); u16_to_a(ta, q->title, 64);
        fprintf(stderr, "win: cls '%s' title '%s' hwnd=%p client=%d shown=%d proc=%p %dx%d at %d,%d parent=%p\n",
                ca, ta, (void *)q, q->client, q->shown, (void *)q->proc, q->cw, q->ch, q->x, q->y, (void *)q->parent);
    }
}

void lp_dump(void) {
    const char *p = getenv("DAISY_SHOT");
    if (!p || !*p || g_closing) return;
    g_closing = 1;
    lgwin *w = 0;
    for (lgwin *q = g_tops; q; q = q->next) {
        if (q->client || !q->px) continue;
        if (!w) { w = q; continue; }
        int qshow = q->shown != 0, wshow = w->shown != 0;
        long qarea = (long)q->cw * surf_h(q), warea = (long)w->cw * surf_h(w);
        if (qshow > wshow || (qshow == wshow && qarea > warea)) w = q;
    }
    /* A pinned frame wins over the window: the window holds the last frame the program presented,
     * and "last" is not a frame a test can name. */
    if (pin_frame() >= 0 && g_snap && write_png(p, g_snap, g_snapw, g_snaph)) {
        printf("shot %s %dx%d (frame %ld)\n", p, g_snapw, g_snaph, pin_frame());
        return;
    }
    if (w && write_png(p, w->px, w->cw, surf_h(w))) { printf("shot %s %dx%d\n", p, w->cw, surf_h(w)); lp_dump_windows(); return; }
    if (g_snap && write_png(p, g_snap, g_snapw, g_snaph)) { printf("shot %s %dx%d (last frame)\n", p, g_snapw, g_snaph); lp_dump_windows(); return; }
    lg_warn("DAISY_SHOT: no frame was ever presented");
    lp_dump_windows();
}
