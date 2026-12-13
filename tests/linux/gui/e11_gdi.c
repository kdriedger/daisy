/* e11: the GDI shapes 7zFM asks for - CreateBitmapIndirect (a BITMAP handed to GDI, x64 layout),
 * a memory DC's blit of it, GetObjectW reporting the bitmap back, and FreeResource as a no-op.
 * A wrong BITMAP offset reads bmBits as one of the LONGs and the blit comes back empty, so the
 * frame is the assertion: three colour bands from the source bits in the order they were written.
 */
#include "win32mini.h"

DECL(gdi32, HBITMAP, CreateBitmapIndirect, const void *);
DECL(gdi32, int, GetObjectW, void *, int, void *);
DECL(gdi32, u32, SetPixel, HDC, int, int, u32);
DECL(user32, int, GetPropW, HWND, const wchar16 *);
DECL(user32, int, SetPropW, HWND, const wchar16 *, void *);
DECL(user32, void *, RemovePropW, HWND, const wchar16 *);
DECL(kernel32, int, FreeResource, void *);
DECL(kernel32, void *, LoadResource, void *, void *);
DECL(kernel32, void *, FindResourceW, void *, const wchar16 *, const wchar16 *);

#define SRCW 20
#define SRCH 6
static HWND g_main;
static int g_bad;

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_PAINT: {
        struct { void *hdc, *fErase; RECT rc; u32 rest[10]; } ps;
        HDC dc = BeginPaint(h, &ps);
        /* a 20x6 24bpp bitmap, rows top-down as CreateBitmap wants, 3 rows of red, 3 of green,
         * each row word aligned (20*3 = 60 bytes is already a multiple of 2) */
        static u8 bits[SRCH][60];   /* 20 px * 3 bytes, word aligned: a CreateBitmap source row is 60 */
        for (int y = 0; y < SRCH; y++) for (int x = 0; x < SRCW; x++) {
            u8 *q = &bits[y][x * 3]; q[0] = y < 3 ? 0 : 0; q[1] = y < 3 ? 0 : 200; q[2] = y < 3 ? 220 : 0;
        }
        /* BITMAP, x64: LONG bmType; LONG bmWidth; LONG bmHeight; LONG bmWidthBytes; WORD bmPlanes;
         * WORD bmBitsPixel; LPVOID bmBits - the two WORDs share one 4-byte slot, then padding. */
        struct { i32 type, w, h, stride; u16 planes, bpp; u32 pad; void *bits; } bm;
        u8 *b = (u8 *)&bm; for (unsigned i = 0; i < sizeof bm; i++) b[i] = 0;
        bm.w = SRCW; bm.h = SRCH; bm.stride = 60; bm.planes = 1; bm.bpp = 24; bm.bits = bits;
        HBITMAP hb = CreateBitmapIndirect(&bm);
        if (!hb) { printf("e11 FAIL CreateBitmapIndirect\n"); g_bad = 1; break; }
        /* GetObjectW writes the same layout back: width, height, and the pixel size */
        struct { i32 type, w, h, stride; u16 planes, bpp; u32 pad; void *bits; } back;
        b = (u8 *)&back; for (unsigned i = 0; i < sizeof back; i++) b[i] = 0x55;
        int n = GetObjectW(hb, sizeof back, &back);
        if (n <= 0 || back.w != SRCW || back.h != SRCH || back.planes != 1 || back.bpp != 24)
            { printf("e11 FAIL GetObjectW %d %d %d %d %d\n", n, back.w, back.h, back.planes, back.bpp); g_bad = 1; }
        HDC mem = CreateCompatibleDC(dc);
        void *old = SelectObject(mem, hb);
        if (!old) { printf("e11 FAIL SelectObject\n"); g_bad = 1; }
        /* 20x6 at 10,10: red rows 10..12, green 13..15 */
        BitBlt(dc, 10, 10, 20, 6, mem, 0, 0, 0x00cc0020);
        SelectObject(mem, old);
        DeleteObject(hb);
        DeleteDC(mem);
        /* FreeResource is the no-op pair for LoadResource and answers 0 (success) */
        if (FreeResource(0) != 0) { printf("e11 FAIL FreeResource\n"); g_bad = 1; }
        EndPaint(h, &ps);
        return 0;
    }
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

int main(void) {
    WNDCLASSEXW wc; MSG msg; int bad = 0;
    static const wchar16 CLASS[] = {'D','a','i','s','y','E','1','1',0};
    for (unsigned i = 0; i < sizeof wc; i++) ((u8 *)&wc)[i] = 0;
    wc.cbSize = sizeof wc; wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = CreateSolidBrush(0xffffff); wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("e11 FAIL RegisterClass\n"); return 1; }
    g_main = CreateWindowExW(0, CLASS, CLASS, WS_OVERLAPPEDWINDOW, 40, 40, 160, 100, 0, 0, 0, 0);
    if (!g_main) { printf("e11 FAIL CreateWindow\n"); return 1; }
    ShowWindow(g_main, 5); UpdateWindow(g_main);
    /* a property is released when the window it hangs off is destroyed: after WM_CLOSE the
     * handle is gone and RemovePropW on it answers 0 - the list went with the window */
    static int v = 7;
    static const wchar16 PN[] = {'e','1','1',0};
    SetPropW(g_main, PN, &v);
    DestroyWindow(g_main);
    if (RemovePropW(g_main, PN) != 0) { printf("e11 FAIL a destroyed window kept its properties\n"); bad = 1; }
    while (GetMessageW(&msg, 0, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    if (bad || g_bad) return 1;
    printf("e11 ok\n");
    return 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
