/* e21: regression test for the Win32 behaviors Qt5/Qt6 depend on:
 * - CoInitializeEx accepts COINIT_DISABLE_OLE1DDE (0x2 | 0x4)
 * - ShellExecuteW / ShellExecuteExW open URLs via DAISY_SHELL_LOG / xdg-open
 * - GetMonitorInfoW writes exact 40-byte MONITORINFO offsets (no mi[10] overflow)
 * - ShowWindow(hwnd, SW_SHOWNOACTIVATE) shows popups (cmd == 4)
 * - Owned top-level window (hWndParent != NULL without WS_CHILD) is not forced into a child
 * - WM_CLOSE closes the window cleanly
 */
#include "win32mini.h"

DECL(ole32, u32, CoInitializeEx, void *, u32);
DECL(shell32, long long, ShellExecuteW, HWND, const wchar16 *, const wchar16 *, const wchar16 *, const wchar16 *, int);
DECL(shell32, int, ShellExecuteExW, void *);
DECL(user32, void *, MonitorFromPoint, int, int, u32);
DECL(user32, int, GetMonitorInfoW, void *, int *);
DECL(user32, int, IsWindowVisible, HWND);
DECL(user32, HWND, GetParent, HWND);

static const wchar16 CLASS[] = {'D','a','i','s','y','E','2','1',0};
static const wchar16 OPEN_W[] = {'o','p','e','n',0};
static const wchar16 URL1[] = {'h','t','t','p','s',':','/','/','e','x','a','m','p','l','e','.','c','o','m',0};
static const wchar16 URL2[] = {'h','t','t','p','s',':','/','/','e','x','a','m','p','l','e','.','c','o','m','/','e','x',0};

static HWND g_main;
static int g_closed;
static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    if (m == WM_CLOSE) { if (h == g_main) g_closed = 1; DestroyWindow(h); return 0; }
    if (m == WM_DESTROY) { if (h == g_main) PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, wp, lp);
}

int main(void) {
    int fails = 0;

    /* 1. CoInitializeEx(COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE) */
    u32 hr = CoInitializeEx(0, 0x2u | 0x4u);
    printf("e21 coinit 0x%x\n", hr);
    if (hr != 0 && hr != 1) { printf("e21 FAIL CoInitializeEx(0x6) = 0x%x\n", hr); fails++; }

    /* 2. ShellExecuteW with https:// URL */
    long long r = ShellExecuteW(0, OPEN_W, URL1, 0, 0, 1);
    printf("e21 shellexec %lld\n", r);
    if (r <= 32) { printf("e21 FAIL ShellExecuteW returned %lld\n", r); fails++; }

    /* 3. ShellExecuteExW with https:// URL */
    u8 sei[112];
    for (unsigned i = 0; i < sizeof sei; i++) sei[i] = 0;
    *(u32 *)(sei + 0) = 112;
    *(const wchar16 **)(sei + 16) = OPEN_W;
    *(const wchar16 **)(sei + 24) = URL2;
    *(int *)(sei + 48) = 1;
    int exok = ShellExecuteExW(sei);
    long long hinst = *(long long *)(sei + 56);
    printf("e21 shellexecex %d %lld\n", exok, hinst);
    if (!exok || hinst <= 32) { printf("e21 FAIL ShellExecuteExW ok=%d hinst=%lld\n", exok, hinst); fails++; }

    /* 4. GetMonitorInfoW exact 40-byte struct offsets */
    int mi[12];
    for (int i = 0; i < 12; i++) mi[i] = 0x12345678;
    mi[0] = 40;
    void *mon = MonitorFromPoint(0, 0, 1);
    int mok = GetMonitorInfoW(mon, mi);
    printf("e21 monitor ok=%d mon=%d,%d,%d,%d work=%d,%d,%d,%d flags=%d guard=0x%x\n",
           mok, mi[1], mi[2], mi[3], mi[4], mi[5], mi[6], mi[7], mi[8], mi[9], (u32)mi[10]);
    if (!mok || mi[3] <= 0 || mi[4] <= 0 || mi[7] <= 0 || mi[8] <= 0 || mi[9] != 1 || mi[10] != 0x12345678) {
        printf("e21 FAIL GetMonitorInfoW offsets/overflow\n");
        fails++;
    }

    WNDCLASSEXW wc; MSG msg;
    for (unsigned i = 0; i < sizeof wc; i++) ((u8 *)&wc)[i] = 0;
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hInstance = 0;
    wc.lpszClassName = CLASS;
    RegisterClassExW(&wc);

    HWND mainw = CreateWindowExW(0, CLASS, CLASS, WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                 10, 10, 200, 120, 0, 0, wc.hInstance, 0);
    g_main = mainw;
    if (!mainw) { printf("e21 FAIL main window\n"); return 1; }

    /* 5. ShowWindow(SW_SHOWNOACTIVATE == 4) must show popups */
    HWND pop = CreateWindowExW(0, CLASS, CLASS, 0x80000000u /* WS_POPUP */,
                               20, 30, 100, 60, 0, 0, wc.hInstance, 0);
    ShowWindow(pop, 4 /* SW_SHOWNOACTIVATE */);
    int pvis = IsWindowVisible(pop);
    printf("e21 popup visible %d\n", pvis);
    if (!pvis) { printf("e21 FAIL SW_SHOWNOACTIVATE left popup hidden\n"); fails++; }

    /* 6. Owned top-level dialog (non-NULL hWndParent, no WS_CHILD) */
    HWND dlg = CreateWindowExW(0, CLASS, CLASS, 0x80c80000u /* WS_POPUP|WS_CAPTION */,
                               30, 40, 160, 100, mainw, 0, wc.hInstance, 0);
    HWND dpar = GetParent(dlg);
    ShowWindow(dlg, 1);
    int dvis = IsWindowVisible(dlg);
    printf("e21 dialog visible %d parent=%d\n", dvis, dpar == mainw ? 1 : 0);
    if (!dvis || !dlg) { printf("e21 FAIL owned dialog\n"); fails++; }

    DestroyWindow(pop);
    DestroyWindow(dlg);

    /* 7. Wait for scripted WM_CLOSE (400:close) */
    while (GetMessageW(&msg, 0, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    printf("e21 closed %d\n", g_closed);
    if (!g_closed) { printf("e21 FAIL WM_CLOSE not received\n"); fails++; }

    if (!fails) printf("e21 ok\n");
    return fails ? 1 : 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
