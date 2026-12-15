/* e10: window properties, and DrawEdge's border.  A property is per-window and per-name: the same
 * name on another window is a different value, a repeated SetPropW replaces instead of adding, and
 * RemovePropW hands the value back.  7zFM and comctl32 hang state off windows this way (7zFM reads
 * back props comctl32 sets), so a table that is not per-window is a wrong answer, not a missing one.
 * Then DrawEdge draws a 1px theme border (raised and sunken look the same: Omarchy chrome is flat).
 */
#include "win32mini.h"

DECL(user32, void *, GetPropW, HWND, const wchar16 *);
DECL(user32, int, SetPropW, HWND, const wchar16 *, void *);
DECL(user32, void *, RemovePropW, HWND, const wchar16 *);
DECL(user32, int, DrawEdge, HDC, const RECT *, u32, u32);
DECL(user32, void *, CreatePopupMenu, void);
DECL(user32, int, InsertMenuItemW, void *, u32, int, const void *);
DECL(user32, int, GetMenuItemInfoW, void *, u32, int, void *);
DECL(user32, int, SetMenuItemInfoW, void *, u32, int, const void *);
DECL(user32, int, EnableMenuItem, void *, u32, u32);
DECL(user32, int, CheckMenuItem, void *, u32, u32);
DECL(user32, int, GetMenuItemCount, void *);
DECL(user32, u32, GetMenuItemID, void *, int);

/* MENUITEMINFOW, x64: the two UINT pairs, then the pointer/LONG_PTR fields */
struct mii { u32 cbSize, fMask; u32 fType, fState; u32 wID, pad0; void *hSubMenu, *hbmpChecked, *hbmpUnchecked;
             u64 dwItemData; wchar16 *dwTypeData; u32 cch, pad1; void *hbmpItem; };
#define MIIM_STATE 0x1
#define MIIM_ID 0x2
#define MIIM_SUBMENU 0x4
#define MIIM_TYPE 0x10
#define MIIM_DATA 0x20
#define MIIM_STRING 0x40
#define MIIM_FTYPE 0x100
#define MF_BYPOSITION 0x400
#define MF_GRAYED 0x1
#define MF_CHECKED 0x8

#define BDR_RAISEDOUTER 0x0001
#define BDR_SUNKENOUTER 0x0002
#define BDR_RAISEDINNER 0x0004
#define BDR_SUNKENINNER 0x0008
#define EDGE_RAISED (BDR_RAISEDOUTER | BDR_RAISEDINNER)
#define EDGE_SUNKEN (BDR_SUNKENOUTER | BDR_SUNKENINNER)
#define BF_LEFT 0x1
#define BF_TOP 0x2
#define BF_RIGHT 0x4
#define BF_BOTTOM 0x8
#define BF_RECT (BF_LEFT | BF_TOP | BF_RIGHT | BF_BOTTOM)
#define BF_MIDDLE 0x800
#define BF_ADJUST 0x2000

