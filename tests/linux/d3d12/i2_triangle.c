/* i2: a triangle, drawn through state the program made itself.
 *
 * What this rung adds to i1 is every object a draw needs: a root signature serialised by the
 * program and created from its blob, a pipeline state object whose two shader blobs are DXIL the
 * bake converted to SPIR-V at build time, an upload-heap vertex buffer written through Map, and the
 * list calls that bind and draw them - SetGraphicsRootSignature, SetPipelineState,
 * IASetVertexBuffers, IASetPrimitiveTopology, RSSetViewports, RSSetScissorRects, DrawInstanced.
 *
 * The triangle is small and red in the middle of a 0x336699 field: the centre must be red and the
 * four corners must still be the clear colour, so a draw that never happened, a pipeline that drew
 * a full-screen quad, or a vertex buffer whose contents were not read all fail the same check.
 *
 * Two frames on two buffers, as in i1, and the judged frame is the second: a backend that left the
 * image in a layout the next frame cannot draw from fails here and not in a program.
 */
#include "win32mini.h"
#include "d3d12.h"
#include "d12v_shaders.h"

_Static_assert(sizeof(D3D12_GRAPHICS_PIPELINE_STATE_DESC) == 656, "the pipeline descriptor is 656 bytes");
_Static_assert(__builtin_offsetof(D3D12_GRAPHICS_PIPELINE_STATE_DESC, InputLayout) == 552, "input layout at 552");
_Static_assert(__builtin_offsetof(D3D12_GRAPHICS_PIPELINE_STATE_DESC, PrimitiveTopologyType) == 572, "topology at 572");
_Static_assert(sizeof(D3D12_ROOT_SIGNATURE_DESC) == 40, "the root signature descriptor is 40 bytes");
_Static_assert(sizeof(D3D12_INPUT_ELEMENT_DESC) == 32, "an input element is 32 bytes");
_Static_assert(sizeof(D3D12_VERTEX_BUFFER_VIEW) == 16, "a vertex buffer view is 16 bytes");
_Static_assert(sizeof(D3D12_VIEWPORT) == 24, "a viewport is 24 bytes");

static const wchar16 CLASS[] = {'D','a','i','s','y','D','1','2','i','2',0};
static const wchar16 TITLE[] = {'d','a','i','s','y',' ','d','3','d','1','2',' ','i','2',0};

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

/* One vertex: a position the shader reads at location 0 and a colour it reads at location 1. */
typedef struct { float x, y, z; u32 rgba; } Vtx;

static const Vtx TRI[3] = {
    /* All three the same colour: the interpolation a per-vertex palette would test is rung i3's
     * textured cube; what i2 has to prove is that these three positions reached the rasteriser. */
    {-0.6f, -0.6f, 0.0f, 0xff0000ffu},
    { 0.6f, -0.6f, 0.0f, 0xff0000ffu},
    { 0.0f,  0.6f, 0.0f, 0xff0000ffu},
};

