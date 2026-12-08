/* h3: the cube rung - a texture, a constant buffer, and a depth buffer in one draw pair.
 *
 * The judge is the same unit cube drawn twice from one vertex buffer.  The near copy is small and
 * near, the far copy is large and far, and the only thing that differs between the two calls is
 * sixty-four bytes written into constant buffer slot 0: so a picture with two differently sized
 * cubes in it is a picture of the constant buffer arriving in the vertex shader.
 *
 * The far copy goes second, on purpose.  It is drawn wider than the near cube, so its rim is
 * visible and its middle is not: white where it sticks out, absent where the near cube covers it.
 * A depth test that never rejected a fragment would paint the near cube white too, and a depth
 * buffer that was never written would do the same after the clear.  Culling is in the same
 * argument: the six faces are emitted with the winding of a closed cube, so only the three that
 * face the camera can reach the image at all.
 */
#include "win32mini.h"
#include "d3d11.h"
#include "d11v_shaders.h"

_Static_assert(sizeof(D3D11_BUFFER_DESC) == 24, "D3D11_BUFFER_DESC is 24 bytes");
_Static_assert(sizeof(D3D11_TEXTURE2D_DESC) == 44, "D3D11_TEXTURE2D_DESC is 44 bytes");
_Static_assert(sizeof(D3D11_SAMPLER_DESC) == 52, "D3D11_SAMPLER_DESC is 52 bytes");
_Static_assert(sizeof(D3D11_SHADER_RESOURCE_VIEW_DESC) == 20, "D3D11_SAMPLER_DESC is 52 bytes");
_Static_assert(sizeof(D3D11_VIEWPORT) == 24, "D3D11_VIEWPORT is 24 bytes");
_Static_assert(__builtin_offsetof(D3D11_SAMPLER_DESC, BorderColor) == 28, "the border colour at 28");
_Static_assert(__builtin_offsetof(D3D11_SAMPLER_DESC, MaxLOD) == 48, "MaxLOD at 48");

static const wchar16 CLASS[] = {'D','a','i','s','y','D','1','1',0};
static const wchar16 TITLE[] = {'d','a','i','s','y',' ','d','3','d','1','1',' ','h','3',0};

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    if (m == WM_CLOSE) { DestroyWindow(h); return 0; }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, wp, lp);
}

static void zero(void *p, unsigned n) { for (unsigned i = 0; i < n; i++) ((u8 *)p)[i] = 0; }

/* one vertex as the layout below describes it: position, then the face's texture coordinate */
typedef struct { float x, y, z, u, v; } vert;

/* a closed unit cube, twenty-four vertices, six faces, each quad counter-clockwise seen from
 * outside - which is the winding D3D calls front-facing once the y flip is applied. */
static const vert CUBE[36] = {
    /* +z */ {-.5f,-.5f,.5f,0,1}, {.5f,.5f,.5f,1,0}, {.5f,-.5f,.5f,1,1},
             {-.5f,-.5f,.5f,0,1}, {-.5f,.5f,.5f,0,0}, {.5f,.5f,.5f,1,0},
    /* -z */ {.5f,-.5f,-.5f,0,1}, {-.5f,.5f,-.5f,1,0}, {-.5f,-.5f,-.5f,1,1},
             {.5f,-.5f,-.5f,0,1}, {.5f,.5f,-.5f,0,0}, {-.5f,.5f,-.5f,1,0},
    /* +x */ {.5f,-.5f,.5f,0,1}, {.5f,.5f,-.5f,1,0}, {.5f,-.5f,-.5f,1,1},
             {.5f,-.5f,.5f,0,1}, {.5f,.5f,.5f,0,0}, {.5f,.5f,-.5f,1,0},
    /* -x */ {-.5f,-.5f,-.5f,0,1}, {-.5f,.5f,.5f,1,0}, {-.5f,-.5f,.5f,1,1},
             {-.5f,-.5f,-.5f,0,1}, {-.5f,.5f,-.5f,0,0}, {-.5f,.5f,.5f,1,0},
    /* +y */ {-.5f,.5f,.5f,0,0}, {.5f,.5f,-.5f,1,1}, {.5f,.5f,.5f,1,0},
             {-.5f,.5f,.5f,0,0}, {-.5f,.5f,-.5f,0,1}, {.5f,.5f,-.5f,1,1},
    /* -y */ {-.5f,-.5f,-.5f,0,0}, {.5f,-.5f,.5f,1,1}, {.5f,-.5f,-.5f,1,0},
             {-.5f,-.5f,-.5f,0,0}, {-.5f,-.5f,.5f,0,1}, {.5f,-.5f,.5f,1,1},
};

