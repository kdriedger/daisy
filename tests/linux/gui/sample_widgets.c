/* sample_widgets: a tour of what the Linux window layer draws today - a menu bar, a report-mode
 * list view with columns and rows, and the program's own GDI painting (text, a filled swatch
 * strip, a framed panel). Built like the milestone fixtures so it exercises the same path a
 * converted Windows program takes.
 */
#include "win32mini.h"

/* the menu calls the runtime implements but win32mini.h does not declare */
DECL(user32, HMENU, CreateMenu, void);
DECL(user32, HMENU, CreatePopupMenu, void);
DECL(user32, int, AppendMenuW, HMENU, u32, u64, const wchar16 *);
DECL(user32, int, SetMenu, HWND, HMENU);
DECL(user32, int, DrawMenuBar, HWND);

#define MF_STRING 0x0
#define MF_POPUP 0x10
#define MF_SEPARATOR 0x800
#define LVM_SETITEMW (LVM_FIRST + 76)

/* PAINTSTRUCT as Windows lays it out: hdc, fErase, rcPaint, fRestore, fIncUpdate, rgbReserved[32] */
typedef struct { HDC hdc; BOOL fErase; RECT rcPaint; BOOL fRestore, fIncUpdate; u8 rgb[32]; } PAINTSTRUCT;

static const wchar16 CLASS[] = {'D','a','i','s','y','S','a','m','p','l','e',0};
static const wchar16 TITLE[] = {'D','A','I','S','Y',' ','-',' ','w','i','d','g','e','t',' ','s','a','m','p','l','e',0};
static const wchar16 LVCLASS[] = {'S','y','s','L','i','s','t','V','i','e','w','3','2',0};
static const wchar16 C0[] = {'N','a','m','e',0};
static const wchar16 C1[] = {'K','i','n','d',0};
static const wchar16 C2[] = {'S','i','z','e',0};
static const wchar16 ROWS[5][3][10] = {
    {{'a','r','c','h','i','v','e',0}, {'A','r','c','h','i','v','e',0}, {'1','2',' ','M','B',0}},
    {{'d','o','c','s',0},           {'F','o','l','d','e','r',0},  {'-',0}},
    {{'b','u','i','l','d','.','l','o','g',0}, {'T','e','x','t',0}, {'8','9',' ','K','B',0}},
    {{'s','e','t','u','p','.','e','x','e',0}, {'P','r','o','g','r','a','m',0}, {'4',' ','M','B',0}},
    {{'r','e','a','d','m','e',0},   {'D','o','c','u','m','e','n','t',0}, {'2',' ','K','B',0}},
};
static const wchar16 HEAD[] = {'D','A','I','S','Y',' ','-',' ','W','i','n','3','2',' ','o','n',' ','L','i','n','u','x',0};
static const wchar16 NOTE[] = {'l','i','s','t',' ','v','i','e','w',',',' ','m','e','n','u',',',' ','G','D','I',0};
static HWND g_lv;

static void paint_top(HDC d) {
    TextOutW(d, 16, 12, HEAD, 22);
    /* a swatch strip: three filled rectangles in the colours the layer renders */
    RECT r;
    for (int k = 0; k < 3; k++) {
        HBRUSH b = CreateSolidBrush(k == 0 ? 0x1e3c8c : k == 1 ? 0xd97706 : 0x1a7f37);
        HGDIOBJ old = SelectObject(d, b);
        r.l = 16 + k * 44; r.t = 36; r.r = r.l + 36; r.b = 56;
        FillRect(d, &r, b);
        SelectObject(d, old);
    }
    SetTextColor(d, 0x444444);
    TextOutW(d, 160, 38, NOTE, 20);
    /* a frame around the list view */
    Rectangle(d, 12, 66, 512, 300);
}

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC d = BeginPaint(h, &ps);
        paint_top(d);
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
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = CreateSolidBrush(0xffffff);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("sample FAIL RegisterClass\n"); return 1; }

    HWND h = CreateWindowExW(0, CLASS, TITLE, WS_OVERLAPPEDWINDOW, 40, 40, 520, 340, 0, 0, 0, 0);
    if (!h) { printf("sample FAIL CreateWindow\n"); return 1; }

    HMENU bar = CreateMenu(), file = CreatePopupMenu(), help = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, 101, (const wchar16 *)L"New\tCtrl+N");
    AppendMenuW(file, MF_STRING, 102, (const wchar16 *)L"Open...");
    AppendMenuW(file, MF_SEPARATOR, 0, 0);
    AppendMenuW(file, MF_STRING, 103, (const wchar16 *)L"Exit");
    AppendMenuW(help, MF_STRING, 201, (const wchar16 *)L"About");
    AppendMenuW(bar, MF_POPUP, (u64)file, (const wchar16 *)L"File");
    AppendMenuW(bar, MF_POPUP, (u64)help, (const wchar16 *)L"Help");
    SetMenu(h, bar);
    DrawMenuBar(h);

    g_lv = CreateWindowExW(0, LVCLASS, 0, WS_CHILD | WS_VISIBLE | LVS_REPORT, 16, 70, 490, 220, h, (HMENU)100, 0, 0);
    if (!g_lv) { printf("sample FAIL list view\n"); return 1; }
    const wchar16 *cols[3] = {C0, C1, C2};
    int widths[3] = {180, 140, 90};
    for (int k = 0; k < 3; k++) {
        LVCOLUMNW c;
        memset(&c, 0, sizeof c);
        c.mask = LVCF_WIDTH | LVCF_TEXT;
        c.cx = widths[k];
        c.pszText = (wchar16 *)cols[k];
        SendMessageW(g_lv, LVM_INSERTCOLUMNW, k, (LPARAM)&c);
    }
    for (int r = 0; r < 5; r++) {
        for (int s = 0; s < 3; s++) {
            LVITEMW it;
            memset(&it, 0, sizeof it);
            it.mask = LVIF_TEXT;
            it.iItem = r;
            it.iSubItem = s;
            it.pszText = (wchar16 *)ROWS[r][s];
            SendMessageW(g_lv, s == 0 ? LVM_INSERTITEMW : LVM_SETITEMW, 0, (LPARAM)&it);
        }
    }
    ShowWindow(h, 5);
    UpdateWindow(h);

    int n = 0;
    while (GetMessageW(&msg, 0, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); n++; }
    printf("sample ok: %d messages, %d rows\n", n, 5);
    return 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
