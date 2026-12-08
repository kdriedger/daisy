/* i1: D3D12CreateDevice, an IDXGIFactory swap chain, a render target descriptor heap, a command
 * allocator and list, ClearRenderTargetView on the current back buffer, and Present - judged from
 * the pixels that survived the trip through Vulkan.
 *
 * The window is the phase-4 SDL3 window and each back buffer is a Vulkan image; Present reads the
 * buffer it just presented back into the window's pixels, DAISY_SHOT writes that to a PNG, and
 * pngcheck.py judges it. Two frames, because the second is the one that would expose a layout the
 * first left in the wrong state.
 *
 * The shape is the one Direct3D 12 forces: a queue, a list that is reset, recorded, closed and
 * executed, and a fence. The colour differs per frame, so a backend that showed the wrong buffer -
 * or the same buffer twice - cannot pass by clearing once and copying twice.
 */
#include "win32mini.h"
#include "d3d12.h"

_Static_assert(sizeof(DXGI_SWAP_CHAIN_DESC1) == 48, "DXGI_SWAP_CHAIN_DESC1 is 48 bytes on 64-bit Windows");
_Static_assert(__builtin_offsetof(DXGI_SWAP_CHAIN_DESC1, Format) == 8, "the format follows the extent");
_Static_assert(__builtin_offsetof(DXGI_SWAP_CHAIN_DESC1, BufferCount) == 28, "the buffer count at 28");
_Static_assert(__builtin_offsetof(DXGI_SWAP_CHAIN_DESC1, SwapEffect) == 36, "the swap effect at 36");
_Static_assert(__builtin_offsetof(D3D12_RESOURCE_DESC, Width) == 16, "Width follows an eight-byte Alignment");
_Static_assert(__builtin_offsetof(D3D12_RESOURCE_BARRIER, Transition) == 8, "the transition starts at 8");
_Static_assert(sizeof(D3D12_GRAPHICS_PIPELINE_STATE_DESC) == 656, "the pipeline descriptor is 656 bytes");
_Static_assert(__builtin_offsetof(D3D12_GRAPHICS_PIPELINE_STATE_DESC, BlendState) == 120, "blend at 120");
_Static_assert(__builtin_offsetof(D3D12_GRAPHICS_PIPELINE_STATE_DESC, RTVFormats) == 580, "formats at 580");
_Static_assert(sizeof(((ID3D12Device *)0)->lpVtbl->CreateCommandQueue) == 8, "a vtable slot is a pointer");
_Static_assert(sizeof(((IDXGISwapChain3 *)0)->lpVtbl->Present) == 8, "a vtable slot is a pointer");

static const wchar16 CLASS[] = {'D','a','i','s','y','D','1','2',0};
static const wchar16 TITLE[] = {'d','a','i','s','y',' ','d','3','d','1','2',' ','i','1',0};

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

