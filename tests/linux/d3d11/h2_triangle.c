/* h2: one triangle through the whole D3D11 pipeline - two shaders a program compiled to DXBC, an
 * input layout, a vertex buffer, a viewport, and Draw(3) - and the pixels that came out of Vulkan.
 *
 * Nothing here was compiled at run time: the two blobs below are what tools/d11v_dxbc.py read, and
 * the SPIR-V in w64/linux/d11v_spv.inc is what it made of them at build time.  The device hashes
 * the bytes it is handed and looks the hash up; if the two tables ever drifted apart the shaders
 * would come back without SPIR-V and the triangle would be missing, not wrong.
 *
 * The triangle is the judge.  Its three vertices are pure red, green and blue at the corners, so
 * every interior pixel is an interpolation: a shader that passed one colour through, or a viewport
 * that put D3D's y-up clip space on the screen the wrong way up, changes those pixels.  The clear
 * colour fills the three bands the triangle does not reach, which is where a missing cull, a wrong
 * scissor or a stale frame would show.
 */
#include "win32mini.h"
#include "d3d11.h"
#include "d11v_shaders.h"

_Static_assert(sizeof(D3D11_BUFFER_DESC) == 24, "D3D11_BUFFER_DESC is 24 bytes");
_Static_assert(__builtin_offsetof(D3D11_BUFFER_DESC, BindFlags) == 8, "bind flags at 8");
_Static_assert(sizeof(D3D11_INPUT_ELEMENT_DESC) == 32, "D3D11_INPUT_ELEMENT_DESC is 32 bytes");
_Static_assert(__builtin_offsetof(D3D11_INPUT_ELEMENT_DESC, Format) == 12, "the format at 12");
_Static_assert(__builtin_offsetof(D3D11_INPUT_ELEMENT_DESC, AlignedByteOffset) == 20, "the offset at 20");
_Static_assert(sizeof(D3D11_VIEWPORT) == 24, "D3D11_VIEWPORT is 24 bytes");
_Static_assert(sizeof(D3D11_MAPPED_SUBRESOURCE) == 16, "D3D11_MAPPED_SUBRESOURCE is 16 bytes");

static const wchar16 CLASS[] = {'D','a','i','s','y','D','1','1',0};
static const wchar16 TITLE[] = {'d','a','i','s','y',' ','d','3','d','1','1',' ','h','2',0};

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    if (m == WM_CLOSE) { DestroyWindow(h); return 0; }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, wp, lp);
}

static void zero(void *p, unsigned n) { for (unsigned i = 0; i < n; i++) ((u8 *)p)[i] = 0; }

/* one vertex as the layout below describes it: position, then colour */
typedef struct { float x, y, z; float r, g, b, a; } vert;

