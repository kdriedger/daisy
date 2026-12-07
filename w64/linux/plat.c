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

int g_lp_quit, g_lp_down[512], g_lp_mx = 100, g_lp_my = 100, g_lp_running;
static int g_inited;
static uint64_t g_t0;
static lgwin *g_tops;               /* the top windows, in creation order (for lp_present_all/lp_dump) */
static int g_ev_ready, g_ev_done;
typedef struct { int at, kind, a, b; } lev;
static lev g_ev[64]; static int g_nev, g_evi;
static int g_closing;               /* DAISY_SHOT taken once */
static uint32_t *g_snap; static int g_snapw, g_snaph;   /* the last frame presented: a program may destroy its window before exiting */

uint64_t lg_now(void) { return g_t0 ? SDL_GetTicks() - g_t0 : 0; }

void lg_warn(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    fputs("daisy: ", stderr); vfprintf(stderr, fmt, ap); fputc('\n', stderr);
    va_end(ap);
}

int lp_init(void) {
    if (g_inited) return 1;
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        lg_warn("SDL_Init: %s", SDL_GetError());
        return 0;
    }
    SDL_SetHint(SDL_HINT_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR, "0");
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
static void make_texture(lgwin *w) {
    if (w->tx) SDL_DestroyTexture(w->tx);
    w->tx = SDL_CreateTexture(w->ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, w->cw > 0 ? w->cw : 1, w->ch > 0 ? w->ch : 1);
    if (!w->tx) lg_warn("texture %dx%d: %s", w->cw, w->ch, SDL_GetError());
    SDL_SetTextureScaleMode(w->tx, SDL_SCALEMODE_NEAREST);
}

