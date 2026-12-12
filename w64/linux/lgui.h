/* Linux GUI layer for the 64-bit runtime: user32/gdi32/winmm/dsound/xinput on SDL3.
 *
 * The macOS runtime draws Windows windows with Cocoa: user32.m owns the window tree and the
 * message queue, gui32.m/font.m draw into a per-window pixel surface (w64_surface), and a small
 * platform file turns NSEvents into Windows messages. This is the same design on SDL3:
 *
 *   plat.c  - the platform layer (SDL window/texture, event -> message translation, offscreen
 *             capture). Owns no Win32 policy.
 *   u32.c   - user32: classes, the window tree, the message queue, painting, input queries.
 *   g32.c   - gdi32: DCs, brushes, pens, fonts (FreeType), bitmaps, blits, text.
 *   audio.c - the one SDL audio device: a ring the device pulls from, format conversion, taps.
 *   a32.c   - winmm waveOut over that device.   dsnd.c - DirectSound 8 over the same device.
 *   xinput.c - XInput 1.4: pads are SDL gamepads, four slots, ERROR_DEVICE_NOT_CONNECTED.
 *
 * Windows programs are unmodified PE files: the W64() macro publishes each function in the
 * w64nat table under its DLL and name, exactly as the Cocoa runtime does.
 */
#pragma once
#include "w64.h"
#include <SDL3/SDL.h>
#include <pthread.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define LGW_MAGIC 0x4c475731u            /* "LGW1" */
typedef int64_t (WINAPI64 *wndproc)(void *, uint32_t, uint64_t, int64_t);   /* a Windows wndproc */
typedef struct lgd gdc;                  /* gdi32 device context (g32.c) */

typedef struct lgwin {
    uint32_t magic;                      /* LGW_MAGIC when valid: HWND values are these pointers */
    SDL_Window *sw; SDL_Renderer *ren; SDL_Texture *tx;
    uint32_t *px; int cw, ch;            /* client pixels, 0x00RRGGBB, stride cw */
    int x, y, ww, wh;                    /* window rect in screen coordinates (no non-client area) */
    /* dirty: the window is invalid and owes a WM_PAINT (Windows' update region), cleared by
     * BeginPaint/ValidateRect.  pxdirty: the client pixels changed and the texture is stale,
     * cleared by lp_present.  One flag for both is a spin: EndPaint uploads, which re-arms the
     * paint message, so a program that paints in WM_PAINT never stops being asked to. */
    int shown, dirty, pxdirty, erase, dead, ncdirty;
    uint32_t style, ex;
    uint16_t cls[128], title[512];
    wndproc proc; void *inst; void *menu;
    uint64_t userdata; uint64_t extra[8];
    void *bk;                            /* background brush (gobj*) */
    struct lgwin *parent, *kids, *next, *lastf, *allnext;  /* next: kids or tops; allnext: the registry */
    int client;                          /* 1: client of a parent (child window) - never has an SDL window */
    int hotx, hoty, minw, minh, maxw, maxh;
    int cur;                             /* cursor id */
    int trk;                             /* TrackMouseEvent(TME_LEAVE) asked for a WM_MOUSELEAVE */
    int ownDC;
    void *ctl;                           /* a standard control's own state (list view, ...) */
    int dying;                           /* WM_DESTROY is being delivered: no re-entry */
} lgwin;

/* ---- plat.c: the platform layer ---- */
int  lp_init(void);                       /* SDL_Init(VIDEO|AUDIO|GAMEPAD) once; 1 on success */
void lp_attach(lgwin *w);                 /* create the SDL window/renderer/texture for a new top window */
void lp_resize(lgwin *w);                 /* (re)allocate the client pixel buffer after a size change */
void lp_title(lgwin *w);
void lp_show(lgwin *w, int show);
void lp_sync(lgwin *w);                   /* move/resize/focus the SDL window from w->x/y/ww/wh */
void lp_present(lgwin *w);                /* upload pixels and present, if dirty */
void lp_present_all(void);
void lp_frame_argb(lgwin *w, const uint32_t *argb, int iw, int ih);  /* a device's back buffer, scaled into the client area */
/* A device created with no window still has frames; this keeps the last one for the shot path, which
   is the only way a headless run can read a program that never had a window to show. */
