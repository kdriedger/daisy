/* e17: GetSysColor / GetSysColorBrush follow the Omarchy theme (or the classic table).
 * Three bands: COLOR_WINDOW, COLOR_BTNFACE, COLOR_HIGHLIGHT, filled through the system
 * brushes so a PNG sample of each band is a proof of the mapping, not of FillRect.
 */
#include "win32mini.h"

DECL(user32, u32, GetSysColor, int);
DECL(user32, HBRUSH, GetSysColorBrush, int);

#define COLOR_WINDOW 5
#define COLOR_HIGHLIGHT 13
#define COLOR_HIGHLIGHTTEXT 14
#define COLOR_BTNFACE 15
#define COLOR_MENUBAR 30

static const wchar16 CLASS[] = {'D','a','i','s','y','E','1','7',0};

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_PAINT: {
        struct { void *hdc, *fErase; RECT rc; u32 rest[10]; } ps;
        HDC dc = BeginPaint(h, &ps);
        RECT a = {0, 0, 200, 40}, b = {0, 40, 200, 80}, c = {0, 80, 200, 120};
        FillRect(dc, &a, GetSysColorBrush(COLOR_WINDOW));
        FillRect(dc, &b, GetSysColorBrush(COLOR_BTNFACE));
        FillRect(dc, &c, GetSysColorBrush(COLOR_HIGHLIGHT));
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
    if (!RegisterClassExW(&wc)) { printf("e17 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, CLASS, WS_OVERLAPPEDWINDOW, 40, 40, 200, 120, 0, 0, 0, 0);
    if (!h) { printf("e17 FAIL CreateWindow\n"); return 1; }
    printf("e17 window %06x\n", GetSysColor(COLOR_WINDOW));
    printf("e17 btnface %06x\n", GetSysColor(COLOR_BTNFACE));
    printf("e17 highlight %06x\n", GetSysColor(COLOR_HIGHLIGHT));
    printf("e17 highlighttext %06x\n", GetSysColor(COLOR_HIGHLIGHTTEXT));
    printf("e17 menubar %06x\n", GetSysColor(COLOR_MENUBAR));
    if (!GetSysColorBrush(COLOR_WINDOW) || !GetSysColorBrush(COLOR_BTNFACE) || !GetSysColorBrush(COLOR_HIGHLIGHT)) {
        printf("e17 FAIL GetSysColorBrush\n"); return 1;
    }
    ShowWindow(h, 5); UpdateWindow(h);
    while (GetMessageW(&msg, 0, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    printf("e17 ok\n");
    return 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
