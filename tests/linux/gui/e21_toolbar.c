/* e21: native ToolbarWindow32, dark-glyph contrast, CreateToolbarEx.
 *
 * 7zFM creates its bar with CreateWindowEx("ToolbarWindow32") then TB_SETIMAGELIST /
 * TB_ADDBUTTONSW.  Converted comctl32 painted through BitBlt SRCAND/SRCPAINT and, after
 * COLOR_BTNFACE went dark, the band was a solid face with no Add/Extract glyphs.  This
 * fixture is that path: a 16x16 dark-grey plus on magenta, AddMasked into an image list,
 * one enabled button.  The PNG must show glyph ink in the toolbar band that is not
 * COLOR_BTNFACE.  CreateToolbarEx is the other construction and must return a live HWND.
 */
#include "win32mini.h"

DECL(user32, u32, GetSysColor, int);
DECL(user32, HBRUSH, GetSysColorBrush, int);
DECL(user32, int, MoveWindow, HWND, int, int, int, int, int);
DECL(gdi32, HBITMAP, CreateBitmap, int, int, u32, u32, const void *);
DECL(kernel32, void *, GetModuleHandleW, const wchar16 *);
DECL(kernel32, void *, GetProcAddress, void *, const char *);

#define COLOR_BTNFACE 15
#define WM_COMMAND 0x0111
#define TB_BUTTONSTRUCTSIZE 0x41e
#define TB_SETIMAGELIST 0x430
#define TB_GETIMAGELIST 0x431
#define TB_ADDBUTTONSW 0x444
#define TB_AUTOSIZE 0x421
#define TB_BUTTONCOUNT 0x418
#define TBSTATE_ENABLED 4

typedef void *(__stdcall *pfn_ilc)(int, int, u32, int, int);
typedef int (__stdcall *pfn_ila)(void *, HBITMAP, u32);
typedef HWND (__stdcall *pfn_ctb)(HWND, u32, u32, int, HINSTANCE, u64, const void *, int, int, int, int, int, u32);

typedef struct {
    int iBitmap, idCommand;
    u8 fsState, fsStyle, bReserved[6];
    u64 dwData;
    i64 iString;
} TBBUTTON;

static HWND g_tb;
static int g_cmd, g_cmd_id;
static const wchar16 CLASS[] = {'D','a','i','s','y','E','2','1',0};
static const wchar16 TBCLASS[] = {'T','o','o','l','b','a','r','W','i','n','d','o','w','3','2',0};
static const wchar16 C32[] = {'c','o','m','c','t','l','3','2','.','d','l','l',0};

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND: g_cmd++; g_cmd_id = (int)(wp & 0xffff); return 0;
    case WM_PAINT: {
        struct { void *hdc, *fErase; RECT rc; u32 rest[10]; } ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r = {0, 0, 320, 80};
        FillRect(dc, &r, GetSysColorBrush(COLOR_BTNFACE));
        EndPaint(h, &ps);
        return 0;
    }
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

static HBITMAP plus_bmp(void) {
    /* 16x16 32bpp, CreateBitmap stride ((16*32+15)/16)*2 = 64.  Magenta key, dark-grey plus. */
    static u8 img[16][64];
    for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) {
        u8 *q = &img[y][x * 4];
        int plus = ((x >= 3 && x <= 12) && (y == 7 || y == 8)) ||
                   ((y >= 3 && y <= 12) && (x == 7 || x == 8));
        if (plus) { q[0] = q[1] = q[2] = 0x40; q[3] = 0; }
        else { q[0] = 0xff; q[1] = 0; q[2] = 0xff; q[3] = 0; }
    }
    return CreateBitmap(16, 16, 1, 32, img);
}

