/* e22: Button, Static, #32770, SysTabControl32 — the classes CPU-Z's main window is made of.
 *
 * CreateDialogIndirectParamW builds a child dialog from a packed DLGTEMPLATE (the same path
 * CPU-Z uses for its tabs). Direct CreateWindowExW children prove Button / Static / tab paint
 * in GetSysColor face/text/highlight, and TCM_* plus a click change the selected tab.
 */
#include "win32mini.h"

DECL(user32, int, GetSysColor, int);
DECL(user32, HBRUSH, GetSysColorBrush, int);
DECL(user32, int, GetClassNameA, HWND, char *, int);
DECL(user32, int, GetClassInfoExW, HINSTANCE, const wchar16 *, void *);
DECL(user32, HWND, GetDlgItem, HWND, int);
DECL(user32, int, SetDlgItemTextW, HWND, int, const wchar16 *);
DECL(user32, u32, GetDlgItemTextW, HWND, int, wchar16 *, int);
DECL(user32, int, IsDialogMessageW, HWND, MSG *);
DECL(user32, int, EndDialog, HWND, i64);
DECL(user32, HWND, CreateDialogIndirectParamW, HINSTANCE, const void *, HWND, void *, i64);
DECL(user32, int, GetDlgCtrlID, HWND);
DECL(user32, int, MoveWindow, HWND, int, int, int, int, int);
DECL(comctl32, int, InitCommonControlsEx, const void *);

#define COLOR_BTNFACE 15
#define COLOR_BTNTEXT 18
#define COLOR_HIGHLIGHT 13
#define WM_COMMAND 0x0111
#define WM_NOTIFY 0x4e
#define WM_INITDIALOG 0x0110
#define BS_PUSHBUTTON 0
#define BS_DEFPUSHBUTTON 1
#define SS_LEFT 0
#define WS_CHILD 0x40000000
#define WS_VISIBLE 0x10000000
#define WS_TABSTOP 0x00010000
#define WS_BORDER 0x00800000
#define TCM_INSERTITEMW 0x133e
#define TCM_GETCURSEL 0x130b
#define TCM_SETCURSEL 0x130c
#define TCM_GETITEMCOUNT 0x1304
#define TCIF_TEXT 1
#define BM_GETCHECK 0xf0
#define BM_SETCHECK 0xf1
#define BN_CLICKED 0

static const wchar16 CLASS[] = {'D','a','i','s','y','E','2','2',0};
static const wchar16 BTNCLS[] = {'B','u','t','t','o','n',0};
static const wchar16 STACLS[] = {'S','t','a','t','i','c',0};
static const wchar16 TABCLS[] = {'S','y','s','T','a','b','C','o','n','t','r','o','l','3','2',0};
static const wchar16 DLGCLS[] = {'#','3','2','7','7','0',0};
static const wchar16 TCPU[] = {'C','P','U',0};
static const wchar16 TCACHE[] = {'C','a','c','h','e','s',0};
static const wchar16 TMAIN[] = {'M','a','i','n','b','o','a','r','d',0};
static const wchar16 LAB[] = {'C','P','U','-','Z',0};
static const wchar16 OK[] = {'O','K',0};
static const wchar16 HELLO[] = {'H','e','l','l','o',0};

static HWND g_tab, g_btn, g_sta, g_dlg;
static int g_cmd, g_cmd_id, g_init, g_bad, g_tab_n, g_sel0, g_sel1, g_notify;

typedef struct { u32 mask; u32 state, stateMask; wchar16 *pszText; int cchTextMax, iImage; i64 lParam; } TCITEMW;

static u8 *put16(u8 *p, u16 v) { memcpy(p, &v, 2); return p + 2; }
static u8 *put32(u8 *p, u32 v) { memcpy(p, &v, 4); return p + 4; }
static u8 *putw(u8 *p, const wchar16 *s) {
    if (!s) return put16(p, 0);
    while (*s) { memcpy(p, s, 2); p += 2; s++; }
    return put16(p, 0);
}
static u8 *align4(u8 *base, u8 *p) { while (((p - base) & 3) != 0) *p++ = 0; return p; }

