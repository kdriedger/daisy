/* e16: the list view as a file panel - sorting, header clicks, and the two "open" gestures.
 *
 * A SysListView32 in report mode holding three rows whose text is a callback into this program
 * (LPSTR_TEXTCALLBACK), each row's lParam an index into names[]:
 *   - a click on the column header must reach the parent as LVN_COLUMNCLICK (iItem -1, iSubItem the
 *     clicked column), and LVM_SORTITEMS must reorder the rows through the program's comparator;
 *   - the comparator gets the items' lParam, and while it runs the list must still be in its
 *     original order - the comparator reads each item's text back with LVM_GETITEMTEXTW and checks
 *     it against names[lParam], which only holds if the sort permutes at the end, not in place;
 *   - the focused item is an identity: it follows its item to the new row;
 *   - a second click sorts the other way;
 *   - a double click must arrive as WM_LBUTTONDBLCLK (the class sets CS_DBLCLKS) and reach the
 *     parent as NM_DBLCLK, and VK_RETURN as LVN_KEYDOWN + NM_RETURN: those are the messages 7-Zip's
 *     panel opens a folder or an archive with.
 *
 * Headless with scripted input, e.g.
 *   DAISY_EVENTS="300:move:100,48 320:down:1 340:up:1 400:move:100,48 420:down:1 440:up:1 \
 *                500:move:100,70 520:down:1 540:up:1 560:down:1 580:up:1 \
 *                700:keydown:0x0d 720:keyup:0x0d 800:close"
 */
#include "win32mini.h"

#define LVN_FIRST ((u32)(0 - 100))
#define LVN_COLUMNCLICK (LVN_FIRST - 8)      /* -108 */
#define LVN_KEYDOWN     (LVN_FIRST - 55)     /* -155 */
#define NM_RETURN       (0 - 4)
#define NM_DBLCLK       (0 - 3)
#define LVM_GETITEMTEXTW (LVM_FIRST + 115)
#define LVM_SORTITEMS    (LVM_FIRST + 48)
#define LVM_SETITEMSTATE (LVM_FIRST + 43)
#define LVM_GETNEXTITEM  (LVM_FIRST + 12)
#define LVNI_FOCUSED 0x1
#define LVIS_FOCUSED 0x1

static const wchar16 CLASS[] = {'D','a','i','s','y','E','1','6',0};
static const wchar16 TITLE[] = {'d','a','i','s','y',' ','e','1','6',0};
static const wchar16 LVCLASS[] = {'S','y','s','L','i','s','t','V','i','e','w','3','2',0};
static const wchar16 COL0[] = {'N','a','m','e',0};
static const wchar16 COL1[] = {'S','i','z','e',0};
/* unsorted on purpose: zeta, alpha, mid */
static const wchar16 *names[3];
static const wchar16 N0[] = {'z','e','t','a',0}, N1[] = {'a','l','p','h','a',0}, N2[] = {'m','i','d',0};

static HWND g_lv;
/* the ledger the assertions read after the loop */
static int g_cc, g_cc_item, g_cc_col, g_key, g_ret, g_dbl;
static int g_dir, g_cmp_calls, g_cmp_mismatch, g_cmp_lp_bad, g_check_inv = 1;
static int g_row0[2];            /* row 0's lParam after the first and the second sort */
static int g_focus[2];           /* the focused row after each sort */
static int g_disp_bad;