int main(void) {
    WNDCLASSEXW wc; MSG msg;
    for (unsigned i = 0; i < sizeof wc; i++) ((u8 *)&wc)[i] = 0;
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("e21 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, CLASS, WS_OVERLAPPEDWINDOW, 40, 40, 320, 80, 0, 0, 0, 0);
    if (!h) { printf("e21 FAIL CreateWindow\n"); return 1; }

    void *cm = GetModuleHandleW(C32);
    pfn_ilc ilc = cm ? (pfn_ilc)GetProcAddress(cm, "ImageList_Create") : 0;
    pfn_ila ila = cm ? (pfn_ila)GetProcAddress(cm, "ImageList_AddMasked") : 0;
    pfn_ctb ctb = cm ? (pfn_ctb)GetProcAddress(cm, "CreateToolbarEx") : 0;
    HBITMAP bm = plus_bmp();
    void *il = (bm && ilc) ? ilc(16, 16, 0x21, 1, 1) : 0;               /* ILC_MASK | ILC_COLOR32 */
    if (!il || !ila) { printf("e21 FAIL no image list: cm %p ilc %p ila %p il %p\n", cm, ilc, ila, il); return 1; }
    if (ila(il, bm, 0x00ff00ff) != 0) { printf("e21 FAIL AddMasked\n"); return 1; }

    g_tb = CreateWindowExW(0, TBCLASS, 0, WS_CHILD | WS_VISIBLE, 0, 0, 320, 32, h, 0, 0, 0);
    if (!g_tb) { printf("e21 FAIL CreateWindow ToolbarWindow32\n"); return 1; }
    SendMessageW(g_tb, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
    if ((void *)SendMessageW(g_tb, TB_SETIMAGELIST, 0, (LPARAM)il) != 0) {
        printf("e21 FAIL SETIMAGELIST previous was not 0\n"); return 1;
    }
    if ((void *)SendMessageW(g_tb, TB_GETIMAGELIST, 0, 0) != il) {
        printf("e21 FAIL GETIMAGELIST\n"); return 1;
    }
    TBBUTTON btn;
    for (unsigned i = 0; i < sizeof btn; i++) ((u8 *)&btn)[i] = 0;
    btn.iBitmap = 0; btn.idCommand = 1001; btn.fsState = TBSTATE_ENABLED;
    if (!SendMessageW(g_tb, TB_ADDBUTTONSW, 1, (LPARAM)&btn)) { printf("e21 FAIL ADDBUTTONSW\n"); return 1; }
    SendMessageW(g_tb, TB_AUTOSIZE, 0, 0);
    MoveWindow(g_tb, 0, 0, 320, 32, 1);
    int n = (int)SendMessageW(g_tb, TB_BUTTONCOUNT, 0, 0);
    printf("e21 buttons %d\n", n);
    if (n != 1) { printf("e21 FAIL button count %d\n", n); return 1; }

    if (!ctb) { printf("e21 FAIL no CreateToolbarEx: cm %p\n", cm); return 1; }
    TBBUTTON btn2 = btn; btn2.idCommand = 1002;
    HWND tb2 = ctb(h, WS_CHILD | WS_VISIBLE, 2, 1, 0, (u64)bm, (const void *)&btn2, 1, 24, 22, 16, 16, sizeof(TBBUTTON));
    printf("e21 CreateToolbarEx %p\n", tb2);
    if (!tb2) { printf("e21 FAIL CreateToolbarEx returned 0\n"); return 1; }
    MoveWindow(tb2, 0, 40, 320, 32, 1);
    int n2 = (int)SendMessageW(tb2, TB_BUTTONCOUNT, 0, 0);
    printf("e21 CreateToolbarEx buttons %d\n", n2);
    if (n2 < 1) { printf("e21 FAIL CreateToolbarEx has no buttons\n"); return 1; }

    ShowWindow(h, 5); UpdateWindow(h);
    InvalidateRect(g_tb, 0, 1); UpdateWindow(g_tb);
    InvalidateRect(tb2, 0, 1); UpdateWindow(tb2);
    while (GetMessageW(&msg, 0, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    printf("e21 command %d id %d\n", g_cmd, g_cmd_id);
    printf("e21 ok\n");
    return 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