static const wchar16 CLASS[] = {'D','a','i','s','y','E','1','0',0};
static const wchar16 PNAME[] = {'d','a','i','s','y',' ','p',0};     /* matched case-insensitively */
static const wchar16 PNAME_U[] = {'D','A','I','S','Y',' ','P',0};
static const wchar16 OTHER[] = {'o','t','h','e','r',0};
static HWND g_child;
static int g_bad, g_making;

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_CREATE:
        /* one child only: g_child is not set until CreateWindowExW returns, so the guard has to be
         * a flag raised before the call or the child's own WM_CREATE makes another one, forever */
        if (!g_making) { g_making = 1; g_child = CreateWindowExW(0, CLASS, CLASS, WS_CHILD | WS_VISIBLE, 0, 0, 40, 20, h, 0, 0, 0); }
        return 0;
    case WM_PAINT: {
        struct { void *hdc, *fErase; RECT rc; u32 rest[10]; } ps;
        HDC dc = BeginPaint(h, &ps);
        /* a raised box at the top, a sunken one below it, both with the inside filled, and the
         * sunken rect asked to come back adjusted so the inset itself is checked */
        RECT a = {10, 10, 110, 40}, b = {10, 50, 110, 80};
        DrawEdge(dc, &a, EDGE_RAISED, BF_RECT | BF_MIDDLE);
        DrawEdge(dc, &b, EDGE_SUNKEN, BF_RECT | BF_MIDDLE | BF_ADJUST);
        if (b.l != 11 || b.t != 51 || b.r != 109 || b.b != 79)
            printf("e10 FAIL BF_ADJUST %d %d %d %d\n", b.l, b.t, b.r, b.b), g_bad = 1;
        EndPaint(h, &ps);
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

int main(void) {
    WNDCLASSEXW wc; MSG msg; int bad = 0;
    for (unsigned i = 0; i < sizeof wc; i++) ((u8 *)&wc)[i] = 0;
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = CreateSolidBrush(0xffffff);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("e10 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, CLASS, WS_OVERLAPPEDWINDOW, 40, 40, 200, 160, 0, 0, 0, 0);
    if (!h || !g_child) { printf("e10 FAIL CreateWindow\n"); return 1; }
    ShowWindow(h, 5); UpdateWindow(h);

    int v1 = 11, v2 = 22, v3 = 33;
    if (GetPropW(h, PNAME) != 0) { printf("e10 FAIL an unset property is not null\n"); bad = 1; }
    if (!SetPropW(h, PNAME, &v1)) { printf("e10 FAIL SetPropW\n"); bad = 1; }
    if (GetPropW(h, PNAME) != &v1) { printf("e10 FAIL GetPropW after set\n"); bad = 1; }
    if (GetPropW(h, PNAME_U) != &v1) { printf("e10 FAIL property names are not case-insensitive\n"); bad = 1; }
    if (GetPropW(g_child, PNAME) != 0) { printf("e10 FAIL a property leaked to another window\n"); bad = 1; }
    SetPropW(g_child, PNAME, &v2);
    if (GetPropW(h, PNAME) != &v1 || GetPropW(g_child, PNAME) != &v2) { printf("e10 FAIL per-window values\n"); bad = 1; }
    SetPropW(h, PNAME, &v3);                        /* replaces, does not add a second entry */
    if (GetPropW(h, PNAME) != &v3) { printf("e10 FAIL a second SetPropW did not replace\n"); bad = 1; }
    if (RemovePropW(h, PNAME) != &v3) { printf("e10 FAIL RemovePropW did not return the value\n"); bad = 1; }
    if (GetPropW(h, PNAME) != 0) { printf("e10 FAIL the property is still there after RemovePropW\n"); bad = 1; }
    if (GetPropW(g_child, PNAME) != &v2) { printf("e10 FAIL removing one window's property touched another's\n"); bad = 1; }
    SetPropW(h, OTHER, &v1);
    if (GetPropW(h, OTHER) != &v1 || GetPropW(h, PNAME) != 0) { printf("e10 FAIL two names on one window\n"); bad = 1; }
    /* an integer atom is a name too - the number itself, not a string that happens to live at
     * that address - and it is a different name from any string */
    const wchar16 *ATOM = (const wchar16 *)0x1234, *ATOM2 = (const wchar16 *)0x1235;
    if (GetPropW(h, ATOM) != 0) { printf("e10 FAIL an unset atom is not null\n"); bad = 1; }
    if (!SetPropW(h, ATOM, &v2)) { printf("e10 FAIL SetPropW atom\n"); bad = 1; }
    if (GetPropW(h, ATOM) != &v2) { printf("e10 FAIL GetPropW atom\n"); bad = 1; }
    if (GetPropW(h, ATOM2) != 0) { printf("e10 FAIL a different atom found the property\n"); bad = 1; }
    if (GetPropW(h, OTHER) != &v1) { printf("e10 FAIL the atom replaced a string name\n"); bad = 1; }
    if (RemovePropW(h, ATOM) != &v2) { printf("e10 FAIL RemovePropW atom did not return the value\n"); bad = 1; }
    if (GetPropW(h, ATOM) != 0) { printf("e10 FAIL the atom is still there\n"); bad = 1; }
    if (GetPropW(h, OTHER) != &v1) { printf("e10 FAIL removing the atom touched the string\n"); bad = 1; }

    /* the menu item info functions: insert by position, read back what was put in, and the state
     * mutators on the same item.  The x64 MENUITEMINFOW layout is the point - a wrong offset reads
     * a pointer as a count and the string never arrives. */
    {
        void *pm = CreatePopupMenu();
        wchar16 t1[] = {'o','n','e',0}, t2[] = {'t','w','o',0}, sub[64];
        struct mii in; int j;
        if (!pm) { printf("e10 FAIL CreatePopupMenu\n"); bad = 1; }
        else {
            for (j = 0; j < (int)sizeof in; j++) ((u8 *)&in)[j] = 0;
            in.cbSize = sizeof in; in.fMask = MIIM_STRING | MIIM_ID; in.wID = 101; in.dwTypeData = t1;
            if (!InsertMenuItemW(pm, 0, 1, &in)) { printf("e10 FAIL InsertMenuItemW 0\n"); bad = 1; }
            for (j = 0; j < (int)sizeof in; j++) ((u8 *)&in)[j] = 0;
            in.cbSize = sizeof in; in.fMask = MIIM_STRING | MIIM_ID; in.wID = 102; in.dwTypeData = t2;
            if (!InsertMenuItemW(pm, 0, 1, &in)) { printf("e10 FAIL InsertMenuItemW 0 again\n"); bad = 1; }
            if (GetMenuItemCount(pm) != 2) { printf("e10 FAIL count %d\n", GetMenuItemCount(pm)); bad = 1; }
            /* position 0 is the second one inserted: "two", id 102 */
            if (GetMenuItemID(pm, 0) != 102 || GetMenuItemID(pm, 1) != 101) { printf("e10 FAIL inserted order\n"); bad = 1; }
            /* insert in the middle, by position 1, then read every item's string back */
            for (j = 0; j < (int)sizeof in; j++) ((u8 *)&in)[j] = 0;
            in.cbSize = sizeof in; in.fMask = MIIM_STRING | MIIM_ID; in.wID = 103; in.dwTypeData = t1;
            InsertMenuItemW(pm, 1, 1, &in);
            for (int k = 0; k < 3; k++) {
                wchar16 buf[32]; struct mii out;
                for (j = 0; j < (int)sizeof out; j++) ((u8 *)&out)[j] = 0;
                out.cbSize = sizeof out; out.fMask = MIIM_STRING | MIIM_ID; out.dwTypeData = buf; out.cch = 32;
                if (!GetMenuItemInfoW(pm, (u32)k, 1, &out)) { printf("e10 FAIL GetMenuItemInfoW %d\n", k); bad = 1; continue; }
                int n = 0; while (buf[n]) n++;
                if (out.cch != (u32)n) { printf("e10 FAIL cch %d is %u, string is %d long\n", k, out.cch, n); bad = 1; }
                if (k == 0 && (out.wID != 102 || n != 3)) { printf("e10 FAIL item 0 id %u len %d\n", out.wID, n); bad = 1; }
                if (k == 1 && (out.wID != 103 || n != 3)) { printf("e10 FAIL item 1 id %u len %d\n", out.wID, n); bad = 1; }
                if (k == 2 && (out.wID != 101 || n != 3)) { printf("e10 FAIL item 2 id %u len %d\n", out.wID, n); bad = 1; }
            }
            /* a submenu, stored in hSubMenu at its real x64 offset */
            void *kid = CreatePopupMenu();
            for (j = 0; j < (int)sizeof in; j++) ((u8 *)&in)[j] = 0;
            in.cbSize = sizeof in; in.fMask = MIIM_SUBMENU | MIIM_STRING; in.hSubMenu = kid; in.dwTypeData = t2;
            if (!InsertMenuItemW(pm, 3, 1, &in)) { printf("e10 FAIL InsertMenuItemW submenu\n"); bad = 1; }
            struct mii out;
            for (j = 0; j < (int)sizeof out; j++) ((u8 *)&out)[j] = 0;
            out.cbSize = sizeof out; out.fMask = MIIM_SUBMENU;
            if (!GetMenuItemInfoW(pm, 3, 1, &out) || out.hSubMenu != kid) { printf("e10 FAIL submenu read back\n"); bad = 1; }
            /* SetMenuItemInfoW replaces the string in place, and cch then reports the new length */
            wchar16 t3[] = {'t','h','r','e','e',0};
            for (j = 0; j < (int)sizeof in; j++) ((u8 *)&in)[j] = 0;
            in.cbSize = sizeof in; in.fMask = MIIM_STRING; in.dwTypeData = t3;
            if (!SetMenuItemInfoW(pm, 102, 0, &in)) { printf("e10 FAIL SetMenuItemInfoW\n"); bad = 1; }
            for (j = 0; j < (int)sizeof out; j++) ((u8 *)&out)[j] = 0;
            out.cbSize = sizeof out; out.fMask = MIIM_STRING; out.dwTypeData = sub; out.cch = 64;
            GetMenuItemInfoW(pm, 102, 0, &out);
            if (out.cch != 5) { printf("e10 FAIL set did not replace: cch %u\n", out.cch); bad = 1; }
            /* and the state mutators return the previous state */
            if (EnableMenuItem(pm, 101, MF_GRAYED) != 0) { printf("e10 FAIL EnableMenuItem did not return the old state\n"); bad = 1; }
            if (EnableMenuItem(pm, 101, MF_GRAYED) != MF_GRAYED) { printf("e10 FAIL EnableMenuItem did not stick\n"); bad = 1; }
            if (CheckMenuItem(pm, 101, MF_CHECKED) != MF_GRAYED) { printf("e10 FAIL CheckMenuItem old state\n"); bad = 1; }
            if (CheckMenuItem(pm, 101, MF_CHECKED) != (MF_GRAYED | MF_CHECKED)) { printf("e10 FAIL CheckMenuItem did not stick\n"); bad = 1; }
            /* an id that is not there is 0xffffffff, never a silent success */
            if (EnableMenuItem(pm, 999, MF_GRAYED) != 0xffffffff) { printf("e10 FAIL EnableMenuItem on a missing id\n"); bad = 1; }
        }
    }

    while (GetMessageW(&msg, 0, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    if (bad || g_bad) return 1;
    printf("e10 ok\n");
    return 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
