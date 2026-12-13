/* e13: window and client geometry across a parent chain, and the system control classes.
 *
 * A child's (x, y) is relative to its parent's CLIENT area, and a top-level window's client area
 * starts below its menu bar.  A coordinate routine that forgets either one drifts by exactly that
 * much per level, and 7zFM's rebar, which maps its own rect into its parent's space, ended up at
 * (-256, -194) and clipped away entirely.  So: a top-level window with a menu, a child, and a
 * grandchild, and every conversion checked for zero drift in both directions.
 *
 * Then the "combobox" class - lowercase, as comctl32 asks for it - has to exist and behave: a
 * ComboBoxEx32 that cannot create its combo answers -1 to WM_CREATE and destroys itself, taking
 * 7zFM's path bar with it.  The frame also proves the combo paints.
 */
#include "win32mini.h"

DECL(user32, int, GetWindowRect, HWND, RECT *);
DECL(user32, int, MoveWindow, HWND, int, int, int, int, int);
DECL(user32, int, MapWindowPoints, HWND, HWND, void *, u32);
DECL(user32, int, ClientToScreen, HWND, POINT *);
DECL(user32, int, ScreenToClient, HWND, POINT *);
DECL(user32, int, IsWindowEnabled, HWND);
DECL(user32, int, EnableWindow, HWND, int);
DECL(user32, u32, GetDoubleClickTime, void);
DECL(user32, int, SetWindowPos, HWND, HWND, int, int, int, int, u32);
DECL(user32, int, AdjustWindowRect, RECT *, u32, int);
DECL(user32, int, SubtractRect, RECT *, const RECT *, const RECT *);
DECL(user32, int, EnumChildWindows, HWND, int (*)(HWND, long long), long long);
DECL(user32, int, GetWindowTextW, HWND, wchar16 *, int);

#define SWP_NOSIZE 0x1
#define SWP_NOMOVE 0x2
#define SWP_NOZORDER 0x4
#define CB_ADDSTRING 0x143
#define CB_GETCOUNT 0x148
#define CB_SETCURSEL 0x14b
#define CB_GETCURSEL 0x147
#define WM_SETTEXT 0xc
#define WM_GETTEXT 0xd

static const wchar16 CLASS[] = {'D','a','i','s','y','E','1','3',0};
static const wchar16 KIDC[] = {'D','a','i','s','y','E','1','3','K',0};
static const wchar16 COMBOC[] = {'c','o','m','b','o','b','o','x',0};   /* lowercase on purpose */
static HWND g_child, g_grand, g_combo;
static int g_bad, g_making;

