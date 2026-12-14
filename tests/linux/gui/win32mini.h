/* The few Windows declarations the runtime's own GUI tests need. They are written here rather
 * than pulled from mingw headers so a test is a real PE32+ program built by clang/lld with no
 * C runtime: no Wine, no mingw, just llvm-dlltool import libraries. */
#pragma once
#define DAISY_WIN32_TYPES 1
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
#define DAISY_WIN32_RECT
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
DECL(user32, LRESULT, SendMessageW, HWND, u32, WPARAM, LPARAM);
/* ---- the list view (e7): a control whose text can live in the program ---- */
typedef struct { u32 mask; int fmt, cx, pad; wchar16 *pszText; int cchTextMax, iSubItem, iImage, iOrder; } LVCOLUMNW;
typedef struct { u32 mask; int iItem, iSubItem; u32 state, stateMask; int pad; wchar16 *pszText; int cchTextMax, iImage; i64 lParam; } LVITEMW;
#define WM_NOTIFY 0x4e
#define WS_CHILD 0x40000000
#define LVS_REPORT 0x1
#define LVM_FIRST 0x1000
#define LVM_GETITEMCOUNT (LVM_FIRST + 4)
#define LVM_SETITEMCOUNT (LVM_FIRST + 47)
#define LVM_INSERTITEMW (LVM_FIRST + 77)
#define LVM_INSERTCOLUMNW (LVM_FIRST + 97)
#define LVM_GETCOLUMNW (LVM_FIRST + 95)
#define LVIF_TEXT 0x1
#define LVIF_PARAM 0x4
#define LVCF_WIDTH 0x2
#define LVCF_TEXT 0x4
#define LVCF_ORDER 0x20
#define LVN_GETDISPINFOW ((u32)((0 - 100) - 77))
#define LVN_COLUMNCLICK ((u32)((0 - 100) - 8))
#define LVN_KEYDOWN ((u32)((0 - 100) - 55))
#define NM_RETURN ((u32)(0 - 4))
#define NM_DBLCLK ((u32)(0 - 3))
#define LVM_GETITEMTEXTW (LVM_FIRST + 115)
#define LVM_SORTITEMS (LVM_FIRST + 48)
#define LVM_SETITEMSTATE (LVM_FIRST + 43)
#define LVM_GETNEXTITEM (LVM_FIRST + 12)
#define LVNI_FOCUSED 0x1
#define LVIS_FOCUSED 0x1
/* Direct3D 9: the one export, and the type it hands back (tests/linux/d3d9/d3d9.h declares the rest) */
#define DAISY_WIN32_DECL_D3D9
struct IDirect3D9;
DECL(d3d9, struct IDirect3D9 *, Direct3DCreate9, u32);
/* Direct3D 11: the two creation exports (tests/linux/d3d11/d3d11.h declares the interfaces and the
 * rest of the SDK a fixture names) */
#define DAISY_WIN32_DECL_D3D11
struct IDXGISwapChain; struct ID3D11Device; struct ID3D11DeviceContext;
DECL(d3d11, i32, D3D11CreateDevice, const void *, u32, const void *, u32, const u32 *, u32, u32, struct ID3D11Device **, u32 *, struct ID3D11DeviceContext **);
DECL(d3d11, i32, D3D11CreateDeviceAndSwapChain, const void *, u32, const void *, u32, const u32 *, u32, u32, const void *, struct IDXGISwapChain **, struct ID3D11Device **, u32 *, struct ID3D11DeviceContext **);
/* Direct3D 12's exports: three names, and every other call in a D3D12 program is a vtable slot. */
DECL(d3d12, i32, D3D12CreateDevice, void *, u32, const void *, void **);
DECL(d3d12, i32, D3D12SerializeRootSignature, const void *, u32, void **, void **);
DECL(dxgi, i32, CreateDXGIFactory2, u32, const void *, void **);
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
DECL(msvcrt, float, cosf, float);
DECL(msvcrt, float, sinf, float);
DECL(msvcrt, float, tanf, float);
DECL(msvcrt, float, sqrtf, float);
DECL(msvcrt, int, atoi, const char *);
DECL(msvcrt, void *, memcpy, void *, const void *, unsigned long long);
DECL(msvcrt, void *, memset, void *, int, unsigned long long);
DECL(msvcrt, int, puts, const char *);
DECL(msvcrt, int, fflush, void *);
DECL(msvcrt, char *, getenv, const char *);
DECL(msvcrt, int, sprintf, char *, const char *, ...);

/* ---- audio (e3 onwards) ---- */
#pragma pack(push, 1)
typedef struct { u16 tag, channels; u32 rate, avg; u16 align, bits, cb; } WAVEFORMATEX;   /* 18 bytes on the wire: nBlockAlign is a WORD */
#pragma pack(pop)
typedef struct { void *data; u32 len, recorded; u64 user; u32 flags, loops; void *next; u64 reserved; } WAVEHDR;
typedef struct { u32 type; u32 u[2]; } MMTIME;
typedef void *HWAVEOUT;

