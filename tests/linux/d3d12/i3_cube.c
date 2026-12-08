/* i3: the cube rung - a texture, root constants, and a depth buffer, all made by the program.
 *
 * What this rung adds to i2 is the rest of a real draw: a descriptor heap the program fills with
 * shader resource views, a root signature with two parameters (sixteen 32-bit constants in b0 and
 * a one-range SRV table bound to t0, paired with a static sampler s0), a depth target with its own
 * view, two textures uploaded through a row-pitched buffer with CopyTextureRegion, and the barrier
 * that turns them into something a pixel shader may sample.
 *
 * The judge is the same unit cube drawn twice from one vertex buffer, as in Direct3D 11's h3: the
 * near copy is small and near, the far copy large and far, and the only difference between the two
 * draws is the sixteen constants written into root parameter 0 - so two differently sized cubes is
 * the picture of root constants arriving in the vertex shader.  The far copy is drawn second and
 * wider, so white where its rim shows past the near cube and no white inside it is a depth test
 * that rejected fragments, not a draw order that happened to look right.
 */
#include "win32mini.h"
#include "d3d12.h"
#include "d12v_shaders.h"

_Static_assert(sizeof(D3D12_GRAPHICS_PIPELINE_STATE_DESC) == 656, "the pipeline descriptor is 656 bytes");
_Static_assert(sizeof(D3D12_ROOT_SIGNATURE_DESC) == 40, "the root signature descriptor is 40 bytes");
_Static_assert(sizeof(D3D12_ROOT_PARAMETER) == 32, "a root parameter is 32 bytes");
_Static_assert(sizeof(D3D12_DESCRIPTOR_RANGE) == 20, "a descriptor range is 20 bytes");
_Static_assert(sizeof(D3D12_STATIC_SAMPLER_DESC) == 52, "a static sampler is 52 bytes");
_Static_assert(sizeof(D3D12_INPUT_ELEMENT_DESC) == 32, "an input element is 32 bytes");
_Static_assert(sizeof(D3D12_RESOURCE_DESC) == 56, "a resource descriptor is 56 bytes");
_Static_assert(sizeof(D3D12_DEPTH_STENCIL_DESC) == 52, "a depth-stencil descriptor is 52 bytes");
_Static_assert(sizeof(D3D12_TEXTURE_COPY_LOCATION) == 48, "a copy location is 48 bytes");
_Static_assert(__builtin_offsetof(D3D12_GRAPHICS_PIPELINE_STATE_DESC, DepthStencilState) == 496, "depth at 496");
_Static_assert(__builtin_offsetof(D3D12_GRAPHICS_PIPELINE_STATE_DESC, DSVFormat) == 612, "DSV format at 612");
_Static_assert(__builtin_offsetof(D3D12_TEXTURE_COPY_LOCATION, PlacedFootprint) == 16, "copy union at 16");
_Static_assert(__builtin_offsetof(D3D12_STATIC_SAMPLER_DESC, ShaderRegister) == 40, "static sampler register");

static const wchar16 CLASS[] = {'D','a','i','s','y','D','1','2','i','3',0};
static const wchar16 TITLE[] = {'d','a','i','s','y',' ','d','3','d','1','2',' ','i','3',0};

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    if (m == WM_CLOSE) { DestroyWindow(h); return 0; }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, wp, lp);
}

static void zero(void *p, unsigned n) { for (unsigned i = 0; i < n; i++) ((u8 *)p)[i] = 0; }

static void barrier(ID3D12GraphicsCommandList *l, ID3D12Resource *r, u32 before, u32 after) {
    D3D12_RESOURCE_BARRIER b;
    zero(&b, sizeof b);
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    l->lpVtbl->ResourceBarrier(l, 1, &b);
}

/* one vertex as the input layout below describes it: position, then the face's texture coordinate */
typedef struct { float x, y, z, u, v; } vert;

/* A closed unit cube, six faces of two triangles, each quad counter-clockwise seen from outside -
 * the winding the taxonomy of h3 used, so the same picture is the same pixels. */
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

