/* e8: the menu bar. A window with a File/Help menu gets a non-client strip at the top of the
 * window: the client area shrinks by the bar's height (as on Windows) and the window rect does
 * not change, and the runtime paints the bar with the item labels - the item under the pointer
 * lit. The pointer is scripted over File by run.sh, so the captured frame proves the hit test as
 * well as the paint; this program proves the geometry from inside, where GetClientRect and
 * GetWindowRect are the truth.
 */
#include "win32mini.h"

DECL(user32, HMENU, CreateMenu, void);
DECL(user32, HMENU, CreatePopupMenu, void);
DECL(user32, int, AppendMenuW, HMENU, u32, u64, const wchar16 *);
DECL(user32, int, SetMenu, HWND, HMENU);
DECL(user32, int, DrawMenuBar, HWND);

#define MF_STRING 0x0
#define MF_POPUP 0x10
#define WM_COMMAND 0x0111
DECL(user32, BOOL, GetWindowRect, HWND, RECT *);

static const wchar16 CLASS[] = {'D','a','i','s','y','E','8',0};
static const wchar16 TITLE[] = {'d','a','i','s','y',' ','e','8',0};
/* '&' marks the mnemonic, as a resource script writes it: the runtime must not draw it and
 * Alt+F must open this item's popup. */
static const wchar16 FILE_[] = {'&','F','i','l','e',0};
static const wchar16 HELP_[] = {'&','H','e','l','p',0};
static const wchar16 OPEN_[] = {'O','p','e','n','.','.','.',0};
static const wchar16 RECENT_[] = {'R','e','c','e','n','t',0};
static const wchar16 SUB1_[] = {'O','n','e',0};
static int g_cmd = 0, g_cmd_id = 0, g_keys = 0, g_alt = 0;   /* g_alt: an Alt run checks keys */

#define WM_KEYDOWN 0x0100
#define WM_SYSKEYDOWN 0x0104
static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    if (m == WM_COMMAND) { g_cmd++; g_cmd_id = (int)(wp & 0xffff); return 0; }
    if (m == WM_KEYDOWN) { g_keys++; }    /* the menu is live: the runtime must not forward these */
    if (m == WM_SYSKEYDOWN) { g_keys++; }  /* Alt+F arrives as WM_SYSKEYDOWN, never WM_KEYDOWN */
    if (m == WM_CLOSE) { DestroyWindow(h); return 0; }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, wp, lp);
}

int main(void) {
    WNDCLASSEXW wc; MSG msg;
    for (unsigned i = 0; i < sizeof wc; i++) ((u8 *)&wc)[i] = 0;
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = CreateSolidBrush(0xffffff);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("e8 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, TITLE, WS_OVERLAPPEDWINDOW, 40, 40, 320, 200, 0, 0, 0, 0);
    if (!h) { printf("e8 FAIL CreateWindow\n"); return 1; }
    RECT before; GetClientRect(h, &before);

    /* the menu is set after the window exists, the way a program loading it from a resource does:
     * the client area must shrink by the bar, and the window rect must not change */
    HMENU bar = CreateMenu(), file = CreatePopupMenu(), help = CreatePopupMenu(), recent = CreatePopupMenu();
    AppendMenuW(recent, MF_STRING, 301, SUB1_);
    AppendMenuW(file, MF_STRING, 102, OPEN_);
    AppendMenuW(file, MF_POPUP, (u64)recent, RECENT_);   /* row 1 of File: a submenu */
    AppendMenuW(help, MF_STRING, 201, (const wchar16 *)L"About");
    AppendMenuW(bar, MF_POPUP, (u64)file, FILE_);
    AppendMenuW(bar, MF_POPUP, (u64)help, HELP_);
    SetMenu(h, bar);
    DrawMenuBar(h);

    RECT after, wr; GetClientRect(h, &after); GetWindowRect(h, &wr);
    int mh = before.b - after.b;
    printf("e8 client before %d x %d, after %d x %d, window %d x %d\n",
           before.r, before.b, after.r, after.b, wr.r - wr.l, wr.b - wr.t);
    if (mh <= 0) { printf("e8 FAIL no menu bar height\n"); return 1; }
    if (after.r != before.r) { printf("e8 FAIL the bar changed the client width\n"); return 1; }
    if ((wr.b - wr.t) != after.b + mh) { printf("e8 FAIL the window is not client + bar\n"); return 1; }

    ShowWindow(h, 5);
    UpdateWindow(h);


    /* interaction: run.sh clicks File (bar item 0) and then Open (popup row 0), and closes the
     * window after; the program must receive WM_COMMAND with the item's id, 102 before it exits */
    /* DAISY_E8_ALT: the run is the Alt+letter one, where WM_SYSKEYDOWN is the expected message
     * and must stay swallowed while the menu is live - the same check as g_keys for arrows. */
    { const char *a = getenv("DAISY_E8_ALT"); g_alt = a && *a; }
    while (GetMessageW(&msg, 0, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    printf("e8 command %d id %d keys %d\n", g_cmd, g_cmd_id, g_keys);
    /* a run that clicked nothing is a frame-only run (the popup is left open for the capture);
     * a run that clicked or typed must have got the item's id, which run.sh also greps for:
     * 102 is File > Open, 201 Help > About after Right on the bar, 301 File > Recent > One one
     * level down. While the menu is live the
     * program gets no WM_KEYDOWN at all - the menu consumed them (keys must stay 0). */
    if (g_cmd && g_cmd_id != 102 && g_cmd_id != 201 && g_cmd_id != 301) { printf("e8 FAIL no WM_COMMAND from the menu\n"); return 1; }
    if (g_cmd && g_keys && !g_alt) { printf("e8 FAIL the menu forwarded its keys to the program\n"); return 1; }
    if (g_alt && g_keys) { printf("e8 FAIL the menu forwarded its keys to the program (alt)\n"); return 1; }
    printf("e8 ok\n");
    return 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