int main(void) {
    WNDCLASSEXW wc;
    zero(&wc, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = CreateSolidBrush(0x000000);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("h2 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, TITLE, WS_OVERLAPPEDWINDOW, 40, 40, 240, 160, 0, 0, 0, 0);
    if (!h) { printf("h2 FAIL CreateWindow\n"); return 1; }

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
    if (hr || !sc || !dev || !ctx) { printf("h2 FAIL create %#x\n", (unsigned)hr); return 1; }

    ID3D11Texture2D *bb = 0;
    hr = sc->lpVtbl->GetBuffer(sc, 0, &IID_ID3D11Texture2D, (void **)&bb);
    if (hr || !bb) { printf("h2 FAIL GetBuffer %#x\n", (unsigned)hr); return 1; }
    ID3D11RenderTargetView *rtv = 0;
    hr = dev->lpVtbl->CreateRenderTargetView(dev, (ID3D11Resource *)bb, 0, &rtv);
    if (hr || !rtv) { printf("h2 FAIL CreateRenderTargetView %#x\n", (unsigned)hr); return 1; }

    /* the shaders: exactly the bytes the bake translated, so the device can find their SPIR-V */
    ID3D11VertexShader *vs = 0;
    hr = dev->lpVtbl->CreateVertexShader(dev, h2_vs_dxbc, h2_vs_dxbc_len, 0, &vs);
    if (hr || !vs) { printf("h2 FAIL CreateVertexShader %#x\n", (unsigned)hr); return 1; }
    ID3D11PixelShader *ps = 0;
    hr = dev->lpVtbl->CreatePixelShader(dev, h2_ps_dxbc, h2_ps_dxbc_len, 0, &ps);
    if (hr || !ps) { printf("h2 FAIL CreatePixelShader %#x\n", (unsigned)hr); return 1; }
    printf("h2 shaders vs %u bytes ps %u bytes\n", h2_vs_dxbc_len, h2_ps_dxbc_len);

    D3D11_INPUT_ELEMENT_DESC el[2];
    zero(el, sizeof el);
    el[0].SemanticName = "POSITION"; el[0].Format = DXGI_FORMAT_R32G32B32_FLOAT;
    el[0].InputSlot = 0; el[0].AlignedByteOffset = 0;
    el[0].InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA; el[0].InstanceDataStepRate = 0;
    el[1].SemanticName = "COLOR"; el[1].Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    el[1].InputSlot = 0; el[1].AlignedByteOffset = 12;
    el[1].InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA; el[1].InstanceDataStepRate = 0;
    ID3D11InputLayout *il = 0;
    hr = dev->lpVtbl->CreateInputLayout(dev, el, 2, h2_vs_dxbc, h2_vs_dxbc_len, &il);
    if (hr || !il) { printf("h2 FAIL CreateInputLayout %#x\n", (unsigned)hr); return 1; }
    /* the layout has no stride of its own; the program's 28 is the one that must match */
    printf("h2 layout elements 2 stride %u\n", (unsigned)sizeof(vert));

    vert v[3];
    zero(v, sizeof v);
    /* clip space, y up: apex at the top of the screen, base along the bottom */
    v[0].x = 0.0f;  v[0].y = 0.8f;  v[0].r = 1.0f;
    v[1].x = 0.9f;  v[1].y = -0.8f; v[1].g = 1.0f;
    v[2].x = -0.9f; v[2].y = -0.8f; v[2].b = 1.0f;
    v[0].a = v[1].a = v[2].a = 1.0f;

    D3D11_BUFFER_DESC bd;
    zero(&bd, sizeof bd);
    bd.ByteWidth = sizeof v;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA init;
    zero(&init, sizeof init);
    init.pSysMem = v;
    ID3D11Buffer *vb = 0;
    hr = dev->lpVtbl->CreateBuffer(dev, &bd, &init, &vb);
    if (hr || !vb) { printf("h2 FAIL CreateBuffer %#x\n", (unsigned)hr); return 1; }
    printf("h2 buffer %u bytes, %u vertices\n", (unsigned)bd.ByteWidth, 3u);

    float clear[4];
    clear[0] = 0x10 / 255.0f; clear[1] = 0x18 / 255.0f; clear[2] = 0x20 / 255.0f; clear[3] = 1.0f;

    D3D11_VIEWPORT vp;
    vp.TopLeftX = 0; vp.TopLeftY = 0; vp.Width = 240; vp.Height = 160; vp.MinDepth = 0; vp.MaxDepth = 1;

    UINT stride = sizeof(vert), offset = 0;
    for (int frame = 0; frame < 2; frame++) {
        ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, 0);
        ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, clear);
        ctx->lpVtbl->RSSetViewports(ctx, 1, &vp);
        ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vb, &stride, &offset);
        ctx->lpVtbl->IASetInputLayout(ctx, il);
        ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->lpVtbl->VSSetShader(ctx, vs, 0, 0);
        ctx->lpVtbl->PSSetShader(ctx, ps, 0, 0);
        ctx->lpVtbl->Draw(ctx, 3, 0);
        ctx->lpVtbl->Flush(ctx);
        hr = sc->lpVtbl->Present(sc, 1, 0);
        if (hr) { printf("h2 FAIL Present %d %#x\n", frame + 1, (unsigned)hr); return 1; }
    }

    vb->lpVtbl->Release(vb);
    il->lpVtbl->Release(il);
    ps->lpVtbl->Release(ps);
    vs->lpVtbl->Release(vs);
    rtv->lpVtbl->Release(rtv);
    bb->lpVtbl->Release(bb);
    ctx->lpVtbl->Release(ctx);
    dev->lpVtbl->Release(dev);
    sc->lpVtbl->Release(sc);
    DestroyWindow(h);
    printf("h2 ok\n");
    return 0;
}

int _fltused = 0;
void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
