/* e7: a SysListView32 whose cells carry LPSTR_TEXTCALLBACK. The text lives in this program, so
 * the list has to ask for it with LVN_GETDISPINFOW - and what it answers has to reach the frame.
 * Headless: DAISY_SHOT writes the client area to a PNG the test checks for text pixels.
 *
 * It also grades the teardown: DestroyWindow notifies the parent first (its WM_DESTROY handler may
 * still talk to its children - that is what 7zFM's CPanel::OnDestroy does when it saves the list
 * view's column layout), and WM_NCDESTROY reaches every window, child before parent.
 */
#include "win32mini.h"

static int g_disp;
static const wchar16 CLASS[] = {'D','a','i','s','y','E','7',0};
static const wchar16 KIDCLASS[] = {'D','a','i','s','y','E','7','K','i','d',0};
static const wchar16 TITLE[] = {'d','a','i','s','y',' ','e','7',0};
static const wchar16 LVCLASS[] = {'S','y','s','L','i','s','t','V','i','e','w','3','2',0};
static const wchar16 COL0[] = {'N','a','m','e',0}, COL1[] = {'S','i','z','e',0};
static const wchar16 N0[] = {'a','l','p','h','a',0}, N1[] = {'b','e','t','a',0};
/* a stored subitem: LVM_SETITEMW is the wide message (LVM_FIRST + 76); the ANSI one at +6 reads
 * pszText as char*, so a LVITEMW handed to it stores only the first character. */
#define LVM_SETITEMW_W (LVM_FIRST + 76)
#define LVM_SETIMAGELIST (LVM_FIRST + 3)
#define LVM_GETIMAGELIST (LVM_FIRST + 2)
#define LVSIL_SMALL 1
#define LVIF_IMAGE 0x2
/* the image list comes from the runtime by address: this fixture carries no comctl32.dll, so an
 * import of ImageList_* would bind to nothing. LVM_SETIMAGELIST/GETIMAGELIST are the program-visible
 * half and are tested through the list view itself. */
typedef void *(__stdcall *pfn_ilc)(int, int, u32, int, int);
typedef int (__stdcall *pfn_ila)(void *, HBITMAP, HBITMAP);
typedef int (__stdcall *pfn_ild)(void *, int, HDC, int, int, u32);
DECL(kernel32, void *, GetModuleHandleW, const wchar16 *);
DECL(kernel32, void *, GetProcAddress, void *, const char *);
DECL(gdi32, HBITMAP, CreateBitmap, int, int, u32, u32, const void *);
DECL(gdi32, HDC, CreateCompatibleDC, HDC);
DECL(gdi32, HBITMAP, CreateCompatibleBitmap, HDC, int, int);
DECL(gdi32, void *, SelectObject, HDC, void *);
DECL(gdi32, u32, SetPixel, HDC, int, int, u32);
DECL(gdi32, u32, GetPixel, HDC, int, int);
DECL(gdi32, int, DeleteDC, HDC);
static const wchar16 SUB1[] = {'b','e','t','a','-','l','o','n','g',0};
static HWND g_lv, g_kid;
/* the teardown ledger: a sequence number per WM_NCDESTROY, so the order is checkable, not just
 * the fact that it happened */
static int g_seq, g_kid_nc, g_parent_nc, g_kid_seq, g_parent_seq, g_kid_destroy;
static int g_lv_alive_in_destroy, g_col_ret, g_col_w, g_col_ord;

static LRESULT __stdcall kidproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_DESTROY: g_kid_destroy++; return 0;
    case 0x0082: g_kid_nc++; g_kid_seq = ++g_seq; return 0;      /* WM_NCDESTROY */
    }
    return DefWindowProcW(h, m, wp, lp);
}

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
    case WM_DESTROY: {
        /* the parent's own WM_DESTROY: on Windows the children are still there, so a
         * SendMessage to one must reach it. LVCF_WIDTH | LVCF_ORDER is what 7zFM asks for. */
        LVCOLUMNW c;
        memset(&c, 0, sizeof c);
        c.mask = LVCF_WIDTH | LVCF_ORDER;
        c.cx = -1; c.iOrder = -1;
        LRESULT r = SendMessageW(g_lv, LVM_GETCOLUMNW, 0, (LPARAM)&c);
        g_col_ret = (int)r; g_col_w = c.cx; g_col_ord = c.iOrder;
        g_lv_alive_in_destroy = (int)(SendMessageW(g_lv, LVM_GETITEMCOUNT, 0, 0) >= 0 && r == 1);
        PostQuitMessage(0);
        return 0;
    }
    case 0x0082: g_parent_nc++; g_parent_seq = ++g_seq; return 0;   /* WM_NCDESTROY */
    }
    return DefWindowProcW(h, m, wp, lp);
}

