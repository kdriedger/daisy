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
    /* The non-client area this layer draws itself: a menu bar strip at the top of the window
     * surface when the window has a menu. It occupies rows 0..mh of the surface, so the client
     * origin - what WM_* lParam points and GetClientRect start from - is (0, mh), and children
     * composite below it. mh is 0 for a window without a menu. */
    int mh, mhot;
    /* The open menu path: mp[0] is the bar item whose popup is open (-1 when none), and each
     * deeper entry is the hot item inside the popup one level up, so a submenu is mp[1], the
     * item lit in it mp[2], and so on.  A path of depth 1 is the plain popup. */
    int mopen;                           /* = mp[0], kept for the bar code that reads it */
    int mpop;                            /* = the hot item at the deepest level, -1 when none */
    int md;                              /* path length: 0 when no popup is open */
    int mp[8];                           /* mp[0] bar item, mp[1] row in popup 1, mp[2] row in popup 2, ... */
    uint32_t style, ex;
    uint16_t cls[128], title[512];
    wndproc proc; void *inst; void *menu;
    uint64_t userdata; uint64_t extra[8];
    void *bk;                            /* background brush (gobj*) */
    struct lgwin *parent, *owner, *kids, *next, *lastf, *allnext;  /* next: kids or tops; allnext: the registry */
    int client;                          /* 1: client of a parent (child window) - never has an SDL window */
    int hotx, hoty, minw, minh, maxw, maxh;
    int cur;                             /* cursor id */
    int trk;                             /* TrackMouseEvent(TME_LEAVE) asked for a WM_MOUSELEAVE */
    int ownDC;
    void *ctl;                           /* a standard control's own state (list view, ...) */
    int dying;                           /* WM_DESTROY is being delivered: no re-entry */
    int zoomed, iconic;                  /* the last ShowWindow's request, for IsZoomed/IsIconic */
    uint64_t tid;                        /* owning thread (pthread_self()) for message/paint routing */
    struct lgprop *props;                 /* SetPropW list: a window's named values, freed with it */
    /* Per-window scroll bar state, SB_HORZ 0 / SB_VERT 1: what SetScrollInfo and the
     * SetScrollRange/SetScrollPos family keep. Nothing draws it (this layer has no non-client
     * scroll bars), but comctl32 reads it back for its own scrolling, and a program that
     * saves and restores a scroll position must get its own numbers back. */
    struct { int min, max, page, pos; } sb[2];
    int sbon[2];                         /* 1 when that overlay bar is shown (omarchy mode) */
} lgwin;