int main(void) {
    WNDCLASSEXW wc;
    zero(&wc, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = CreateSolidBrush(0x000000);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("i2 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, TITLE, WS_OVERLAPPEDWINDOW, 40, 40, 240, 160, 0, 0, 0, 0);
    if (!h) { printf("i2 FAIL CreateWindow\n"); return 1; }
    ShowWindow(h, 1);

    IDXGIFactory4 *fac = 0;
    HRESULT hr = CreateDXGIFactory2(0, &IID_IDXGIFactory4, (void **)&fac);
    if (hr || !fac) { printf("i2 FAIL CreateDXGIFactory2 %08x\n", (unsigned)hr); return 1; }

    ID3D12Device *dev = 0;
    hr = D3D12CreateDevice(0, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&dev);
    if (hr || !dev) { printf("i2 FAIL D3D12CreateDevice %08x\n", (unsigned)hr); return 1; }

    D3D12_COMMAND_QUEUE_DESC qd;
    zero(&qd, sizeof qd);
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ID3D12CommandQueue *q = 0;
    hr = dev->lpVtbl->CreateCommandQueue(dev, &qd, &IID_ID3D12CommandQueue, (void **)&q);
    if (hr || !q) { printf("i2 FAIL CreateCommandQueue %08x\n", (unsigned)hr); return 1; }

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
    if (hr || !sc1) { printf("i2 FAIL CreateSwapChainForHwnd %08x\n", (unsigned)hr); return 1; }
    IDXGISwapChain3 *sc = 0;
    if (sc1->lpVtbl->QueryInterface(sc1, &IID_IDXGISwapChain3, (void **)&sc) || !sc) {
        printf("i2 FAIL QueryInterface IDXGISwapChain3\n"); return 1;
    }

    D3D12_DESCRIPTOR_HEAP_DESC hd;
    zero(&hd, sizeof hd);
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = 2;
    ID3D12DescriptorHeap *heap = 0;
    hr = dev->lpVtbl->CreateDescriptorHeap(dev, &hd, &IID_ID3D12DescriptorHeap, (void **)&heap);
    if (hr || !heap) { printf("i2 FAIL CreateDescriptorHeap %08x\n", (unsigned)hr); return 1; }
    u32 inc = dev->lpVtbl->GetDescriptorHandleIncrementSize(dev, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv[2];
    rtv[0].ptr = heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(heap);
    rtv[1].ptr = rtv[0].ptr + inc;

    ID3D12Resource *bb[2] = {0, 0};
    for (u32 i = 0; i < 2; i++) {
        hr = sc->lpVtbl->GetBuffer(sc, i, &IID_ID3D12Resource, (void **)&bb[i]);
        if (hr || !bb[i]) { printf("i2 FAIL GetBuffer %u %08x\n", (unsigned)i, (unsigned)hr); return 1; }
        hr = dev->lpVtbl->CreateRenderTargetView(dev, bb[i], 0, rtv[i]);
        if (hr) { printf("i2 FAIL CreateRenderTargetView %u %08x\n", (unsigned)i, (unsigned)hr); return 1; }
    }

    /* The root signature: no parameters, one static-free descriptor, and the flag that says the
     * input assembler may feed the shaders.  No static samplers, so nothing to bind and nothing for
     * the layout to hold. */
    D3D12_ROOT_SIGNATURE_DESC rsd;
    zero(&rsd, sizeof rsd);
    rsd.NumParameters = 0;
    rsd.pParameters = 0;
    rsd.NumStaticSamplers = 0;
    rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ID3D10Blob *rsblob = 0, *rserr = 0;
    hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, (void **)&rsblob, (void **)&rserr);
    if (hr || !rsblob) { printf("i2 FAIL SerializeRootSignature %08x\n", (unsigned)hr); return 1; }
    const void *rsbytes = (const void *)rsblob->lpVtbl->GetBufferPointer(rsblob);
    u64 rslen = rsblob->lpVtbl->GetBufferSize(rsblob);
    ID3D12RootSignature *rs = 0;
    hr = dev->lpVtbl->CreateRootSignature(dev, 0, rsbytes, rslen, &IID_ID3D12RootSignature, (void **)&rs);
    if (hr || !rs) { printf("i2 FAIL CreateRootSignature %08x\n", (unsigned)hr); return 1; }
    printf("i2 root signature %u bytes, %u parameter(s)\n", (unsigned)rslen, 0u);

    D3D12_INPUT_ELEMENT_DESC el[2];
    zero(el, sizeof el);
    el[0].SemanticName = "POSITION"; el[0].Format = DXGI_FORMAT_R32G32B32_FLOAT;
    el[0].InputSlot = 0; el[0].AlignedByteOffset = 0;
    el[0].InputClassification = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
    el[1].SemanticName = "COLOR"; el[1].Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    el[1].InputSlot = 0; el[1].AlignedByteOffset = 12;
    el[1].InputClassification = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;

    /* The pipeline state.  BlendState zeroed means blending off and a write mask of 0, which writes
     * no colour at all, so the mask is set the way a program must; the rasteriser culls nothing so
     * the triangle's winding is not what this rung is testing. */
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd;
    zero(&pd, sizeof pd);
    pd.pRootSignature = rs;
    pd.VS.pShaderBytecode = i2_vs_dxil; pd.VS.BytecodeLength = i2_vs_dxil_len;
    pd.PS.pShaderBytecode = i2_ps_dxil; pd.PS.BytecodeLength = i2_ps_dxil_len;
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = 1;
    pd.InputLayout.pInputElementDescs = el;
    pd.InputLayout.NumElements = 2;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    pd.SampleDesc.Count = 1;
    ID3D12PipelineState *pso = 0;
    hr = dev->lpVtbl->CreateGraphicsPipelineState(dev, &pd, &IID_ID3D12PipelineState, (void **)&pso);
    if (hr || !pso) { printf("i2 FAIL CreateGraphicsPipelineState %08x\n", (unsigned)hr); return 1; }
    printf("i2 pipeline vs %u bytes ps %u bytes\n", (unsigned)i2_vs_dxil_len, (unsigned)i2_ps_dxil_len);

    /* The vertex buffer, on the upload heap, written through Map: the only path a Direct3D 12
     * program has to put data where a draw can read it. */
    D3D12_HEAP_PROPERTIES hp;
    zero(&hp, sizeof hp);
    hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC rb;
    zero(&rb, sizeof rb);
    rb.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rb.Width = sizeof TRI;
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
    if (hr || !vb) { printf("i2 FAIL CreateCommittedResource %08x\n", (unsigned)hr); return 1; }
    void *p = 0;
    hr = vb->lpVtbl->Map(vb, 0, 0, &p);
    if (hr || !p) { printf("i2 FAIL Map %08x\n", (unsigned)hr); return 1; }
    for (unsigned i = 0; i < sizeof TRI; i++) ((u8 *)p)[i] = ((const u8 *)TRI)[i];
    vb->lpVtbl->Unmap(vb, 0, 0);
    D3D12_VERTEX_BUFFER_VIEW vbv;
    vbv.BufferLocation = vb->lpVtbl->GetGPUVirtualAddress(vb);
    vbv.SizeInBytes = (u32)sizeof TRI;
    vbv.StrideInBytes = (u32)sizeof(Vtx);
    printf("i2 vertex buffer %u bytes, stride %u, at %llx\n", vbv.SizeInBytes, vbv.StrideInBytes,
           (unsigned long long)vbv.BufferLocation);

    ID3D12CommandAllocator *al = 0;
    hr = dev->lpVtbl->CreateCommandAllocator(dev, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator,
                                             (void **)&al);
    if (hr || !al) { printf("i2 FAIL CreateCommandAllocator %08x\n", (unsigned)hr); return 1; }
    ID3D12GraphicsCommandList *list = 0;
    hr = dev->lpVtbl->CreateCommandList(dev, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, al, 0,
                                        &IID_ID3D12GraphicsCommandList, (void **)&list);
    if (hr || !list) { printf("i2 FAIL CreateCommandList %08x\n", (unsigned)hr); return 1; }
    list->lpVtbl->Close(list);

    ID3D12Fence *fence = 0;
    hr = dev->lpVtbl->CreateFence(dev, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence);
    if (hr || !fence) { printf("i2 FAIL CreateFence %08x\n", (unsigned)hr); return 1; }

    static const float clear[4] = {0.2f, 0.4f, 0.6f, 1.0f};      /* 33 66 99 */
    D3D12_VIEWPORT vp = {0.0f, 0.0f, 240.0f, 160.0f, 0.0f, 1.0f};
    D3D12_RECT sr = {0, 0, 240, 160};
    for (u32 f = 0; f < 2; f++) {
        u32 i = sc->lpVtbl->GetCurrentBackBufferIndex(sc);
        if (i != f) { printf("i2 FAIL back buffer index %u on frame %u\n", (unsigned)i, (unsigned)f); return 1; }
        hr = al->lpVtbl->Reset(al);
        if (hr) { printf("i2 FAIL allocator Reset %08x\n", (unsigned)hr); return 1; }
        hr = list->lpVtbl->Reset(list, al, 0);
        if (hr) { printf("i2 FAIL list Reset %08x\n", (unsigned)hr); return 1; }
        barrier(list, bb[i], D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        list->lpVtbl->OMSetRenderTargets(list, 1, &rtv[i], 0, 0);
        list->lpVtbl->ClearRenderTargetView(list, rtv[i], clear, 0, 0);
        list->lpVtbl->SetGraphicsRootSignature(list, rs);
        list->lpVtbl->SetPipelineState(list, pso);
        list->lpVtbl->IASetPrimitiveTopology(list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->lpVtbl->IASetVertexBuffers(list, 0, 1, &vbv);
        list->lpVtbl->RSSetViewports(list, 1, &vp);
        list->lpVtbl->RSSetScissorRects(list, 1, &sr);
        list->lpVtbl->DrawInstanced(list, 3, 1, 0, 0);
        barrier(list, bb[i], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        hr = list->lpVtbl->Close(list);
        if (hr) { printf("i2 FAIL list Close %08x\n", (unsigned)hr); return 1; }
        void *cl = list;
        q->lpVtbl->ExecuteCommandLists(q, 1, &cl);
        q->lpVtbl->Signal(q, fence, f + 1);
        if (fence->lpVtbl->GetCompletedValue(fence) < f + 1) {
            printf("i2 FAIL fence %llu after frame %u\n",
                   (unsigned long long)fence->lpVtbl->GetCompletedValue(fence), (unsigned)f);
            return 1;
        }
        hr = sc->lpVtbl->Present(sc, 1, 0);
        if (hr) { printf("i2 FAIL Present %u %08x\n", (unsigned)f, (unsigned)hr); return 1; }
    }
    printf("i2 drew 3 vertices on 2 buffers\n");
    printf("i2 ok\n");
    DestroyWindow(h);
    return 0;
}

void mainCRTStartup(void) {
    ExitProcess((u32)main());
}
