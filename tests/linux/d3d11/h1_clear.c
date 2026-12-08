/* h1: D3D11CreateDeviceAndSwapChain, GetBuffer(0), CreateRenderTargetView, ClearRenderTargetView,
 * Present - and the pixels that survived the trip through Vulkan.
 *
 * The window is the phase-4 SDL3 window and buffer 0 is a Vulkan image: Present reads it back into
 * the window's pixels, DAISY_SHOT writes that frame to a PNG, and pngcheck.py judges it. Two frames,
 * because the second one is the one that would expose a layout left in the wrong state by the first.
 *
 * The colour is R8G8B8A8, which on Windows means the red byte sits first - the backend keeps one
 * 32-bit image layout and swaps on the way to the window, so this is the assertion that would catch
 * it getting that wrong.
 */
#include "win32mini.h"
#include "d3d11.h"

_Static_assert(sizeof(DXGI_SWAP_CHAIN_DESC) == 72, "DXGI_SWAP_CHAIN_DESC is 72 bytes on 64-bit Windows");
_Static_assert(__builtin_offsetof(DXGI_SWAP_CHAIN_DESC, BufferDesc) == 0, "the buffer desc leads");
_Static_assert(__builtin_offsetof(DXGI_SWAP_CHAIN_DESC, SampleDesc) == 28, "samples follow 28 bytes of mode");
_Static_assert(__builtin_offsetof(DXGI_SWAP_CHAIN_DESC, OutputWindow) == 48, "the HWND is 8-aligned at byte 48");
_Static_assert(__builtin_offsetof(DXGI_SWAP_CHAIN_DESC, SwapEffect) == 60, "the swap effect at 60");
_Static_assert(sizeof(D3D11_TEXTURE2D_DESC) == 44, "D3D11_TEXTURE2D_DESC is 44 bytes");
_Static_assert(__builtin_offsetof(D3D11_TEXTURE2D_DESC, Format) == 16, "the format follows the extent");
_Static_assert(__builtin_offsetof(D3D11_TEXTURE2D_DESC, BindFlags) == 32, "bind flags at 32");
_Static_assert(sizeof(((ID3D11Device *)0)->lpVtbl->CreateTexture2D) == 8, "a vtable slot is a pointer");
_Static_assert(sizeof(((IDXGISwapChain *)0)->lpVtbl->GetBuffer) == 8, "a vtable slot is a pointer");

static const wchar16 CLASS[] = {'D','a','i','s','y','D','1','1',0};
static const wchar16 TITLE[] = {'d','a','i','s','y',' ','d','3','d','1','1',' ','h','1',0};

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    if (m == WM_CLOSE) { DestroyWindow(h); return 0; }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, wp, lp);
}

static void zero(void *p, unsigned n) { for (unsigned i = 0; i < n; i++) ((u8 *)p)[i] = 0; }

int main(void) {
    WNDCLASSEXW wc;
    zero(&wc, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = CreateSolidBrush(0x000000);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("h1 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, TITLE, WS_OVERLAPPEDWINDOW, 40, 40, 240, 160, 0, 0, 0, 0);
    if (!h) { printf("h1 FAIL CreateWindow\n"); return 1; }
    RECT rc;
    GetClientRect(h, &rc);
    printf("h1 client %d x %d\n", (int)(rc.r - rc.l), (int)(rc.b - rc.t));

    DXGI_SWAP_CHAIN_DESC sd;
    zero(&sd, sizeof sd);
    sd.BufferDesc.Width = 240;
    sd.BufferDesc.Height = 160;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 1;
    sd.OutputWindow = h;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    D3D_FEATURE_LEVEL levels[1];
    levels[0] = D3D_FEATURE_LEVEL_11_0;
    D3D_FEATURE_LEVEL got = 0;
    IDXGISwapChain *sc = 0;
    ID3D11Device *dev = 0;
    ID3D11DeviceContext *ctx = 0;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(0, D3D_DRIVER_TYPE_HARDWARE, 0, 0, levels, 1,
                                               D3D11_SDK_VERSION, &sd, &sc, &dev, &got, &ctx);
    if (hr || !sc || !dev || !ctx) { printf("h1 FAIL create %#x\n", (unsigned)hr); return 1; }
    printf("h1 device feature level %#x\n", (unsigned)got);

    ID3D11Texture2D *bb = 0;
    hr = sc->lpVtbl->GetBuffer(sc, 0, &IID_ID3D11Texture2D, (void **)&bb);
    if (hr || !bb) { printf("h1 FAIL GetBuffer %#x\n", (unsigned)hr); return 1; }
    D3D11_TEXTURE2D_DESC dd;
    bb->lpVtbl->GetDesc(bb, &dd);
    printf("h1 buffer %u x %u format %u mips %u\n", dd.Width, dd.Height, dd.Format, dd.MipLevels);

    ID3D11RenderTargetView *rtv = 0;
    hr = dev->lpVtbl->CreateRenderTargetView(dev, (ID3D11Resource *)bb, 0, &rtv);
    if (hr || !rtv) { printf("h1 FAIL CreateRenderTargetView %#x\n", (unsigned)hr); return 1; }

    float a[4], b[4];
    a[0] = 0x10 / 255.0f; a[1] = 0x30 / 255.0f; a[2] = 0x50 / 255.0f; a[3] = 1.0f;
    b[0] = 0x20 / 255.0f; b[1] = 0x60 / 255.0f; b[2] = 0xc0 / 255.0f; b[3] = 1.0f;

    /* frame 1: a colour no other milestone uses */
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, 0);
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, a);
    ctx->lpVtbl->Flush(ctx);
    hr = sc->lpVtbl->Present(sc, 1, 0);
    if (hr) { printf("h1 FAIL Present 1 %#x\n", (unsigned)hr); return 1; }

    /* frame 2: the frame the PNG holds */
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, b);
    hr = sc->lpVtbl->Present(sc, 1, 0);
    if (hr) { printf("h1 FAIL Present 2 %#x\n", (unsigned)hr); return 1; }

    rtv->lpVtbl->Release(rtv);
    bb->lpVtbl->Release(bb);
    ctx->lpVtbl->Release(ctx);
    dev->lpVtbl->Release(dev);
    sc->lpVtbl->Release(sc);
    DestroyWindow(h);
    printf("h1 ok\n");
    return 0;
}

int _fltused = 0;
void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
