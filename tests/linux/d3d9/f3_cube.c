/* f3: a textured spinning cube, drawn by the program's own vertex and pixel shaders.
 *
 * This is the rung that proves the bake path: the two shaders below are D3D9 assembly, assembled to
 * bytecode by tools/d9v_asm.py at build time, handed to CreateVertexShader/CreatePixelShader exactly
 * as a real program hands over bytecode it compiled. The runtime translates neither of them - a learn
 * run records the bytecode and tools/d9v_bake.py turns it into SPIR-V, so a program whose shaders
 * were never recorded draws nothing and says so on stderr.
 *
 * The picture is a cube whose six faces sample a 4x4 checker through the pixel shader's sampler, with
 * the pixel shader multiplying the sample by its own constant c0. The projection is orthographic on
 * purpose: an orthographic view of a unit cube at yaw 0 is exactly the rectangle x=45..195,
 * y=30..130 in a 240x160 frame, so the test can demand exact texel colours inside it instead of
 * tolerances. Two cameras are therefore meaningful and both are exercised:
 *
 *   yaw 0     the front face fills that rectangle. Every sample inside it must be one of the two
 *             checker colours, and both must be present - a flat fill, a pink texture or a black
 *             frame all fail. x=25 and x=215 are background.
 *   yaw 45    the cube's silhouette widens to x=14..226, so x=25 and x=215 become cube: the frame
 *             changed because the transform reached the shader, not because the clear colour did.
 *
 * The cube turns 45 degrees per frame, and F3_FRAMES says how many frames to present (default 2), so
 * the last frame - the one Present reads back - sits at yaw 45*(frames-1). The rotation is one fixed
 * matrix multiplied frame after frame rather than a trig call per frame: the same numbers every run,
 * on every machine, which is what makes an exact pixel gate possible at all. The knob is not called
 * DAISY_something because the runtime keeps its own DAISY_* out of the environment a Windows program
 * sees (w64/crt.c, env_mac): a fixture that could read the runtime's settings would be a hole, not a
 * feature.
 */
#include "win32mini.h"
#include "d3d9.h"
#include "f3_shaders.inc"          /* f3_cube_vs_vs / f3_cube_ps_ps, from tests/linux/d3d9/shaders */

_Static_assert(sizeof(D3DPRESENT_PARAMETERS) == 64, "D3DPRESENT_PARAMETERS is 64 bytes on 64-bit Windows");
_Static_assert(sizeof(D3DVERTEXELEMENT9) == 12, "D3DVERTEXELEMENT9 is six uint16s");

static const wchar16 CLASS[] = {'D','a','i','s','y','D','3','D',0};
static const wchar16 TITLE[] = {'d','a','i','s','y',' ','d','3','d','9',' ','f','3',0};

#define BACKGROUND 0xff101820u
#define CHECK_A    0xffe04020u        /* orange, and in a checker, exactly one of the two colours */
#define CHECK_B    0xff2040e0u        /* blue */

/* POSITION (FLOAT3, offset 0) then TEXCOORD0 (FLOAT2, offset 12): the declaration below says so,
 * and the vertex shader's dcl_position v0 / dcl_texcoord0 v1 read it at those two locations. */
typedef struct { float x, y, z, u, v; } V;

/* six faces, four corners each, counter-clockwise seen from outside; face i owns vertices 4i..4i+3 */
static const V cube[24] = {
    /* front  z = -1 */ {-1,-1,-1, 0,1}, { 1,-1,-1, 1,1}, { 1, 1,-1, 1,0}, {-1, 1,-1, 0,0},
    /* back   z = +1 */ { 1,-1, 1, 0,1}, {-1,-1, 1, 1,1}, {-1, 1, 1, 1,0}, { 1, 1, 1, 0,0},
    /* left   x = -1 */ {-1,-1, 1, 0,1}, {-1,-1,-1, 1,1}, {-1, 1,-1, 1,0}, {-1, 1, 1, 0,0},
    /* right  x = +1 */ { 1,-1,-1, 0,1}, { 1,-1, 1, 1,1}, { 1, 1, 1, 1,0}, { 1, 1,-1, 0,0},
    /* top    y = +1 */ {-1, 1,-1, 0,1}, { 1, 1,-1, 1,1}, { 1, 1, 1, 1,0}, {-1, 1, 1, 0,0},
    /* bottom y = -1 */ {-1,-1, 1, 0,1}, { 1,-1, 1, 1,1}, { 1,-1,-1, 1,0}, {-1,-1,-1, 0,0},
};
static const u16 cube_idx[36] = {
    0,1,2, 0,2,3,   4,5,6, 4,6,7,   8,9,10, 8,10,11,
    12,13,14, 12,14,15,   16,17,18, 16,18,19,   20,21,22, 20,22,23,
};