/* A one-item child dialog: a Static id 100. Style WS_CHILD|WS_VISIBLE, no DS_SETFONT. */
static int pack_dlg(u8 *b, int cap) {
    u8 *p = b, *end = b + cap;
    if (p + 64 > end) return 0;
    p = put32(p, WS_CHILD | WS_VISIBLE | WS_BORDER);  /* style */
    p = put32(p, 0);                                  /* ex */
    p = put16(p, 1);                                  /* one item */
    p = put16(p, 8); p = put16(p, 88);                /* x, y DLU */
    p = put16(p, 80); p = put16(p, 16);               /* cx, cy */
    p = put16(p, 0); p = put16(p, 0);                 /* menu, class -> #32770 */
    p = putw(p, CLASS);                               /* title, unused for a child */
    p = align4(b, p);
    p = put32(p, WS_CHILD | WS_VISIBLE | SS_LEFT);
    p = put32(p, 0);
    p = put16(p, 2); p = put16(p, 2); p = put16(p, 70); p = put16(p, 12);
    p = put16(p, 100);                                /* id */
    p = put16(p, 0xffff); p = put16(p, 0x82);         /* Static ordinal */
    p = putw(p, HELLO);
    p = put16(p, 0);                                  /* extra */
    return (int)(p - b);
}

static i64 __stdcall dlgproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    (void)lp;
    if (m == WM_INITDIALOG) { g_init++; return 1; }
    if (m == WM_COMMAND && (wp & 0xffff) == 1) { EndDialog(h, 1); return 1; }
    return 0;
}

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND:
        g_cmd++; g_cmd_id = (int)(wp & 0xffff);
        printf("e22 command id %d\n", g_cmd_id);
        return 0;
    case WM_NOTIFY: {
        u8 *b = (u8 *)lp;
        i32 code = *(i32 *)(b + 16);
        if (code == -551) g_notify++;                 /* TCN_SELCHANGE */
        return 0;
    }
    case WM_PAINT: {
        struct { void *hdc, *fErase; RECT rc; u32 rest[10]; } ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r = {0, 0, 400, 240};
        FillRect(dc, &r, GetSysColorBrush(COLOR_BTNFACE));
        EndPaint(h, &ps);
        return 0;
    }
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

