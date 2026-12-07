#include <windows.h>

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT all; GetClientRect(h, &all);
        HBRUSH bg = CreateSolidBrush(RGB(30, 60, 140));
        FillRect(dc, &all, bg);
        DeleteObject(bg);
        RECT box = {40, 40, 200, 140};
        HBRUSH fg = CreateSolidBrush(RGB(250, 210, 40));
        FillRect(dc, &box, fg);
        DeleteObject(fg);
        const char *msg = "Hello from a Windows exe, running native on Linux";
        TextOutA(dc, 40, 170, msg, lstrlenA(msg));
        EndPaint(h, &ps);
        return 0;
    }
    case WM_CLOSE:   DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE prev, LPSTR cmd, int show) {
    WNDCLASSEXA wc = {0};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.lpszClassName = "HelloWin";
    RegisterClassExA(&wc);

    HWND h = CreateWindowExA(0, "HelloWin", "DAISY Linux hello",
                             WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                             640, 360, NULL, NULL, hi, NULL);
    ShowWindow(h, show);
    UpdateWindow(h);

    MSG msg;
    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return (int)msg.wParam;
}