/* row-vector 4x4 multiply, the convention D3D9 stores matrices in (p' = p * M) */
static void mul(float o[16], const float a[16], const float b[16]) {
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a[i * 4 + k] * b[k * 4 + j];
            o[i * 4 + j] = s;
        }
}

/* Shader constants are the transpose of the matrix a D3D9 program keeps: m4x4 computes
 * dst.x = dot(src, c0), so the c registers must hold the matrix's *columns*. Every D3D9 program
 * that uploads a matrix to a shader does this transpose; SetTransform is the one place the API
 * does it for you, and this fixture never uses SetTransform because it runs its own shaders. */
static void transpose(float o[16], const float m[16]) {
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) o[i * 4 + j] = m[j * 4 + i];
}

static LRESULT __stdcall wndproc(HWND h, u32 m, WPARAM wp, LPARAM lp) {
    if (m == WM_CLOSE) { DestroyWindow(h); return 0; }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, wp, lp);
}

/* a decimal integer from the environment, or dflt when the variable is absent or not a number */
static int envi(const char *n, int dflt) {
    const char *s = getenv(n);
    if (!s || !*s) return dflt;
    int v = 0;
    for (; *s >= '0' && *s <= '9'; s++) v = v * 10 + (*s - '0');
    return v;
}

/* OrthoLH(3.2, 3.2, 1, 10) * a view that pushes the cube 3 units down +z: the unit cube's front
 * face lands exactly on clip x = +-0.625, y = +-0.625, i.e. pixels 45..195 by 30..130 of 240x160. */
static const float VIEW[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,3,1};
static const float PROJ[16] = {0.625f,0,0,0, 0,0.625f,0,0, 0,0,0.11111111f,0, 0,0,-0.11111111f,1};

