/* f2: the triangle - three fills, all three ways a D3D9 program can hand vertices to a device.
 *
 * The image is three bands, and each band is drawn by a different path so a failure names itself:
 *
 *   0..48    DrawPrimitiveUP, FVF XYZ|DIFFUSE          red, left half
 *            DrawPrimitive through a stream source     green, right half - so the seam at x=120
 *                                                      proves both landed where they were put
 *   48..96   DrawPrimitiveUP, coloured vertices         one triangle, red/green/blue: the middle
 *            (a gradient, so the interpolation is read  band only has the triangle, so its three
 *             back, not just the paint)                 corners are checked within a tolerance
 *   96..160  CreateIndexBuffer + DrawIndexedPrimitive   blue, full width
 *
 * Every band's colours are the vertex colours, so a band's interior is one exact value that the
 * pixel check can demand; only the gradient's corners need a tolerance, and they are checked where
 * the barycentric weight is ~1 so the tolerance stays small.
 */
#include "win32mini.h"
#include "d3d9.h"

_Static_assert(sizeof(D3DPRESENT_PARAMETERS) == 64, "D3DPRESENT_PARAMETERS is 64 bytes on 64-bit Windows");

static const wchar16 CLASS[] = {'D','a','i','s','y','D','3','D',0};
static const wchar16 TITLE[] = {'d','a','i','s','y',' ','d','3','d','9',' ','f','2',0};

#define RED   0xffc81e28u
#define GREEN 0xff1e9e4au
#define BLUE  0xff2050c8u

typedef struct { float x, y, z; u32 c; } V;

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    if (m == WM_CLOSE) { DestroyWindow(h); return 0; }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, wp, lp);
}

/* two triangles covering a clip-space rectangle, all one colour: a flat fill with an exact value */
static void rect(V out[6], float x0, float y0, float x1, float y1, u32 c) {
    V v[6] = {{x0, y0, 0.5f, c}, {x1, y0, 0.5f, c}, {x0, y1, 0.5f, c},
              {x1, y0, 0.5f, c}, {x1, y1, 0.5f, c}, {x0, y1, 0.5f, c}};
    for (int i = 0; i < 6; i++) out[i] = v[i];
}