int main(void) {
    u32 icc[2] = {8, 0x4008};                         /* dwSize, ICC_TAB | ICC_STANDARD */
    if (!InitCommonControlsEx(icc)) { printf("e22 FAIL InitCommonControlsEx\n"); return 1; }

    WNDCLASSEXW wc; MSG msg;
    for (unsigned i = 0; i < sizeof wc; i++) ((u8 *)&wc)[i] = 0;
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("e22 FAIL RegisterClass\n"); return 1; }

    u8 wci[80];
    memset(wci, 0, 80);
    if (!GetClassInfoExW(0, BTNCLS, wci)) { printf("e22 FAIL GetClassInfoExW Button\n"); return 1; }
    if (!GetClassInfoExW(0, STACLS, wci)) { printf("e22 FAIL GetClassInfoExW Static\n"); return 1; }
    if (!GetClassInfoExW(0, TABCLS, wci)) { printf("e22 FAIL GetClassInfoExW SysTabControl32\n"); return 1; }
    if (!GetClassInfoExW(0, DLGCLS, wci)) { printf("e22 FAIL GetClassInfoExW #32770\n"); return 1; }
    printf("e22 classes Button Static SysTabControl32 #32770\n");

    HWND h = CreateWindowExW(0, CLASS, CLASS, WS_OVERLAPPEDWINDOW, 40, 40, 400, 240, 0, 0, 0, 0);
    if (!h) { printf("e22 FAIL CreateWindow\n"); return 1; }

    g_tab = CreateWindowExW(0, TABCLS, 0, WS_CHILD | WS_VISIBLE, 8, 8, 384, 36, h, (HMENU)(u64)200, 0, 0);
    g_sta = CreateWindowExW(0, STACLS, LAB, WS_CHILD | WS_VISIBLE | SS_LEFT, 16, 56, 200, 24, h, (HMENU)(u64)101, 0, 0);
    g_btn = CreateWindowExW(0, BTNCLS, OK, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                            16, 200, 96, 28, h, (HMENU)(u64)1, 0, 0);
    if (!g_tab || !g_sta || !g_btn) { printf("e22 FAIL children tab %p sta %p btn %p\n", g_tab, g_sta, g_btn); return 1; }

    char cn[32];
    GetClassNameA(g_tab, cn, 32); printf("e22 tab class %s\n", cn);
    GetClassNameA(g_btn, cn, 32); printf("e22 button class %s\n", cn);
    GetClassNameA(g_sta, cn, 32); printf("e22 static class %s\n", cn);
    if (GetDlgCtrlID(g_btn) != 1) { printf("e22 FAIL GetDlgCtrlID %d\n", GetDlgCtrlID(g_btn)); return 1; }

    TCITEMW it;
    memset(&it, 0, sizeof it);
    it.mask = TCIF_TEXT;
    it.pszText = (wchar16 *)TCPU;
    if (SendMessageW(g_tab, TCM_INSERTITEMW, 0, (LPARAM)&it) != 0) { printf("e22 FAIL insert CPU\n"); return 1; }
    it.pszText = (wchar16 *)TCACHE;
    if (SendMessageW(g_tab, TCM_INSERTITEMW, 1, (LPARAM)&it) != 1) { printf("e22 FAIL insert Caches\n"); return 1; }
    it.pszText = (wchar16 *)TMAIN;
    if (SendMessageW(g_tab, TCM_INSERTITEMW, 2, (LPARAM)&it) != 2) { printf("e22 FAIL insert Mainboard\n"); return 1; }
    g_tab_n = (int)SendMessageW(g_tab, TCM_GETITEMCOUNT, 0, 0);
    g_sel0 = (int)SendMessageW(g_tab, TCM_GETCURSEL, 0, 0);
    SendMessageW(g_tab, TCM_SETCURSEL, 1, 0);
    g_sel1 = (int)SendMessageW(g_tab, TCM_GETCURSEL, 0, 0);
    printf("e22 tabs %d sel %d -> %d\n", g_tab_n, g_sel0, g_sel1);
    if (g_tab_n != 3 || g_sel0 != 0 || g_sel1 != 1) { printf("e22 FAIL tab state\n"); return 1; }
    SendMessageW(g_tab, TCM_SETCURSEL, 0, 0);         /* CPU selected for the shot */

    u8 tpl[256];
    int n = pack_dlg(tpl, (int)sizeof tpl);
    if (n <= 0) { printf("e22 FAIL pack\n"); return 1; }
    g_dlg = CreateDialogIndirectParamW(0, tpl, h, (void *)dlgproc, 0);
    printf("e22 dialog %p init %d\n", g_dlg, g_init);
    if (!g_dlg) { printf("e22 FAIL CreateDialogIndirectParamW\n"); return 1; }
    if (!g_init) { printf("e22 FAIL WM_INITDIALOG\n"); return 1; }
    GetClassNameA(g_dlg, cn, 32); printf("e22 dialog class %s\n", cn);
    HWND item = GetDlgItem(g_dlg, 100);
    if (!item) { printf("e22 FAIL GetDlgItem 100\n"); return 1; }
    wchar16 got[16]; memset(got, 0, sizeof got);
    GetDlgItemTextW(g_dlg, 100, got, 16);
    if (got[0] != 'H' || got[1] != 'e') { printf("e22 FAIL GetDlgItemTextW\n"); g_bad = 1; }
    SetDlgItemTextW(g_dlg, 100, LAB);
    memset(got, 0, sizeof got);
    GetDlgItemTextW(g_dlg, 100, got, 16);
    if (got[0] != 'C' || got[3] != '-') { printf("e22 FAIL SetDlgItemTextW\n"); g_bad = 1; }
    printf("e22 dlgitem ok\n");
    ShowWindow(g_dlg, 0);                             /* off the shot and off the OK button's hit test */

    ShowWindow(h, 5); UpdateWindow(h);
    InvalidateRect(g_tab, 0, 1); UpdateWindow(g_tab);
    InvalidateRect(g_btn, 0, 1); UpdateWindow(g_btn);
    InvalidateRect(g_sta, 0, 1); UpdateWindow(g_sta);
    SendMessageW(g_btn, 0xf5, 0, 0);                  /* BM_CLICK: same WM_COMMAND a pointer-up posts */
    printf("e22 bm_click command %d id %d\n", g_cmd, g_cmd_id);

    while (GetMessageW(&msg, 0, 0, 0)) {
        if (g_dlg && IsDialogMessageW(g_dlg, &msg)) continue;
        TranslateMessage(&msg); DispatchMessageW(&msg);
    }
    printf("e22 command %d id %d notify %d\n", g_cmd, g_cmd_id, g_notify);
    if (g_bad) { printf("e22 FAIL checks\n"); return 1; }
    printf("e22 ok\n");
    return 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