static int __stdcall enum_cb(HWND h, long long p) { return (int)p + 1; }   /* keep walking */

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_CREATE:
        /* built once: CreateWindowExW returns after the child's own WM_CREATE has run */
        if (!g_making) {
            g_making = 1;
            g_child = CreateWindowExW(0, KIDC, KIDC, WS_CHILD | WS_VISIBLE, 10, 15, 100, 80, h, 0, 0, 0);
            g_grand = CreateWindowExW(0, KIDC, KIDC, WS_CHILD | WS_VISIBLE, 5, 7, 40, 30, g_child, 0, 0, 0);
            g_combo = CreateWindowExW(0, COMBOC, COMBOC, WS_CHILD | WS_VISIBLE, 20, 120, 90, 200, h, 0, 0, 0);
        }
        return 0;
    case WM_PAINT: {
        struct { void *hdc, *fErase; RECT rc; u32 rest[10]; } ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r = {0, 0, 200, 200};
        FillRect(dc, &r, (void *)0);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

static void reg(const wchar16 *name) {
    WNDCLASSEXW wc;
    for (unsigned i = 0; i < sizeof wc; i++) ((u8 *)&wc)[i] = 0;
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = CreateSolidBrush(0xffffff);
    wc.lpszClassName = name;
    RegisterClassExW(&wc);
}

#define CHECK(cond, what) do { if (!(cond)) { printf("e13 FAIL %s\n", what); g_bad = 1; } } while (0)

int main(void) {
    MSG msg;
    reg(CLASS); reg(KIDC);
    /* a top-level window at (80, 60) with a menu bar: the client origin is (80, 60 + menu) */
    HWND h = CreateWindowExW(0, CLASS, CLASS, WS_OVERLAPPEDWINDOW, 80, 60, 200, 200, 0, (void *)0x1234, 0, 0);
    if (!h || !g_child || !g_grand || !g_combo) { printf("e13 FAIL CreateWindow child=%p grand=%p combo=%p\n", g_child, g_grand, g_combo); return 1; }
    ShowWindow(h, 5); UpdateWindow(h);

    /* --- geometry ------------------------------------------------------------------------- */
    RECT wr, cr;
    GetWindowRect(h, &wr);
    printf("e13 info top-level rect %d %d %d %d\n", wr.l, wr.t, wr.r, wr.b);
    CHECK(wr.l == 80 && wr.t == 60, "a top-level window rect starts at its own (x, y)");
    GetClientRect(h, &cr);
    int mh = (wr.b - wr.t) - (cr.b - cr.t);          /* the non-client strip: the menu bar */
    CHECK(mh >= 0, "the client rect is not larger than the window rect");

    /* the child is at (10, 15) in the parent's client space */
    GetWindowRect(g_child, &wr);
    CHECK(wr.l == 80 + 10 && wr.t == 60 + mh + 15, "a child's window rect is parent-client + child xy");
    /* the grandchild is at (5, 7) in the child's client space, and a child has no menu */
    GetWindowRect(g_grand, &wr);
    CHECK(wr.l == 80 + 10 + 5 && wr.t == 60 + mh + 15 + 7, "a grandchild sums the whole chain");

    /* every conversion is an exact inverse */
    POINT pt = {13, 21};
    POINT back = pt;
    ClientToScreen(g_grand, &back);
    CHECK(back.x == 80 + 10 + 5 + 13 && back.y == 60 + mh + 15 + 7 + 21, "ClientToScreen of a grandchild");
    ScreenToClient(g_grand, &back);
    CHECK(back.x == pt.x && back.y == pt.y, "ScreenToClient is the inverse of ClientToScreen");

    /* MapWindowPoints between two windows: the grandchild's origin (0,0) in its own space is its
     * xy in the child's space, and converting back returns to zero */
    RECT mp = {0, 0, 40, 30};
    MapWindowPoints(g_grand, g_child, &mp, 2);
    CHECK(mp.l == 5 && mp.t == 7, "MapWindowPoints(grand, child) puts the grandchild origin at its xy");
    MapWindowPoints(g_child, g_grand, &mp, 2);
    CHECK(mp.l == 0 && mp.t == 0, "MapWindowPoints back returns to zero");
    /* and to the desktop: NULL is the root, so the sum is the screen position */
    mp.l = 0; mp.t = 0;
    MapWindowPoints(g_grand, 0, &mp, 1);
    CHECK(mp.l == 80 + 10 + 5 && mp.t == 60 + mh + 15 + 7, "MapWindowPoints to NULL is the screen position");

    /* --- SetWindowPos sends its two messages and honours the flags ------------------------- */
    {
        RECT before, after;
        GetWindowRect(g_child, &before);
        SetWindowPos(g_child, 0, 30, 40, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
        GetWindowRect(g_child, &after);
        CHECK(after.l == 80 + 30 && after.t == 60 + mh + 40, "SetWindowPos moves by the new parent-client xy");
        CHECK(after.r - after.l == before.r - before.l, "SWP_NOSIZE kept the width");
        SetWindowPos(g_child, 0, 0, 0, 60, 50, SWP_NOMOVE | SWP_NOZORDER);
        GetWindowRect(g_child, &after);
        CHECK(after.r - after.l == 60 && after.b - after.t == 50, "SetWindowPos resizes");
        CHECK(after.l == 80 + 30, "SWP_NOMOVE kept x");
        SetWindowPos(g_child, 0, 10, 15, 100, 80, SWP_NOZORDER);   /* back where the checks expect it */
    }

    /* --- the system control classes ------------------------------------------------------- */
    {
        wchar16 one[] = {'o','n','e',0}, two[] = {'t','w','o',0}, buf[32];
        CHECK(SendMessageW(g_combo, CB_ADDSTRING, 0, (long long)one) == 0, "CB_ADDSTRING first index is 0");
        CHECK(SendMessageW(g_combo, CB_ADDSTRING, 0, (long long)two) == 1, "CB_ADDSTRING second index is 1");
        CHECK(SendMessageW(g_combo, CB_GETCOUNT, 0, 0) == 2, "CB_GETCOUNT");
        CHECK(SendMessageW(g_combo, CB_GETCURSEL, 0, 0) == -1, "nothing selected yet");
        CHECK(SendMessageW(g_combo, CB_SETCURSEL, 0, 0) == 0, "CB_SETCURSEL returns the new index");
        CHECK(SendMessageW(g_combo, CB_GETCURSEL, 0, 0) == 0, "CB_GETCURSEL reads back");
        SendMessageW(g_combo, CB_SETCURSEL, 1, 0);
        SendMessageW(g_combo, WM_GETTEXT, 32, (long long)buf);
        CHECK(buf[0] == 't' && buf[1] == 'w' && buf[2] == 'o' && !buf[3], "WM_GETTEXT returns the selected item");
        wchar16 hi[] = {'h','i',0};
        SendMessageW(g_combo, WM_SETTEXT, 0, (long long)hi);
        SendMessageW(g_combo, WM_GETTEXT, 32, (long long)buf);
        CHECK(buf[0] == 'h' && buf[1] == 'i' && !buf[2], "WM_SETTEXT/WM_GETTEXT round-trip");
    }

    /* --- the plain USER32 helpers --------------------------------------------------------- */
    {
        CHECK(IsWindowEnabled(g_child), "a window is enabled by default");
        CHECK(EnableWindow(g_child, 0) == 1, "EnableWindow returns the previous state");
        CHECK(!IsWindowEnabled(g_child), "and the window reports disabled");
        CHECK(EnableWindow(g_child, 1) == 0, "re-enabling returns the previous (disabled) state");
        CHECK(IsWindowEnabled(g_child), "and it is enabled again");
        CHECK(GetDoubleClickTime() == 500, "GetDoubleClickTime");
        RECT a = {0, 0, 100, 50}, b = {0, 0, 30, 50}, o;
        CHECK(SubtractRect(&o, &a, &b) && o.l == 30 && o.r == 100 && o.t == 0 && o.b == 50, "SubtractRect removes a left band");
        b.l = 70; b.r = 100;
        CHECK(SubtractRect(&o, &a, &b) && o.l == 0 && o.r == 70, "SubtractRect removes a right band");
        b.l = 20; b.r = 80;                       /* not a full edge: refused, a left untouched */
        CHECK(!SubtractRect(&o, &a, &b) && o.l == 0 && o.r == 100, "SubtractRect refuses a partial overlap");
        RECT ar = {0, 0, 100, 50};
        CHECK(AdjustWindowRect(&ar, WS_OVERLAPPEDWINDOW, 0) && ar.b - ar.t == 50, "AdjustWindowRect without a menu adds nothing");
        ar.b = 50;
        CHECK(AdjustWindowRect(&ar, WS_OVERLAPPEDWINDOW, 1) && ar.b - ar.t > 50, "AdjustWindowRect with a menu reserves the bar");
    }

    while (GetMessageW(&msg, 0, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    if (g_bad) return 1;
    printf("e13 ok\n");
    return 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
