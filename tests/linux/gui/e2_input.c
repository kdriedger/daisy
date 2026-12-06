/* e2: keyboard and mouse. SDL3 events become Windows messages - WM_KEYDOWN/WM_CHAR/WM_KEYUP,
 * WM_MOUSEMOVE, WM_LBUTTONDOWN/UP with client coordinates in lParam - and GetAsyncKeyState sees a
 * key held down while its WM_KEYDOWN is being handled. GetCursorPos is the screen, lParam is the
 * client. The window sits at 60,60 so the two are never the same number: an implementation that
 * mixes them up fails here instead of looking plausible.
 *
 * Run headless with DAISY_EVENTS="200:keydown:0x41 250:keyup:0x41 300:move:100,90 350:down:1 \
 * 400:up:1 450:close".
 */
#include "win32mini.h"

static const wchar16 CLASS[] = {'D','a','i','s','y','E','2',0};
static const wchar16 TITLE[] = {'d','a','i','s','y',' ','e','2',0};

static int nkey, nchar, nmove, nbtn[2], nclose;
static int key_async_during_down = -1;
static int char_code = -1;
static int move_x = -1, move_y = -1;
static int btn_x[2], btn_y[2], cur_x[2], cur_y[2];
static int async_after_up = -1, bad;

static void check(int cond, const char *what) {
    if (cond) printf("  ok   %s\n", what);
    else { printf("  FAIL %s\n", what); bad++; }
}

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    int x = (short)(lp & 0xffff), y = (short)((lp >> 16) & 0xffff);
    switch (m) {
    case WM_KEYDOWN:
        nkey++;
        if (nkey == 1) key_async_during_down = (GetAsyncKeyState((int)wp) & 0x8000) != 0;
        printf("e2 keydown vk=%u\n", (u32)wp);
        return 0;
    case 0x101:                                     /* WM_KEYUP */
        printf("e2 keyup vk=%u\n", (u32)wp);
        async_after_up = (GetAsyncKeyState((int)wp) & 0x8000) != 0;
        return 0;
    case WM_CHAR:
        nchar++; char_code = (int)wp;
        printf("e2 char %u\n", (u32)wp);
        return 0;
    case WM_MOUSEMOVE:
        nmove++; move_x = x; move_y = y;
        printf("e2 mousemove client %d,%d\n", x, y);
        return 0;
    case WM_LBUTTONDOWN:
    case 0x202: {                                   /* WM_LBUTTONUP */
        int i = m == WM_LBUTTONDOWN ? 0 : 1;
        POINT p;
        nbtn[i]++; btn_x[i] = x; btn_y[i] = y;
        GetCursorPos(&p);
        cur_x[i] = p.x; cur_y[i] = p.y;
        printf("e2 %s client %d,%d cursor %d,%d\n", i ? "lbuttonup" : "lbuttondown", x, y, p.x, p.y);
        return 0;
    }
    case WM_CLOSE:
        nclose++;
        DestroyWindow(h);        /* the default WM_CLOSE: a program that handles it still closes */
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

int main(void) {
    WNDCLASSEXW wc; MSG msg;
    for (unsigned i = 0; i < sizeof wc; i++) ((u8 *)&wc)[i] = 0;
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("e2 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, TITLE, WS_OVERLAPPEDWINDOW, 60, 60, 300, 200, 0, 0, 0, 0);
    if (!h) { printf("e2 FAIL CreateWindow\n"); return 1; }
    ShowWindow(h, 5);
    UpdateWindow(h);
    while (GetMessageW(&msg, 0, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }

    printf("e2 input: key=%d char=%d move=%d down=%d up=%d close=%d\n",
           nkey, nchar, nmove, nbtn[0], nbtn[1], nclose);
    check(nkey == 1, "one WM_KEYDOWN for the scripted press");
    check(nchar == 1 && char_code == 'a', "WM_CHAR carries 'a' for VK_A with no shift");
    check(key_async_during_down == 1, "GetAsyncKeyState says the key is down inside WM_KEYDOWN");
    check(async_after_up == 0, "GetAsyncKeyState says up after WM_KEYUP");
    check(nmove >= 1 && move_x == 40 && move_y == 30, "WM_MOUSEMOVE carries client 40,30");
    check(nbtn[0] == 1 && nbtn[1] == 1, "one WM_LBUTTONDOWN and one WM_LBUTTONUP");
    check(btn_x[0] == 40 && btn_y[0] == 30, "WM_LBUTTONDOWN carries client 40,30");
    check(cur_x[0] == 100 && cur_y[0] == 90, "GetCursorPos is the screen point 100,90");
    check(nclose == 1, "one WM_CLOSE from the scripted close");
    printf(bad ? "e2 FAIL %d checks\n" : "e2 ok\n", bad);
    return bad ? 1 : 0;
}

void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
