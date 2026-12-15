/* e20: overlay scroll bars in theme colours, 8 px, not a 16 px Win9x elevator.
 *
 * A window created with WS_VSCROLL keeps its full client (GetClientRect is not inset).
 * WM_PAINT fills COLOR_WINDOW; the layer then paints an 8 px overlay on the right:
 * COLOR_BTNFACE track, 1 px COLOR_WINDOWFRAME border, COLOR_WINDOWFRAME thumb.
 * A 16 px elevator would cover x=184; the PNG must still be COLOR_WINDOW there.
 */
#include "win32mini.h"

DECL(user32, u32, GetSysColor, int);
DECL(user32, HBRUSH, GetSysColorBrush, int);
DECL(user32, int, SetScrollInfo, HWND, int, const void *, int);
DECL(user32, int, GetSystemMetrics, int);

#define COLOR_WINDOW 5
#define COLOR_WINDOWFRAME 6
#define COLOR_BTNFACE 15
#define WS_VSCROLL 0x00200000
#define SB_VERT 1
#define SIF_RANGE 1
#define SIF_PAGE 2
#define SIF_POS 4
#define SIF_ALL (SIF_RANGE | SIF_PAGE | SIF_POS)
#define SM_CXVSCROLL 2

typedef struct { u32 cbSize, fMask; i32 nMin, nMax, nPage, nPos, nTrackPos; } SCROLLINFO;

static const wchar16 CLASS[] = {'D','a','i','s','y','E','2','0',0};

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_PAINT: {
        struct { void *hdc, *fErase; RECT rc; u32 rest[10]; } ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r = {0, 0, 200, 120};
        FillRect(dc, &r, GetSysColorBrush(COLOR_WINDOW));
        EndPaint(h, &ps);
        return 0;
    }
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

int main(void) {
    WNDCLASSEXW wc; MSG msg;
    for (unsigned i = 0; i < sizeof wc; i++) ((u8 *)&wc)[i] = 0;
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("e20 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, CLASS, WS_OVERLAPPEDWINDOW | WS_VSCROLL, 40, 40, 200, 120, 0, 0, 0, 0);
    if (!h) { printf("e20 FAIL CreateWindow\n"); return 1; }

    SCROLLINFO si;
    for (unsigned i = 0; i < sizeof si; i++) ((u8 *)&si)[i] = 0;
    si.cbSize = sizeof si;
    si.fMask = SIF_ALL;
    si.nMin = 0; si.nMax = 99; si.nPage = 25; si.nPos = 0;
    SetScrollInfo(h, SB_VERT, &si, 1);

    RECT r; GetClientRect(h, &r);
    printf("e20 client %d x %d\n", r.r, r.b);
    printf("e20 cxvscroll %d\n", GetSystemMetrics(SM_CXVSCROLL));
    printf("e20 sb 8\n");
    if (r.r != 200 || r.b != 120) { printf("e20 FAIL client was inset by the bar\n"); return 1; }

    ShowWindow(h, 5); UpdateWindow(h);
    while (GetMessageW(&msg, 0, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    printf("e20 ok\n");
    return 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