#define WAVE_MAPPER 0xffffffff
#define CALLBACK_FUNCTION 0x00030000
#define WHDR_DONE 0x1
#define WHDR_PREPARED 0x2
#define WHDR_INQUEUE 0x10

DECL(winmm, u32, waveOutOpen, HWAVEOUT *, u32, const WAVEFORMATEX *, u64, u64, u32);
DECL(winmm, u32, waveOutPrepareHeader, HWAVEOUT, WAVEHDR *, u32);
DECL(winmm, u32, waveOutWrite, HWAVEOUT, WAVEHDR *, u32);
DECL(winmm, u32, waveOutUnprepareHeader, HWAVEOUT, WAVEHDR *, u32);
DECL(winmm, u32, waveOutReset, HWAVEOUT);
DECL(winmm, u32, waveOutClose, HWAVEOUT);
DECL(winmm, u32, waveOutGetPosition, HWAVEOUT, MMTIME *, u32);
DECL(winmm, u32, waveOutGetNumDevs, void);

/* DirectSound is COM: the object's first word is its vtable, and every method is called by index.
 * These are the indices of the interfaces the runtime builds (see w64/linux/dsnd.c). */
typedef u64 (*DSFN)(void *, u64, u64, u64, u64, u64, u64, u64);
static inline u64 ds_call(void *o, int i, u64 a, u64 b, u64 c, u64 d) {
    void **vt = *(void ***)o;
    return ((DSFN)vt[i])(o, a, b, c, d, 0, 0, 0);
}
static inline u64 ds_call7(void *o, int i, u64 a, u64 b, u64 c, u64 d, u64 e, u64 f, u64 g) {
    void **vt = *(void ***)o;
    return ((DSFN)vt[i])(o, a, b, c, d, e, f, g);
}
#define IDS_Release 2
#define IDSB_Release 2
#define IDS_CreateSoundBuffer 3
#define IDS_SetCooperativeLevel 6
#define IDSB_GetCurrentPosition 4
#define IDSB_GetStatus 9
#define IDSB_Lock 11
#define IDSB_Play 12
#define IDSB_SetCurrentPosition 13
#define IDSB_SetVolume 15
#define IDSB_Stop 18
#define IDSB_Unlock 19
#define DSBCAPS_CTRLVOLUME 0x80
#define DSBCAPS_CTRLPAN 0x40
#define DSBCAPS_CTRLFREQUENCY 0x20
#define DSBCAPS_LOCHARDWARE 0x4
#define DSBPLAY_LOOPING 0x1

DECL(dsound, i32, DirectSoundCreate8, const void *, void **, void *);

/* ---- XInput (e4): a pad is four slots, a button mask, and four axes ---- */
typedef struct { u16 buttons; u8 lt, rt; i16 lx, ly, rx, ry; } XINPUT_GAMEPAD;
typedef struct { u32 packet; XINPUT_GAMEPAD pad; } XINPUT_STATE;
typedef struct { u16 lo, hi; } XINPUT_VIBRATION;
typedef struct { u8 type, subtype; u16 flags; XINPUT_GAMEPAD pad; XINPUT_VIBRATION vib; } XINPUT_CAPABILITIES;

#define XUSER_MAX_COUNT 4
#define ERROR_DEVICE_NOT_CONNECTED 1167
#define ERROR_BAD_ARGUMENTS 160
#define XINPUT_GAMEPAD_DPAD_UP 0x0001
#define XINPUT_GAMEPAD_DPAD_DOWN 0x0002
#define XINPUT_GAMEPAD_DPAD_LEFT 0x0004
#define XINPUT_GAMEPAD_DPAD_RIGHT 0x0008
#define XINPUT_GAMEPAD_START 0x0010
#define XINPUT_GAMEPAD_BACK 0x0020
#define XINPUT_GAMEPAD_LEFT_THUMB 0x0040
#define XINPUT_GAMEPAD_RIGHT_THUMB 0x0080
#define XINPUT_GAMEPAD_LEFT_SHOULDER 0x0100
#define XINPUT_GAMEPAD_RIGHT_SHOULDER 0x0200
#define XINPUT_GAMEPAD_A 0x1000
#define XINPUT_GAMEPAD_B 0x2000
#define XINPUT_GAMEPAD_X 0x4000
#define XINPUT_GAMEPAD_Y 0x8000

DECL(xinput1_4, u32, XInputGetState, u32, XINPUT_STATE *);
DECL(xinput1_4, u32, XInputSetState, u32, XINPUT_VIBRATION *);
DECL(xinput1_4, u32, XInputGetCapabilities, u32, u32, XINPUT_CAPABILITIES *);
DECL(xinput1_4, void, XInputEnable, int);
DECL(xinput1_4, u32, XInputGetBatteryInformation, u32, u8, u8 *);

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