int main(void) {
    WNDCLASSEXW wc;
    zero(&wc, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = CreateSolidBrush(0x000000);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("i1 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, TITLE, WS_OVERLAPPEDWINDOW, 40, 40, 240, 160, 0, 0, 0, 0);
    if (!h) { printf("i1 FAIL CreateWindow\n"); return 1; }
    ShowWindow(h, 1);

    IDXGIFactory4 *fac = 0;
    HRESULT hr = CreateDXGIFactory2(0, &IID_IDXGIFactory4, (void **)&fac);
    if (hr || !fac) { printf("i1 FAIL CreateDXGIFactory2 %08x\n", (unsigned)hr); return 1; }

    ID3D12Device *dev = 0;
    hr = D3D12CreateDevice(0, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&dev);
    if (hr || !dev) { printf("i1 FAIL D3D12CreateDevice %08x\n", (unsigned)hr); return 1; }
    printf("i1 device nodes %u\n", (unsigned)dev->lpVtbl->GetNodeCount(dev));
    if (dev->lpVtbl->GetNodeCount(dev) != 1) { printf("i1 FAIL node count\n"); return 1; }

    D3D12_COMMAND_QUEUE_DESC qd;
    zero(&qd, sizeof qd);
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ID3D12CommandQueue *q = 0;
    hr = dev->lpVtbl->CreateCommandQueue(dev, &qd, &IID_ID3D12CommandQueue, (void **)&q);
    if (hr || !q) { printf("i1 FAIL CreateCommandQueue %08x\n", (unsigned)hr); return 1; }

    /* A flip-model swap chain, two buffers: buffer 0 is shown by the first Present and buffer 1 by
     * the second, so which image reaches the window is part of what this rung proves. */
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
    if (hr || !sc1) { printf("i1 FAIL CreateSwapChainForHwnd %08x\n", (unsigned)hr); return 1; }
    IDXGISwapChain3 *sc = 0;
    if (sc1->lpVtbl->QueryInterface(sc1, &IID_IDXGISwapChain3, (void **)&sc) || !sc) {
        printf("i1 FAIL QueryInterface IDXGISwapChain3\n"); return 1;
    }
    printf("i1 swap chain 240 x 160 format 28 buffers 2\n");

    D3D12_DESCRIPTOR_HEAP_DESC hd;
    zero(&hd, sizeof hd);
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = 2;
    ID3D12DescriptorHeap *heap = 0;
    hr = dev->lpVtbl->CreateDescriptorHeap(dev, &hd, &IID_ID3D12DescriptorHeap, (void **)&heap);
    if (hr || !heap) { printf("i1 FAIL CreateDescriptorHeap %08x\n", (unsigned)hr); return 1; }
    u32 inc = dev->lpVtbl->GetDescriptorHandleIncrementSize(dev, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv[2];
    rtv[0].ptr = heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(heap);
    rtv[1].ptr = rtv[0].ptr + inc;
    printf("i1 heap rtv increment %u\n", (unsigned)inc);

    ID3D12Resource *bb[2] = {0, 0};
    for (u32 i = 0; i < 2; i++) {
        hr = sc->lpVtbl->GetBuffer(sc, i, &IID_ID3D12Resource, (void **)&bb[i]);
        if (hr || !bb[i]) { printf("i1 FAIL GetBuffer %u %08x\n", (unsigned)i, (unsigned)hr); return 1; }
        hr = dev->lpVtbl->CreateRenderTargetView(dev, bb[i], 0, rtv[i]);
        if (hr) { printf("i1 FAIL CreateRenderTargetView %u %08x\n", (unsigned)i, (unsigned)hr); return 1; }
    }

    ID3D12CommandAllocator *al = 0;
    hr = dev->lpVtbl->CreateCommandAllocator(dev, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator,
                                             (void **)&al);
    if (hr || !al) { printf("i1 FAIL CreateCommandAllocator %08x\n", (unsigned)hr); return 1; }
    ID3D12GraphicsCommandList *list = 0;
    hr = dev->lpVtbl->CreateCommandList(dev, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, al, 0,
                                        &IID_ID3D12GraphicsCommandList, (void **)&list);
    if (hr || !list) { printf("i1 FAIL CreateCommandList %08x\n", (unsigned)hr); return 1; }
    list->lpVtbl->Close(list);

    ID3D12Fence *fence = 0;
    hr = dev->lpVtbl->CreateFence(dev, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence);
    if (hr || !fence) { printf("i1 FAIL CreateFence %08x\n", (unsigned)hr); return 1; }

    static const float col[2][4] = {
        {0.12f, 0.45f, 0.85f, 1.0f},          /* 1f 73 d9 - the first frame, never judged */
        {0.12f, 0.75f, 0.38f, 1.0f},          /* 1f bf 61 - the second, judged */
    };
    for (u32 f = 0; f < 2; f++) {
        u32 i = sc->lpVtbl->GetCurrentBackBufferIndex(sc);
        if (i != f) { printf("i1 FAIL back buffer index %u on frame %u\n", (unsigned)i, (unsigned)f); return 1; }
        hr = al->lpVtbl->Reset(al);
        if (hr) { printf("i1 FAIL allocator Reset %08x\n", (unsigned)hr); return 1; }
        hr = list->lpVtbl->Reset(list, al, 0);
        if (hr) { printf("i1 FAIL list Reset %08x\n", (unsigned)hr); return 1; }
        barrier(list, bb[i], D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        list->lpVtbl->OMSetRenderTargets(list, 1, &rtv[i], 0, 0);
        list->lpVtbl->ClearRenderTargetView(list, rtv[i], col[f], 0, 0);
        barrier(list, bb[i], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        hr = list->lpVtbl->Close(list);
        if (hr) { printf("i1 FAIL list Close %08x\n", (unsigned)hr); return 1; }
        void *cl = list;                      /* the queue takes command lists, plural */
        q->lpVtbl->ExecuteCommandLists(q, 1, &cl);
        q->lpVtbl->Signal(q, fence, f + 1);
        if (fence->lpVtbl->GetCompletedValue(fence) < f + 1) {
            printf("i1 FAIL fence %llu after frame %u\n",
                   (unsigned long long)fence->lpVtbl->GetCompletedValue(fence), (unsigned)f);
            return 1;
        }
        hr = sc->lpVtbl->Present(sc, 1, 0);
        if (hr) { printf("i1 FAIL Present %u %08x\n", (unsigned)f, (unsigned)hr); return 1; }
    }
    printf("i1 presented 2 frames\n");
    printf("i1 ok\n");
    DestroyWindow(h);
    return 0;
}

/* The PE's entry point. d3d11's fixtures spell it this way for the same reason: the subsystem is
 * WINDOWS, so the image starts at mainCRTStartup, not at main. */
void mainCRTStartup(void) {
    ExitProcess((u32)main());
}