void lp_resize(lgwin *w) {
    if (!w->sw) return;
    if (w->cw < 1) w->cw = 1; if (w->ch < 1) w->ch = 1;
    free(w->px);
    w->px = calloc((size_t)w->cw * w->ch, 4);
    make_texture(w);
    w->dirty = w->erase = 1;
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

void lp_attach(lgwin *w) {
    if (w->client) return;
    if (!lp_init()) return;
    char title[1024]; utf8_title(w->title, title, sizeof title);
    SDL_WindowFlags f = SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    w->sw = SDL_CreateWindow(*title ? title : "daisy", w->ww > 0 ? w->ww : 640, w->wh > 0 ? w->wh : 480, f);
    if (!w->sw) { lg_warn("CreateWindow: %s", SDL_GetError()); return; }
    w->ren = SDL_CreateRenderer(w->sw, NULL);
    if (!w->ren) lg_warn("renderer: %s", SDL_GetError());
    w->cw = w->ww; w->ch = w->wh;
    lp_resize(w);
    w->next = g_tops; g_tops = w;
    SDL_StartTextInput(w->sw);
}

void lp_title(lgwin *w) {
    if (!w->sw) return;
    char t[1024]; utf8_title(w->title, t, sizeof t);
    SDL_SetWindowTitle(w->sw, t);
}

void lp_show(lgwin *w, int show) {
    if (!w->sw) return;
    if (show) SDL_ShowWindow(w->sw); else SDL_HideWindow(w->sw);
    if (show) SDL_RaiseWindow(w->sw);
}

void lp_sync(lgwin *w) {
    if (!w->sw) return;
    SDL_SetWindowPosition(w->sw, w->x, w->y);
    if (w->ww != w->cw || w->wh != w->ch) SDL_SetWindowSize(w->sw, w->ww, w->wh);
}

void lp_present(lgwin *w) {
    if (!w->sw || !w->tx || !w->px || w->dead) return;
    if (!w->dirty) return;
    if (!SDL_UpdateTexture(w->tx, NULL, w->px, w->cw * 4)) { w->dirty = 0; return; }
    if (w->ren) {
        SDL_SetRenderDrawColor(w->ren, 0, 0, 0, 255);
        SDL_RenderClear(w->ren);
        SDL_RenderTexture(w->ren, w->tx, NULL, NULL);
        SDL_RenderPresent(w->ren);
    }
    w->dirty = 0;
    if (getenv("DAISY_SHOT") && !w->client) {   /* keep the frame the desktop would have seen */
        if (g_snapw != w->cw || g_snaph != w->ch) {
            free(g_snap); g_snap = malloc((size_t)w->cw * w->ch * 4);
            g_snapw = g_snap ? w->cw : 0; g_snaph = g_snap ? w->ch : 0;
        }
        if (g_snap) memcpy(g_snap, w->px, (size_t)w->cw * w->ch * 4);
    }
}

void lp_present_all(void) { for (lgwin *w = g_tops; w; w = w->next) lp_present(w); }

/* A Direct3D back buffer, scaled into the client area. Nearest-neighbour only: a D3D program sets its
 * own resolution, and a test that draws a 240x160 triangle wants those pixels, not a bilinear blur.
 * Presenting a D3D frame is also the moment the desktop sees it, so the pixels are uploaded here
 * rather than waiting for the program's message loop to run lp_present_all. */
void lp_frame_argb(lgwin *w, const uint32_t *src, int iw, int ih) {
    if (!w || !w->px || iw <= 0 || ih <= 0) return;
    for (int y = 0; y < w->ch; y++) {
        int sy = (int)((int64_t)y * ih / w->ch); if (sy >= ih) sy = ih - 1;
        const uint32_t *s = src + (size_t)sy * iw;
        uint32_t *d = w->px + (size_t)y * w->cw;
        for (int x = 0; x < w->cw; x++) {
            int sx = (int)((int64_t)x * iw / w->cw); if (sx >= iw) sx = iw - 1;
            d[x] = s[sx] & 0x00ffffffu;
        }
    }
    w->dirty = 1;
    lp_present(w);
}

/* A D3D9 device can be created with no window at all - the demo rung does exactly that - and its
 * frames still exist. Present uploads them here so a headless run can read the frame the program
 * drew; write_png() only ever looks at the low 24 bits, which is the same colour a window would get. */
void lp_frame_snap(const uint32_t *argb, int iw, int ih) {
    if (!lp_init()) return;       /* a windowless device may be the first thing that needs the platform:
                                   * this is what registers the shot writer the headless run depends on */
    if (!argb || iw <= 0 || ih <= 0) return;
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
    lgwin **p = &g_tops; while (*p && *p != w) p = &(*p)->next; if (*p) *p = w->next;
    if (w->tx) SDL_DestroyTexture(w->tx);
    if (w->ren) SDL_DestroyRenderer(w->ren);
    if (w->sw) SDL_DestroyWindow(w->sw);
    w->tx = 0; w->ren = 0; w->sw = 0;
    free(w->px); w->px = 0;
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

/* the window a pointer event belongs to: the top window under the pointer */
static lgwin *top_at(int x, int y) {
    for (lgwin *w = g_tops; w; w = w->next)
        if (!w->dead && w->shown && x >= w->x && y >= w->y && x < w->x + w->ww && y < w->y + w->wh) return w;
    return 0;
}
static lgwin *top_focus(void) {
    lgwin *f = lg_focus_get(); while (f && f->parent) f = f->parent;
    if (f && !f->dead) return f;
    for (lgwin *w = g_tops; w; w = w->next) if (!w->dead && w->shown) return w;
    return g_tops;
}
/* the client point in a window, which may be a child */
static lgwin *hit(int x, int y, int *cx, int *cy) {
    lgwin *t = top_at(x, y); if (!t) return 0;
    for (lgwin *k = t->kids; k; k = k->next) {
        if (!k->shown) continue;
        int kx, ky; lgwin *q = k; kx = q->x; ky = q->y;
        if (x >= kx + t->x && y >= ky + t->y && x < kx + t->x + k->ww && y < ky + t->y + k->wh) { t = k; break; }
    }
    *cx = x - t->x; *cy = y - t->y;
    return t;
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
    lgwin *w = top_focus(); if (!w) return;
    int64_t lp = 1 | ((int64_t)(vk < 512 ? 0 : 0) << 16) | ((int64_t)(repeat ? 1 : 0) << 30);
    lg_post((uint64_t)w, down ? 0x100 : 0x101, vk, lp);
}

static void mouse_btn(int btn, int down, float fx, float fy) {
    int x = (int)fx, y = (int)fy, cx, cy;
    g_lp_mx = x; g_lp_my = y;
    lgwin *w = hit(x, y, &cx, &cy); if (!w) return;
    lg_focus_set(w);
    uint32_t msg = btn == SDL_BUTTON_LEFT ? (down ? 0x201 : 0x202) : btn == SDL_BUTTON_RIGHT ? (down ? 0x204 : 0x205) : (down ? 0x207 : 0x208);
    uint64_t wp = (uint64_t)((btn == SDL_BUTTON_LEFT ? 1 : btn == SDL_BUTTON_RIGHT ? 2 : 16) | (g_lp_down[0x10] ? 8 : 0) | (g_lp_down[0x11] ? 4 : 0) | (g_lp_down[0x12] ? 0x20 : 0));
    if (down) lg_focus_set(w);
    lg_post((uint64_t)w, msg, wp, (int64_t)((uint32_t)(uint16_t)cy << 16 | (uint16_t)cx));
}

static void mouse_move(int x, int y) {
    g_lp_mx = x; g_lp_my = y;
    int cx, cy; lgwin *w = hit(x, y, &cx, &cy); if (!w) return;
    lg_post((uint64_t)w, 0x200, 0, (int64_t)((uint32_t)(uint16_t)cy << 16 | (uint16_t)cx));
}

static void resized(lgwin *w, int nw, int nh) {
    if (nw == w->cw && nh == w->ch) return;
    w->ww = w->cw = nw > 0 ? nw : 1; w->wh = w->ch = nh > 0 ? nh : 1;
    lp_resize(w);
    lg_post((uint64_t)w, 0x0005, 0, (int64_t)(uint32_t)w->ch << 16 | (uint32_t)w->cw);
    lg_invalidate(w, 0, 1);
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
        for (lgwin *w = g_tops; w; w = w->next) if (w->sw && SDL_GetWindowID(w->sw) == e->window.windowID) resized(w, e->window.data1, e->window.data2);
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
    case SDL_EVENT_KEY_DOWN: { uint32_t vk = vk_of(e->key.scancode); if (vk) key_ev(vk, 1, e->key.repeat); break; }
    case SDL_EVENT_KEY_UP:   { uint32_t vk = vk_of(e->key.scancode); if (vk) key_ev(vk, 0, 0); break; }
    case SDL_EVENT_TEXT_INPUT: {
        lgwin *w = top_focus(); if (!w) break;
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
    case SDL_EVENT_MOUSE_MOTION: mouse_move((int)e->motion.x, (int)e->motion.y); break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: mouse_btn(e->button.button, 1, e->button.x, e->button.y); break;
    case SDL_EVENT_MOUSE_BUTTON_UP: mouse_btn(e->button.button, 0, e->button.x, e->button.y); break;
    case SDL_EVENT_MOUSE_WHEEL: {
        float fx, fy; int x, y, cx, cy; SDL_GetMouseState(&fx, &fy); x = (int)fx; y = (int)fy;
        lgwin *w = hit((int)x, (int)y, &cx, &cy); if (!w) break;
        lg_post((uint64_t)w, 0x020a, (uint64_t)(int64_t)((int16_t)(-e->wheel.y * 120) << 16), (int64_t)((uint32_t)(uint16_t)cy << 16 | (uint16_t)cx));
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
        if (!strcmp(kind, "move") || !strcmp(kind, "resize")) { if (arg[0]) sscanf(arg, "%d,%d", &a, &b); }
        else if (arg[0]) a = (int)strtol(arg, 0, 0);
        lev *e = &g_ev[g_nev++]; e->at = at; e->a = a; e->b = b;
        e->kind = !strcmp(kind, "keydown") ? 1 : !strcmp(kind, "keyup") ? 2 : !strcmp(kind, "char") ? 3 :
                  !strcmp(kind, "move") ? 4 : !strcmp(kind, "down") ? 5 : !strcmp(kind, "up") ? 6 :
                  !strcmp(kind, "close") ? 7 : !strcmp(kind, "resize") ? 8 : 0;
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
                  lgwin *w = ch ? top_focus() : 0;
                  if (w) lg_post((uint64_t)w, 0x0102, (uint64_t)ch, 1);
                  break; }
        case 2: key_ev((uint32_t)e->a, 0, 0); break;
        case 3: { lgwin *w = top_focus(); if (w) lg_post((uint64_t)w, 0x0102, (uint64_t)e->a, 1); break; }
        case 4: mouse_move(e->a, e->b); break;
        case 5: mouse_btn(e->a ? e->a : SDL_BUTTON_LEFT, 1, (float)g_lp_mx, (float)g_lp_my); break;
        case 6: mouse_btn(e->a ? e->a : SDL_BUTTON_LEFT, 0, (float)g_lp_mx, (float)g_lp_my); break;
        case 7: for (lgwin *w = g_tops; w; w = w->next) if (!w->dead) lg_post((uint64_t)w, 0x0010, 0, 0); break;
        case 8: { lgwin *w = top_focus(); if (w) resized(w, e->a, e->b); break; }
        default: break;
        }
    }
}

void lp_pump(int wait_ms) {
    if (!g_inited) { if (!lp_init()) return; }
    if (wait_ms > 0) { SDL_Event e; if (SDL_WaitEventTimeout(&e, wait_ms)) { do_event(&e); } }
    SDL_Event e;
    while (SDL_PollEvent(&e)) do_event(&e);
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

void lp_dump(void) {
    const char *p = getenv("DAISY_SHOT");
    if (!p || !*p || g_closing) return;
    g_closing = 1;
    lgwin *w = 0;
    for (lgwin *q = g_tops; q; q = q->next) if (!q->client && q->px) { w = q; break; }
    if (w && write_png(p, w->px, w->cw, w->ch)) { printf("shot %s %dx%d\n", p, w->cw, w->ch); return; }
    if (g_snap && write_png(p, g_snap, g_snapw, g_snaph)) { printf("shot %s %dx%d (last frame)\n", p, g_snapw, g_snaph); return; }
    lg_warn("DAISY_SHOT: no frame was ever presented");
}