/* The sixteen floats the frame writes into b0, row-vector convention: clip.x is the dot product of
 * (x, y, z, 1) with the first ROW.  World is +-1 in y and the viewport is 240x160, so x is divided
 * by the aspect to keep squares square.  Exactly h3's matrix, because this is h3's picture. */
static void matrix(float m[16], float s, float tz) {
    zero(m, 64);
    m[0] = s / (240.0f / 160.0f);
    m[5] = s; m[10] = s; m[11] = tz;
    m[15] = 1.0f;
}

/* A 2D resource on a heap, in a state the caller names. */
static ID3D12Resource *texture(ID3D12Device *dev, u32 w, u32 h, u32 fmt, u32 state) {
    D3D12_HEAP_PROPERTIES hp;
    zero(&hp, sizeof hp);
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd;
    zero(&rd, sizeof rd);
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = w;
    rd.Height = h;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = fmt;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    ID3D12Resource *r = 0;
    HRESULT hr = dev->lpVtbl->CreateCommittedResource(dev, &hp, D3D12_HEAP_FLAG_NONE, &rd, state, 0,
                                                      &IID_ID3D12Resource, (void **)&r);
    if (hr || !r) { printf("i3 FAIL CreateCommittedResource texture %08x\n", (unsigned)hr); return 0; }
    return r;
}

/* Copy one footprint out of an upload buffer into a texture at (0,0), pitch in bytes. */
static void upload(ID3D12GraphicsCommandList *l, ID3D12Resource *dst, ID3D12Resource *src,
                   u64 offset, u32 w, u32 h, u32 pitch) {
    D3D12_TEXTURE_COPY_LOCATION d, s;
    zero(&d, sizeof d);
    zero(&s, sizeof s);
    d.pResource = dst; d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    d.SubresourceIndex = 0;
    s.pResource = src; s.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    s.PlacedFootprint.Offset = offset;
    s.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    s.PlacedFootprint.Footprint.Width = w;
    s.PlacedFootprint.Footprint.Height = h;
    s.PlacedFootprint.Footprint.Depth = 1;
    s.PlacedFootprint.Footprint.RowPitch = pitch;
    l->lpVtbl->CopyTextureRegion(l, &d, 0, 0, 0, &s, 0);
}

