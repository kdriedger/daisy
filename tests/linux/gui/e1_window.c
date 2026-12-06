/* e1: a real Windows GUI program as native ELF. RegisterClass, CreateWindow, a message loop,
 * GDI FillRect + TextOut in WM_PAINT, WM_CLOSE via the window manager. Headless here, it still
 * produces the pixels: DAISY_SHOT writes the client area to a PNG for the test to check.
 */
#include "win32mini.h"

static int g_paints, g_closed;
static const wchar16 CLASS[] = {'D','a','i','s','y','E','1',0};
static const wchar16 TITLE[] = {'d','a','i','s','y',' ','e','1',0};
static const wchar16 HELLO[] = {'H','e','l','l','o',' ','f','r','o','m',' ','W','i','n','3','2',0};

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_PAINT: {
        struct { void *hdc, *fErase; RECT rc; u32 rest[10]; } ps;
        HDC dc = BeginPaint(h, &ps);
        RECT a = {0, 0, 200, 40}, b = {0, 40, 200, 80}, c = {0, 80, 200, 120};
        /* COLORREF, as on Windows: 0x00BBGGRR, so 0x0000cc is RGB(0xcc,0,0) - pure red */
        HBRUSH red = CreateSolidBrush(0x0000cc), green = CreateSolidBrush(0x40b020), blue = CreateSolidBrush(0xd04020);
        FillRect(dc, &a, red); FillRect(dc, &b, green); FillRect(dc, &c, blue);
        DeleteObject(red); DeleteObject(green); DeleteObject(blue);
        SetBkMode(dc, 1);
        SetTextColor(dc, 0xffffff);
        TextOutW(dc, 8, 8, HELLO, 15);
        EndPaint(h, &ps);
        g_paints++;
        printf("e1 paint %d\n", g_paints);
        return 0;
    }
    case WM_CLOSE:
        printf("e1 WM_CLOSE\n"); g_closed = 1;
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

int main(void) {
    WNDCLASSEXW wc; MSG msg;
    for (unsigned i = 0; i < sizeof wc; i++) ((u8 *)&wc)[i] = 0;
    wc.cbSize = sizeof wc;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = CreateSolidBrush(0xffffff);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("e1 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, TITLE, WS_OVERLAPPEDWINDOW, 60, 60, 200, 120, 0, 0, 0, 0);
    if (!h) { printf("e1 FAIL CreateWindow\n"); return 1; }
    ShowWindow(h, 5);
    UpdateWindow(h);
    RECT r; GetClientRect(h, &r);
    printf("e1 client %d x %d\n", r.r, r.b);
    if (r.r != 200 || r.b != 120) { printf("e1 FAIL client size\n"); return 1; }
    while (GetMessageW(&msg, 0, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    printf("e1 loop ended paints=%d closed=%d\n", g_paints, g_closed);
    if (g_paints < 1 || !g_closed) { printf("e1 FAIL no paint or no WM_CLOSE\n"); return 1; }
    printf("e1 ok\n");
    return 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
