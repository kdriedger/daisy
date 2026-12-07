/* f1: Direct3DCreate9, CreateDevice, Clear, BeginScene/EndScene, Present - and the pixels that
 * survived the trip through Vulkan.
 *
 * The window is the phase-4 SDL3 window: the device's back buffer is a Vulkan image, Present reads
 * it back into the window's pixels, and DAISY_SHOT writes that frame to a PNG. Two frames, because
 * the second one is the one that would expose a layout transition left in the wrong state.
 */
#include "win32mini.h"
#include "d3d9.h"

_Static_assert(sizeof(D3DPRESENT_PARAMETERS) == 64, "D3DPRESENT_PARAMETERS is 64 bytes on 64-bit Windows");
_Static_assert(__builtin_offsetof(D3DPRESENT_PARAMETERS, hwnd) == 32, "the HWND is 8-aligned at byte 32");
_Static_assert(__builtin_offsetof(D3DPRESENT_PARAMETERS, autods) == 44, "EnableAutoDepthStencil follows the HWND");
_Static_assert(sizeof(((IDirect3DDevice9 *)0)->lpVtbl->Clear) == 8, "a vtable slot is a pointer");

static const wchar16 CLASS[] = {'D','a','i','s','y','D','3','D',0};
static const wchar16 TITLE[] = {'d','a','i','s','y',' ','d','3','d','9',' ','f','1',0};

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    if (m == WM_CLOSE) { DestroyWindow(h); return 0; }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, wp, lp);
}

int main(void) {
    WNDCLASSEXW wc;
    for (unsigned i = 0; i < sizeof wc; i++) ((u8 *)&wc)[i] = 0;
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = CreateSolidBrush(0x000000);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("f1 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, TITLE, WS_OVERLAPPEDWINDOW, 40, 40, 240, 160, 0, 0, 0, 0);
    if (!h) { printf("f1 FAIL CreateWindow\n"); return 1; }
    RECT rc;
    GetClientRect(h, &rc);
    printf("f1 client %d x %d\n", (int)(rc.r - rc.l), (int)(rc.b - rc.t));

    IDirect3D9 *d3d = Direct3DCreate9(32);
    if (!d3d) { printf("f1 FAIL Direct3DCreate9\n"); return 1; }

    D3DPRESENT_PARAMETERS pp;
    for (unsigned i = 0; i < sizeof pp; i++) ((u8 *)&pp)[i] = 0;
    pp.w = 240; pp.h = 160;
    pp.fmt = D3DFMT_X8R8G8B8;
    pp.count = 1;
    pp.swap = D3DSWAPEFFECT_DISCARD;
    pp.hwnd = h;
    pp.windowed = 1;
    pp.autods = 1;
    pp.dsfmt = D3DFMT_D24S8;
    pp.interval = 1;

    IDirect3DDevice9 *dev = 0;
    HRESULT hr = d3d->lpVtbl->CreateDevice(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, h,
                                           D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
    if (hr != 0 || !dev) { printf("f1 FAIL CreateDevice %#x\n", (unsigned)hr); return 1; }
    printf("f1 device %dx%d\n", (int)pp.w, (int)pp.h);

    /* frame 1: a colour no other milestone uses, cleared with the depth buffer too */
    dev->lpVtbl->Clear(dev, 0, 0, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_XRGB(0x10, 0x30, 0x50), 1.0f, 0);
    dev->lpVtbl->BeginScene(dev);
    dev->lpVtbl->EndScene(dev);
    dev->lpVtbl->Present(dev, 0, 0, 0, 0);

    /* frame 2: the frame the PNG holds - the second use of the same image */
    hr = dev->lpVtbl->Clear(dev, 0, 0, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_XRGB(0x20, 0x60, 0xc0), 1.0f, 0);
    if (hr != 0) { printf("f1 FAIL second Clear %#x\n", (unsigned)hr); return 1; }
    dev->lpVtbl->BeginScene(dev);
    dev->lpVtbl->EndScene(dev);
    hr = dev->lpVtbl->Present(dev, 0, 0, 0, 0);
    if (hr != 0) { printf("f1 FAIL Present %#x\n", (unsigned)hr); return 1; }

    dev->lpVtbl->Release(dev);
    d3d->lpVtbl->Release(d3d);
    DestroyWindow(h);
    printf("f1 ok\n");
    return 0;
}

/* D3D9 passes floats by value (Clear's Z), which makes the compiler reference _fltused */
int _fltused = 0;
void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
