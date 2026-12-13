/* e15: the image-list half of the icon path 7zFM's panels and toolbar use.
 *
 * SysListView32 must store and return one image list per LVSIL_* slot - LVM_SETIMAGELIST answers
 * the previous handle and LVM_GETIMAGELIST the current one - and a row inserted with
 * I_IMAGECALLBACK must make the control ask its program for the image through LVN_GETDISPINFOW
 * with LVIF_IMAGE set, because a file panel does not know a row's icon until the row is painted.
 *
 * BitBlt's ternary ROPs are NOT covered here: this layer's BitBlt ignores the ROP for most
 * operations, so an assertion about SRCAND/SRCPAINT would fail.  That gap is recorded in
 * NIGHTQUEUE.md rather than papered over.
 */
#include "win32mini.h"


#define LVM_SETIMAGELIST (0x1000 + 3)
#define LVM_GETIMAGELIST (0x1000 + 2)
#define LVM_INSERTITEMW (0x1000 + 77)
#define LVM_INSERTCOLUMNW (0x1000 + 97)
#define LVIF_IMAGE 0x2
#define LVSIL_NORMAL 0
#define LVSIL_SMALL 1
#define LVSIL_STATE 2
#define LVCF_WIDTH 0x2

static HWND g_main, g_list;
static int g_asked, g_answered;

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_NOTIFY: {
        /* NMLVDISPINFOW: the NMHDR first (code at 16), then the LVITEM at 24 - so iImage is at 60 */
        u8 *b = (u8 *)lp;
        if (b && *(u32 *)(b + 16) == LVN_GETDISPINFOW) {
            g_asked++;
            if (*(u32 *)(b + 24) & LVIF_IMAGE) { *(int *)(b + 60) = 7; g_answered++; }
        }
        return 0;
    }
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

int main(void) {
    WNDCLASSEXW wc; MSG msg; int bad = 0;
    static const wchar16 CLASS[] = {'D','a','i','s','y','E','1','5',0};
    static const wchar16 LV[] = {'S','y','s','L','i','s','t','V','i','e','w','3','2',0};
    static const wchar16 HDR[] = {'n','a','m','e',0};
    static const wchar16 CELL[] = {'r','o','w',0};
    for (unsigned i = 0; i < sizeof wc; i++) ((u8 *)&wc)[i] = 0;
    wc.cbSize = sizeof wc; wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = CreateSolidBrush(0xffffff); wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("e15 FAIL RegisterClass\n"); return 1; }
    g_main = CreateWindowExW(0, CLASS, CLASS, WS_OVERLAPPEDWINDOW, 40, 40, 260, 160, 0, 0, 0, 0);
    if (!g_main) { printf("e15 FAIL CreateWindow\n"); return 1; }
    ShowWindow(g_main, 5); UpdateWindow(g_main);

    /* ---- 2. the list view's image lists ---- */
    g_list = CreateWindowExW(0, LV, LV, WS_CHILD | LVS_REPORT, 0, 0, 240, 100, g_main, 0, 0, 0);
    if (!g_list) { printf("e15 FAIL CreateWindow list\n"); return 1; }
    void *fake_small = (void *)0x1234, *fake_state = (void *)0x5678;
    void *prev = (void *)SendMessageW(g_list, LVM_SETIMAGELIST, LVSIL_SMALL, (i64)fake_small);
    void *got = (void *)SendMessageW(g_list, LVM_GETIMAGELIST, LVSIL_SMALL, 0);
    printf("e15 imagelist prev %p get %p\n", prev, got);
    if (got != fake_small) { printf("e15 FAIL LVM_GETIMAGELIST did not return what was set\n"); bad = 1; }
    if ((void *)SendMessageW(g_list, LVM_GETIMAGELIST, LVSIL_NORMAL, 0) != 0) { printf("e15 FAIL the normal slot answered the small list\n"); bad = 1; }
    SendMessageW(g_list, LVM_SETIMAGELIST, LVSIL_STATE, (i64)fake_state);
    if ((void *)SendMessageW(g_list, LVM_GETIMAGELIST, LVSIL_STATE, 0) != fake_state) { printf("e15 FAIL the state slot\n"); bad = 1; }

    LVCOLUMNW col; for (unsigned i = 0; i < sizeof col; i++) ((u8 *)&col)[i] = 0;
    col.mask = LVCF_WIDTH | 4; col.cx = 120; col.pszText = (wchar16 *)HDR;
    SendMessageW(g_list, LVM_INSERTCOLUMNW, 0, (i64)&col);
    LVITEMW it; for (unsigned i = 0; i < sizeof it; i++) ((u8 *)&it)[i] = 0;
    it.mask = LVIF_TEXT | LVIF_IMAGE; it.iItem = 0; it.pszText = (wchar16 *)CELL;
    it.iImage = -1;                                  /* I_IMAGECALLBACK */
    SendMessageW(g_list, LVM_INSERTITEMW, 0, (i64)&it);
    InvalidateRect(g_list, 0, 1);
    UpdateWindow(g_list);
    printf("e15 callback asked %d answered %d\n", g_asked, g_answered);
    if (!g_asked || !g_answered) { printf("e15 FAIL LVN_GETDISPINFOW was not asked for the image\n"); bad = 1; }

    DestroyWindow(g_main);
    while (GetMessageW(&msg, 0, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    if (bad) return 1;
    printf("e15 ok\n");
    return 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