static int __stdcall cmp(const i64 a, const i64 b, const i64 param) {
    g_cmp_calls++;
    /* While the FIRST sort runs the list is still in insertion order, so row a must still hold
     * item a - the comparator reads its text back and checks it. A sort that permuted in place
     * would hand the comparator a half-sorted list and fail here. (After a sort the rows are
     * permuted with their items, so the invariant is only meaningful before the first one.) */
    if (g_check_inv) {
        wchar16 buf[64];
        LVITEMW q;
        memset(&q, 0, sizeof q);
        q.iSubItem = 0;
        q.pszText = buf;
        q.cchTextMax = 64;
        SendMessageW(g_lv, LVM_GETITEMTEXTW, (WPARAM)a, (LPARAM)&q);
        const wchar16 *want = names[a];
        int k = 0;
        for (; want[k] && buf[k] == want[k]; k++) ;
        if (want[k] || buf[k]) g_cmp_mismatch++;
    }
    if (a < 0 || a > 2 || b < 0 || b > 2) g_cmp_lp_bad++;
    /* ascending: alpha < mid < zeta */
    const wchar16 *x = names[a], *y = names[b];
    int r = 0, k;
    for (k = 0; x[k] && x[k] == y[k]; k++) ;
    if (x[k] < y[k]) r = -1; else if (x[k] > y[k]) r = 1;
    return param ? -r : r;                       /* param 1 sorts the other way */
}

static int row_lparam(int row) {
    /* read the row's text and look it up: the text is names[lParam] */
    wchar16 buf[64];
    LVITEMW q;
    memset(&q, 0, sizeof q);
    q.iSubItem = 0;
    q.pszText = buf;
    q.cchTextMax = 64;
    SendMessageW(g_lv, LVM_GETITEMTEXTW, (WPARAM)row, (LPARAM)&q);
    for (int i = 0; i < 3; i++) {
        int k = 0;
        for (; names[i][k] && buf[k] == names[i][k]; k++) ;
        if (!names[i][k] && !buf[k]) return i;
    }
    return -1;
}

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_NOTIFY: {
        u8 *b = (u8 *)lp;
        int code = *(int *)(b + 16);
        if (code == LVN_GETDISPINFOW) {
            int it = *(int *)(b + 28), sub = *(int *)(b + 32);
            i64 param = *(i64 *)(b + 64);
            wchar16 *dst = *(wchar16 **)(b + 48);
            int cap = *(int *)(b + 56);
            if (param < 0 || param > 2) { g_disp_bad++; return 0; }
            const wchar16 *s = names[param];
            if (sub != 0 || !dst || cap < 2) return 0;
            int k = 0;
            for (; s[k] && k < cap - 1; k++) dst[k] = s[k];
            dst[k] = 0;
        } else if (code == LVN_COLUMNCLICK) {
            g_cc++;
            g_cc_item = *(int *)(b + 24);
            g_cc_col = *(int *)(b + 28);
            /* the program's answer to a header click: sort by that column, toggling direction.
             * The message form is (WPARAM)lParamSort, (LPARAM)pfnCompare - the C macro
             * ListView_SortItems swaps them for you, SendMessage does not. */
            SendMessageW(g_lv, LVM_SORTITEMS, (WPARAM)g_dir, (LPARAM)(void *)cmp);
            g_check_inv = 0;
            if (g_cc <= 2) {
                g_row0[g_cc - 1] = row_lparam(0);
                g_focus[g_cc - 1] = (int)SendMessageW(g_lv, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_FOCUSED);
            }
            g_dir ^= 1;
        } else if (code == LVN_KEYDOWN) {
            g_key = *(u16 *)(b + 24);
        } else if (code == (u32)NM_RETURN) {
            g_ret++;
        } else if (code == (u32)NM_DBLCLK) {
            g_dbl++;
        }
        return 0;
    }
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