int main(void) {
    WNDCLASSEXW wc;
    for (unsigned i = 0; i < sizeof wc; i++) ((u8 *)&wc)[i] = 0;
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = CreateSolidBrush(0x000000);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("f2 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, TITLE, WS_OVERLAPPEDWINDOW, 40, 40, 240, 160, 0, 0, 0, 0);
    if (!h) { printf("f2 FAIL CreateWindow\n"); return 1; }

    IDirect3D9 *d3d = Direct3DCreate9(32);
    if (!d3d) { printf("f2 FAIL Direct3DCreate9\n"); return 1; }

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
    if (hr != 0 || !dev) { printf("f2 FAIL CreateDevice %#x\n", (unsigned)hr); return 1; }
    printf("f2 device %dx%d\n", (int)pp.w, (int)pp.h);

    hr = dev->lpVtbl->Clear(dev, 0, 0, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_XRGB(0, 0, 0), 1.0f, 0);
    if (hr != 0) { printf("f2 FAIL Clear %#x\n", (unsigned)hr); return 1; }
    if (dev->lpVtbl->BeginScene(dev) != 0) { printf("f2 FAIL BeginScene\n"); return 1; }

    const DWORD fvf = D3DFVF_XYZ | D3DFVF_DIFFUSE;

    /* 1. DrawPrimitiveUP: the left half of the top band, straight from the stack */
    V up[6];
    rect(up, -1.0f, 1.0f, 0.0f, 0.4f, RED);
    hr = dev->lpVtbl->SetFVF(dev, fvf);
    if (hr != 0) { printf("f2 FAIL SetFVF %#x\n", (unsigned)hr); return 1; }
    hr = dev->lpVtbl->DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 2, up, sizeof(V));
    if (hr != 0) { printf("f2 FAIL DrawPrimitiveUP %#x\n", (unsigned)hr); return 1; }

    /* 2. a vertex buffer, locked, filled, unlocked, then DrawPrimitive from stream 0 */
    IDirect3DVertexBuffer9 *vb = 0;
    hr = dev->lpVtbl->CreateVertexBuffer(dev, 6 * sizeof(V), 0, fvf, D3DPOOL_DEFAULT, &vb, 0);
    if (hr != 0 || !vb) { printf("f2 FAIL CreateVertexBuffer %#x\n", (unsigned)hr); return 1; }
    void *locked = 0;
    hr = vb->lpVtbl->Lock(vb, 0, 0, &locked, 0);
    if (hr != 0 || !locked) { printf("f2 FAIL Lock %#x\n", (unsigned)hr); return 1; }
    rect((V *)locked, 0.0f, 1.0f, 1.0f, 0.4f, GREEN);
    vb->lpVtbl->Unlock(vb);
    hr = dev->lpVtbl->SetStreamSource(dev, 0, vb, 0, sizeof(V));
    if (hr != 0) { printf("f2 FAIL SetStreamSource %#x\n", (unsigned)hr); return 1; }
    hr = dev->lpVtbl->DrawPrimitive(dev, D3DPT_TRIANGLELIST, 0, 2);
    if (hr != 0) { printf("f2 FAIL DrawPrimitive %#x\n", (unsigned)hr); return 1; }

    /* 3. a gradient triangle in the middle band: three vertex colours, nothing else */
    V grad[3] = {{-1.0f, 0.4f, 0.5f, RED}, {1.0f, 0.4f, 0.5f, GREEN}, {0.0f, -0.2f, 0.5f, BLUE}};
    hr = dev->lpVtbl->DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 1, grad, sizeof(V));
    if (hr != 0) { printf("f2 FAIL DrawPrimitiveUP gradient %#x\n", (unsigned)hr); return 1; }

    /* 4. an index buffer: 16-bit indices, DrawIndexedPrimitive */
    IDirect3DVertexBuffer9 *vb2 = 0;
    hr = dev->lpVtbl->CreateVertexBuffer(dev, 6 * sizeof(V), 0, fvf, D3DPOOL_DEFAULT, &vb2, 0);
    if (hr != 0 || !vb2) { printf("f2 FAIL CreateVertexBuffer 2 %#x\n", (unsigned)hr); return 1; }
    locked = 0;
    hr = vb2->lpVtbl->Lock(vb2, 0, 0, &locked, 0);
    if (hr != 0 || !locked) { printf("f2 FAIL Lock 2 %#x\n", (unsigned)hr); return 1; }
    {
        V v[6];
        rect(v, -1.0f, -0.2f, 1.0f, -1.0f, BLUE);
        for (int i = 0; i < 6; i++) ((V *)locked)[i] = v[i];
    }
    vb2->lpVtbl->Unlock(vb2);

    IDirect3DIndexBuffer9 *ib = 0;
    hr = dev->lpVtbl->CreateIndexBuffer(dev, 6 * sizeof(u16), 0, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &ib, 0);
    if (hr != 0 || !ib) { printf("f2 FAIL CreateIndexBuffer %#x\n", (unsigned)hr); return 1; }
    locked = 0;
    hr = ib->lpVtbl->Lock(ib, 0, 0, &locked, 0);
    if (hr != 0 || !locked) { printf("f2 FAIL index Lock %#x\n", (unsigned)hr); return 1; }
    {
        static const u16 idx[6] = {0, 1, 2, 3, 4, 5};
        for (int i = 0; i < 6; i++) ((u16 *)locked)[i] = idx[i];
    }
    ib->lpVtbl->Unlock(ib);

    hr = dev->lpVtbl->SetStreamSource(dev, 0, vb2, 0, sizeof(V));
    if (hr != 0) { printf("f2 FAIL SetStreamSource 2 %#x\n", (unsigned)hr); return 1; }
    hr = dev->lpVtbl->SetIndices(dev, ib);
    if (hr != 0) { printf("f2 FAIL SetIndices %#x\n", (unsigned)hr); return 1; }
    hr = dev->lpVtbl->DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, 0, 0, 6, 0, 2);
    if (hr != 0) { printf("f2 FAIL DrawIndexedPrimitive %#x\n", (unsigned)hr); return 1; }

    if (dev->lpVtbl->EndScene(dev) != 0) { printf("f2 FAIL EndScene\n"); return 1; }
    hr = dev->lpVtbl->Present(dev, 0, 0, 0, 0);
    if (hr != 0) { printf("f2 FAIL Present %#x\n", (unsigned)hr); return 1; }
    printf("f2 drew 4 fills, 2 through UP, 1 locked VB, 1 locked index buffer\n");

    ib->lpVtbl->Release(ib);
    vb2->lpVtbl->Release(vb2);
    vb->lpVtbl->Release(vb);
    dev->lpVtbl->Release(dev);
    d3d->lpVtbl->Release(d3d);
    DestroyWindow(h);
    printf("f2 ok\n");
    return 0;
}

/* D3D9 passes floats by value (Clear's Z), which makes the compiler reference _fltused */
int _fltused = 0;
void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
