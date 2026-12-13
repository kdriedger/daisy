/* e7: a SysListView32 whose cells carry LPSTR_TEXTCALLBACK. The text lives in this program, so
 * the list has to ask for it with LVN_GETDISPINFOW - and what it answers has to reach the frame.
 * Headless: DAISY_SHOT writes the client area to a PNG the test checks for text pixels.
 */
#include "win32mini.h"

static int g_disp;
static const wchar16 CLASS[] = {'D','a','i','s','y','E','7',0};
static const wchar16 TITLE[] = {'d','a','i','s','y',' ','e','7',0};
static const wchar16 LVCLASS[] = {'S','y','s','L','i','s','t','V','i','e','w','3','2',0};
static const wchar16 COL0[] = {'N','a','m','e',0}, COL1[] = {'S','i','z','e',0};
static const wchar16 N0[] = {'a','l','p','h','a',0}, N1[] = {'b','e','t','a',0};
/* a stored subitem: LVM_SETITEMW is the wide message (LVM_FIRST + 76); the ANSI one at +6 reads
 * pszText as char*, so a LVITEMW handed to it stores only the first character. */
#define LVM_SETITEMW_W (LVM_FIRST + 76)
static const wchar16 SUB1[] = {'b','e','t','a','-','l','o','n','g',0};
static HWND g_lv;

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_NOTIFY: {
        u8 *b = (u8 *)lp;
        if (*(u32 *)(b + 16) == LVN_GETDISPINFOW) {       /* NMLVDISPINFOW: hdr, then LVITEM at 24 */
            int it = *(int *)(b + 28), sub = *(int *)(b + 32);
            wchar16 *dst = *(wchar16 **)(b + 48);
            int cap = *(int *)(b + 56);
            const wchar16 *s = it == 0 ? N0 : it == 1 ? N1 : 0;
            int k = 0;
            if (s && sub == 0 && dst && cap > 1) for (; s[k] && k < cap - 1; k++) dst[k] = s[k];
            if (dst && cap > 0) dst[k] = 0;
            g_disp++;
        }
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
    if (!RegisterClassExW(&wc)) { printf("e7 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, TITLE, WS_OVERLAPPEDWINDOW, 60, 60, 240, 160, 0, 0, 0, 0);
    if (!h) { printf("e7 FAIL CreateWindow\n"); return 1; }
    g_lv = CreateWindowExW(0, LVCLASS, 0, WS_CHILD | WS_VISIBLE | LVS_REPORT, 0, 0, 240, 120, h, (HMENU)100, 0, 0);
    if (!g_lv) { printf("e7 FAIL CreateWindow list view\n"); return 1; }
    LVCOLUMNW c;
    memset(&c, 0, sizeof c);
    c.mask = LVCF_WIDTH | LVCF_TEXT;
    c.cx = 120; c.pszText = (wchar16 *)COL0;
    SendMessageW(g_lv, LVM_INSERTCOLUMNW, 0, (LPARAM)&c);
    c.cx = 60; c.pszText = (wchar16 *)COL1;
    SendMessageW(g_lv, LVM_INSERTCOLUMNW, 1, (LPARAM)&c);
    SendMessageW(g_lv, LVM_SETITEMCOUNT, 2, 0);           /* a hint: it must not count as two items */
    for (int k = 0; k < 2; k++) {
        LVITEMW it;
        memset(&it, 0, sizeof it);
        it.mask = LVIF_TEXT | LVIF_PARAM;
        it.iItem = k;
        it.pszText = (wchar16 *)-1;                       /* LPSTR_TEXTCALLBACK */
        it.lParam = k;
        SendMessageW(g_lv, LVM_INSERTITEMW, k, (LPARAM)&it);
    }
    LVITEMW si;
    memset(&si, 0, sizeof si);
    si.mask = LVIF_TEXT;
    si.iItem = 0;
    si.iSubItem = 1;
    si.pszText = (wchar16 *)SUB1;
    SendMessageW(g_lv, LVM_SETITEMW_W, 0, (LPARAM)&si);
    ShowWindow(h, 5);
    UpdateWindow(h);
    InvalidateRect(g_lv, 0, 1);
    UpdateWindow(g_lv);                                   /* paints now, so the dispinfo count is settled */
    int n = (int)SendMessageW(g_lv, LVM_GETITEMCOUNT, 0, 0);
    printf("e7 items %d dispinfo %d\n", n, g_disp);
    if (n != 2) { printf("e7 FAIL item count\n"); return 1; }
    if (g_disp < 2) { printf("e7 FAIL the list never asked for callback text\n"); return 1; }
    while (GetMessageW(&msg, 0, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    printf("e7 ok\n");
    return 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