int main(void) {
    WNDCLASSEXW wc;
    MSG msg;
    int bad = 0;
    names[0] = N0; names[1] = N1; names[2] = N2;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = CreateSolidBrush(0xffffff);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("e16 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, TITLE, WS_OVERLAPPEDWINDOW, 40, 40, 240, 160, 0, 0, 0, 0);
    if (!h) { printf("e16 FAIL CreateWindow\n"); return 1; }
    g_lv = CreateWindowExW(0, LVCLASS, 0, WS_CHILD | WS_VISIBLE | LVS_REPORT, 0, 0, 240, 120, h, (HMENU)100, 0, 0);
    if (!g_lv) { printf("e16 FAIL CreateWindow list view\n"); return 1; }
    LVCOLUMNW c;
    memset(&c, 0, sizeof c);
    c.mask = LVCF_WIDTH | LVCF_TEXT;
    c.cx = 120; c.pszText = (wchar16 *)COL0;
    SendMessageW(g_lv, LVM_INSERTCOLUMNW, 0, (LPARAM)&c);
    c.cx = 60; c.pszText = (wchar16 *)COL1;
    SendMessageW(g_lv, LVM_INSERTCOLUMNW, 1, (LPARAM)&c);
    for (int k = 0; k < 3; k++) {
        LVITEMW it;
        memset(&it, 0, sizeof it);
        it.mask = LVIF_TEXT | LVIF_PARAM;
        it.iItem = k;
        it.pszText = (wchar16 *)-1;                  /* LPSTR_TEXTCALLBACK */
        it.lParam = k;
        SendMessageW(g_lv, LVM_INSERTITEMW, k, (LPARAM)&it);
    }
    /* the focus starts on row 0 (zeta): after the sort it must be on zeta's new row */
    LVITEMW st;
    memset(&st, 0, sizeof st);
    st.stateMask = LVIS_FOCUSED;
    st.state = LVIS_FOCUSED;
    SendMessageW(g_lv, LVM_SETITEMSTATE, 0, (LPARAM)&st);
    ShowWindow(h, 5);
    UpdateWindow(h);
    while (GetMessageW(&msg, 0, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    printf("e16 cc %d item %d col %d key %d ret %d dbl %d cmp %d mismatch %d lpbad %d row0 %d %d focus %d %d dispbad %d\n",
           g_cc, g_cc_item, g_cc_col, g_key, g_ret, g_dbl, g_cmp_calls, g_cmp_mismatch, g_cmp_lp_bad,
           g_row0[0], g_row0[1], g_focus[0], g_focus[1], g_disp_bad);
    if (g_cc != 2) { printf("e16 FAIL %d header clicks reached the parent, wanted 2\n", g_cc); bad = 1; }
    if (g_cc_item != -1) { printf("e16 FAIL LVN_COLUMNCLICK iItem %d, wanted -1\n", g_cc_item); bad = 1; }
    if (g_cc_col != 0) { printf("e16 FAIL LVN_COLUMNCLICK iSubItem %d, wanted 0 (the Name column)\n", g_cc_col); bad = 1; }
    if (g_cmp_calls < 2) { printf("e16 FAIL the comparator ran %d times\n", g_cmp_calls); bad = 1; }
    if (g_cmp_lp_bad) { printf("e16 FAIL the comparator got %d lParam values that are not item lParams\n", g_cmp_lp_bad); bad = 1; }
    if (g_cmp_mismatch) { printf("e16 FAIL during the sort row N held something other than item N %d times\n", g_cmp_mismatch); bad = 1; }
    if (g_row0[0] != 1) { printf("e16 FAIL after the first sort row 0 is item %d, wanted 1 (alpha)\n", g_row0[0]); bad = 1; }
    if (g_row0[1] != 0) { printf("e16 FAIL after the second sort row 0 is item %d, wanted 0 (zeta)\n", g_row0[1]); bad = 1; }
    if (g_focus[0] != 2) { printf("e16 FAIL the focus did not follow zeta to row 2, it is on row %d\n", g_focus[0]); bad = 1; }
    if (g_disp_bad) { printf("e16 FAIL the text callback was asked for %d rows with no lParam\n", g_disp_bad); bad = 1; }
    if (g_dbl != 1) { printf("e16 FAIL %d NM_DBLCLK, wanted 1 (a double click is WM_LBUTTONDBLCLK)\n", g_dbl); bad = 1; }
    if (g_key != 0x0d) { printf("e16 FAIL LVN_KEYDOWN wVKey %d, wanted 0x0d\n", g_key); bad = 1; }
    if (g_ret != 1) { printf("e16 FAIL %d NM_RETURN, wanted 1\n", g_ret); bad = 1; }
    if (bad) return 1;
    printf("e16 ok\n");
    return 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