void lp_frame_snap(const uint32_t *argb, int iw, int ih);
lgwin *lg_top(void);                       /* the first top-level window: the desktop a program actually has */
void lp_close(lgwin *w);                  /* destroy the SDL window and free its pixels */
void lp_pump(int wait_ms);                /* translate SDL events into messages (0 = poll) */
void lp_dump(void);                      /* DAISY_SHOT: write the first top window to a PNG */
void lp_event_script(void);               /* DAISY_EVENTS: apply due scripted input events */
extern int g_lp_quit;                     /* set by SDL_EVENT_QUIT: windows get WM_CLOSE */
extern int g_lp_down[512];                /* key state by virtual key (0/1) */
extern int g_lp_mx, g_lp_my;              /* cursor position, screen coordinates */
extern int g_lp_running;

/* ---- u32.c: message delivery, shared with the platform layer ---- */
void lg_post(uint64_t hwnd, uint32_t msg, uint64_t wp, int64_t lp);   /* PostMessage to the queue */
int64_t lg_send(lgwin *w, uint32_t msg, uint64_t wp, int64_t lp);     /* SendMessage to the wndproc */
lgwin *lg_win(void *h);                   /* validate an HWND */
lgwin *lg_focus_get(void);
void lg_focus_set(lgwin *w);
lgwin *lg_capture_get(void);
void lg_capture_set(lgwin *w);
int64_t lg_defproc(lgwin *w, uint32_t msg, uint64_t wp, int64_t lp);
void lg_invalidate(lgwin *w, const int32_t *r, int erase);
int  lg_client_size(lgwin *w, int *cw, int *ch);
void lg_active(lgwin *w, int on);
uint64_t lg_now(void);
void lg_timers(void);

/* ---- g32.c ---- */
gdc *lg_dc(lgwin *w, int ox, int oy);     /* a DC drawing on a window's client surface */
void lg_dc_free(gdc *d);
void lg_flush_dc(gdc *d);
void *lg_brush(uint32_t color);           /* cached solid brush, for backgrounds */
uint32_t lg_color(void *brush);           /* 0x00RRGGBB of a brush, ~0 if not a brush */
int  lg_fill_rect(void *dc, int x, int y, int w, int h, uint32_t color);
int  lg_text(void *dc, int x, int y, const uint16_t *s, int n);
void lg_text_colors(void *dc, uint32_t fg, uint32_t bk);
void lg_dc_font(void *dc, void *f);          /* the DC's selected font (gdi32 SelectObject's GK_FONT) */
void *lg_font(int height, int weight, int italic, const uint16_t *face);
int32_t *lg_rect(int32_t *r, int l, int t, int rr, int b);

/* ---- DPI (plat.c) ----
 * Windows measures a process in one of two rulers and lets the process say which. 0 is unaware,
 * which is what a program that asks for nothing gets - the client area is the compositor's logical
 * units and its frames are upscaled, exactly as a DPI-unaware Windows program is stretched. Anything
 * else (1 system, 2 per-monitor, 3 per-monitor V2) means the client area is real pixels; see the
 * comment in plat.c for what that changes. */
void lp_dpi_set(int level);
int  lp_dpi_aware(void);
int  lp_dpi_of(lgwin *w);                 /* 96, or the window's real DPI: what GetDpiForWindow answers */
int  lp_dpi(void);                        /* the same for the process: GetDpiForSystem */
void lp_desktop(int *w, int *h);          /* the primary display, in the process's ruler */
void lp_dpi_manifest(void);               /* the program's own RT_MANIFEST, read before its first window */

/* shared helpers (u32.c) */
int16_t lg_i16(int64_t v);
int lg_trace(void);
void lg_warn(const char *fmt, ...);