/* The two matrices the frame writes into cb0, row-vector convention: clip.x is the dot product of
 * (x, y, z, 1) with the first row.  World is +-1 in y, and the viewport is 240x160, so x has to be
 * divided by the aspect to keep squares square. */
static void matrix(float m[16], float s, float tz) {
    zero(m, 64);
    m[0] = s / (240.0f / 160.0f);
    m[5] = s; m[10] = s; m[11] = tz;
    m[15] = 1.0f;
}

int main(void) {
    WNDCLASSEXW wc;
    zero(&wc, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = CreateSolidBrush(0x000000);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("h3 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, TITLE, WS_OVERLAPPEDWINDOW, 40, 40, 240, 160, 0, 0, 0, 0);
    if (!h) { printf("h3 FAIL CreateWindow\n"); return 1; }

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
    if (hr || !sc || !dev || !ctx) { printf("h3 FAIL create %#x\n", (unsigned)hr); return 1; }

    ID3D11Texture2D *bb = 0;
    hr = sc->lpVtbl->GetBuffer(sc, 0, &IID_ID3D11Texture2D, (void **)&bb);
    if (hr || !bb) { printf("h3 FAIL GetBuffer %#x\n", (unsigned)hr); return 1; }
    ID3D11RenderTargetView *rtv = 0;
    hr = dev->lpVtbl->CreateRenderTargetView(dev, (ID3D11Resource *)bb, 0, &rtv);
    if (hr || !rtv) { printf("h3 FAIL CreateRenderTargetView %#x\n", (unsigned)hr); return 1; }

    /* the depth buffer: the surface the far cube has to lose to */
    D3D11_TEXTURE2D_DESC dd;
    zero(&dd, sizeof dd);
    dd.Width = 240; dd.Height = 160; dd.MipLevels = 1; dd.ArraySize = 1;
    dd.Format = DXGI_FORMAT_D32_FLOAT;
    dd.SampleDesc.Count = 1;
    dd.Usage = D3D11_USAGE_DEFAULT;
    dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    ID3D11Texture2D *dt = 0;
    hr = dev->lpVtbl->CreateTexture2D(dev, &dd, 0, &dt);
    if (hr || !dt) { printf("h3 FAIL CreateTexture2D depth %#x\n", (unsigned)hr); return 1; }
    ID3D11DepthStencilView *dsv = 0;
    hr = dev->lpVtbl->CreateDepthStencilView(dev, (ID3D11Resource *)dt, 0, &dsv);
    if (hr || !dsv) { printf("h3 FAIL CreateDepthStencilView %#x\n", (unsigned)hr); return 1; }
    printf("h3 depth 240 x 160 format 40\n");

    /* the shaders: the bytes the bake translated, so the device can find their SPIR-V */
    ID3D11VertexShader *vs = 0;
    hr = dev->lpVtbl->CreateVertexShader(dev, h3_vs_dxbc, h3_vs_dxbc_len, 0, &vs);
    if (hr || !vs) { printf("h3 FAIL CreateVertexShader %#x\n", (unsigned)hr); return 1; }
    ID3D11PixelShader *ps = 0;
    hr = dev->lpVtbl->CreatePixelShader(dev, h3_ps_dxbc, h3_ps_dxbc_len, 0, &ps);
    if (hr || !ps) { printf("h3 FAIL CreatePixelShader %#x\n", (unsigned)hr); return 1; }
    printf("h3 shaders vs %u bytes ps %u bytes\n", h3_vs_dxbc_len, h3_ps_dxbc_len);

    D3D11_INPUT_ELEMENT_DESC el[2];
    zero(el, sizeof el);
    el[0].SemanticName = "POSITION"; el[0].Format = DXGI_FORMAT_R32G32B32_FLOAT;
    el[0].AlignedByteOffset = 0;
    el[1].SemanticName = "TEXCOORD"; el[1].Format = DXGI_FORMAT_R32G32_FLOAT;
    el[1].AlignedByteOffset = 12;
    ID3D11InputLayout *il = 0;
    hr = dev->lpVtbl->CreateInputLayout(dev, el, 2, h3_vs_dxbc, h3_vs_dxbc_len, &il);
    if (hr || !il) { printf("h3 FAIL CreateInputLayout %#x\n", (unsigned)hr); return 1; }
    printf("h3 layout elements 2 stride %u\n", (unsigned)sizeof(vert));

    /* one vertex buffer, drawn twice: nothing in it knows which cube it belongs to */
    D3D11_BUFFER_DESC bd;
    zero(&bd, sizeof bd);
    bd.ByteWidth = sizeof CUBE;
    bd.Usage = D3D11_USAGE_IMMUTABLE;
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA init;
    zero(&init, sizeof init);
    init.pSysMem = CUBE;
    ID3D11Buffer *vb = 0;
    hr = dev->lpVtbl->CreateBuffer(dev, &bd, &init, &vb);
    if (hr || !vb) { printf("h3 FAIL CreateBuffer vertex %#x\n", (unsigned)hr); return 1; }
    printf("h3 buffer %u bytes, %u vertices\n", (unsigned)bd.ByteWidth, 36u);

    /* the constant buffer: four rows of four, rewritten between the two draws */
    D3D11_BUFFER_DESC cbd;
    zero(&cbd, sizeof cbd);
    cbd.ByteWidth = 64;
    cbd.Usage = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ID3D11Buffer *cb = 0;
    hr = dev->lpVtbl->CreateBuffer(dev, &cbd, 0, &cb);
    if (hr || !cb) { printf("h3 FAIL CreateBuffer constants %#x\n", (unsigned)hr); return 1; }
    printf("h3 constants %u bytes\n", (unsigned)cbd.ByteWidth);

    /* two textures: the near cube's four-colour face, and a single white texel for the far one */
    unsigned char face[16];
    face[0] = 255; face[1] = 0;   face[2] = 0;   face[3] = 255;   /* (0,0) red     */
    face[4] = 0;   face[5] = 255; face[6] = 0;   face[7] = 255;   /* (1,0) green   */
    face[8] = 0;   face[9] = 0;   face[10] = 255; face[11] = 255; /* (0,1) blue    */
    face[12] = 255; face[13] = 255; face[14] = 0; face[15] = 255; /* (1,1) yellow  */
    unsigned char white[4];
    white[0] = white[1] = white[2] = white[3] = 255;

    ID3D11Texture2D *tx[2]; ID3D11ShaderResourceView *srv[2];
    zero(tx, sizeof tx); zero(srv, sizeof srv);
    for (int i = 0; i < 2; i++) {
        D3D11_TEXTURE2D_DESC td;
        zero(&td, sizeof td);
        td.Width = i ? 1 : 2; td.Height = i ? 1 : 2; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd2;
        zero(&sd2, sizeof sd2);
        sd2.pSysMem = i ? white : face;
        sd2.SysMemPitch = i ? 4 : 8;
        hr = dev->lpVtbl->CreateTexture2D(dev, &td, &sd2, &tx[i]);
        if (hr || !tx[i]) { printf("h3 FAIL CreateTexture2D %d %#x\n", i, (unsigned)hr); return 1; }
        D3D11_SHADER_RESOURCE_VIEW_DESC vd;
        zero(&vd, sizeof vd);
        vd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        hr = dev->lpVtbl->CreateShaderResourceView(dev, (ID3D11Resource *)tx[i], &vd, &srv[i]);
        if (hr || !srv[i]) { printf("h3 FAIL CreateShaderResourceView %d %#x\n", i, (unsigned)hr); return 1; }
    }
    printf("h3 textures 2x2 and 1x1, nearest\n");

    D3D11_SAMPLER_DESC smp;
    zero(&smp, sizeof smp);
    smp.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    smp.ComparisonFunc = D3D11_COMPARISON_NEVER;
    smp.MinLOD = 0; smp.MaxLOD = 0;
    ID3D11SamplerState *sam = 0;
    hr = dev->lpVtbl->CreateSamplerState(dev, &smp, &sam);
    if (hr || !sam) { printf("h3 FAIL CreateSamplerState %#x\n", (unsigned)hr); return 1; }

    float clear[4];
    clear[0] = 0x10 / 255.0f; clear[1] = 0x18 / 255.0f; clear[2] = 0x20 / 255.0f; clear[3] = 1.0f;

    D3D11_VIEWPORT vp;
    vp.TopLeftX = 0; vp.TopLeftY = 0; vp.Width = 240; vp.Height = 160; vp.MinDepth = 0; vp.MaxDepth = 1;
    UINT stride = sizeof(vert), offset = 0;

    for (int frame = 0; frame < 2; frame++) {
        ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, dsv);
        ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, clear);
        ctx->lpVtbl->ClearDepthStencilView(ctx, dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
        ctx->lpVtbl->RSSetViewports(ctx, 1, &vp);
        ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vb, &stride, &offset);
        ctx->lpVtbl->IASetInputLayout(ctx, il);
        ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->lpVtbl->VSSetShader(ctx, vs, 0, 0);
        ctx->lpVtbl->PSSetShader(ctx, ps, 0, 0);
        ctx->lpVtbl->VSSetConstantBuffers(ctx, 0, 1, &cb);
        ctx->lpVtbl->PSSetSamplers(ctx, 0, 1, &sam);

        /* the near cube first, then the far one - the order a program would use if it wanted the
         * depth test to be the only thing keeping the far one out of the near one's face */
        for (int pass = 0; pass < 2; pass++) {
            D3D11_MAPPED_SUBRESOURCE ms;
            hr = ctx->lpVtbl->Map(ctx, (ID3D11Resource *)cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms);
            if (hr || !ms.pData) { printf("h3 FAIL Map %#x\n", (unsigned)hr); return 1; }
            float m[16];
            matrix(m, pass ? 0.95f : 0.60f, pass ? 0.20f : -0.20f);
            for (int i = 0; i < 16; i++) ((float *)ms.pData)[i] = m[i];
            ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)cb, 0);
            ctx->lpVtbl->PSSetShaderResources(ctx, 0, 1, &srv[pass]);
            ctx->lpVtbl->Draw(ctx, 36, 0);
        }
        ctx->lpVtbl->Flush(ctx);
        hr = sc->lpVtbl->Present(sc, 1, 0);
        if (hr) { printf("h3 FAIL Present %d %#x\n", frame + 1, (unsigned)hr); return 1; }
    }

    for (int i = 0; i < 2; i++) { srv[i]->lpVtbl->Release(srv[i]); tx[i]->lpVtbl->Release(tx[i]); }
    sam->lpVtbl->Release(sam);
    cb->lpVtbl->Release(cb);
    vb->lpVtbl->Release(vb);
    il->lpVtbl->Release(il);
    ps->lpVtbl->Release(ps);
    vs->lpVtbl->Release(vs);
    dsv->lpVtbl->Release(dsv);
    dt->lpVtbl->Release(dt);
    rtv->lpVtbl->Release(rtv);
    bb->lpVtbl->Release(bb);
    ctx->lpVtbl->Release(ctx);
    dev->lpVtbl->Release(dev);
    sc->lpVtbl->Release(sc);
    DestroyWindow(h);
    printf("h3 ok\n");
    return 0;
}

int _fltused = 0;
void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
