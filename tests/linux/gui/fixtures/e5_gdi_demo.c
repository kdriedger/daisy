/* e5: a foreign Win32 GUI program, converted to native Linux ELF.
 *
 * "Foreign" here means: not built by this repo's own test harness. This source is compiled by
 * zig 0.17.1 (cc -target x86_64-windows-gnu) against mingw-w64's <windows.h>, linked with
 * mingw-w64's CRT and a real import table, entered through WinMainCRTStartup as a GUI-subsystem
 * PE. Nothing in it knows about daisy, SDL, or win32mini.h: it is the plain Win32 idiom from
 * Petzold - RegisterClassEx, CreateWindowEx, a message loop, GDI in WM_PAINT, WM_CLOSE quits.
 *
 * Written for this test and released into the public domain (CC0-1.0, see LICENSE); the toolchain
 * and exact build command are in README.md.
 */
#include <windows.h>
#include <stdio.h>

static const TCHAR CLASS[] = TEXT("DaisyE5Demo");
static const TCHAR TITLE[] = TEXT("e5 gdi demo");
static int g_paints;

static void on_paint(HWND h) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT all = {0, 0, 240, 160};
    RECT bands[3] = {{0, 0, 240, 30}, {0, 30, 240, 60}, {0, 60, 240, 90}};
    COLORREF cols[3] = {RGB(0xc8, 0x1e, 0x28), RGB(0x1e, 0x9e, 0x4a), RGB(0x20, 0x50, 0xc8)};
    HBRUSH bg = CreateSolidBrush(RGB(0xff, 0xff, 0xff));
    HPEN pen;
    HGDIOBJ old;
    int i;

    FillRect(dc, &all, bg);
    DeleteObject(bg);

    /* three filled bands, each its own brush, straight through FillRect */
    for (i = 0; i < 3; i++) {
        HBRUSH b = CreateSolidBrush(cols[i]);
        FillRect(dc, &bands[i], b);
        DeleteObject(b);
    }

    /* a framed rectangle: black 1px pen, white brush, so only the border is ink */
    HBRUSH white = CreateSolidBrush(RGB(0xff, 0xff, 0xff));
    pen = CreatePen(PS_SOLID, 1, RGB(0x10, 0x10, 0x10));
    old = SelectObject(dc, pen);
    SelectObject(dc, white);
    Rectangle(dc, 10, 100, 110, 150);
    SelectObject(dc, old);
    DeleteObject(pen);
    DeleteObject(white);

    /* an ellipse: orange fill, near-black outline */
    HBRUSH orange = CreateSolidBrush(RGB(0xf0, 0xa0, 0x00));
    pen = CreatePen(PS_SOLID, 1, RGB(0x10, 0x10, 0x10));
    old = SelectObject(dc, pen);
    SelectObject(dc, orange);
    Ellipse(dc, 130, 100, 230, 150);
    SelectObject(dc, old);
    DeleteObject(pen);
    DeleteObject(orange);

    /* a thick magenta line across the gap between the bands and the shapes */
    pen = CreatePen(PS_SOLID, 3, RGB(0xff, 0x00, 0xff));
    old = SelectObject(dc, pen);
    MoveToEx(dc, 20, 95, NULL);
    LineTo(dc, 220, 95);
    SelectObject(dc, old);
    DeleteObject(pen);

    /* text in white over the red band */
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(0xff, 0xff, 0xff));
    TextOutA(dc, 12, 6, "e5 gdi demo", 11);

    EndPaint(h, &ps);
    g_paints++;
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_PAINT:
        on_paint(h);
        return 0;
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(h, m, wp, lp);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show) {
    WNDCLASSEX wc;
    MSG msg;
    RECT rc;
    HWND h;

    (void)prev; (void)cmd; (void)show;
    ZeroMemory(&wc, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wc.lpszClassName = CLASS;
    if (!RegisterClassEx(&wc)) {
        printf("e5 FAIL RegisterClassEx %lu\n", (unsigned long)GetLastError());
        return 1;
    }
    h = CreateWindowEx(0, CLASS, TITLE, WS_OVERLAPPEDWINDOW,
                       80, 80, 240, 160, NULL, NULL, inst, NULL);
    if (!h) {
        printf("e5 FAIL CreateWindowEx %lu\n", (unsigned long)GetLastError());
        return 1;
    }
    ShowWindow(h, SW_SHOW);
    UpdateWindow(h);
    GetClientRect(h, &rc);
    printf("e5 client %ld x %ld\n", (long)rc.right, (long)rc.bottom);
    if (rc.right != 240 || rc.bottom != 160) {
        printf("e5 FAIL client size\n");
        return 1;
    }
    while (GetMessage(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    printf("e5 paints %d\n", g_paints);
    if (g_paints < 1) {
        printf("e5 FAIL nothing was painted\n");
        return 1;
    }
    printf("e5 ok\n");
    return 0;
}