/* ---- plat.c: the platform layer ---- */
int  lp_init(void);                       /* SDL_Init(VIDEO|AUDIO|GAMEPAD) once; 1 on success */
void lp_attach(lgwin *w);                 /* create the SDL window/renderer/texture for a new top window */
void lp_resize(lgwin *w);                 /* (re)allocate the client pixel buffer after a size change */
void lp_title(lgwin *w);
void lp_set_cursor(int id);               /* set SDL system cursor by Win32 IDC_* resource id */
int  lp_cursor_get(void);
void lp_menu_update(lgwin *w);           /* SetMenu/DrawMenuBar: reconcile the menu strip with w->menu */
void menu_hover(lgwin *t, int x, int y); /* the bar/popup hot item follows a client-space pointer */
void lp_show(lgwin *w, int show);
void lp_set_owner(lgwin *w, lgwin *owner, int modal);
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
lgwin *u_all_windows(void);               /* u32.c: every live window, parents and children */
void u16_to_a(char *o, const uint16_t *s, int n);   /* u32.c: a UTF-16 name as ASCII, for trace lines */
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
void lg_capture_release(lgwin *w);
int64_t lg_defproc(lgwin *w, uint32_t msg, uint64_t wp, int64_t lp);
void lg_invalidate(lgwin *w, const int32_t *r, int erase);
int  lg_client_size(lgwin *w, int *cw, int *ch);
int  lg_menu_height(lgwin *w);            /* the menu bar's height in pixels: 0 when there is no menu */
void lg_menu_paint(lgwin *w);             /* draw the menu bar into the top of w's surface */
int  lg_menu_hit(lgwin *w, int x, int y); /* the menu bar item under a surface point, or -1 */
int  lg_menu_click(lgwin *w, int x, int y); /* a click at a surface point: 1 if the menu took it */
void lg_menu_pop_paint(lgwin *w);        /* draw the open popup over the bar */
void lg_sb_paint(lgwin *w);              /* overlay thin scroll bars in theme colours (omarchy mode) */
int  lg_menu_pop_hit(lgwin *w, int x, int y); /* the open popup's item under a surface point, or -1 */
int  lg_menu_pop_level(lgwin *w, int x, int y, int *item); /* deepest popup under a point: its level, or -1 */
void lg_menu_hover_pop(lgwin *w, int x, int y);            /* hover update inside open popups */
int  lg_menu_key(lgwin *w, uint32_t vk);  /* a keydown while the menu is live: 1 if the menu took it */
void lg_menu_init_popup(lgwin *w, int bar_idx); /* send WM_INITMENUPOPUP for a bar item's submenu */
int  lg_tpm_active(void);
void lg_tpm_prepaint(lgwin *w);
void lg_tpm_paint(lgwin *w);
void lg_tpm_hover(lgwin *t, int x, int y);
int  lg_tpm_click(lgwin *t, int btn, int down, int x, int y);
int  lg_tpm_key(uint32_t vk);
void lg_tpm_cancel(int for_close);
int  lg_cb_drop_active(void);
void lg_cb_drop_paint(lgwin *w);
int  lg_cb_drop_hover(lgwin *t, int x, int y);
int  lg_cb_drop_click(lgwin *t, int btn, int down, int x, int y);
int  lg_cb_drop_wheel(lgwin *t, int notches);
int  lg_cb_drop_key(uint32_t vk);
void lg_cb_drop_cancel(void);
void lg_active(lgwin *w, int on);
uint64_t lg_now(void);
int  lg_cls_dblclks(lgwin *w);            /* the window's class set CS_DBLCLKS (u32.c reads the registry) */
void lg_timers(void);

/* ---- g32.c ---- */
gdc *lg_dc(lgwin *w, int ox, int oy);     /* a DC drawing on a window's client surface */
gdc *lg_dc_window(lgwin *w);              /* a DC on the whole window surface, menu bar included */
void lg_dc_free(gdc *d);
void lg_dc_window_resized(lgwin *w);      /* a window's surface moved: follow it */
void lg_flush_dc(gdc *d);
void *lg_brush(uint32_t color);           /* cached solid brush, for backgrounds */
uint32_t lg_color(void *brush);           /* 0x00RRGGBB of a brush, ~0 if not a brush */
int  lg_fill_rect(void *dc, int x, int y, int w, int h, uint32_t color);
int  lg_text(void *dc, int x, int y, const uint16_t *s, int n);
int  lg_text_clip(void *dc, int x, int y, const uint16_t *s, int n, const int32_t *clip);
int  lg_text_size(void *dc, const uint16_t *s, int n, int32_t *o);   /* w,h of a run in the DC's font */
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

/* ---- look and feel / Omarchy theme (theme.c) ----
 * DAISY_LOOK=native (default) uses classic Win32 chrome; DAISY_LOOK=omarchy reads colors.toml
 * (from DAISY_THEME or ~/.local/state/omarchy/current/theme/colors.toml) and enables flat borders,
 * borderless Hyprland windows, fontconfig monospace AA fonts, overlay scrollbars, and 8px pad. */
int  lg_look_omarchy(void);               /* 1 when Omarchy look and feel is active */
int  lg_pad_ui(void);                     /* 8 in omarchy mode, 4 in native mode */
uint32_t lg_syscolor(int i);              /* COLORREF (0x00BBGGRR) */
uint32_t lg_syscolor_rgb(int i);          /* framebuffer RGB (0x00RRGGBB) */
uint32_t lg_cref_rgb(uint32_t cref);      /* swap COLORREF <-> framebuffer RGB */
int  lg_theme_loaded(void);               /* 1 when omarchy mode loaded a colors.toml */
void lg_theme_poll(void);                 /* reload if colors.toml changed (omarchy mode) */
void lg_glyph_contrast(uint32_t *px, int n, int has_alpha);

/* shared helpers (u32.c) */
int16_t lg_i16(int64_t v);
int lg_trace(void);
void lg_warn(const char *fmt, ...);