int main(void) {
    WNDCLASSEXW wc;
    for (unsigned i = 0; i < sizeof wc; i++) ((u8 *)&wc)[i] = 0;
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = (void *)wndproc;
    wc.hbrBackground = CreateSolidBrush(0x000000);
    wc.lpszClassName = CLASS;
    if (!RegisterClassExW(&wc)) { printf("f3 FAIL RegisterClass\n"); return 1; }
    HWND h = CreateWindowExW(0, CLASS, TITLE, WS_OVERLAPPEDWINDOW, 40, 40, 240, 160, 0, 0, 0, 0);
    if (!h) { printf("f3 FAIL CreateWindow\n"); return 1; }

    IDirect3D9 *d3d = Direct3DCreate9(32);
    if (!d3d) { printf("f3 FAIL Direct3DCreate9\n"); return 1; }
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
    if (hr != 0 || !dev) { printf("f3 FAIL CreateDevice %#x\n", (unsigned)hr); return 1; }
    printf("f3 device %dx%d\n", (int)pp.w, (int)pp.h);

    /* ---- the checker the pixel shader samples: 64x64, 16-pixel blocks, two exact colours -------- */
    IDirect3DTexture9 *tex = 0;
    hr = dev->lpVtbl->CreateTexture(dev, 64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, 0);
    if (hr != 0 || !tex) { printf("f3 FAIL CreateTexture %#x\n", (unsigned)hr); return 1; }
    D3DLOCKED_RECT lr;
    lr.pitch = 0; lr.bits = 0;
    hr = tex->lpVtbl->LockRect(tex, 0, &lr, 0, 0);
    if (hr != 0 || !lr.bits) { printf("f3 FAIL LockRect %#x\n", (unsigned)hr); return 1; }
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            u32 c = (((x / 16) + (y / 16)) & 1) ? CHECK_B : CHECK_A;
            *(u32 *)((u8 *)lr.bits + y * (int)lr.pitch + x * 4) = c;
        }
    tex->lpVtbl->UnlockRect(tex, 0);
    if (dev->lpVtbl->SetTexture(dev, 0, (IDirect3DBaseTexture9 *)tex) != 0) { printf("f3 FAIL SetTexture\n"); return 1; }
    /* POINT on all three: a texel centre is exactly a texel colour, which is what makes an exact
       pixel gate legitimate. CLAMP keeps the face's border texels from bleeding across the edge. */
    dev->lpVtbl->SetSamplerState(dev, 0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->lpVtbl->SetSamplerState(dev, 0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    dev->lpVtbl->SetSamplerState(dev, 0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->lpVtbl->SetSamplerState(dev, 0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->lpVtbl->SetSamplerState(dev, 0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);

    /* ---- the geometry -------------------------------------------------------------------------- */
    IDirect3DVertexDeclaration9 *decl = 0;
    static const D3DVERTEXELEMENT9 elems[] = {
        {0, 0,  D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0},
        {0, 12, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0},
        {0xff, 0, 0, 0, 0, 0},                       /* D3DDECL_END */
    };
    hr = dev->lpVtbl->CreateVertexDeclaration(dev, elems, &decl);
    if (hr != 0 || !decl) { printf("f3 FAIL CreateVertexDeclaration %#x\n", (unsigned)hr); return 1; }

    IDirect3DVertexBuffer9 *vb = 0;
    hr = dev->lpVtbl->CreateVertexBuffer(dev, sizeof cube, 0, 0, D3DPOOL_MANAGED, &vb, 0);
    if (hr != 0 || !vb) { printf("f3 FAIL CreateVertexBuffer %#x\n", (unsigned)hr); return 1; }
    void *locked = 0;
    hr = vb->lpVtbl->Lock(vb, 0, 0, &locked, 0);
    if (hr != 0 || !locked) { printf("f3 FAIL Lock %#x\n", (unsigned)hr); return 1; }
    for (unsigned i = 0; i < sizeof cube / sizeof cube[0]; i++) ((V *)locked)[i] = cube[i];
    vb->lpVtbl->Unlock(vb);

    IDirect3DIndexBuffer9 *ib = 0;
    hr = dev->lpVtbl->CreateIndexBuffer(dev, sizeof cube_idx, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib, 0);
    if (hr != 0 || !ib) { printf("f3 FAIL CreateIndexBuffer %#x\n", (unsigned)hr); return 1; }
    locked = 0;
    hr = ib->lpVtbl->Lock(ib, 0, 0, &locked, 0);
    if (hr != 0 || !locked) { printf("f3 FAIL index Lock %#x\n", (unsigned)hr); return 1; }
    for (unsigned i = 0; i < sizeof cube_idx / sizeof cube_idx[0]; i++) ((u16 *)locked)[i] = cube_idx[i];
    ib->lpVtbl->Unlock(ib);

    /* ---- the program's own shaders, compiled by tools/d9v_asm.py and baked at build time -------- */
    IDirect3DVertexShader9 *vs = 0;
    hr = dev->lpVtbl->CreateVertexShader(dev, f3_cube_vs_vs, &vs);
    if (hr != 0 || !vs) { printf("f3 FAIL CreateVertexShader %#x\n", (unsigned)hr); return 1; }
    IDirect3DPixelShader9 *ps = 0;
    hr = dev->lpVtbl->CreatePixelShader(dev, f3_cube_ps_ps, &ps);
    if (hr != 0 || !ps) { printf("f3 FAIL CreatePixelShader %#x\n", (unsigned)hr); return 1; }
    hr = dev->lpVtbl->SetVertexShader(dev, vs);
    if (hr != 0) { printf("f3 FAIL SetVertexShader %#x\n", (unsigned)hr); return 1; }
    hr = dev->lpVtbl->SetPixelShader(dev, ps);
    if (hr != 0) { printf("f3 FAIL SetPixelShader %#x\n", (unsigned)hr); return 1; }
    hr = dev->lpVtbl->SetVertexDeclaration(dev, decl);
    if (hr != 0) { printf("f3 FAIL SetVertexDeclaration %#x\n", (unsigned)hr); return 1; }

    /* white: the shader's own `mul r0, r0, c0` proves the pixel constant block arrived, because a
       block that never arrived is zeroes and the frame would be black inside the cube */
    {
        const float white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        hr = dev->lpVtbl->SetPixelShaderConstantF(dev, 0, white, 1);
        if (hr != 0) { printf("f3 FAIL SetPixelShaderConstantF %#x\n", (unsigned)hr); return 1; }
    }

    dev->lpVtbl->SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE);
    dev->lpVtbl->SetRenderState(dev, D3DRS_LIGHTING, 0);
    dev->lpVtbl->SetRenderState(dev, D3DRS_ZENABLE, 1);
    dev->lpVtbl->SetRenderState(dev, D3DRS_ZWRITEENABLE, 1);
    dev->lpVtbl->SetStreamSource(dev, 0, vb, 0, sizeof(V));
    dev->lpVtbl->SetIndices(dev, ib);

    /* 45 degrees a frame, multiplied in: no trig, so frame N's yaw is exactly N*45 on every run */
    const float step45[16] = {0.70710678f, 0, -0.70710678f, 0,
                              0, 1, 0, 0,
                              0.70710678f, 0, 0.70710678f, 0,
                              0, 0, 0, 1};
    float world[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    int frames = envi("F3_FRAMES", 2);
    if (frames < 1) frames = 1;
    if (frames > 8) frames = 8;

    for (int f = 0; f < frames; f++) {
        float wvp[16], tmp[16], uploaded[16];
        mul(tmp, world, VIEW);
        mul(wvp, tmp, PROJ);
        transpose(uploaded, wvp);
        hr = dev->lpVtbl->SetVertexShaderConstantF(dev, 0, uploaded, 4);
        if (hr != 0) { printf("f3 FAIL SetVertexShaderConstantF %#x\n", (unsigned)hr); return 1; }

        hr = dev->lpVtbl->Clear(dev, 0, 0, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_XRGB(0x10, 0x18, 0x20), 1.0f, 0);
        if (hr != 0) { printf("f3 FAIL Clear %#x\n", (unsigned)hr); return 1; }
        if (dev->lpVtbl->BeginScene(dev) != 0) { printf("f3 FAIL BeginScene\n"); return 1; }
        hr = dev->lpVtbl->DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, 0, 0, 24, 0, 12);
        if (hr != 0) { printf("f3 FAIL DrawIndexedPrimitive %#x\n", (unsigned)hr); return 1; }
        if (dev->lpVtbl->EndScene(dev) != 0) { printf("f3 FAIL EndScene\n"); return 1; }
        hr = dev->lpVtbl->Present(dev, 0, 0, 0, 0);
        if (hr != 0) { printf("f3 FAIL Present %#x\n", (unsigned)hr); return 1; }
        printf("f3 frame %d yaw %d\n", f, f * 45);
        mul(tmp, world, step45);          /* next frame's world: one more 45-degree turn */
        for (int i = 0; i < 16; i++) world[i] = tmp[i];
    }
    printf("f3 drew %d frames of a textured cube, 2 shaders from the bake table\n", frames);

    ib->lpVtbl->Release(ib);
    vb->lpVtbl->Release(vb);
    decl->lpVtbl->Release(decl);
    ps->lpVtbl->Release(ps);
    vs->lpVtbl->Release(vs);
    tex->lpVtbl->Release(tex);
    dev->lpVtbl->Release(dev);
    d3d->lpVtbl->Release(d3d);
    DestroyWindow(h);
    printf("f3 ok\n");
    return 0;
}

/* D3D9 passes floats by value (Clear's Z), which makes the compiler reference _fltused */
int _fltused = 0;
void mainCRTStartup(void) { int r = main(); ExitProcess((u32)r); }