int main(void) {
    WNDCLASSEXW wc; MSG msg;
    int bad = 0;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = CreateSolidBrush(0xffffff);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("e7 FAIL RegisterClass\n"); return 1; }
    wc.lpfnWndProc = (void *)kidproc;
    wc.lpszClassName = KIDCLASS;
    if (!RegisterClassExW(&wc)) { printf("e7 FAIL RegisterClass kid\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, TITLE, WS_OVERLAPPEDWINDOW, 60, 60, 240, 160, 0, 0, 0, 0);
    if (!h) { printf("e7 FAIL CreateWindow\n"); return 1; }
    g_lv = CreateWindowExW(0, LVCLASS, 0, WS_CHILD | WS_VISIBLE | LVS_REPORT, 0, 0, 240, 120, h, (HMENU)100, 0, 0);
    if (!g_lv) { printf("e7 FAIL CreateWindow list view\n"); return 1; }
    /* not WS_VISIBLE: it is composited nowhere, but it is still a child the parent destroys */
    g_kid = CreateWindowExW(0, KIDCLASS, 0, WS_CHILD, 0, 0, 10, 10, h, (HMENU)101, 0, 0);
    if (!g_kid) { printf("e7 FAIL CreateWindow kid\n"); return 1; }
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
    /* an image list with two 16x16 cells: cell 0 solid red, cell 1 solid green. A 32bpp
     * CreateBitmap source is BGRA, rows top-down, so red is bytes 00 00 ff 00. */
    /* CreateBitmap reads a row at the bitmap's own stride (((32 * 32 + 15) / 16) * 2 = 128 bytes),
     * so the source must be laid out 128 bytes per row - a 64-byte row made row y read the next
     * half-row and both cells came back green. */
    static u8 img[16][128];
    for (int y = 0; y < 16; y++) for (int x = 0; x < 32; x++) {
        u8 *q = &img[y][x * 4]; int k = x / 16;
        q[0] = 0; q[1] = k ? 255 : 0; q[2] = k ? 0 : 255;
    }
    HBITMAP bm = CreateBitmap(32, 16, 1, 32, img);
    static const wchar16 C32[] = {'c','o','m','c','t','l','3','2','.','d','l','l',0};
    void *cm = GetModuleHandleW(C32);
    pfn_ilc ilc = cm ? (pfn_ilc)GetProcAddress(cm, "ImageList_Create") : 0;
    pfn_ila ila = cm ? (pfn_ila)GetProcAddress(cm, "ImageList_Add") : 0;
    void *il = bm && ilc ? ilc(16, 16, 0, 2, 2) : 0;
    if (!il || !ila) { printf("e7 FAIL no image list functions: cm %p ilc %p ila %p il %p\n", cm, ilc, ila, il); return 1; }
    if (ila(il, bm, 0) != 0) { printf("e7 FAIL the image list never took its bitmap: bm %p add %d\n", bm, ila(il, bm, 0)); return 1; }
    /* ImageList_Draw is what a program that hands the list to no control calls itself: draw both
     * cells into a memory DC and read them back with GetPixel, the way the program sees them. The
     * DC starts solid blue so a skipped pixel shows as the background, not as black. */
    pfn_ild ild = cm ? (pfn_ild)GetProcAddress(cm, "ImageList_Draw") : 0;
    HDC mdc = CreateCompatibleDC(0);
    HBITMAP mbm = CreateCompatibleBitmap(mdc, 64, 16);
    if (!ild || !mdc || !mbm) { printf("e7 FAIL no ImageList_Draw: ild %p mdc %p mbm %p\n", ild, mdc, mbm); return 1; }
    SelectObject(mdc, mbm);
    for (int y = 0; y < 16; y++) for (int x = 0; x < 64; x++) SetPixel(mdc, x, y, 0x0000ff);
    int d0 = ild(il, 0, mdc, 0, 0, 0), d1 = ild(il, 1, mdc, 32, 0, 0), d9 = ild(il, 9, mdc, 48, 0, 0);
    u32 p0 = GetPixel(mdc, 8, 8), p1 = GetPixel(mdc, 40, 8), p9 = GetPixel(mdc, 56, 8);
    printf("e7 ild %d %d %d px %06x %06x %06x\n", d0, d1, d9, p0, p1, p9);
    if (!d0 || !d1) { printf("e7 FAIL ImageList_Draw refused a live cell\n"); return 1; }
    if (d9) { printf("e7 FAIL ImageList_Draw drew a cell that does not exist\n"); return 1; }
    if (p0 != 0x0000ff) { printf("e7 FAIL cell 0 is not red in the DC: %06x\n", p0); return 1; }
    if (p1 != 0x00ff00) { printf("e7 FAIL cell 1 is not green in the DC: %06x\n", p1); return 1; }
    if (p9 != 0x0000ff) { printf("e7 FAIL a missing cell touched the DC: %06x\n", p9); return 1; }
    void *old_il = (void *)SendMessageW(g_lv, LVM_SETIMAGELIST, LVSIL_SMALL, (LPARAM)il);
    if (old_il) { printf("e7 FAIL LVM_SETIMAGELIST returned %p, wanted 0\n", old_il); return 1; }
    if ((void *)SendMessageW(g_lv, LVM_GETIMAGELIST, LVSIL_SMALL, 0) != il) { printf("e7 FAIL LVM_GETIMAGELIST does not return what was set\n"); return 1; }
    LVITEMW ii;
    memset(&ii, 0, sizeof ii);
    ii.mask = LVIF_IMAGE;
    ii.iItem = 0;
    ii.iImage = 1;                                       /* the green cell */
    SendMessageW(g_lv, LVM_SETITEMW_W, 0, (LPARAM)&ii);
    ShowWindow(h, 5);
    UpdateWindow(h);
    HWND hdr = (HWND)SendMessageW(g_lv, 0x101f, 0, 0);    /* LVM_GETHEADER */
    if (!hdr) { printf("e7 FAIL LVM_GETHEADER returned null\n"); return 1; }
    if (SendMessageW(hdr, 0x1200, 0, 0) != 2) { printf("e7 FAIL HDM_GETITEMCOUNT != 2\n"); return 1; }
    {
        struct { u32 mask; int cxy; wchar16 *pszText; void *hbm; int cchTextMax; int fmt; LPARAM lParam; int iImage; int iOrder; u32 type; void *pvFilter; u32 state; } hi;
        memset(&hi, 0, sizeof hi);
        hi.mask = 4; hi.fmt = 0x0400;                     /* HDI_FORMAT | HDF_SORTUP */
        if (!SendMessageW(hdr, 0x120c, 0, (LPARAM)&hi)) { printf("e7 FAIL HDM_SETITEMW col 0\n"); return 1; }
        hi.fmt = 0;
        if (!SendMessageW(hdr, 0x120b, 0, (LPARAM)&hi) || !(hi.fmt & 0x0400)) { printf("e7 FAIL HDM_GETITEMW HDF_SORTUP\n"); return 1; }
        hi.mask = 4; hi.fmt = 0x0200;                     /* HDI_FORMAT | HDF_SORTDOWN */
        if (!SendMessageW(hdr, 0x120c, 1, (LPARAM)&hi)) { printf("e7 FAIL HDM_SETITEMW col 1\n"); return 1; }
        hi.fmt = 0;
        if (!SendMessageW(hdr, 0x120b, 1, (LPARAM)&hi) || !(hi.fmt & 0x0200)) { printf("e7 FAIL HDM_GETITEMW HDF_SORTDOWN\n"); return 1; }
    }
    SendMessageW(g_lv, 0x0201, 1, (8 << 16) | 120); /* WM_LBUTTONDOWN on col 0 divider */
    SendMessageW(g_lv, 0x0200, 1, (8 << 16) | 160); /* WM_MOUSEMOVE -> 160 */
    SendMessageW(g_lv, 0x0202, 0, (8 << 16) | 160); /* WM_LBUTTONUP */
    if (SendMessageW(g_lv, 0x101d, 0, 0) != 160) { printf("e7 FAIL col drag resize\n"); return 1; }
    SendMessageW(g_lv, 0x0201, 1, (8 << 16) | 160); /* drag back to 120 */
    SendMessageW(g_lv, 0x0200, 1, (8 << 16) | 120);
    SendMessageW(g_lv, 0x0202, 0, (8 << 16) | 120);
    if (SendMessageW(g_lv, 0x101d, 0, 0) != 120) { printf("e7 FAIL col drag restore\n"); return 1; }
    InvalidateRect(g_lv, 0, 1);
    UpdateWindow(g_lv);                                   /* paints now, so the dispinfo count is settled */
    int n = (int)SendMessageW(g_lv, LVM_GETITEMCOUNT, 0, 0);
    printf("e7 items %d dispinfo %d\n", n, g_disp);
    if (n != 2) { printf("e7 FAIL item count\n"); return 1; }
    if (g_disp < 2) { printf("e7 FAIL the list never asked for callback text\n"); return 1; }
    while (GetMessageW(&msg, 0, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    /* the teardown, after DestroyWindow returned: what the parent saw from inside its own
     * WM_DESTROY, and who got WM_NCDESTROY in which order */
    printf("e7 destroy col %d width %d order %d alive %d kid_nc %d parent_nc %d kid_first %d kid_destroy %d\n",
           g_col_ret, g_col_w, g_col_ord, g_lv_alive_in_destroy, g_kid_nc, g_parent_nc,
           (g_kid_seq && g_parent_seq && g_kid_seq < g_parent_seq), g_kid_destroy);
    if (g_col_ret != 1) { printf("e7 FAIL the list view was already gone in the parent's WM_DESTROY\n"); bad = 1; }
    if (g_col_w != 120) { printf("e7 FAIL LVCF_WIDTH read back %d, wanted 120\n", g_col_w); bad = 1; }
    if (g_col_ord != 0) { printf("e7 FAIL LVCF_ORDER read back %d, wanted 0\n", g_col_ord); bad = 1; }
    if (g_kid_nc != 1 || g_parent_nc != 1) { printf("e7 FAIL WM_NCDESTROY kid %d parent %d, wanted 1 each\n", g_kid_nc, g_parent_nc); bad = 1; }
    if (!(g_kid_seq && g_parent_seq && g_kid_seq < g_parent_seq)) { printf("e7 FAIL WM_NCDESTROY reached the parent before the child\n"); bad = 1; }
    if (bad) return 1;
    printf("e7 ok\n");
    return 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