int main(void) {
    WNDCLASSEXW wc;
    zero(&wc, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = CreateSolidBrush(0x000000);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("i3 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, TITLE, WS_OVERLAPPEDWINDOW, 40, 40, 240, 160, 0, 0, 0, 0);
    if (!h) { printf("i3 FAIL CreateWindow\n"); return 1; }
    ShowWindow(h, 1);

    IDXGIFactory4 *fac = 0;
    HRESULT hr = CreateDXGIFactory2(0, &IID_IDXGIFactory4, (void **)&fac);
    if (hr || !fac) { printf("i3 FAIL CreateDXGIFactory2 %08x\n", (unsigned)hr); return 1; }

    ID3D12Device *dev = 0;
    hr = D3D12CreateDevice(0, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&dev);
    if (hr || !dev) { printf("i3 FAIL D3D12CreateDevice %08x\n", (unsigned)hr); return 1; }

    D3D12_COMMAND_QUEUE_DESC qd;
    zero(&qd, sizeof qd);
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ID3D12CommandQueue *q = 0;
    hr = dev->lpVtbl->CreateCommandQueue(dev, &qd, &IID_ID3D12CommandQueue, (void **)&q);
    if (hr || !q) { printf("i3 FAIL CreateCommandQueue %08x\n", (unsigned)hr); return 1; }

    DXGI_SWAP_CHAIN_DESC1 sd;
    zero(&sd, sizeof sd);
    sd.Width = 240; sd.Height = 160;
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    IDXGISwapChain1 *sc1 = 0;
    hr = fac->lpVtbl->CreateSwapChainForHwnd(fac, q, h, &sd, 0, 0, (void **)&sc1);
    if (hr || !sc1) { printf("i3 FAIL CreateSwapChainForHwnd %08x\n", (unsigned)hr); return 1; }
    IDXGISwapChain3 *sc = 0;
    if (sc1->lpVtbl->QueryInterface(sc1, &IID_IDXGISwapChain3, (void **)&sc) || !sc) {
        printf("i3 FAIL QueryInterface IDXGISwapChain3\n"); return 1;
    }

    /* Three heaps, one per descriptor kind the rung uses: two render targets (one per buffer), one
     * depth view, and the shader-visible table the SRVs live in. */
    D3D12_DESCRIPTOR_HEAP_DESC hd;
    zero(&hd, sizeof hd);
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = 2;
    ID3D12DescriptorHeap *rtvheap = 0;
    hr = dev->lpVtbl->CreateDescriptorHeap(dev, &hd, &IID_ID3D12DescriptorHeap, (void **)&rtvheap);
    if (hr || !rtvheap) { printf("i3 FAIL CreateDescriptorHeap RTV %08x\n", (unsigned)hr); return 1; }
    u32 rinc = dev->lpVtbl->GetDescriptorHandleIncrementSize(dev, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv[2];
    rtv[0].ptr = rtvheap->lpVtbl->GetCPUDescriptorHandleForHeapStart(rtvheap);
    rtv[1].ptr = rtv[0].ptr + rinc;

    zero(&hd, sizeof hd);
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    hd.NumDescriptors = 1;
    ID3D12DescriptorHeap *dsvheap = 0;
    hr = dev->lpVtbl->CreateDescriptorHeap(dev, &hd, &IID_ID3D12DescriptorHeap, (void **)&dsvheap);
    if (hr || !dsvheap) { printf("i3 FAIL CreateDescriptorHeap DSV %08x\n", (unsigned)hr); return 1; }
    D3D12_CPU_DESCRIPTOR_HANDLE dsv;
    dsv.ptr = dsvheap->lpVtbl->GetCPUDescriptorHandleForHeapStart(dsvheap);

    zero(&hd, sizeof hd);
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    hd.NumDescriptors = 2;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    ID3D12DescriptorHeap *srvheap = 0;
    hr = dev->lpVtbl->CreateDescriptorHeap(dev, &hd, &IID_ID3D12DescriptorHeap, (void **)&srvheap);
    if (hr || !srvheap) { printf("i3 FAIL CreateDescriptorHeap SRV %08x\n", (unsigned)hr); return 1; }
    u32 sinc = dev->lpVtbl->GetDescriptorHandleIncrementSize(dev, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE srv[2];
    D3D12_GPU_DESCRIPTOR_HANDLE srgpu[2];
    srv[0].ptr = srvheap->lpVtbl->GetCPUDescriptorHandleForHeapStart(srvheap);
    srgpu[0].ptr = srvheap->lpVtbl->GetGPUDescriptorHandleForHeapStart(srvheap);
    srv[1].ptr = srv[0].ptr + sinc;
    srgpu[1].ptr = srgpu[0].ptr + sinc;

    ID3D12Resource *bb[2] = {0, 0};
    for (u32 i = 0; i < 2; i++) {
        hr = sc->lpVtbl->GetBuffer(sc, i, &IID_ID3D12Resource, (void **)&bb[i]);
        if (hr || !bb[i]) { printf("i3 FAIL GetBuffer %u %08x\n", (unsigned)i, (unsigned)hr); return 1; }
        hr = dev->lpVtbl->CreateRenderTargetView(dev, bb[i], 0, rtv[i]);
        if (hr) { printf("i3 FAIL CreateRenderTargetView %u %08x\n", (unsigned)i, (unsigned)hr); return 1; }
    }

    /* the depth target: the surface the far cube has to lose to */
    ID3D12Resource *dt = texture(dev, 240, 160, DXGI_FORMAT_D32_FLOAT, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    if (!dt) return 1;
    hr = dev->lpVtbl->CreateDepthStencilView(dev, dt, 0, dsv);
    if (hr) { printf("i3 FAIL CreateDepthStencilView %08x\n", (unsigned)hr); return 1; }
    printf("i3 depth 240 x 160 format 40\n");

    /* The root signature: sixteen constants in b0 (the matrix, a push constant on Vulkan), then a
     * table whose one range is t0.  The static sampler names s0, which is what pairs the table's
     * binding with an immutable sampler instead of a second bound object. */
    D3D12_DESCRIPTOR_RANGE range;
    zero(&range, sizeof range);
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = 1;
    range.BaseShaderRegister = 0;
    range.RegisterSpace = 0;
    range.OffsetInDescriptorsFromTableStart = 0;

    D3D12_ROOT_PARAMETER pr[2];
    zero(pr, sizeof pr);
    pr[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    pr[0].Constants.ShaderRegister = 0;
    pr[0].Constants.RegisterSpace = 0;
    pr[0].Constants.Num32BitValues = 16;
    pr[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    pr[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    pr[1].DescriptorTable.NumDescriptorRanges = 1;
    pr[1].DescriptorTable.pDescriptorRanges = &range;
    pr[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_STATIC_SAMPLER_DESC sam;
    zero(&sam, sizeof sam);
    sam.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
    sam.AddressU = sam.AddressV = sam.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sam.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    sam.BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
    sam.MinLOD = 0.0f; sam.MaxLOD = 0.0f;
    sam.ShaderRegister = 0;
    sam.RegisterSpace = 0;
    sam.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_ROOT_SIGNATURE_DESC rsd;
    zero(&rsd, sizeof rsd);
    rsd.NumParameters = 2;
    rsd.pParameters = pr;
    rsd.NumStaticSamplers = 1;
    rsd.pStaticSamplers = &sam;
    rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ID3D10Blob *rsblob = 0, *rserr = 0;
    hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, (void **)&rsblob, (void **)&rserr);
    if (hr || !rsblob) { printf("i3 FAIL SerializeRootSignature %08x\n", (unsigned)hr); return 1; }
    const void *rsbytes = (const void *)rsblob->lpVtbl->GetBufferPointer(rsblob);
    u64 rslen = rsblob->lpVtbl->GetBufferSize(rsblob);
    ID3D12RootSignature *rs = 0;
    hr = dev->lpVtbl->CreateRootSignature(dev, 0, rsbytes, rslen, &IID_ID3D12RootSignature, (void **)&rs);
    if (hr || !rs) { printf("i3 FAIL CreateRootSignature %08x\n", (unsigned)hr); return 1; }
    printf("i3 root signature %u bytes, %u parameter(s)\n", (unsigned)rslen, 2u);

    D3D12_INPUT_ELEMENT_DESC el[2];
    zero(el, sizeof el);
    el[0].SemanticName = "POSITION"; el[0].Format = DXGI_FORMAT_R32G32B32_FLOAT;
    el[0].InputSlot = 0; el[0].AlignedByteOffset = 0;
    el[0].InputClassification = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
    el[1].SemanticName = "TEXCOORD"; el[1].Format = DXGI_FORMAT_R32G32_FLOAT;
    el[1].InputSlot = 0; el[1].AlignedByteOffset = 12;
    el[1].InputClassification = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd;
    zero(&pd, sizeof pd);
    pd.pRootSignature = rs;
    pd.VS.pShaderBytecode = i3_vs_dxil; pd.VS.BytecodeLength = i3_vs_dxil_len;
    pd.PS.pShaderBytecode = i3_ps_dxil; pd.PS.BytecodeLength = i3_ps_dxil_len;
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    /* Back faces are culled, which is the state Direct3D 12's zeroed rasteriser descriptor asks
     * for and the one this cube's winding was emitted for: the face the camera sees is the +z
     * quad, and the -z quad behind it is dropped rather than drawn over it mirrored. */
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
    pd.RasterizerState.DepthClipEnable = 1;
    pd.DepthStencilState.DepthEnable = TRUE;
    pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
    pd.InputLayout.pInputElementDescs = el;
    pd.InputLayout.NumElements = 2;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    pd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    pd.SampleDesc.Count = 1;
    ID3D12PipelineState *pso = 0;
    hr = dev->lpVtbl->CreateGraphicsPipelineState(dev, &pd, &IID_ID3D12PipelineState, (void **)&pso);
    if (hr || !pso) { printf("i3 FAIL CreateGraphicsPipelineState %08x\n", (unsigned)hr); return 1; }
    printf("i3 pipeline vs %u bytes ps %u bytes\n", (unsigned)i3_vs_dxil_len, (unsigned)i3_ps_dxil_len);

    /* the vertex buffer, on the upload heap, written through Map */
    D3D12_HEAP_PROPERTIES hp;
    zero(&hp, sizeof hp);
    hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC rb;
    zero(&rb, sizeof rb);
    rb.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rb.Width = sizeof CUBE;
    rb.Height = 1;
    rb.DepthOrArraySize = 1;
    rb.MipLevels = 1;
    rb.Format = DXGI_FORMAT_UNKNOWN;
    rb.SampleDesc.Count = 1;
    rb.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource *vb = 0;
    hr = dev->lpVtbl->CreateCommittedResource(dev, &hp, D3D12_HEAP_FLAG_NONE, &rb,
                                              D3D12_RESOURCE_STATE_GENERIC_READ, 0,
                                              &IID_ID3D12Resource, (void **)&vb);
    if (hr || !vb) { printf("i3 FAIL CreateCommittedResource vertex %08x\n", (unsigned)hr); return 1; }
    void *p = 0;
    hr = vb->lpVtbl->Map(vb, 0, 0, &p);
    if (hr || !p) { printf("i3 FAIL Map vertex %08x\n", (unsigned)hr); return 1; }
    for (unsigned i = 0; i < sizeof CUBE; i++) ((u8 *)p)[i] = ((const u8 *)CUBE)[i];
    vb->lpVtbl->Unmap(vb, 0, 0);
    D3D12_VERTEX_BUFFER_VIEW vbv;
    vbv.BufferLocation = vb->lpVtbl->GetGPUVirtualAddress(vb);
    vbv.SizeInBytes = (u32)sizeof CUBE;
    vbv.StrideInBytes = (u32)sizeof(vert);
    printf("i3 vertex buffer %u bytes, stride %u, at %llx\n", vbv.SizeInBytes, vbv.StrideInBytes,
           (unsigned long long)vbv.BufferLocation);

    /* An identity index buffer, 36 16-bit indices: the far cube is drawn through it with
     * DrawIndexedInstanced, so the rung exercises indexed geometry as well as the same 36 vertices -
     * and the frame it produces has to be the frame the non-indexed draw made. */
    static const u16 IDX[36] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,
                                18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35};
    D3D12_RESOURCE_DESC ibd;
    zero(&ibd, sizeof ibd);
    ibd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    ibd.Width = sizeof IDX;
    ibd.Height = 1;
    ibd.DepthOrArraySize = 1;
    ibd.MipLevels = 1;
    ibd.Format = DXGI_FORMAT_UNKNOWN;
    ibd.SampleDesc.Count = 1;
    ibd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource *ibuf = 0;
    hr = dev->lpVtbl->CreateCommittedResource(dev, &hp, D3D12_HEAP_FLAG_NONE, &ibd,
                                              D3D12_RESOURCE_STATE_GENERIC_READ, 0,
                                              &IID_ID3D12Resource, (void **)&ibuf);
    if (hr || !ibuf) { printf("i3 FAIL CreateCommittedResource indices %08x\n", (unsigned)hr); return 1; }
    hr = ibuf->lpVtbl->Map(ibuf, 0, 0, &p);
    if (hr || !p) { printf("i3 FAIL Map indices %08x\n", (unsigned)hr); return 1; }
    for (unsigned i = 0; i < sizeof IDX; i++) ((u8 *)p)[i] = ((const u8 *)IDX)[i];
    ibuf->lpVtbl->Unmap(ibuf, 0, 0);
    D3D12_INDEX_BUFFER_VIEW ibv;
    ibv.BufferLocation = ibuf->lpVtbl->GetGPUVirtualAddress(ibuf);
    ibv.SizeInBytes = (u32)sizeof IDX;
    ibv.Format = DXGI_FORMAT_R16_UINT;

    /* The upload buffer the two textures are copied out of: 256-byte rows, the pitch a placed
     * footprint names, at 0 (the 2x2 face, two rows) and 512 (the 1x1 white texel). */
    D3D12_RESOURCE_DESC ub;
    zero(&ub, sizeof ub);
    ub.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    ub.Width = 768;
    ub.Height = 1;
    ub.DepthOrArraySize = 1;
    ub.MipLevels = 1;
    ub.Format = DXGI_FORMAT_UNKNOWN;
    ub.SampleDesc.Count = 1;
    ub.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource *up = 0;
    hr = dev->lpVtbl->CreateCommittedResource(dev, &hp, D3D12_HEAP_FLAG_NONE, &ub,
                                              D3D12_RESOURCE_STATE_GENERIC_READ, 0,
                                              &IID_ID3D12Resource, (void **)&up);
    if (hr || !up) { printf("i3 FAIL CreateCommittedResource upload %08x\n", (unsigned)hr); return 1; }
    hr = up->lpVtbl->Map(up, 0, 0, &p);
    if (hr || !p) { printf("i3 FAIL Map upload %08x\n", (unsigned)hr); return 1; }
    {
        u8 *px = (u8 *)p;
        for (unsigned i = 0; i < 768; i++) px[i] = 0;
        /* (0,0) red, (1,0) green, (0,1) blue, (1,1) yellow - h3's face, byte for byte */
        px[0] = 255; px[1] = 0;   px[2] = 0;   px[3] = 255;
        px[4] = 0;   px[5] = 255; px[6] = 0;   px[7] = 255;
        px[256] = 0;   px[257] = 0;   px[258] = 255; px[259] = 255;
        px[260] = 255; px[261] = 255; px[262] = 0;   px[263] = 255;
        /* the far cube's single white texel */
        px[512] = 255; px[513] = 255; px[514] = 255; px[515] = 255;
    }
    up->lpVtbl->Unmap(up, 0, 0);

    ID3D12Resource *tx[2];
    tx[0] = texture(dev, 2, 2, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_STATE_COPY_DEST);
    tx[1] = texture(dev, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_STATE_COPY_DEST);
    if (!tx[0] || !tx[1]) return 1;
    for (int i = 0; i < 2; i++) {
        hr = dev->lpVtbl->CreateShaderResourceView(dev, tx[i], 0, srv[i]);
        if (hr) { printf("i3 FAIL CreateShaderResourceView %d %08x\n", i, (unsigned)hr); return 1; }
    }
    printf("i3 textures 2x2 and 1x1, nearest\n");

    ID3D12CommandAllocator *al = 0;
    hr = dev->lpVtbl->CreateCommandAllocator(dev, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator,
                                             (void **)&al);
    if (hr || !al) { printf("i3 FAIL CreateCommandAllocator %08x\n", (unsigned)hr); return 1; }
    ID3D12GraphicsCommandList *list = 0;
    hr = dev->lpVtbl->CreateCommandList(dev, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, al, 0,
                                        &IID_ID3D12GraphicsCommandList, (void **)&list);
    if (hr || !list) { printf("i3 FAIL CreateCommandList %08x\n", (unsigned)hr); return 1; }
    list->lpVtbl->Close(list);

    ID3D12Fence *fence = 0;
    hr = dev->lpVtbl->CreateFence(dev, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence);
    if (hr || !fence) { printf("i3 FAIL CreateFence %08x\n", (unsigned)hr); return 1; }

    /* The upload pass: two copies out of the row-pitched buffer, then the barrier that makes both
     * textures something a pixel shader may read.  A program does this once; the frames after it
     * only sample. */
    al->lpVtbl->Reset(al);
    list->lpVtbl->Reset(list, al, 0);
    upload(list, tx[0], up, 0, 2, 2, 256);
    upload(list, tx[1], up, 512, 1, 1, 256);
    barrier(list, tx[0], D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    barrier(list, tx[1], D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    hr = list->lpVtbl->Close(list);
    if (hr) { printf("i3 FAIL upload Close %08x\n", (unsigned)hr); return 1; }
    {
        void *cl = list;
        q->lpVtbl->ExecuteCommandLists(q, 1, &cl);
        q->lpVtbl->Signal(q, fence, 1);
        if (fence->lpVtbl->GetCompletedValue(fence) < 1) { printf("i3 FAIL fence after upload\n"); return 1; }
    }

    static const float clear[4] = {0x10 / 255.0f, 0x18 / 255.0f, 0x20 / 255.0f, 1.0f};
    D3D12_VIEWPORT vp = {0.0f, 0.0f, 240.0f, 160.0f, 0.0f, 1.0f};
    D3D12_RECT sr = {0, 0, 240, 160};
    for (u32 f = 0; f < 2; f++) {
        u32 i = sc->lpVtbl->GetCurrentBackBufferIndex(sc);
        if (i != f) { printf("i3 FAIL back buffer index %u on frame %u\n", (unsigned)i, (unsigned)f); return 1; }
        hr = al->lpVtbl->Reset(al);
        if (hr) { printf("i3 FAIL allocator Reset %08x\n", (unsigned)hr); return 1; }
        hr = list->lpVtbl->Reset(list, al, 0);
        if (hr) { printf("i3 FAIL list Reset %08x\n", (unsigned)hr); return 1; }
        barrier(list, bb[i], D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        list->lpVtbl->OMSetRenderTargets(list, 1, &rtv[i], 0, &dsv);
        list->lpVtbl->ClearRenderTargetView(list, rtv[i], clear, 0, 0);
        list->lpVtbl->ClearDepthStencilView(list, dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, 0);
        list->lpVtbl->RSSetViewports(list, 1, &vp);
        list->lpVtbl->RSSetScissorRects(list, 1, &sr);
        list->lpVtbl->SetGraphicsRootSignature(list, rs);
        list->lpVtbl->SetPipelineState(list, pso);
        list->lpVtbl->SetDescriptorHeaps(list, 1, (void *const *)&srvheap);
        list->lpVtbl->IASetPrimitiveTopology(list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->lpVtbl->IASetVertexBuffers(list, 0, 1, &vbv);
        list->lpVtbl->IASetIndexBuffer(list, &ibv);

        /* the near cube, then the far one - the order that makes the depth test the only thing
         * keeping the far one out of the near one's face */
        for (int pass = 0; pass < 2; pass++) {
            float m[16];
            matrix(m, pass ? 0.95f : 0.60f, pass ? 0.20f : -0.20f);
            list->lpVtbl->SetGraphicsRoot32BitConstants(list, 0, 16, m, 0);
            list->lpVtbl->SetGraphicsRootDescriptorTable(list, 1, srgpu[pass]);
            /* the near cube from the vertex buffer, the far one through its indices */
            if (pass == 0) list->lpVtbl->DrawInstanced(list, 36, 1, 0, 0);
            else list->lpVtbl->DrawIndexedInstanced(list, 36, 1, 0, 0, 0);
        }
        barrier(list, bb[i], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        hr = list->lpVtbl->Close(list);
        if (hr) { printf("i3 FAIL list Close %08x\n", (unsigned)hr); return 1; }
        {
            void *cl = list;
            q->lpVtbl->ExecuteCommandLists(q, 1, &cl);
            q->lpVtbl->Signal(q, fence, f + 2);
            if (fence->lpVtbl->GetCompletedValue(fence) < f + 2) {
                printf("i3 FAIL fence %llu after frame %u\n",
                       (unsigned long long)fence->lpVtbl->GetCompletedValue(fence), (unsigned)f);
                return 1;
            }
        }
        hr = sc->lpVtbl->Present(sc, 1, 0);
        if (hr) { printf("i3 FAIL Present %u %08x\n", (unsigned)f, (unsigned)hr); return 1; }
    }
    printf("i3 drew 36 vertices twice on 2 buffers\n");
    printf("i3 indexed draw 36 x 16-bit indices\n");
    printf("i3 ok\n");
    DestroyWindow(h);
    return 0;
}

int _fltused = 0;
void mainCRTStartup(void) {
    ExitProcess((u32)main());
}
