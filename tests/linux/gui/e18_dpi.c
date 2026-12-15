/* e18: DPI queries follow SetProcessDPIAware and DAISY_DPI, and a window created in logical
 * units keeps that client size on the offscreen driver (no compositor to scale).  The same
 * resized_logical path plat.c uses for SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED is what a real
 * HiDPI session feeds; here DAISY_DPI=2 stands in for a 192-dpi display.
 */
#include "win32mini.h"

DECL(user32, int, SetProcessDPIAware, void);
DECL(user32, u32, GetDpiForWindow, HWND);
DECL(user32, u32, GetDpiForSystem, void);

static const wchar16 CLASS[] = {'D','a','i','s','y','E','1','8',0};

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    if (m == WM_CLOSE) { DestroyWindow(h); return 0; }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, wp, lp);
}

int main(void) {
    u32 unaware = GetDpiForSystem();
    printf("e18 unaware dpi %u\n", unaware);
    if (unaware != 96) { printf("e18 FAIL unaware dpi is not 96\n"); return 1; }
    if (!SetProcessDPIAware()) { printf("e18 FAIL SetProcessDPIAware\n"); return 1; }
    u32 aware = GetDpiForSystem();
    printf("e18 aware dpi %u\n", aware);
    WNDCLASSEXW wc; MSG msg;
    for (unsigned i = 0; i < sizeof wc; i++) ((u8 *)&wc)[i] = 0;
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = CreateSolidBrush(0xffffff);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("e18 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, CLASS, WS_OVERLAPPEDWINDOW, 40, 40, 200, 120, 0, 0, 0, 0);
    if (!h) { printf("e18 FAIL CreateWindow\n"); return 1; }
    ShowWindow(h, 5); UpdateWindow(h);
    u32 wdpi = GetDpiForWindow(h);
    RECT r; GetClientRect(h, &r);
    printf("e18 window dpi %u client %d x %d\n", wdpi, r.r, r.b);
    if (wdpi != aware) { printf("e18 FAIL GetDpiForWindow %u != system %u\n", wdpi, aware); return 1; }
    /* offscreen has no compositor: DAISY_DPI changes the queries, not the drawable.  A 200x120
     * CreateWindow stays 200x120, which is the 1:1 frame plat.c documents for DAISY_DPI. */
    if (r.r != 200 || r.b != 120) { printf("e18 FAIL client size\n"); return 1; }
    while (GetMessageW(&msg, 0, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    printf("e18 ok\n");
    return 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
