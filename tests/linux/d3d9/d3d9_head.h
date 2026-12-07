/* The part of Direct3D 9 a test program needs, written out rather than pulled from mingw: the
 * structures it passes by value, and the types behind them. The interfaces themselves are generated
 * (tools/gen_d3d9_h.py) from the same table that generates the runtime's vtables, so a slot cannot
 * drift between the header a fixture compiles against and the thunk that answers it.
 *
 * Sizes and offsets are the 64-bit Windows ones: D3DPRESENT_PARAMETERS carries a 64-bit HWND, which
 * is why the runtime reads its tail at dword 11 rather than dword 10.
 */
#pragma once
/* A Direct3D 9 program includes <windows.h> for these; here the Direct3D header is the whole SDK, so
 * the two constants windows.h would have brought in are here, guarded so a real windows.h still wins. */
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32;
typedef unsigned long long u64; typedef long long i64; typedef int i32;
typedef short i16;
typedef u32 DWORD; typedef u32 UINT; typedef int BOOL; typedef int INT; typedef void *LPVOID;
typedef unsigned long ULONG; typedef void *HWND; typedef void *HANDLE; typedef void *HMONITOR;
typedef void *HDC; typedef u32 D3DCOLOR; typedef u32 FOURCC;
typedef const void *REFIID; typedef const void *REFGUID; typedef u32 D3DFORMAT;
typedef int D3DDEVTYPE, D3DPOOL, D3DPRIMITIVETYPE, D3DRENDERSTATETYPE, D3DTEXTURESTAGESTATETYPE,
    D3DSAMPLERSTATETYPE, D3DTRANSFORMSTATETYPE, D3DFILLMODE, D3DSHADEMODE, D3DCULL, D3DBLEND, D3DBLENDOP,
    D3DCMPFUNC, D3DTEXTUREOP, D3DTEXTUREFILTERTYPE, D3DTEXTUREADDRESS, D3DSTATEBLOCKTYPE, D3DSWAPEFFECT,
    D3DBACKBUFFER_TYPE, D3DMULTISAMPLE_TYPE, D3DCUBEMAP_FACES, D3DRESOURCETYPE, D3DQUERYTYPE, D3DSTENCILOP,
    D3DTEXTURETRANSFORMFLAGS, D3DZBUFFERTYPE, D3DSWAPEFFECTT, D3DCOLORVALUE_T;

#ifndef DAISY_WIN32_RECT
typedef struct { i32 l, t, r, b; } RECT;
#endif
typedef struct RGNDATA RGNDATA;
typedef struct { u8 peRed, peGreen, peBlue, peFlags; } PALETTEENTRY;
typedef struct { u32 StartVertexOffsetWidth, StartVertexOffsetHeight, Width, Height, Stride, Basis; u32 Degree; } D3DRECTPATCH_INFO;
typedef struct { u32 StartVertexOffset, NumVertices; u32 Degree; } D3DTRIPATCH_INFO;
typedef struct IDirect3DVolume9 IDirect3DVolume9;
typedef struct IDirect3DBaseTexture9 IDirect3DBaseTexture9;
#ifndef DAISY_WIN32_RECT
typedef struct { i32 x, y; } POINT;
#endif
typedef struct { u32 x, y, w, h; } D3DRECT;
typedef struct { float m[4][4]; } D3DMATRIX;
typedef struct { float r, g, b, a; } D3DCOLORVALUE;
typedef struct { float x, y, z; } D3DVECTOR;
typedef struct { D3DCOLORVALUE diffuse, ambient, specular, emissive; float power; } D3DMATERIAL9;
typedef struct {
    D3DCOLORVALUE diffuse, specular, ambient; float position[3], direction[3], range, falloff, attenuation0, attenuation1,
        attenuation2; float theta, phi; u32 type;
} D3DLIGHT9;
typedef struct { u32 w, h; D3DFORMAT fmt; u32 refresh; } D3DDISPLAYMODE;
typedef struct { u32 x, y, w, h; float minz, maxz; } D3DVIEWPORT9;
typedef struct { u32 adapter, devtype, pad; HWND focus; u32 flags; } D3DDEVICE_CREATION_PARAMETERS;
/* The fields a real program names (BackBufferWidth, hDeviceWindow, EnableAutoDepthStencil, ...) beside
 * the short names the fixtures here use, in anonymous unions so both spellings address the same dword
 * and the layout stays the one the runtime reads by offset. */
typedef struct {
    union { u32 w; u32 BackBufferWidth; };
    union { u32 h; u32 BackBufferHeight; };
    union { u32 fmt; u32 BackBufferFormat; };
    union { u32 count; u32 BackBufferCount; };
    union { u32 ms; u32 MultiSampleType; };
    union { u32 msq; u32 MultiSampleQuality; };
    union { u32 swap; u32 SwapEffect; };
    union { HWND hwnd; HWND hDeviceWindow; };
    union { u32 windowed; BOOL Windowed; };
    union { u32 autods; BOOL EnableAutoDepthStencil; };
    union { u32 dsfmt; D3DFORMAT AutoDepthStencilFormat; };
    union { u32 flags; u32 Flags; };
    union { u32 refresh; u32 FullScreen_RefreshRateInHz; };
    union { u32 interval; u32 PresentationInterval; };
} D3DPRESENT_PARAMETERS;
#ifndef FAILED
#define FAILED(hr) (((HRESULT)(hr)) < 0)
#endif
#ifndef SUCCEEDED
#define SUCCEEDED(hr) (((HRESULT)(hr)) >= 0)
#endif
typedef struct { u32 w, h, fmt, pool, ms, msq, usage; } D3DSURFACE_DESC;
typedef struct { union { u32 pitch; u32 Pitch; }; union { void *bits; void *pBits; }; } D3DLOCKED_RECT;
typedef struct { u32 size, usage, fvf, pool; } D3DVERTEXBUFFER_DESC;
typedef struct { u32 size, usage, fmt, pool; } D3DINDEXBUFFER_DESC;
typedef struct { u16 stream, offset, type, method, usage, usageindex; } D3DVERTEXELEMENT9;
typedef struct { u32 size; u8 data[300]; } D3DCAPS9;     /* 304 bytes, as the runtime fills them */
typedef struct { u8 size[1100]; } D3DADAPTER_IDENTIFIER9;
typedef struct { u32 fmt, type, pool, ms, msq, usage, w, h, d; } D3DVOLUME_DESC;
typedef struct { i32 l, t, r, b, zmin, zmax; } D3DCLIPSTATUS9;
typedef struct { u16 red[256], green[256], blue[256]; } D3DGAMMARAMP;
typedef struct { BOOL InVBlank; u32 ScanLine; } D3DRASTER_STATUS;
typedef struct { u32 x, y, z; } D3DBOX;
typedef struct { u32 pitch, slicepitch; void *bits; } D3DLOCKED_BOX;
