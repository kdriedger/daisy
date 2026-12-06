/* The few Windows declarations the runtime's own GUI tests need. They are written here rather
 * than pulled from mingw headers so a test is a real PE32+ program built by clang/lld with no
 * C runtime: no Wine, no mingw, just llvm-dlltool import libraries. */
#pragma once
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32;
typedef unsigned long long u64; typedef long long i64; typedef int i32;
typedef short i16; typedef unsigned short wchar16;

#define DECL(dll, ret, name, ...) __declspec(dllimport) ret __stdcall name(__VA_ARGS__)
#define NULLP ((void *)0)
typedef void *HWND; typedef void *HINSTANCE; typedef void *HBRUSH; typedef void *HICON; typedef void *HCURSOR;
typedef void *HMENU; typedef void *HDC; typedef void *HFONT; typedef void *HBITMAP; typedef void *HGDIOBJ;
typedef i64 LRESULT; typedef u64 WPARAM; typedef i64 LPARAM; typedef u32 UINT; typedef u32 DWORD; typedef int BOOL;

typedef struct { u32 cbSize, style; void *lpfnWndProc; int cbClsExtra, cbWndExtra; HINSTANCE hInstance;
    HICON hIcon; HCURSOR hCursor; HBRUSH hbrBackground; const wchar16 *lpszMenuName, *lpszClassName; HICON hIconSm; } WNDCLASSEXW;
typedef struct { i64 h; u32 m, pad; WPARAM w; LPARAM l; u32 t; i32 x, y; } MSG;
typedef struct { i32 l, t, r, b; } RECT;
typedef struct { i32 x, y; } POINT;

DECL(user32, u16, RegisterClassExW, const WNDCLASSEXW *);
DECL(user32, HWND, CreateWindowExW, u32, const wchar16 *, const wchar16 *, u32, int, int, int, int, HWND, HMENU, HINSTANCE, void *);
DECL(user32, BOOL, ShowWindow, HWND, int);
DECL(user32, BOOL, UpdateWindow, HWND);
DECL(user32, i64, DefWindowProcW, HWND, u32, WPARAM, LPARAM);
DECL(user32, BOOL, GetMessageW, MSG *, HWND, u32, u32);
DECL(user32, BOOL, PeekMessageW, MSG *, HWND, u32, u32, u32);
DECL(user32, BOOL, TranslateMessage, const MSG *);
DECL(user32, LRESULT, DispatchMessageW, const MSG *);
DECL(user32, void, PostQuitMessage, int);
DECL(user32, BOOL, DestroyWindow, HWND);
DECL(user32, HDC, BeginPaint, HWND, void *);
DECL(user32, BOOL, EndPaint, HWND, const void *);
DECL(user32, BOOL, InvalidateRect, HWND, const RECT *, BOOL);
DECL(user32, BOOL, GetClientRect, HWND, RECT *);
DECL(user32, HDC, GetDC, HWND);
DECL(user32, int, ReleaseDC, HWND, HDC);
DECL(user32, BOOL, SetWindowTextW, HWND, const wchar16 *);
DECL(user32, i16, GetAsyncKeyState, int);
DECL(user32, BOOL, GetCursorPos, POINT *);
DECL(user32, u64, SetTimer, HWND, u64, u32, void *);
DECL(user32, BOOL, KillTimer, HWND, u64);
DECL(user32, int, MessageBoxW, HWND, const wchar16 *, const wchar16 *, u32);

DECL(gdi32, HBRUSH, CreateSolidBrush, u32);
DECL(gdi32, int, FillRect, HDC, const RECT *, HBRUSH);
DECL(gdi32, int, SetBkMode, HDC, int);
DECL(gdi32, u32, SetTextColor, HDC, u32);
DECL(gdi32, u32, SetBkColor, HDC, u32);
DECL(gdi32, BOOL, TextOutW, HDC, int, int, const wchar16 *, int);
DECL(gdi32, HFONT, CreateFontW, int, int, int, int, int, u32, u32, u32, u32, u32, u32, u32, u32, const wchar16 *);
DECL(gdi32, HGDIOBJ, SelectObject, HDC, HGDIOBJ);
DECL(gdi32, BOOL, DeleteObject, HGDIOBJ);
DECL(gdi32, BOOL, Rectangle, HDC, int, int, int, int);
DECL(gdi32, BOOL, GetTextExtentPoint32W, HDC, const wchar16 *, int, void *);
DECL(gdi32, HDC, CreateCompatibleDC, HDC);
DECL(gdi32, HBITMAP, CreateCompatibleBitmap, HDC, int, int);
DECL(gdi32, BOOL, BitBlt, HDC, int, int, int, int, HDC, int, int, u32);
DECL(gdi32, BOOL, DeleteDC, HDC);

DECL(kernel32, void, ExitProcess, u32);
DECL(kernel32, u32, GetTickCount, void);
DECL(kernel32, void, Sleep, u32);
DECL(msvcrt, int, printf, const char *, ...);
DECL(msvcrt, int, puts, const char *);
DECL(msvcrt, int, fflush, void *);
DECL(msvcrt, int, sprintf, char *, const char *, ...);

#define WM_CREATE 0x1
#define WM_DESTROY 0x2
#define WM_CLOSE 0x10
#define WM_PAINT 0xf
#define WM_KEYDOWN 0x100
#define WM_MOUSEMOVE 0x200
#define WM_LBUTTONDOWN 0x201
#define WM_CHAR 0x102
#define WS_OVERLAPPEDWINDOW 0x00cf0000
#define WS_VISIBLE 0x10000000
#define CS_HREDRAW 0x2
#define CS_VREDRAW 0x1
#define MB_OK 0
