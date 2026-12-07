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

/* everything below is generated by tools/gen_d3d9_h.py */
/* Direct3D 9 constants. */
#define CONST const
#define MAKEFOURCC(a,b,c,d) ((unsigned)((a) | ((b) << 8) | ((c) << 16) | ((d) << 24)))
#define D3D_OK 0
#define D3DERR_INVALIDCALL 0x8876086Cu
#define D3DERR_NOTAVAILABLE 0x8876086Au
#define D3DADAPTER_DEFAULT 0
#define D3DCOLOR_ARGB(a,r,g,b) ((D3DCOLOR)((((a)&0xffu)<<24)|(((r)&0xffu)<<16)|(((g)&0xffu)<<8)|((b)&0xffu)))
#define D3DCOLOR_RGBA(r,g,b,a) D3DCOLOR_ARGB(a,r,g,b)
#define D3DCOLOR_XRGB(r,g,b) D3DCOLOR_ARGB(0xff,r,g,b)
typedef int HRESULT;
#define D3D_SDK_VERSION 32
enum {
    D3DFMT_UNKNOWN = 0,
    D3DFMT_R8G8B8 = 20,
    D3DFMT_A8R8G8B8 = 21,
    D3DFMT_X8R8G8B8 = 22,
    D3DFMT_R5G6B5 = 23,
    D3DFMT_X1R5G5B5 = 24,
    D3DFMT_A1R5G5B5 = 25,
    D3DFMT_A4R4G4B4 = 26,
    D3DFMT_R3G3B2 = 27,
    D3DFMT_A8 = 28,
    D3DFMT_A8R3G3B2 = 29,
    D3DFMT_X4R4G4B4 = 30,
    D3DFMT_A2B10G10R10 = 31,
    D3DFMT_A8B8G8R8 = 32,
    D3DFMT_X8B8G8R8 = 33,
    D3DFMT_G16R16 = 34,
    D3DFMT_A2R10G10B10 = 35,
    D3DFMT_A16B16G16R16 = 36,
    D3DFMT_A8P8 = 40,
    D3DFMT_P8 = 41,
    D3DFMT_L8 = 50,
    D3DFMT_A8L8 = 51,
    D3DFMT_A4L4 = 52,
    D3DFMT_V8U8 = 60,
    D3DFMT_L6V5U5 = 61,
    D3DFMT_X8L8V8U8 = 62,
    D3DFMT_Q8W8V8U8 = 63,
    D3DFMT_V16U16 = 64,
    D3DFMT_A2W10V10U10 = 67,
    D3DFMT_UYVY = MAKEFOURCC('U', 'Y', 'V', 'Y'),
    D3DFMT_R8G8_B8G8 = MAKEFOURCC('R', 'G', 'B', 'G'),
    D3DFMT_YUY2 = MAKEFOURCC('Y', 'U', 'Y', '2'),
    D3DFMT_G8R8_G8B8 = MAKEFOURCC('G', 'R', 'G', 'B'),
    D3DFMT_DXT1 = MAKEFOURCC('D', 'X', 'T', '1'),
    D3DFMT_DXT2 = MAKEFOURCC('D', 'X', 'T', '2'),
    D3DFMT_DXT3 = MAKEFOURCC('D', 'X', 'T', '3'),
    D3DFMT_DXT4 = MAKEFOURCC('D', 'X', 'T', '4'),
    D3DFMT_DXT5 = MAKEFOURCC('D', 'X', 'T', '5'),
    D3DFMT_D16_LOCKABLE = 70,
    D3DFMT_D32 = 71,
    D3DFMT_D15S1 = 73,
    D3DFMT_D24S8 = 75,
    D3DFMT_D24X8 = 77,
    D3DFMT_D24X4S4 = 79,
    D3DFMT_D16 = 80,
    D3DFMT_D32F_LOCKABLE = 82,
    D3DFMT_D24FS8 = 83,
    D3DFMT_S8_LOCKABLE = 85,
    D3DFMT_VERTEXDATA = 100,
    D3DFMT_INDEX16 = 101,
    D3DFMT_INDEX32 = 102,
    D3DFMT_Q16W16V16U16 = 110,
    D3DFMT_MULTI2_ARGB8 = MAKEFOURCC('M','E','T','1'),
    D3DFMT_G16R16F = 112,
    D3DFMT_A16B16G16R16F = 113,
    D3DFMT_G32R32F = 115,
    D3DFMT_A32B32G32R32F = 116,
    D3DFMT_CxV8U8 = 117
};
enum {
    D3DPOOL_DEFAULT = 0,
    D3DPOOL_MANAGED = 1,
    D3DPOOL_SYSTEMMEM = 2,
    D3DPOOL_SCRATCH = 3
};
enum {
    D3DPT_POINTLIST = 1,
    D3DPT_LINELIST = 2,
    D3DPT_LINESTRIP = 3,
    D3DPT_TRIANGLELIST = 4,
    D3DPT_TRIANGLESTRIP = 5,
    D3DPT_TRIANGLEFAN = 6
};
enum {
    D3DRS_ZENABLE = 7,
    D3DRS_FILLMODE = 8,
    D3DRS_SHADEMODE = 9,
    D3DRS_ZWRITEENABLE = 14,
    D3DRS_ALPHATESTENABLE = 15,
    D3DRS_LASTPIXEL = 16,
    D3DRS_SRCBLEND = 19,
    D3DRS_DESTBLEND = 20,
    D3DRS_CULLMODE = 22,
    D3DRS_ZFUNC = 23,
    D3DRS_ALPHAREF = 24,
    D3DRS_ALPHAFUNC = 25,
    D3DRS_DITHERENABLE = 26,
    D3DRS_ALPHABLENDENABLE = 27,
    D3DRS_FOGENABLE = 28,
    D3DRS_SPECULARENABLE = 29,
    D3DRS_FOGCOLOR = 34,
    D3DRS_FOGTABLEMODE = 35,
    D3DRS_FOGSTART = 36,
    D3DRS_FOGEND = 37,
    D3DRS_FOGDENSITY = 38,
    D3DRS_RANGEFOGENABLE = 48,
    D3DRS_STENCILENABLE = 52,
    D3DRS_STENCILFAIL = 53,
    D3DRS_STENCILZFAIL = 54,
    D3DRS_STENCILPASS = 55,
    D3DRS_STENCILFUNC = 56,
    D3DRS_STENCILREF = 57,
    D3DRS_STENCILMASK = 58,
    D3DRS_STENCILWRITEMASK = 59,
    D3DRS_TEXTUREFACTOR = 60,
    D3DRS_WRAP0 = 128,
    D3DRS_WRAP1 = 129,
    D3DRS_WRAP2 = 130,
    D3DRS_WRAP3 = 131,
    D3DRS_WRAP4 = 132,
    D3DRS_WRAP5 = 133,
    D3DRS_WRAP6 = 134,
    D3DRS_WRAP7 = 135,
    D3DRS_CLIPPING = 136,
    D3DRS_LIGHTING = 137,
    D3DRS_AMBIENT = 139,
    D3DRS_FOGVERTEXMODE = 140,
    D3DRS_COLORVERTEX = 141,
    D3DRS_LOCALVIEWER = 142,
    D3DRS_NORMALIZENORMALS = 143,
    D3DRS_DIFFUSEMATERIALSOURCE = 145,
    D3DRS_SPECULARMATERIALSOURCE = 146,
    D3DRS_AMBIENTMATERIALSOURCE = 147,
    D3DRS_EMISSIVEMATERIALSOURCE = 148,
    D3DRS_VERTEXBLEND = 151,
    D3DRS_CLIPPLANEENABLE = 152,
    D3DRS_POINTSIZE = 154,
    D3DRS_POINTSIZE_MIN = 155,
    D3DRS_POINTSPRITEENABLE = 156,
    D3DRS_POINTSCALEENABLE = 157,
    D3DRS_POINTSCALE_A = 158,
    D3DRS_POINTSCALE_B = 159,
    D3DRS_POINTSCALE_C = 160,
    D3DRS_MULTISAMPLEANTIALIAS = 161,
    D3DRS_INDEXEDVERTEXBLENDENABLE = 167,
    D3DRS_COLORWRITEENABLE = 168,
    D3DRS_SLOPESCALEDEPTHBIAS = 175,
    D3DRS_ANTIALIASEDLINEENABLE = 176,
    D3DRS_MINTESSELLATIONLEVEL = 178,
    D3DRS_MAXTESSELLATIONLEVEL = 179,
    D3DRS_ADAPTIVETESS_X = 180,
    D3DRS_ADAPTIVETESS_Y = 181,
    D3DRS_ADAPTIVETESS_Z = 182,
    D3DRS_ADAPTIVETESS_W = 183,
    D3DRS_ENABLEADAPTIVETESSELLATION = 184,
    D3DRS_TWOSIDEDSTENCILMODE = 185,
    D3DRS_CCW_STENCILFAIL = 186,
    D3DRS_CCW_STENCILZFAIL = 187,
    D3DRS_CCW_STENCILPASS = 188,
    D3DRS_CCW_STENCILFUNC = 189,
    D3DRS_COLORWRITEENABLE1 = 190,
    D3DRS_COLORWRITEENABLE2 = 191,
    D3DRS_COLORWRITEENABLE3 = 192,
    D3DRS_BLENDFACTOR = 193,
    D3DRS_SRGBWRITEENABLE = 194,
    D3DRS_DEPTHBIAS = 195,
    D3DRS_WRAP8 = 198,
    D3DRS_WRAP9 = 199,
    D3DRS_WRAP10 = 200,
    D3DRS_WRAP11 = 201,
    D3DRS_WRAP12 = 202,
    D3DRS_WRAP13 = 203,
    D3DRS_WRAP14 = 204,
    D3DRS_WRAP15 = 205,
    D3DRS_SEPARATEALPHABLENDENABLE = 206,
    D3DRS_SRCBLENDALPHA = 207,
    D3DRS_DESTBLENDALPHA = 208,
    D3DRS_BLENDOPALPHA = 209
};
enum {
    D3DTSS_COLOROP = 1,
    D3DTSS_COLORARG1 = 2,
    D3DTSS_COLORARG2 = 3,
    D3DTSS_ALPHAOP = 4,
    D3DTSS_ALPHAARG1 = 5,
    D3DTSS_ALPHAARG2 = 6,
    D3DTSS_BUMPENVMAT00 = 7,
    D3DTSS_BUMPENVMAT01 = 8,
    D3DTSS_BUMPENVMAT10 = 9,
    D3DTSS_BUMPENVMAT11 = 10,
    D3DTSS_TEXCOORDINDEX = 11,
    D3DTSS_BUMPENVLSCALE = 22,
    D3DTSS_BUMPENVLOFFSET = 23,
    D3DTSS_TEXTURETRANSFORMFLAGS = 24,
    D3DTSS_COLORARG0 = 26,
    D3DTSS_ALPHAARG0 = 27,
    D3DTSS_RESULTARG = 28,
    D3DTSS_CONSTANT = 32
};
enum {
    D3DSAMP_ADDRESSU = 1,
    D3DSAMP_ADDRESSV = 2,
    D3DSAMP_ADDRESSW = 3,
    D3DSAMP_BORDERCOLOR = 4,
    D3DSAMP_MAGFILTER = 5,
    D3DSAMP_MINFILTER = 6,
    D3DSAMP_MIPFILTER = 7,
    D3DSAMP_MIPMAPLODBIAS = 8,
    D3DSAMP_MAXMIPLEVEL = 9,
    D3DSAMP_MAXANISOTROPY = 10,
    D3DSAMP_SRGBTEXTURE = 11,
    D3DSAMP_ELEMENTINDEX = 12,
    D3DSAMP_DMAPOFFSET = 13
};
enum {
    D3DTS_VIEW = 2,
    D3DTS_PROJECTION = 3,
    D3DTS_VIEWPROJ = 4,
    D3DTS_WORLD = 256,
    D3DTS_TEXTURE0 = 16,
    D3DTS_TEXTURE1 = 17,
    D3DTS_TEXTURE2 = 18,
    D3DTS_TEXTURE3 = 19,
    D3DTS_TEXTURE4 = 20,
    D3DTS_TEXTURE5 = 21,
    D3DTS_TEXTURE6 = 22,
    D3DTS_TEXTURE7 = 23
};
enum {
    D3DCULL_NONE = 1,
    D3DCULL_CW = 2,
    D3DCULL_CCW = 3
};
enum {
    D3DBLEND_ZERO = 1,
    D3DBLEND_ONE = 2,
    D3DBLEND_SRCCOLOR = 3,
    D3DBLEND_INVSRCCOLOR = 4,
    D3DBLEND_SRCALPHA = 5,
    D3DBLEND_INVSRCALPHA = 6,
    D3DBLEND_DESTALPHA = 7,
    D3DBLEND_INVDESTALPHA = 8,
    D3DBLEND_DESTCOLOR = 9,
    D3DBLEND_INVDESTCOLOR = 10,
    D3DBLEND_SRCALPHASAT = 11,
    D3DBLEND_BOTHSRCALPHA = 12,
    D3DBLEND_BOTHINVSRCALPHA = 13,
    D3DBLEND_BLENDFACTOR = 14,
    D3DBLEND_INVBLENDFACTOR = 15,
    D3DBLEND_INVSRCCOLOR2 = 17
};
enum {
    D3DCMP_NEVER = 1,
    D3DCMP_LESS = 2,
    D3DCMP_EQUAL = 3,
    D3DCMP_LESSEQUAL = 4,
    D3DCMP_GREATER = 5,
    D3DCMP_NOTEQUAL = 6,
    D3DCMP_GREATEREQUAL = 7,
    D3DCMP_ALWAYS = 8
};
enum {
    with,
    subtract
};
enum {
    D3DSBT_ALL = 1
};
enum {
    D3DSWAPEFFECT_DISCARD = 1,
    D3DSWAPEFFECT_FLIP = 2,
    D3DSWAPEFFECT_COPY = 3,
    D3DSWAPEFFECT_FLIPEX = 5
};
enum {
    D3DBACKBUFFER_TYPE_MONO = 0,
    D3DBACKBUFFER_TYPE_LEFT = 1,
    D3DBACKBUFFER_TYPE_RIGHT = 2
};
enum {
    D3DDEVTYPE_HAL = 1,
    D3DDEVTYPE_REF = 2,
    D3DDEVTYPE_SW = 3,
    D3DDEVTYPE_NULLREF = 4
};
enum {
    D3DMULTISAMPLE_NONE = 0,
    D3DMULTISAMPLE_NONMASKABLE = 1,
    D3DMULTISAMPLE_2_SAMPLES = 2,
    D3DMULTISAMPLE_3_SAMPLES = 3,
    D3DMULTISAMPLE_4_SAMPLES = 4,
    D3DMULTISAMPLE_5_SAMPLES = 5,
    D3DMULTISAMPLE_6_SAMPLES = 6,
    D3DMULTISAMPLE_7_SAMPLES = 7,
    D3DMULTISAMPLE_8_SAMPLES = 8,
    D3DMULTISAMPLE_9_SAMPLES = 9,
    D3DMULTISAMPLE_10_SAMPLES = 10,
    D3DMULTISAMPLE_11_SAMPLES = 11,
    D3DMULTISAMPLE_12_SAMPLES = 12,
    D3DMULTISAMPLE_13_SAMPLES = 13,
    D3DMULTISAMPLE_14_SAMPLES = 14,
    D3DMULTISAMPLE_15_SAMPLES = 15,
    D3DMULTISAMPLE_16_SAMPLES = 16
};
enum {
    D3DCUBEMAP_FACE_POSITIVE_X = 0,
    D3DCUBEMAP_FACE_NEGATIVE_X = 1,
    D3DCUBEMAP_FACE_POSITIVE_Y = 2,
    D3DCUBEMAP_FACE_NEGATIVE_Y = 3,
    D3DCUBEMAP_FACE_POSITIVE_Z = 4,
    D3DCUBEMAP_FACE_NEGATIVE_Z = 5
};
enum {
    D3DRTYPE_SURFACE = 1,
    D3DRTYPE_VOLUME = 2,
    D3DRTYPE_TEXTURE = 3,
    D3DRTYPE_VOLUMETEXTURE = 4,
    D3DRTYPE_CUBETEXTURE = 5,
    D3DRTYPE_VERTEXBUFFER = 6,
    D3DRTYPE_INDEXBUFFER = 7,
    change
};
enum {
    D3DQUERYTYPE_VCACHE = 4,
    D3DQUERYTYPE_RESOURCEMANAGER = 5,
    D3DQUERYTYPE_VERTEXSTATS = 6,
    D3DQUERYTYPE_EVENT = 8,
    D3DQUERYTYPE_OCCLUSION = 9,
    D3DQUERYTYPE_TIMESTAMP = 10,
    D3DQUERYTYPE_TIMESTAMPDISJOINT = 11,
    D3DQUERYTYPE_TIMESTAMPFREQ = 12,
    D3DQUERYTYPE_PIPELINETIMINGS = 13,
    D3DQUERYTYPE_INTERFACETIMINGS = 14,
    D3DQUERYTYPE_VERTEXTIMINGS = 15,
    D3DQUERYTYPE_PIXELTIMINGS = 16,
    D3DQUERYTYPE_BANDWIDTHTIMINGS = 17,
    D3DQUERYTYPE_CACHEUTILIZATION = 18
};
enum {
    D3DTEXF_NONE = 0,
    D3DTEXF_POINT = 1,
    D3DTEXF_LINEAR = 2,
    D3DTEXF_ANISOTROPIC = 3
};
enum {
    D3DBLENDOP_ADD = 1,
    D3DBLENDOP_SUBTRACT = 2,
    D3DBLENDOP_REVSUBTRACT = 3,
    D3DBLENDOP_MIN = 4,
    D3DBLENDOP_MAX = 5
};
enum {
    D3DTADDRESS_WRAP = 1,
    D3DTADDRESS_MIRROR = 2,
    D3DTADDRESS_CLAMP = 3,
    D3DTADDRESS_BORDER = 4,
    D3DTADDRESS_MIRRORONCE = 5
};
enum {
    D3DTTFF_DISABLE = 0
};
enum {
    D3DSHADE_FLAT = 1,
    D3DSHADE_GOURAUD = 2,
    D3DSHADE_PHONG = 3
};
enum {
    D3DFILL_POINT = 1,
    D3DFILL_WIREFRAME = 2,
    D3DFILL_SOLID = 3
};
enum {
    D3DSTENCILOP_KEEP = 1,
    D3DSTENCILOP_ZERO = 2,
    D3DSTENCILOP_REPLACE = 3,
    D3DSTENCILOP_INCRSAT = 4,
    D3DSTENCILOP_DECRSAT = 5,
    D3DSTENCILOP_INVERT = 6,
    D3DSTENCILOP_INCR = 7,
    D3DSTENCILOP_DECR = 8
};
enum {
    D3DZB_FALSE = 0,
    D3DZB_TRUE = 1,
#define D3DCLEAR_TARGET 0x00000001l
#define D3DCLEAR_ZBUFFER 0x00000002l
#define D3DCLEAR_STENCIL 0x00000004l
#define D3DFVF_RESERVED0 0x001
#define D3DFVF_POSITION_MASK 0x400E
#define D3DFVF_XYZ 0x002
#define D3DFVF_XYZRHW 0x004
#define D3DFVF_XYZB1 0x006
#define D3DFVF_XYZB2 0x008
#define D3DFVF_XYZB3 0x00a
#define D3DFVF_XYZB4 0x00c
#define D3DFVF_XYZB5 0x00e
#define D3DFVF_XYZW 0x4002
#define D3DFVF_NORMAL 0x010
#define D3DFVF_PSIZE 0x020
#define D3DFVF_DIFFUSE 0x040
#define D3DFVF_SPECULAR 0x080
#define D3DFVF_TEXCOUNT_MASK 0xf00
#define D3DFVF_TEXCOUNT_SHIFT 8
#define D3DFVF_TEX0 0x000
#define D3DFVF_TEX1 0x100
#define D3DFVF_TEX2 0x200
#define D3DFVF_TEX3 0x300
#define D3DFVF_TEX4 0x400
#define D3DFVF_TEX5 0x500
#define D3DFVF_TEX6 0x600
#define D3DFVF_TEX7 0x700
#define D3DFVF_TEX8 0x800
#define D3DFVF_LASTBETA_UBYTE4 0x1000
#define D3DFVF_LASTBETA_D3DCOLOR 0x8000
#define D3DFVF_RESERVED2 0x6000
#define D3DFVF_TEXTUREFORMAT2 0
#define D3DFVF_TEXTUREFORMAT1 3
#define D3DFVF_TEXTUREFORMAT3 1
#define D3DFVF_TEXTUREFORMAT4 2
#define D3DPRESENT_RATE_DEFAULT 0x00000000
#define D3DUSAGE_RENDERTARGET (0x00000001L)
#define D3DUSAGE_DEPTHSTENCIL (0x00000002L)
#define D3DUSAGE_DYNAMIC (0x00000200L)
#define D3DUSAGE_NONSECURE (0x00800000L)
#define D3DUSAGE_AUTOGENMIPMAP (0x00000400L)
#define D3DUSAGE_DMAP (0x00004000L)
#define D3DUSAGE_QUERY_LEGACYBUMPMAP (0x00008000L)
#define D3DUSAGE_QUERY_SRGBREAD (0x00010000L)
#define D3DUSAGE_QUERY_FILTER (0x00020000L)
#define D3DUSAGE_QUERY_SRGBWRITE (0x00040000L)
#define D3DUSAGE_QUERY_POSTPIXELSHADER_BLENDING (0x00080000L)
#define D3DUSAGE_QUERY_VERTEXTEXTURE (0x00100000L)
#define D3DUSAGE_QUERY_WRAPANDMIP (0x00200000L)
#define D3DUSAGE_WRITEONLY (0x00000008L)
#define D3DUSAGE_SOFTWAREPROCESSING (0x00000010L)
#define D3DUSAGE_DONOTCLIP (0x00000020L)
#define D3DUSAGE_POINTS (0x00000040L)
#define D3DUSAGE_RTPATCHES (0x00000080L)
#define D3DUSAGE_NPATCHES (0x00000100L)
#define D3DUSAGE_TEXTAPI (0x10000000L)
#define D3DUSAGE_RESTRICTED_CONTENT (0x00000800L)
#define D3DUSAGE_RESTRICT_SHARED_RESOURCE (0x00002000L)
#define D3DUSAGE_RESTRICT_SHARED_RESOURCE_DRIVER (0x00001000L)
#define D3DCREATE_FPU_PRESERVE 0x00000002L
#define D3DCREATE_MULTITHREADED 0x00000004L
#define D3DCREATE_PUREDEVICE 0x00000010L
#define D3DCREATE_SOFTWARE_VERTEXPROCESSING 0x00000020L
#define D3DCREATE_HARDWARE_VERTEXPROCESSING 0x00000040L
#define D3DCREATE_MIXED_VERTEXPROCESSING 0x00000080L
#define D3DCREATE_DISABLE_DRIVER_MANAGEMENT 0x00000100L
#define D3DCREATE_ADAPTERGROUP_DEVICE 0x00000200L
#define D3DCREATE_DISABLE_DRIVER_MANAGEMENT_EX 0x00000400L
#define D3DCREATE_NOWINDOWCHANGES 0x00000800L
#define D3DCREATE_DISABLE_PSGP_THREADING 0x00002000L
#define D3DCREATE_ENABLE_PRESENTSTATS 0x00004000L
#define D3DCREATE_DISABLE_PRINTSCREEN 0x00008000L
#define D3DCREATE_SCREENSAVER 0x10000000L
#define D3DADAPTER_DEFAULT 0
#define D3DPRESENT_BACK_BUFFERS_MAX 3L
#define D3DPRESENT_BACK_BUFFERS_MAX_EX 30L
#define D3DPRESENT_DONOTWAIT 0x00000001L
#define D3DPRESENT_LINEAR_CONTENT 0x00000002L
#define D3DPRESENT_DONOTFLIP 0x00000004L
#define D3DPRESENT_FLIPRESTART 0x00000008L
#define D3DPRESENT_VIDEO_RESTRICT_TO_MONITOR 0x00000010L
#define D3DPRESENT_UPDATEOVERLAYONLY 0x00000020L
#define D3DPRESENT_HIDEOVERLAY 0x00000040L
#define D3DPRESENT_UPDATECOLORKEY 0x00000080L
#define D3DPRESENT_FORCEIMMEDIATE 0x00000100L
};
enum {
    D3DDECLTYPE_FLOAT1 = 0,
    D3DDECLTYPE_FLOAT2 = 1,
    D3DDECLTYPE_FLOAT3 = 2,
    D3DDECLTYPE_FLOAT4 = 3,
    D3DDECLTYPE_D3DCOLOR = 4,
    D3DDECLTYPE_UBYTE4 = 5,
    D3DDECLTYPE_SHORT2 = 6,
    D3DDECLTYPE_SHORT4 = 7,
    D3DDECLTYPE_UBYTE4N = 8,
    D3DDECLTYPE_SHORT2N = 9,
    D3DDECLTYPE_SHORT4N = 10,
    D3DDECLTYPE_USHORT2N = 11,
    D3DDECLTYPE_USHORT4N = 12,
    D3DDECLTYPE_UDEC3 = 13,
    D3DDECLTYPE_DEC3N = 14,
    D3DDECLTYPE_FLOAT16_2 = 15,
    D3DDECLTYPE_FLOAT16_4 = 16,
    D3DDECLTYPE_UNUSED = 17
};
enum {
    D3DDECLUSAGE_POSITION = 0,
    D3DDECLUSAGE_BLENDWEIGHT = 1,
    D3DDECLUSAGE_BLENDINDICES = 2,
    D3DDECLUSAGE_NORMAL = 3,
    D3DDECLUSAGE_PSIZE = 4,
    D3DDECLUSAGE_TEXCOORD = 5,
    D3DDECLUSAGE_TANGENT = 6,
    D3DDECLUSAGE_BINORMAL = 7,
    D3DDECLUSAGE_TESSFACTOR = 8,
    D3DDECLUSAGE_POSITIONT = 9,
    D3DDECLUSAGE_COLOR = 10,
    D3DDECLUSAGE_FOG = 11,
    D3DDECLUSAGE_DEPTH = 12,
    D3DDECLUSAGE_SAMPLE = 13
};


/* The interfaces: every method in vtable order, with its real signature. */
#define STDMETHODCALLTYPE
typedef struct IDirect3D9 IDirect3D9;
typedef struct IDirect3DDevice9 IDirect3DDevice9;
typedef struct IDirect3DStateBlock9 IDirect3DStateBlock9;
typedef struct IDirect3DSwapChain9 IDirect3DSwapChain9;
typedef struct IDirect3DVertexDeclaration9 IDirect3DVertexDeclaration9;
typedef struct IDirect3DVertexShader9 IDirect3DVertexShader9;
typedef struct IDirect3DPixelShader9 IDirect3DPixelShader9;
typedef struct IDirect3DTexture9 IDirect3DTexture9;
typedef struct IDirect3DVolumeTexture9 IDirect3DVolumeTexture9;
typedef struct IDirect3DCubeTexture9 IDirect3DCubeTexture9;
typedef struct IDirect3DVertexBuffer9 IDirect3DVertexBuffer9;
typedef struct IDirect3DIndexBuffer9 IDirect3DIndexBuffer9;
typedef struct IDirect3DSurface9 IDirect3DSurface9;
typedef struct IDirect3DQuery9 IDirect3DQuery9;
typedef struct IDirect3DResource9 IDirect3DResource9;
typedef struct IDirect3DBaseTexture9 IDirect3DBaseTexture9;

/* IDirect3DResource9: the slots IDirect3DVertexBuffer9, IDirect3DIndexBuffer9, IDirect3DSurface9 share, in vtable order. */
typedef struct IDirect3DResource9Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDirect3DResource9 *This, REFIID riid, void** ppvObj);
    ULONG (STDMETHODCALLTYPE *AddRef)(IDirect3DResource9 *This);
    ULONG (STDMETHODCALLTYPE *Release)(IDirect3DResource9 *This);
    HRESULT (STDMETHODCALLTYPE *GetDevice)(IDirect3DResource9 *This, IDirect3DDevice9** ppDevice);
    HRESULT (STDMETHODCALLTYPE *SetPrivateData)(IDirect3DResource9 *This, REFGUID refguid,CONST void* pData,DWORD SizeOfData,DWORD Flags);
    HRESULT (STDMETHODCALLTYPE *GetPrivateData)(IDirect3DResource9 *This, REFGUID refguid,void* pData,DWORD* pSizeOfData);
    HRESULT (STDMETHODCALLTYPE *FreePrivateData)(IDirect3DResource9 *This, REFGUID refguid);
    DWORD (STDMETHODCALLTYPE *SetPriority)(IDirect3DResource9 *This, DWORD PriorityNew);
    DWORD (STDMETHODCALLTYPE *GetPriority)(IDirect3DResource9 *This);
    void (STDMETHODCALLTYPE *PreLoad)(IDirect3DResource9 *This);
    D3DRESOURCETYPE (STDMETHODCALLTYPE *GetType)(IDirect3DResource9 *This);
} IDirect3DResource9Vtbl;
struct IDirect3DResource9 {
    IDirect3DResource9Vtbl *lpVtbl;
#ifdef __cplusplus
    HRESULT QueryInterface(REFIID riid, void** ppvObj) { return ((IDirect3DResource9Vtbl *)lpVtbl)->QueryInterface(this, riid, ppvObj); }
    ULONG AddRef(void) { return ((IDirect3DResource9Vtbl *)lpVtbl)->AddRef(this); }
    ULONG Release(void) { return ((IDirect3DResource9Vtbl *)lpVtbl)->Release(this); }
    HRESULT GetDevice(IDirect3DDevice9** ppDevice) { return ((IDirect3DResource9Vtbl *)lpVtbl)->GetDevice(this, ppDevice); }
    HRESULT SetPrivateData(REFGUID refguid, CONST void* pData, DWORD SizeOfData, DWORD Flags) { return ((IDirect3DResource9Vtbl *)lpVtbl)->SetPrivateData(this, refguid, pData, SizeOfData, Flags); }
    HRESULT GetPrivateData(REFGUID refguid, void* pData, DWORD* pSizeOfData) { return ((IDirect3DResource9Vtbl *)lpVtbl)->GetPrivateData(this, refguid, pData, pSizeOfData); }
    HRESULT FreePrivateData(REFGUID refguid) { return ((IDirect3DResource9Vtbl *)lpVtbl)->FreePrivateData(this, refguid); }
    DWORD SetPriority(DWORD PriorityNew) { return ((IDirect3DResource9Vtbl *)lpVtbl)->SetPriority(this, PriorityNew); }
    DWORD GetPriority(void) { return ((IDirect3DResource9Vtbl *)lpVtbl)->GetPriority(this); }
    void PreLoad(void) { ((IDirect3DResource9Vtbl *)lpVtbl)->PreLoad(this); }
    D3DRESOURCETYPE GetType(void) { return ((IDirect3DResource9Vtbl *)lpVtbl)->GetType(this); }
#endif
};


/* IDirect3DBaseTexture9: the slots IDirect3DTexture9, IDirect3DVolumeTexture9, IDirect3DCubeTexture9 share, in vtable order. */
typedef struct IDirect3DBaseTexture9Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDirect3DBaseTexture9 *This, REFIID riid, void** ppvObj);
    ULONG (STDMETHODCALLTYPE *AddRef)(IDirect3DBaseTexture9 *This);
    ULONG (STDMETHODCALLTYPE *Release)(IDirect3DBaseTexture9 *This);
    HRESULT (STDMETHODCALLTYPE *GetDevice)(IDirect3DBaseTexture9 *This, IDirect3DDevice9** ppDevice);
    HRESULT (STDMETHODCALLTYPE *SetPrivateData)(IDirect3DBaseTexture9 *This, REFGUID refguid,CONST void* pData,DWORD SizeOfData,DWORD Flags);
    HRESULT (STDMETHODCALLTYPE *GetPrivateData)(IDirect3DBaseTexture9 *This, REFGUID refguid,void* pData,DWORD* pSizeOfData);
    HRESULT (STDMETHODCALLTYPE *FreePrivateData)(IDirect3DBaseTexture9 *This, REFGUID refguid);
    DWORD (STDMETHODCALLTYPE *SetPriority)(IDirect3DBaseTexture9 *This, DWORD PriorityNew);
    DWORD (STDMETHODCALLTYPE *GetPriority)(IDirect3DBaseTexture9 *This);
    void (STDMETHODCALLTYPE *PreLoad)(IDirect3DBaseTexture9 *This);
    D3DRESOURCETYPE (STDMETHODCALLTYPE *GetType)(IDirect3DBaseTexture9 *This);
    DWORD (STDMETHODCALLTYPE *SetLOD)(IDirect3DBaseTexture9 *This, DWORD LODNew);
    DWORD (STDMETHODCALLTYPE *GetLOD)(IDirect3DBaseTexture9 *This);
    DWORD (STDMETHODCALLTYPE *GetLevelCount)(IDirect3DBaseTexture9 *This);
    HRESULT (STDMETHODCALLTYPE *SetAutoGenFilterType)(IDirect3DBaseTexture9 *This, D3DTEXTUREFILTERTYPE FilterType);
    D3DTEXTUREFILTERTYPE (STDMETHODCALLTYPE *GetAutoGenFilterType)(IDirect3DBaseTexture9 *This);
    void (STDMETHODCALLTYPE *GenerateMipSubLevels)(IDirect3DBaseTexture9 *This);
} IDirect3DBaseTexture9Vtbl;
#ifdef __cplusplus
struct IDirect3DBaseTexture9 : public IDirect3DResource9 {
#else
struct IDirect3DBaseTexture9 {
    IDirect3DBaseTexture9Vtbl *lpVtbl;
#endif
#ifdef __cplusplus
    HRESULT QueryInterface(REFIID riid, void** ppvObj) { return ((IDirect3DBaseTexture9Vtbl *)lpVtbl)->QueryInterface(this, riid, ppvObj); }
    ULONG AddRef(void) { return ((IDirect3DBaseTexture9Vtbl *)lpVtbl)->AddRef(this); }
    ULONG Release(void) { return ((IDirect3DBaseTexture9Vtbl *)lpVtbl)->Release(this); }
    HRESULT GetDevice(IDirect3DDevice9** ppDevice) { return ((IDirect3DBaseTexture9Vtbl *)lpVtbl)->GetDevice(this, ppDevice); }
    HRESULT SetPrivateData(REFGUID refguid, CONST void* pData, DWORD SizeOfData, DWORD Flags) { return ((IDirect3DBaseTexture9Vtbl *)lpVtbl)->SetPrivateData(this, refguid, pData, SizeOfData, Flags); }
    HRESULT GetPrivateData(REFGUID refguid, void* pData, DWORD* pSizeOfData) { return ((IDirect3DBaseTexture9Vtbl *)lpVtbl)->GetPrivateData(this, refguid, pData, pSizeOfData); }
    HRESULT FreePrivateData(REFGUID refguid) { return ((IDirect3DBaseTexture9Vtbl *)lpVtbl)->FreePrivateData(this, refguid); }
    DWORD SetPriority(DWORD PriorityNew) { return ((IDirect3DBaseTexture9Vtbl *)lpVtbl)->SetPriority(this, PriorityNew); }
    DWORD GetPriority(void) { return ((IDirect3DBaseTexture9Vtbl *)lpVtbl)->GetPriority(this); }
    void PreLoad(void) { ((IDirect3DBaseTexture9Vtbl *)lpVtbl)->PreLoad(this); }
    D3DRESOURCETYPE GetType(void) { return ((IDirect3DBaseTexture9Vtbl *)lpVtbl)->GetType(this); }
    DWORD SetLOD(DWORD LODNew) { return ((IDirect3DBaseTexture9Vtbl *)lpVtbl)->SetLOD(this, LODNew); }
    DWORD GetLOD(void) { return ((IDirect3DBaseTexture9Vtbl *)lpVtbl)->GetLOD(this); }
    DWORD GetLevelCount(void) { return ((IDirect3DBaseTexture9Vtbl *)lpVtbl)->GetLevelCount(this); }
    HRESULT SetAutoGenFilterType(D3DTEXTUREFILTERTYPE FilterType) { return ((IDirect3DBaseTexture9Vtbl *)lpVtbl)->SetAutoGenFilterType(this, FilterType); }
    D3DTEXTUREFILTERTYPE GetAutoGenFilterType(void) { return ((IDirect3DBaseTexture9Vtbl *)lpVtbl)->GetAutoGenFilterType(this); }
    void GenerateMipSubLevels(void) { ((IDirect3DBaseTexture9Vtbl *)lpVtbl)->GenerateMipSubLevels(this); }
#endif
};


typedef struct IDirect3D9Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDirect3D9 *This, REFIID riid, void** ppvObj);
    ULONG (STDMETHODCALLTYPE *AddRef)(IDirect3D9 *This);
    ULONG (STDMETHODCALLTYPE *Release)(IDirect3D9 *This);
    HRESULT (STDMETHODCALLTYPE *RegisterSoftwareDevice)(IDirect3D9 *This, void* pInitializeFunction);
    UINT (STDMETHODCALLTYPE *GetAdapterCount)(IDirect3D9 *This);
    HRESULT (STDMETHODCALLTYPE *GetAdapterIdentifier)(IDirect3D9 *This, UINT Adapter,DWORD Flags,D3DADAPTER_IDENTIFIER9* pIdentifier);
    UINT (STDMETHODCALLTYPE *GetAdapterModeCount)(IDirect3D9 *This, UINT Adapter,D3DFORMAT Format);
    HRESULT (STDMETHODCALLTYPE *EnumAdapterModes)(IDirect3D9 *This, UINT Adapter,D3DFORMAT Format,UINT Mode,D3DDISPLAYMODE* pMode);
    HRESULT (STDMETHODCALLTYPE *GetAdapterDisplayMode)(IDirect3D9 *This, UINT Adapter,D3DDISPLAYMODE* pMode);
    HRESULT (STDMETHODCALLTYPE *CheckDeviceType)(IDirect3D9 *This, UINT Adapter,D3DDEVTYPE DevType,D3DFORMAT AdapterFormat,D3DFORMAT BackBufferFormat,BOOL bWindowed);
    HRESULT (STDMETHODCALLTYPE *CheckDeviceFormat)(IDirect3D9 *This, UINT Adapter,D3DDEVTYPE DeviceType,D3DFORMAT AdapterFormat,DWORD Usage,D3DRESOURCETYPE RType,D3DFORMAT CheckFormat);
    HRESULT (STDMETHODCALLTYPE *CheckDeviceMultiSampleType)(IDirect3D9 *This, UINT Adapter,D3DDEVTYPE DeviceType,D3DFORMAT SurfaceFormat,BOOL Windowed,D3DMULTISAMPLE_TYPE MultiSampleType,DWORD* pQualityLevels);
    HRESULT (STDMETHODCALLTYPE *CheckDepthStencilMatch)(IDirect3D9 *This, UINT Adapter,D3DDEVTYPE DeviceType,D3DFORMAT AdapterFormat,D3DFORMAT RenderTargetFormat,D3DFORMAT DepthStencilFormat);
    HRESULT (STDMETHODCALLTYPE *CheckDeviceFormatConversion)(IDirect3D9 *This, UINT Adapter,D3DDEVTYPE DeviceType,D3DFORMAT SourceFormat,D3DFORMAT TargetFormat);
    HRESULT (STDMETHODCALLTYPE *GetDeviceCaps)(IDirect3D9 *This, UINT Adapter,D3DDEVTYPE DeviceType,D3DCAPS9* pCaps);
    HMONITOR (STDMETHODCALLTYPE *GetAdapterMonitor)(IDirect3D9 *This, UINT Adapter);
    HRESULT (STDMETHODCALLTYPE *CreateDevice)(IDirect3D9 *This, UINT Adapter,D3DDEVTYPE DeviceType,HWND hFocusWindow,DWORD BehaviorFlags,D3DPRESENT_PARAMETERS* pPresentationParameters,IDirect3DDevice9** ppReturnedDeviceInterface);
} IDirect3D9Vtbl;
struct IDirect3D9 {
    IDirect3D9Vtbl *lpVtbl;
#ifdef __cplusplus
    HRESULT QueryInterface(REFIID riid, void** ppvObj) { return ((IDirect3D9Vtbl *)lpVtbl)->QueryInterface(this, riid, ppvObj); }
    ULONG AddRef(void) { return ((IDirect3D9Vtbl *)lpVtbl)->AddRef(this); }
    ULONG Release(void) { return ((IDirect3D9Vtbl *)lpVtbl)->Release(this); }
    HRESULT RegisterSoftwareDevice(void* pInitializeFunction) { return ((IDirect3D9Vtbl *)lpVtbl)->RegisterSoftwareDevice(this, pInitializeFunction); }
    UINT GetAdapterCount(void) { return ((IDirect3D9Vtbl *)lpVtbl)->GetAdapterCount(this); }
    HRESULT GetAdapterIdentifier(UINT Adapter, DWORD Flags, D3DADAPTER_IDENTIFIER9* pIdentifier) { return ((IDirect3D9Vtbl *)lpVtbl)->GetAdapterIdentifier(this, Adapter, Flags, pIdentifier); }
    UINT GetAdapterModeCount(UINT Adapter, D3DFORMAT Format) { return ((IDirect3D9Vtbl *)lpVtbl)->GetAdapterModeCount(this, Adapter, Format); }
    HRESULT EnumAdapterModes(UINT Adapter, D3DFORMAT Format, UINT Mode, D3DDISPLAYMODE* pMode) { return ((IDirect3D9Vtbl *)lpVtbl)->EnumAdapterModes(this, Adapter, Format, Mode, pMode); }
    HRESULT GetAdapterDisplayMode(UINT Adapter, D3DDISPLAYMODE* pMode) { return ((IDirect3D9Vtbl *)lpVtbl)->GetAdapterDisplayMode(this, Adapter, pMode); }
    HRESULT CheckDeviceType(UINT Adapter, D3DDEVTYPE DevType, D3DFORMAT AdapterFormat, D3DFORMAT BackBufferFormat, BOOL bWindowed) { return ((IDirect3D9Vtbl *)lpVtbl)->CheckDeviceType(this, Adapter, DevType, AdapterFormat, BackBufferFormat, bWindowed); }
    HRESULT CheckDeviceFormat(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat, DWORD Usage, D3DRESOURCETYPE RType, D3DFORMAT CheckFormat) { return ((IDirect3D9Vtbl *)lpVtbl)->CheckDeviceFormat(this, Adapter, DeviceType, AdapterFormat, Usage, RType, CheckFormat); }
    HRESULT CheckDeviceMultiSampleType(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT SurfaceFormat, BOOL Windowed, D3DMULTISAMPLE_TYPE MultiSampleType, DWORD* pQualityLevels) { return ((IDirect3D9Vtbl *)lpVtbl)->CheckDeviceMultiSampleType(this, Adapter, DeviceType, SurfaceFormat, Windowed, MultiSampleType, pQualityLevels); }
    HRESULT CheckDepthStencilMatch(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat, D3DFORMAT RenderTargetFormat, D3DFORMAT DepthStencilFormat) { return ((IDirect3D9Vtbl *)lpVtbl)->CheckDepthStencilMatch(this, Adapter, DeviceType, AdapterFormat, RenderTargetFormat, DepthStencilFormat); }
    HRESULT CheckDeviceFormatConversion(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT SourceFormat, D3DFORMAT TargetFormat) { return ((IDirect3D9Vtbl *)lpVtbl)->CheckDeviceFormatConversion(this, Adapter, DeviceType, SourceFormat, TargetFormat); }
    HRESULT GetDeviceCaps(UINT Adapter, D3DDEVTYPE DeviceType, D3DCAPS9* pCaps) { return ((IDirect3D9Vtbl *)lpVtbl)->GetDeviceCaps(this, Adapter, DeviceType, pCaps); }
    HMONITOR GetAdapterMonitor(UINT Adapter) { return ((IDirect3D9Vtbl *)lpVtbl)->GetAdapterMonitor(this, Adapter); }
    HRESULT CreateDevice(UINT Adapter, D3DDEVTYPE DeviceType, HWND hFocusWindow, DWORD BehaviorFlags, D3DPRESENT_PARAMETERS* pPresentationParameters, IDirect3DDevice9** ppReturnedDeviceInterface) { return ((IDirect3D9Vtbl *)lpVtbl)->CreateDevice(this, Adapter, DeviceType, hFocusWindow, BehaviorFlags, pPresentationParameters, ppReturnedDeviceInterface); }
#endif
};


typedef struct IDirect3DDevice9Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDirect3DDevice9 *This, REFIID riid, void** ppvObj);
    ULONG (STDMETHODCALLTYPE *AddRef)(IDirect3DDevice9 *This);
    ULONG (STDMETHODCALLTYPE *Release)(IDirect3DDevice9 *This);
    HRESULT (STDMETHODCALLTYPE *TestCooperativeLevel)(IDirect3DDevice9 *This);
    UINT (STDMETHODCALLTYPE *GetAvailableTextureMem)(IDirect3DDevice9 *This);
    HRESULT (STDMETHODCALLTYPE *EvictManagedResources)(IDirect3DDevice9 *This);
    HRESULT (STDMETHODCALLTYPE *GetDirect3D)(IDirect3DDevice9 *This, IDirect3D9** ppD3D9);
    HRESULT (STDMETHODCALLTYPE *GetDeviceCaps)(IDirect3DDevice9 *This, D3DCAPS9* pCaps);
    HRESULT (STDMETHODCALLTYPE *GetDisplayMode)(IDirect3DDevice9 *This, UINT iSwapChain,D3DDISPLAYMODE* pMode);
    HRESULT (STDMETHODCALLTYPE *GetCreationParameters)(IDirect3DDevice9 *This, D3DDEVICE_CREATION_PARAMETERS *pParameters);
    HRESULT (STDMETHODCALLTYPE *SetCursorProperties)(IDirect3DDevice9 *This, UINT XHotSpot,UINT YHotSpot,IDirect3DSurface9* pCursorBitmap);
    void (STDMETHODCALLTYPE *SetCursorPosition)(IDirect3DDevice9 *This, int X,int Y,DWORD Flags);
    BOOL (STDMETHODCALLTYPE *ShowCursor)(IDirect3DDevice9 *This, BOOL bShow);
    HRESULT (STDMETHODCALLTYPE *CreateAdditionalSwapChain)(IDirect3DDevice9 *This, D3DPRESENT_PARAMETERS* pPresentationParameters,IDirect3DSwapChain9** pSwapChain);
    HRESULT (STDMETHODCALLTYPE *GetSwapChain)(IDirect3DDevice9 *This, UINT iSwapChain,IDirect3DSwapChain9** pSwapChain);
    UINT (STDMETHODCALLTYPE *GetNumberOfSwapChains)(IDirect3DDevice9 *This);
    HRESULT (STDMETHODCALLTYPE *Reset)(IDirect3DDevice9 *This, D3DPRESENT_PARAMETERS* pPresentationParameters);
    HRESULT (STDMETHODCALLTYPE *Present)(IDirect3DDevice9 *This, CONST RECT* pSourceRect,CONST RECT* pDestRect,HWND hDestWindowOverride,CONST RGNDATA* pDirtyRegion);
    HRESULT (STDMETHODCALLTYPE *GetBackBuffer)(IDirect3DDevice9 *This, UINT iSwapChain,UINT iBackBuffer,D3DBACKBUFFER_TYPE Type,IDirect3DSurface9** ppBackBuffer);
    HRESULT (STDMETHODCALLTYPE *GetRasterStatus)(IDirect3DDevice9 *This, UINT iSwapChain,D3DRASTER_STATUS* pRasterStatus);
    HRESULT (STDMETHODCALLTYPE *SetDialogBoxMode)(IDirect3DDevice9 *This, BOOL bEnableDialogs);
    void (STDMETHODCALLTYPE *SetGammaRamp)(IDirect3DDevice9 *This, UINT iSwapChain,DWORD Flags,CONST D3DGAMMARAMP* pRamp);
    void (STDMETHODCALLTYPE *GetGammaRamp)(IDirect3DDevice9 *This, UINT iSwapChain,D3DGAMMARAMP* pRamp);
    HRESULT (STDMETHODCALLTYPE *CreateTexture)(IDirect3DDevice9 *This, UINT Width,UINT Height,UINT Levels,DWORD Usage,D3DFORMAT Format,D3DPOOL Pool,IDirect3DTexture9** ppTexture,HANDLE* pSharedHandle);
    HRESULT (STDMETHODCALLTYPE *CreateVolumeTexture)(IDirect3DDevice9 *This, UINT Width,UINT Height,UINT Depth,UINT Levels,DWORD Usage,D3DFORMAT Format,D3DPOOL Pool,IDirect3DVolumeTexture9** ppVolumeTexture,HANDLE* pSharedHandle);
    HRESULT (STDMETHODCALLTYPE *CreateCubeTexture)(IDirect3DDevice9 *This, UINT EdgeLength,UINT Levels,DWORD Usage,D3DFORMAT Format,D3DPOOL Pool,IDirect3DCubeTexture9** ppCubeTexture,HANDLE* pSharedHandle);
    HRESULT (STDMETHODCALLTYPE *CreateVertexBuffer)(IDirect3DDevice9 *This, UINT Length,DWORD Usage,DWORD FVF,D3DPOOL Pool,IDirect3DVertexBuffer9** ppVertexBuffer,HANDLE* pSharedHandle);
    HRESULT (STDMETHODCALLTYPE *CreateIndexBuffer)(IDirect3DDevice9 *This, UINT Length,DWORD Usage,D3DFORMAT Format,D3DPOOL Pool,IDirect3DIndexBuffer9** ppIndexBuffer,HANDLE* pSharedHandle);
    HRESULT (STDMETHODCALLTYPE *CreateRenderTarget)(IDirect3DDevice9 *This, UINT Width,UINT Height,D3DFORMAT Format,D3DMULTISAMPLE_TYPE MultiSample,DWORD MultisampleQuality,BOOL Lockable,IDirect3DSurface9** ppSurface,HANDLE* pSharedHandle);
    HRESULT (STDMETHODCALLTYPE *CreateDepthStencilSurface)(IDirect3DDevice9 *This, UINT Width,UINT Height,D3DFORMAT Format,D3DMULTISAMPLE_TYPE MultiSample,DWORD MultisampleQuality,BOOL Discard,IDirect3DSurface9** ppSurface,HANDLE* pSharedHandle);
    HRESULT (STDMETHODCALLTYPE *UpdateSurface)(IDirect3DDevice9 *This, IDirect3DSurface9* pSourceSurface,CONST RECT* pSourceRect,IDirect3DSurface9* pDestinationSurface,CONST POINT* pDestPoint);
    HRESULT (STDMETHODCALLTYPE *UpdateTexture)(IDirect3DDevice9 *This, IDirect3DBaseTexture9* pSourceTexture,IDirect3DBaseTexture9* pDestinationTexture);
    HRESULT (STDMETHODCALLTYPE *GetRenderTargetData)(IDirect3DDevice9 *This, IDirect3DSurface9* pRenderTarget,IDirect3DSurface9* pDestSurface);
    HRESULT (STDMETHODCALLTYPE *GetFrontBufferData)(IDirect3DDevice9 *This, UINT iSwapChain,IDirect3DSurface9* pDestSurface);
    HRESULT (STDMETHODCALLTYPE *StretchRect)(IDirect3DDevice9 *This, IDirect3DSurface9* pSourceSurface,CONST RECT* pSourceRect,IDirect3DSurface9* pDestSurface,CONST RECT* pDestRect,D3DTEXTUREFILTERTYPE Filter);
    HRESULT (STDMETHODCALLTYPE *ColorFill)(IDirect3DDevice9 *This, IDirect3DSurface9* pSurface,CONST RECT* pRect,D3DCOLOR color);
    HRESULT (STDMETHODCALLTYPE *CreateOffscreenPlainSurface)(IDirect3DDevice9 *This, UINT Width,UINT Height,D3DFORMAT Format,D3DPOOL Pool,IDirect3DSurface9** ppSurface,HANDLE* pSharedHandle);
    HRESULT (STDMETHODCALLTYPE *SetRenderTarget)(IDirect3DDevice9 *This, DWORD RenderTargetIndex,IDirect3DSurface9* pRenderTarget);
    HRESULT (STDMETHODCALLTYPE *GetRenderTarget)(IDirect3DDevice9 *This, DWORD RenderTargetIndex,IDirect3DSurface9** ppRenderTarget);
    HRESULT (STDMETHODCALLTYPE *SetDepthStencilSurface)(IDirect3DDevice9 *This, IDirect3DSurface9* pNewZStencil);
    HRESULT (STDMETHODCALLTYPE *GetDepthStencilSurface)(IDirect3DDevice9 *This, IDirect3DSurface9** ppZStencilSurface);
    HRESULT (STDMETHODCALLTYPE *BeginScene)(IDirect3DDevice9 *This);
    HRESULT (STDMETHODCALLTYPE *EndScene)(IDirect3DDevice9 *This);
    HRESULT (STDMETHODCALLTYPE *Clear)(IDirect3DDevice9 *This, DWORD Count,CONST D3DRECT* pRects,DWORD Flags,D3DCOLOR Color,float Z,DWORD Stencil);
    HRESULT (STDMETHODCALLTYPE *SetTransform)(IDirect3DDevice9 *This, D3DTRANSFORMSTATETYPE State,CONST D3DMATRIX* pMatrix);
    HRESULT (STDMETHODCALLTYPE *GetTransform)(IDirect3DDevice9 *This, D3DTRANSFORMSTATETYPE State,D3DMATRIX* pMatrix);
    HRESULT (STDMETHODCALLTYPE *MultiplyTransform)(IDirect3DDevice9 *This, D3DTRANSFORMSTATETYPE,CONST D3DMATRIX*);
    HRESULT (STDMETHODCALLTYPE *SetViewport)(IDirect3DDevice9 *This, CONST D3DVIEWPORT9* pViewport);
    HRESULT (STDMETHODCALLTYPE *GetViewport)(IDirect3DDevice9 *This, D3DVIEWPORT9* pViewport);
    HRESULT (STDMETHODCALLTYPE *SetMaterial)(IDirect3DDevice9 *This, CONST D3DMATERIAL9* pMaterial);
    HRESULT (STDMETHODCALLTYPE *GetMaterial)(IDirect3DDevice9 *This, D3DMATERIAL9* pMaterial);
    HRESULT (STDMETHODCALLTYPE *SetLight)(IDirect3DDevice9 *This, DWORD Index,CONST D3DLIGHT9*);
    HRESULT (STDMETHODCALLTYPE *GetLight)(IDirect3DDevice9 *This, DWORD Index,D3DLIGHT9*);
    HRESULT (STDMETHODCALLTYPE *LightEnable)(IDirect3DDevice9 *This, DWORD Index,BOOL Enable);
    HRESULT (STDMETHODCALLTYPE *GetLightEnable)(IDirect3DDevice9 *This, DWORD Index,BOOL* pEnable);
    HRESULT (STDMETHODCALLTYPE *SetClipPlane)(IDirect3DDevice9 *This, DWORD Index,CONST float* pPlane);
    HRESULT (STDMETHODCALLTYPE *GetClipPlane)(IDirect3DDevice9 *This, DWORD Index,float* pPlane);
    HRESULT (STDMETHODCALLTYPE *SetRenderState)(IDirect3DDevice9 *This, D3DRENDERSTATETYPE State,DWORD Value);
    HRESULT (STDMETHODCALLTYPE *GetRenderState)(IDirect3DDevice9 *This, D3DRENDERSTATETYPE State,DWORD* pValue);
    HRESULT (STDMETHODCALLTYPE *CreateStateBlock)(IDirect3DDevice9 *This, D3DSTATEBLOCKTYPE Type,IDirect3DStateBlock9** ppSB);
    HRESULT (STDMETHODCALLTYPE *BeginStateBlock)(IDirect3DDevice9 *This);
    HRESULT (STDMETHODCALLTYPE *EndStateBlock)(IDirect3DDevice9 *This, IDirect3DStateBlock9** ppSB);
    HRESULT (STDMETHODCALLTYPE *SetClipStatus)(IDirect3DDevice9 *This, CONST D3DCLIPSTATUS9* pClipStatus);
    HRESULT (STDMETHODCALLTYPE *GetClipStatus)(IDirect3DDevice9 *This, D3DCLIPSTATUS9* pClipStatus);
    HRESULT (STDMETHODCALLTYPE *GetTexture)(IDirect3DDevice9 *This, DWORD Stage,IDirect3DBaseTexture9** ppTexture);
    HRESULT (STDMETHODCALLTYPE *SetTexture)(IDirect3DDevice9 *This, DWORD Stage,IDirect3DBaseTexture9* pTexture);
    HRESULT (STDMETHODCALLTYPE *GetTextureStageState)(IDirect3DDevice9 *This, DWORD Stage,D3DTEXTURESTAGESTATETYPE Type,DWORD* pValue);
    HRESULT (STDMETHODCALLTYPE *SetTextureStageState)(IDirect3DDevice9 *This, DWORD Stage,D3DTEXTURESTAGESTATETYPE Type,DWORD Value);
    HRESULT (STDMETHODCALLTYPE *GetSamplerState)(IDirect3DDevice9 *This, DWORD Sampler,D3DSAMPLERSTATETYPE Type,DWORD* pValue);
    HRESULT (STDMETHODCALLTYPE *SetSamplerState)(IDirect3DDevice9 *This, DWORD Sampler,D3DSAMPLERSTATETYPE Type,DWORD Value);
    HRESULT (STDMETHODCALLTYPE *ValidateDevice)(IDirect3DDevice9 *This, DWORD* pNumPasses);
    HRESULT (STDMETHODCALLTYPE *SetPaletteEntries)(IDirect3DDevice9 *This, UINT PaletteNumber,CONST PALETTEENTRY* pEntries);
    HRESULT (STDMETHODCALLTYPE *GetPaletteEntries)(IDirect3DDevice9 *This, UINT PaletteNumber,PALETTEENTRY* pEntries);
    HRESULT (STDMETHODCALLTYPE *SetCurrentTexturePalette)(IDirect3DDevice9 *This, UINT PaletteNumber);
    HRESULT (STDMETHODCALLTYPE *GetCurrentTexturePalette)(IDirect3DDevice9 *This, UINT *PaletteNumber);
    HRESULT (STDMETHODCALLTYPE *SetScissorRect)(IDirect3DDevice9 *This, CONST RECT* pRect);
    HRESULT (STDMETHODCALLTYPE *GetScissorRect)(IDirect3DDevice9 *This, RECT* pRect);
    HRESULT (STDMETHODCALLTYPE *SetSoftwareVertexProcessing)(IDirect3DDevice9 *This, BOOL bSoftware);
    BOOL (STDMETHODCALLTYPE *GetSoftwareVertexProcessing)(IDirect3DDevice9 *This);
    HRESULT (STDMETHODCALLTYPE *SetNPatchMode)(IDirect3DDevice9 *This, float nSegments);
    float (STDMETHODCALLTYPE *GetNPatchMode)(IDirect3DDevice9 *This);
    HRESULT (STDMETHODCALLTYPE *DrawPrimitive)(IDirect3DDevice9 *This, D3DPRIMITIVETYPE PrimitiveType,UINT StartVertex,UINT PrimitiveCount);
    HRESULT (STDMETHODCALLTYPE *DrawIndexedPrimitive)(IDirect3DDevice9 *This, D3DPRIMITIVETYPE,INT BaseVertexIndex,UINT MinVertexIndex,UINT NumVertices,UINT startIndex,UINT primCount);
    HRESULT (STDMETHODCALLTYPE *DrawPrimitiveUP)(IDirect3DDevice9 *This, D3DPRIMITIVETYPE PrimitiveType,UINT PrimitiveCount,CONST void* pVertexStreamZeroData,UINT VertexStreamZeroStride);
    HRESULT (STDMETHODCALLTYPE *DrawIndexedPrimitiveUP)(IDirect3DDevice9 *This, D3DPRIMITIVETYPE PrimitiveType,UINT MinVertexIndex,UINT NumVertices,UINT PrimitiveCount,CONST void* pIndexData,D3DFORMAT IndexDataFormat,CONST void* pVertexStreamZeroData,UINT VertexStreamZeroStride);
    HRESULT (STDMETHODCALLTYPE *ProcessVertices)(IDirect3DDevice9 *This, UINT SrcStartIndex,UINT DestIndex,UINT VertexCount,IDirect3DVertexBuffer9* pDestBuffer,IDirect3DVertexDeclaration9* pVertexDecl,DWORD Flags);
    HRESULT (STDMETHODCALLTYPE *CreateVertexDeclaration)(IDirect3DDevice9 *This, CONST D3DVERTEXELEMENT9* pVertexElements,IDirect3DVertexDeclaration9** ppDecl);
    HRESULT (STDMETHODCALLTYPE *SetVertexDeclaration)(IDirect3DDevice9 *This, IDirect3DVertexDeclaration9* pDecl);
    HRESULT (STDMETHODCALLTYPE *GetVertexDeclaration)(IDirect3DDevice9 *This, IDirect3DVertexDeclaration9** ppDecl);
    HRESULT (STDMETHODCALLTYPE *SetFVF)(IDirect3DDevice9 *This, DWORD FVF);
    HRESULT (STDMETHODCALLTYPE *GetFVF)(IDirect3DDevice9 *This, DWORD* pFVF);
    HRESULT (STDMETHODCALLTYPE *CreateVertexShader)(IDirect3DDevice9 *This, CONST DWORD* pFunction,IDirect3DVertexShader9** ppShader);
    HRESULT (STDMETHODCALLTYPE *SetVertexShader)(IDirect3DDevice9 *This, IDirect3DVertexShader9* pShader);
    HRESULT (STDMETHODCALLTYPE *GetVertexShader)(IDirect3DDevice9 *This, IDirect3DVertexShader9** ppShader);
    HRESULT (STDMETHODCALLTYPE *SetVertexShaderConstantF)(IDirect3DDevice9 *This, UINT StartRegister,CONST float* pConstantData,UINT Vector4fCount);
    HRESULT (STDMETHODCALLTYPE *GetVertexShaderConstantF)(IDirect3DDevice9 *This, UINT StartRegister,float* pConstantData,UINT Vector4fCount);
    HRESULT (STDMETHODCALLTYPE *SetVertexShaderConstantI)(IDirect3DDevice9 *This, UINT StartRegister,CONST int* pConstantData,UINT Vector4iCount);
    HRESULT (STDMETHODCALLTYPE *GetVertexShaderConstantI)(IDirect3DDevice9 *This, UINT StartRegister,int* pConstantData,UINT Vector4iCount);
    HRESULT (STDMETHODCALLTYPE *SetVertexShaderConstantB)(IDirect3DDevice9 *This, UINT StartRegister,CONST BOOL* pConstantData,UINT BoolCount);
    HRESULT (STDMETHODCALLTYPE *GetVertexShaderConstantB)(IDirect3DDevice9 *This, UINT StartRegister,BOOL* pConstantData,UINT BoolCount);
    HRESULT (STDMETHODCALLTYPE *SetStreamSource)(IDirect3DDevice9 *This, UINT StreamNumber,IDirect3DVertexBuffer9* pStreamData,UINT OffsetInBytes,UINT Stride);
    HRESULT (STDMETHODCALLTYPE *GetStreamSource)(IDirect3DDevice9 *This, UINT StreamNumber,IDirect3DVertexBuffer9** ppStreamData,UINT* pOffsetInBytes,UINT* pStride);
    HRESULT (STDMETHODCALLTYPE *SetStreamSourceFreq)(IDirect3DDevice9 *This, UINT StreamNumber,UINT Setting);
    HRESULT (STDMETHODCALLTYPE *GetStreamSourceFreq)(IDirect3DDevice9 *This, UINT StreamNumber,UINT* pSetting);
    HRESULT (STDMETHODCALLTYPE *SetIndices)(IDirect3DDevice9 *This, IDirect3DIndexBuffer9* pIndexData);
    HRESULT (STDMETHODCALLTYPE *GetIndices)(IDirect3DDevice9 *This, IDirect3DIndexBuffer9** ppIndexData);
    HRESULT (STDMETHODCALLTYPE *CreatePixelShader)(IDirect3DDevice9 *This, CONST DWORD* pFunction,IDirect3DPixelShader9** ppShader);
    HRESULT (STDMETHODCALLTYPE *SetPixelShader)(IDirect3DDevice9 *This, IDirect3DPixelShader9* pShader);
    HRESULT (STDMETHODCALLTYPE *GetPixelShader)(IDirect3DDevice9 *This, IDirect3DPixelShader9** ppShader);
    HRESULT (STDMETHODCALLTYPE *SetPixelShaderConstantF)(IDirect3DDevice9 *This, UINT StartRegister,CONST float* pConstantData,UINT Vector4fCount);
    HRESULT (STDMETHODCALLTYPE *GetPixelShaderConstantF)(IDirect3DDevice9 *This, UINT StartRegister,float* pConstantData,UINT Vector4fCount);
    HRESULT (STDMETHODCALLTYPE *SetPixelShaderConstantI)(IDirect3DDevice9 *This, UINT StartRegister,CONST int* pConstantData,UINT Vector4iCount);
    HRESULT (STDMETHODCALLTYPE *GetPixelShaderConstantI)(IDirect3DDevice9 *This, UINT StartRegister,int* pConstantData,UINT Vector4iCount);
    HRESULT (STDMETHODCALLTYPE *SetPixelShaderConstantB)(IDirect3DDevice9 *This, UINT StartRegister,CONST BOOL* pConstantData,UINT BoolCount);
    HRESULT (STDMETHODCALLTYPE *GetPixelShaderConstantB)(IDirect3DDevice9 *This, UINT StartRegister,BOOL* pConstantData,UINT BoolCount);
    HRESULT (STDMETHODCALLTYPE *DrawRectPatch)(IDirect3DDevice9 *This, UINT Handle,CONST float* pNumSegs,CONST D3DRECTPATCH_INFO* pRectPatchInfo);
    HRESULT (STDMETHODCALLTYPE *DrawTriPatch)(IDirect3DDevice9 *This, UINT Handle,CONST float* pNumSegs,CONST D3DTRIPATCH_INFO* pTriPatchInfo);
    HRESULT (STDMETHODCALLTYPE *DeletePatch)(IDirect3DDevice9 *This, UINT Handle);
    HRESULT (STDMETHODCALLTYPE *CreateQuery)(IDirect3DDevice9 *This, D3DQUERYTYPE Type,IDirect3DQuery9** ppQuery);
} IDirect3DDevice9Vtbl;
struct IDirect3DDevice9 {
    IDirect3DDevice9Vtbl *lpVtbl;
#ifdef __cplusplus
    HRESULT QueryInterface(REFIID riid, void** ppvObj) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->QueryInterface(this, riid, ppvObj); }
    ULONG AddRef(void) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->AddRef(this); }
    ULONG Release(void) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->Release(this); }
    HRESULT TestCooperativeLevel(void) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->TestCooperativeLevel(this); }
    UINT GetAvailableTextureMem(void) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetAvailableTextureMem(this); }
    HRESULT EvictManagedResources(void) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->EvictManagedResources(this); }
    HRESULT GetDirect3D(IDirect3D9** ppD3D9) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetDirect3D(this, ppD3D9); }
    HRESULT GetDeviceCaps(D3DCAPS9* pCaps) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetDeviceCaps(this, pCaps); }
    HRESULT GetDisplayMode(UINT iSwapChain, D3DDISPLAYMODE* pMode) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetDisplayMode(this, iSwapChain, pMode); }
    HRESULT GetCreationParameters(D3DDEVICE_CREATION_PARAMETERS *pParameters) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetCreationParameters(this, pParameters); }
    HRESULT SetCursorProperties(UINT XHotSpot, UINT YHotSpot, IDirect3DSurface9* pCursorBitmap) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetCursorProperties(this, XHotSpot, YHotSpot, pCursorBitmap); }
    void SetCursorPosition(int X, int Y, DWORD Flags) { ((IDirect3DDevice9Vtbl *)lpVtbl)->SetCursorPosition(this, X, Y, Flags); }
    BOOL ShowCursor(BOOL bShow) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->ShowCursor(this, bShow); }
    HRESULT CreateAdditionalSwapChain(D3DPRESENT_PARAMETERS* pPresentationParameters, IDirect3DSwapChain9** pSwapChain) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->CreateAdditionalSwapChain(this, pPresentationParameters, pSwapChain); }
    HRESULT GetSwapChain(UINT iSwapChain, IDirect3DSwapChain9** pSwapChain) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetSwapChain(this, iSwapChain, pSwapChain); }
    UINT GetNumberOfSwapChains(void) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetNumberOfSwapChains(this); }
    HRESULT Reset(D3DPRESENT_PARAMETERS* pPresentationParameters) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->Reset(this, pPresentationParameters); }
    HRESULT Present(CONST RECT* pSourceRect, CONST RECT* pDestRect, HWND hDestWindowOverride, CONST RGNDATA* pDirtyRegion) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->Present(this, pSourceRect, pDestRect, hDestWindowOverride, pDirtyRegion); }
    HRESULT GetBackBuffer(UINT iSwapChain, UINT iBackBuffer, D3DBACKBUFFER_TYPE Type, IDirect3DSurface9** ppBackBuffer) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetBackBuffer(this, iSwapChain, iBackBuffer, Type, ppBackBuffer); }
    HRESULT GetRasterStatus(UINT iSwapChain, D3DRASTER_STATUS* pRasterStatus) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetRasterStatus(this, iSwapChain, pRasterStatus); }
    HRESULT SetDialogBoxMode(BOOL bEnableDialogs) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetDialogBoxMode(this, bEnableDialogs); }
    void SetGammaRamp(UINT iSwapChain, DWORD Flags, CONST D3DGAMMARAMP* pRamp) { ((IDirect3DDevice9Vtbl *)lpVtbl)->SetGammaRamp(this, iSwapChain, Flags, pRamp); }
    void GetGammaRamp(UINT iSwapChain, D3DGAMMARAMP* pRamp) { ((IDirect3DDevice9Vtbl *)lpVtbl)->GetGammaRamp(this, iSwapChain, pRamp); }
    HRESULT CreateTexture(UINT Width, UINT Height, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DTexture9** ppTexture, HANDLE* pSharedHandle) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->CreateTexture(this, Width, Height, Levels, Usage, Format, Pool, ppTexture, pSharedHandle); }
    HRESULT CreateVolumeTexture(UINT Width, UINT Height, UINT Depth, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DVolumeTexture9** ppVolumeTexture, HANDLE* pSharedHandle) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->CreateVolumeTexture(this, Width, Height, Depth, Levels, Usage, Format, Pool, ppVolumeTexture, pSharedHandle); }
    HRESULT CreateCubeTexture(UINT EdgeLength, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DCubeTexture9** ppCubeTexture, HANDLE* pSharedHandle) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->CreateCubeTexture(this, EdgeLength, Levels, Usage, Format, Pool, ppCubeTexture, pSharedHandle); }
    HRESULT CreateVertexBuffer(UINT Length, DWORD Usage, DWORD FVF, D3DPOOL Pool, IDirect3DVertexBuffer9** ppVertexBuffer, HANDLE* pSharedHandle) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->CreateVertexBuffer(this, Length, Usage, FVF, Pool, ppVertexBuffer, pSharedHandle); }
    HRESULT CreateIndexBuffer(UINT Length, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DIndexBuffer9** ppIndexBuffer, HANDLE* pSharedHandle) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->CreateIndexBuffer(this, Length, Usage, Format, Pool, ppIndexBuffer, pSharedHandle); }
    HRESULT CreateRenderTarget(UINT Width, UINT Height, D3DFORMAT Format, D3DMULTISAMPLE_TYPE MultiSample, DWORD MultisampleQuality, BOOL Lockable, IDirect3DSurface9** ppSurface, HANDLE* pSharedHandle) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->CreateRenderTarget(this, Width, Height, Format, MultiSample, MultisampleQuality, Lockable, ppSurface, pSharedHandle); }
    HRESULT CreateDepthStencilSurface(UINT Width, UINT Height, D3DFORMAT Format, D3DMULTISAMPLE_TYPE MultiSample, DWORD MultisampleQuality, BOOL Discard, IDirect3DSurface9** ppSurface, HANDLE* pSharedHandle) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->CreateDepthStencilSurface(this, Width, Height, Format, MultiSample, MultisampleQuality, Discard, ppSurface, pSharedHandle); }
    HRESULT UpdateSurface(IDirect3DSurface9* pSourceSurface, CONST RECT* pSourceRect, IDirect3DSurface9* pDestinationSurface, CONST POINT* pDestPoint) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->UpdateSurface(this, pSourceSurface, pSourceRect, pDestinationSurface, pDestPoint); }
    HRESULT UpdateTexture(IDirect3DBaseTexture9* pSourceTexture, IDirect3DBaseTexture9* pDestinationTexture) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->UpdateTexture(this, pSourceTexture, pDestinationTexture); }
    HRESULT GetRenderTargetData(IDirect3DSurface9* pRenderTarget, IDirect3DSurface9* pDestSurface) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetRenderTargetData(this, pRenderTarget, pDestSurface); }
    HRESULT GetFrontBufferData(UINT iSwapChain, IDirect3DSurface9* pDestSurface) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetFrontBufferData(this, iSwapChain, pDestSurface); }
    HRESULT StretchRect(IDirect3DSurface9* pSourceSurface, CONST RECT* pSourceRect, IDirect3DSurface9* pDestSurface, CONST RECT* pDestRect, D3DTEXTUREFILTERTYPE Filter) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->StretchRect(this, pSourceSurface, pSourceRect, pDestSurface, pDestRect, Filter); }
    HRESULT ColorFill(IDirect3DSurface9* pSurface, CONST RECT* pRect, D3DCOLOR color) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->ColorFill(this, pSurface, pRect, color); }
    HRESULT CreateOffscreenPlainSurface(UINT Width, UINT Height, D3DFORMAT Format, D3DPOOL Pool, IDirect3DSurface9** ppSurface, HANDLE* pSharedHandle) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->CreateOffscreenPlainSurface(this, Width, Height, Format, Pool, ppSurface, pSharedHandle); }
    HRESULT SetRenderTarget(DWORD RenderTargetIndex, IDirect3DSurface9* pRenderTarget) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetRenderTarget(this, RenderTargetIndex, pRenderTarget); }
    HRESULT GetRenderTarget(DWORD RenderTargetIndex, IDirect3DSurface9** ppRenderTarget) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetRenderTarget(this, RenderTargetIndex, ppRenderTarget); }
    HRESULT SetDepthStencilSurface(IDirect3DSurface9* pNewZStencil) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetDepthStencilSurface(this, pNewZStencil); }
    HRESULT GetDepthStencilSurface(IDirect3DSurface9** ppZStencilSurface) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetDepthStencilSurface(this, ppZStencilSurface); }
    HRESULT BeginScene(void) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->BeginScene(this); }
    HRESULT EndScene(void) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->EndScene(this); }
    HRESULT Clear(DWORD Count, CONST D3DRECT* pRects, DWORD Flags, D3DCOLOR Color, float Z, DWORD Stencil) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->Clear(this, Count, pRects, Flags, Color, Z, Stencil); }
    HRESULT SetTransform(D3DTRANSFORMSTATETYPE State, CONST D3DMATRIX* pMatrix) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetTransform(this, State, pMatrix); }
    HRESULT GetTransform(D3DTRANSFORMSTATETYPE State, D3DMATRIX* pMatrix) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetTransform(this, State, pMatrix); }
    HRESULT MultiplyTransform(D3DTRANSFORMSTATETYPE a0, CONST D3DMATRIX* a1) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->MultiplyTransform(this, a0, a1); }
    HRESULT SetViewport(CONST D3DVIEWPORT9* pViewport) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetViewport(this, pViewport); }
    HRESULT GetViewport(D3DVIEWPORT9* pViewport) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetViewport(this, pViewport); }
    HRESULT SetMaterial(CONST D3DMATERIAL9* pMaterial) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetMaterial(this, pMaterial); }
    HRESULT GetMaterial(D3DMATERIAL9* pMaterial) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetMaterial(this, pMaterial); }
    HRESULT SetLight(DWORD Index, CONST D3DLIGHT9* a1) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetLight(this, Index, a1); }
    HRESULT GetLight(DWORD Index, D3DLIGHT9* a1) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetLight(this, Index, a1); }
    HRESULT LightEnable(DWORD Index, BOOL Enable) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->LightEnable(this, Index, Enable); }
    HRESULT GetLightEnable(DWORD Index, BOOL* pEnable) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetLightEnable(this, Index, pEnable); }
    HRESULT SetClipPlane(DWORD Index, CONST float* pPlane) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetClipPlane(this, Index, pPlane); }
    HRESULT GetClipPlane(DWORD Index, float* pPlane) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetClipPlane(this, Index, pPlane); }
    HRESULT SetRenderState(D3DRENDERSTATETYPE State, DWORD Value) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetRenderState(this, State, Value); }
    HRESULT GetRenderState(D3DRENDERSTATETYPE State, DWORD* pValue) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetRenderState(this, State, pValue); }
    HRESULT CreateStateBlock(D3DSTATEBLOCKTYPE Type, IDirect3DStateBlock9** ppSB) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->CreateStateBlock(this, Type, ppSB); }
    HRESULT BeginStateBlock(void) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->BeginStateBlock(this); }
    HRESULT EndStateBlock(IDirect3DStateBlock9** ppSB) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->EndStateBlock(this, ppSB); }
    HRESULT SetClipStatus(CONST D3DCLIPSTATUS9* pClipStatus) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetClipStatus(this, pClipStatus); }
    HRESULT GetClipStatus(D3DCLIPSTATUS9* pClipStatus) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetClipStatus(this, pClipStatus); }
    HRESULT GetTexture(DWORD Stage, IDirect3DBaseTexture9** ppTexture) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetTexture(this, Stage, ppTexture); }
    HRESULT SetTexture(DWORD Stage, IDirect3DBaseTexture9* pTexture) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetTexture(this, Stage, pTexture); }
    HRESULT GetTextureStageState(DWORD Stage, D3DTEXTURESTAGESTATETYPE Type, DWORD* pValue) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetTextureStageState(this, Stage, Type, pValue); }
    HRESULT SetTextureStageState(DWORD Stage, D3DTEXTURESTAGESTATETYPE Type, DWORD Value) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetTextureStageState(this, Stage, Type, Value); }
    HRESULT GetSamplerState(DWORD Sampler, D3DSAMPLERSTATETYPE Type, DWORD* pValue) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetSamplerState(this, Sampler, Type, pValue); }
    HRESULT SetSamplerState(DWORD Sampler, D3DSAMPLERSTATETYPE Type, DWORD Value) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetSamplerState(this, Sampler, Type, Value); }
    HRESULT ValidateDevice(DWORD* pNumPasses) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->ValidateDevice(this, pNumPasses); }
    HRESULT SetPaletteEntries(UINT PaletteNumber, CONST PALETTEENTRY* pEntries) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetPaletteEntries(this, PaletteNumber, pEntries); }
    HRESULT GetPaletteEntries(UINT PaletteNumber, PALETTEENTRY* pEntries) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetPaletteEntries(this, PaletteNumber, pEntries); }
    HRESULT SetCurrentTexturePalette(UINT PaletteNumber) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetCurrentTexturePalette(this, PaletteNumber); }
    HRESULT GetCurrentTexturePalette(UINT *PaletteNumber) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetCurrentTexturePalette(this, PaletteNumber); }
    HRESULT SetScissorRect(CONST RECT* pRect) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetScissorRect(this, pRect); }
    HRESULT GetScissorRect(RECT* pRect) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetScissorRect(this, pRect); }
    HRESULT SetSoftwareVertexProcessing(BOOL bSoftware) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetSoftwareVertexProcessing(this, bSoftware); }
    BOOL GetSoftwareVertexProcessing(void) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetSoftwareVertexProcessing(this); }
    HRESULT SetNPatchMode(float nSegments) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetNPatchMode(this, nSegments); }
    float GetNPatchMode(void) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetNPatchMode(this); }
    HRESULT DrawPrimitive(D3DPRIMITIVETYPE PrimitiveType, UINT StartVertex, UINT PrimitiveCount) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->DrawPrimitive(this, PrimitiveType, StartVertex, PrimitiveCount); }
    HRESULT DrawIndexedPrimitive(D3DPRIMITIVETYPE a0, INT BaseVertexIndex, UINT MinVertexIndex, UINT NumVertices, UINT startIndex, UINT primCount) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->DrawIndexedPrimitive(this, a0, BaseVertexIndex, MinVertexIndex, NumVertices, startIndex, primCount); }
    HRESULT DrawPrimitiveUP(D3DPRIMITIVETYPE PrimitiveType, UINT PrimitiveCount, CONST void* pVertexStreamZeroData, UINT VertexStreamZeroStride) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->DrawPrimitiveUP(this, PrimitiveType, PrimitiveCount, pVertexStreamZeroData, VertexStreamZeroStride); }
    HRESULT DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE PrimitiveType, UINT MinVertexIndex, UINT NumVertices, UINT PrimitiveCount, CONST void* pIndexData, D3DFORMAT IndexDataFormat, CONST void* pVertexStreamZeroData, UINT VertexStreamZeroStride) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->DrawIndexedPrimitiveUP(this, PrimitiveType, MinVertexIndex, NumVertices, PrimitiveCount, pIndexData, IndexDataFormat, pVertexStreamZeroData, VertexStreamZeroStride); }
    HRESULT ProcessVertices(UINT SrcStartIndex, UINT DestIndex, UINT VertexCount, IDirect3DVertexBuffer9* pDestBuffer, IDirect3DVertexDeclaration9* pVertexDecl, DWORD Flags) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->ProcessVertices(this, SrcStartIndex, DestIndex, VertexCount, pDestBuffer, pVertexDecl, Flags); }
    HRESULT CreateVertexDeclaration(CONST D3DVERTEXELEMENT9* pVertexElements, IDirect3DVertexDeclaration9** ppDecl) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->CreateVertexDeclaration(this, pVertexElements, ppDecl); }
    HRESULT SetVertexDeclaration(IDirect3DVertexDeclaration9* pDecl) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetVertexDeclaration(this, pDecl); }
    HRESULT GetVertexDeclaration(IDirect3DVertexDeclaration9** ppDecl) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetVertexDeclaration(this, ppDecl); }
    HRESULT SetFVF(DWORD FVF) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetFVF(this, FVF); }
    HRESULT GetFVF(DWORD* pFVF) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetFVF(this, pFVF); }
    HRESULT CreateVertexShader(CONST DWORD* pFunction, IDirect3DVertexShader9** ppShader) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->CreateVertexShader(this, pFunction, ppShader); }
    HRESULT SetVertexShader(IDirect3DVertexShader9* pShader) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetVertexShader(this, pShader); }
    HRESULT GetVertexShader(IDirect3DVertexShader9** ppShader) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetVertexShader(this, ppShader); }
    HRESULT SetVertexShaderConstantF(UINT StartRegister, CONST float* pConstantData, UINT Vector4fCount) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetVertexShaderConstantF(this, StartRegister, pConstantData, Vector4fCount); }
    HRESULT GetVertexShaderConstantF(UINT StartRegister, float* pConstantData, UINT Vector4fCount) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetVertexShaderConstantF(this, StartRegister, pConstantData, Vector4fCount); }
    HRESULT SetVertexShaderConstantI(UINT StartRegister, CONST int* pConstantData, UINT Vector4iCount) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetVertexShaderConstantI(this, StartRegister, pConstantData, Vector4iCount); }
    HRESULT GetVertexShaderConstantI(UINT StartRegister, int* pConstantData, UINT Vector4iCount) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetVertexShaderConstantI(this, StartRegister, pConstantData, Vector4iCount); }
    HRESULT SetVertexShaderConstantB(UINT StartRegister, CONST BOOL* pConstantData, UINT BoolCount) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetVertexShaderConstantB(this, StartRegister, pConstantData, BoolCount); }
    HRESULT GetVertexShaderConstantB(UINT StartRegister, BOOL* pConstantData, UINT BoolCount) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetVertexShaderConstantB(this, StartRegister, pConstantData, BoolCount); }
    HRESULT SetStreamSource(UINT StreamNumber, IDirect3DVertexBuffer9* pStreamData, UINT OffsetInBytes, UINT Stride) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetStreamSource(this, StreamNumber, pStreamData, OffsetInBytes, Stride); }
    HRESULT GetStreamSource(UINT StreamNumber, IDirect3DVertexBuffer9** ppStreamData, UINT* pOffsetInBytes, UINT* pStride) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetStreamSource(this, StreamNumber, ppStreamData, pOffsetInBytes, pStride); }
    HRESULT SetStreamSourceFreq(UINT StreamNumber, UINT Setting) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetStreamSourceFreq(this, StreamNumber, Setting); }
    HRESULT GetStreamSourceFreq(UINT StreamNumber, UINT* pSetting) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetStreamSourceFreq(this, StreamNumber, pSetting); }
    HRESULT SetIndices(IDirect3DIndexBuffer9* pIndexData) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetIndices(this, pIndexData); }
    HRESULT GetIndices(IDirect3DIndexBuffer9** ppIndexData) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetIndices(this, ppIndexData); }
    HRESULT CreatePixelShader(CONST DWORD* pFunction, IDirect3DPixelShader9** ppShader) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->CreatePixelShader(this, pFunction, ppShader); }
    HRESULT SetPixelShader(IDirect3DPixelShader9* pShader) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetPixelShader(this, pShader); }
    HRESULT GetPixelShader(IDirect3DPixelShader9** ppShader) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetPixelShader(this, ppShader); }
    HRESULT SetPixelShaderConstantF(UINT StartRegister, CONST float* pConstantData, UINT Vector4fCount) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetPixelShaderConstantF(this, StartRegister, pConstantData, Vector4fCount); }
    HRESULT GetPixelShaderConstantF(UINT StartRegister, float* pConstantData, UINT Vector4fCount) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetPixelShaderConstantF(this, StartRegister, pConstantData, Vector4fCount); }
    HRESULT SetPixelShaderConstantI(UINT StartRegister, CONST int* pConstantData, UINT Vector4iCount) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetPixelShaderConstantI(this, StartRegister, pConstantData, Vector4iCount); }
    HRESULT GetPixelShaderConstantI(UINT StartRegister, int* pConstantData, UINT Vector4iCount) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetPixelShaderConstantI(this, StartRegister, pConstantData, Vector4iCount); }
    HRESULT SetPixelShaderConstantB(UINT StartRegister, CONST BOOL* pConstantData, UINT BoolCount) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->SetPixelShaderConstantB(this, StartRegister, pConstantData, BoolCount); }
    HRESULT GetPixelShaderConstantB(UINT StartRegister, BOOL* pConstantData, UINT BoolCount) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->GetPixelShaderConstantB(this, StartRegister, pConstantData, BoolCount); }
    HRESULT DrawRectPatch(UINT Handle, CONST float* pNumSegs, CONST D3DRECTPATCH_INFO* pRectPatchInfo) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->DrawRectPatch(this, Handle, pNumSegs, pRectPatchInfo); }
    HRESULT DrawTriPatch(UINT Handle, CONST float* pNumSegs, CONST D3DTRIPATCH_INFO* pTriPatchInfo) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->DrawTriPatch(this, Handle, pNumSegs, pTriPatchInfo); }
    HRESULT DeletePatch(UINT Handle) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->DeletePatch(this, Handle); }
    HRESULT CreateQuery(D3DQUERYTYPE Type, IDirect3DQuery9** ppQuery) { return ((IDirect3DDevice9Vtbl *)lpVtbl)->CreateQuery(this, Type, ppQuery); }
#endif
};


typedef struct IDirect3DStateBlock9Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDirect3DStateBlock9 *This, REFIID riid, void** ppvObj);
    ULONG (STDMETHODCALLTYPE *AddRef)(IDirect3DStateBlock9 *This);
    ULONG (STDMETHODCALLTYPE *Release)(IDirect3DStateBlock9 *This);
    HRESULT (STDMETHODCALLTYPE *GetDevice)(IDirect3DStateBlock9 *This, IDirect3DDevice9** ppDevice);
    HRESULT (STDMETHODCALLTYPE *Capture)(IDirect3DStateBlock9 *This);
    HRESULT (STDMETHODCALLTYPE *Apply)(IDirect3DStateBlock9 *This);
} IDirect3DStateBlock9Vtbl;
struct IDirect3DStateBlock9 {
    IDirect3DStateBlock9Vtbl *lpVtbl;
#ifdef __cplusplus
    HRESULT QueryInterface(REFIID riid, void** ppvObj) { return ((IDirect3DStateBlock9Vtbl *)lpVtbl)->QueryInterface(this, riid, ppvObj); }
    ULONG AddRef(void) { return ((IDirect3DStateBlock9Vtbl *)lpVtbl)->AddRef(this); }
    ULONG Release(void) { return ((IDirect3DStateBlock9Vtbl *)lpVtbl)->Release(this); }
    HRESULT GetDevice(IDirect3DDevice9** ppDevice) { return ((IDirect3DStateBlock9Vtbl *)lpVtbl)->GetDevice(this, ppDevice); }
    HRESULT Capture(void) { return ((IDirect3DStateBlock9Vtbl *)lpVtbl)->Capture(this); }
    HRESULT Apply(void) { return ((IDirect3DStateBlock9Vtbl *)lpVtbl)->Apply(this); }
#endif
};


typedef struct IDirect3DSwapChain9Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDirect3DSwapChain9 *This, REFIID riid, void** ppvObj);
    ULONG (STDMETHODCALLTYPE *AddRef)(IDirect3DSwapChain9 *This);
    ULONG (STDMETHODCALLTYPE *Release)(IDirect3DSwapChain9 *This);
    HRESULT (STDMETHODCALLTYPE *Present)(IDirect3DSwapChain9 *This, CONST RECT* pSourceRect,CONST RECT* pDestRect,HWND hDestWindowOverride,CONST RGNDATA* pDirtyRegion,DWORD dwFlags);
    HRESULT (STDMETHODCALLTYPE *GetFrontBufferData)(IDirect3DSwapChain9 *This, IDirect3DSurface9* pDestSurface);
    HRESULT (STDMETHODCALLTYPE *GetBackBuffer)(IDirect3DSwapChain9 *This, UINT iBackBuffer,D3DBACKBUFFER_TYPE Type,IDirect3DSurface9** ppBackBuffer);
    HRESULT (STDMETHODCALLTYPE *GetRasterStatus)(IDirect3DSwapChain9 *This, D3DRASTER_STATUS* pRasterStatus);
    HRESULT (STDMETHODCALLTYPE *GetDisplayMode)(IDirect3DSwapChain9 *This, D3DDISPLAYMODE* pMode);
    HRESULT (STDMETHODCALLTYPE *GetDevice)(IDirect3DSwapChain9 *This, IDirect3DDevice9** ppDevice);
    HRESULT (STDMETHODCALLTYPE *GetPresentParameters)(IDirect3DSwapChain9 *This, D3DPRESENT_PARAMETERS* pPresentationParameters);
} IDirect3DSwapChain9Vtbl;
struct IDirect3DSwapChain9 {
    IDirect3DSwapChain9Vtbl *lpVtbl;
#ifdef __cplusplus
    HRESULT QueryInterface(REFIID riid, void** ppvObj) { return ((IDirect3DSwapChain9Vtbl *)lpVtbl)->QueryInterface(this, riid, ppvObj); }
    ULONG AddRef(void) { return ((IDirect3DSwapChain9Vtbl *)lpVtbl)->AddRef(this); }
    ULONG Release(void) { return ((IDirect3DSwapChain9Vtbl *)lpVtbl)->Release(this); }
    HRESULT Present(CONST RECT* pSourceRect, CONST RECT* pDestRect, HWND hDestWindowOverride, CONST RGNDATA* pDirtyRegion, DWORD dwFlags) { return ((IDirect3DSwapChain9Vtbl *)lpVtbl)->Present(this, pSourceRect, pDestRect, hDestWindowOverride, pDirtyRegion, dwFlags); }
    HRESULT GetFrontBufferData(IDirect3DSurface9* pDestSurface) { return ((IDirect3DSwapChain9Vtbl *)lpVtbl)->GetFrontBufferData(this, pDestSurface); }
    HRESULT GetBackBuffer(UINT iBackBuffer, D3DBACKBUFFER_TYPE Type, IDirect3DSurface9** ppBackBuffer) { return ((IDirect3DSwapChain9Vtbl *)lpVtbl)->GetBackBuffer(this, iBackBuffer, Type, ppBackBuffer); }
    HRESULT GetRasterStatus(D3DRASTER_STATUS* pRasterStatus) { return ((IDirect3DSwapChain9Vtbl *)lpVtbl)->GetRasterStatus(this, pRasterStatus); }
    HRESULT GetDisplayMode(D3DDISPLAYMODE* pMode) { return ((IDirect3DSwapChain9Vtbl *)lpVtbl)->GetDisplayMode(this, pMode); }
    HRESULT GetDevice(IDirect3DDevice9** ppDevice) { return ((IDirect3DSwapChain9Vtbl *)lpVtbl)->GetDevice(this, ppDevice); }
    HRESULT GetPresentParameters(D3DPRESENT_PARAMETERS* pPresentationParameters) { return ((IDirect3DSwapChain9Vtbl *)lpVtbl)->GetPresentParameters(this, pPresentationParameters); }
#endif
};


typedef struct IDirect3DVertexDeclaration9Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDirect3DVertexDeclaration9 *This, REFIID riid, void** ppvObj);
    ULONG (STDMETHODCALLTYPE *AddRef)(IDirect3DVertexDeclaration9 *This);
    ULONG (STDMETHODCALLTYPE *Release)(IDirect3DVertexDeclaration9 *This);
    HRESULT (STDMETHODCALLTYPE *GetDevice)(IDirect3DVertexDeclaration9 *This, IDirect3DDevice9** ppDevice);
    HRESULT (STDMETHODCALLTYPE *GetDeclaration)(IDirect3DVertexDeclaration9 *This, D3DVERTEXELEMENT9* pElement,UINT* pNumElements);
} IDirect3DVertexDeclaration9Vtbl;
struct IDirect3DVertexDeclaration9 {
    IDirect3DVertexDeclaration9Vtbl *lpVtbl;
#ifdef __cplusplus
    HRESULT QueryInterface(REFIID riid, void** ppvObj) { return ((IDirect3DVertexDeclaration9Vtbl *)lpVtbl)->QueryInterface(this, riid, ppvObj); }
    ULONG AddRef(void) { return ((IDirect3DVertexDeclaration9Vtbl *)lpVtbl)->AddRef(this); }
    ULONG Release(void) { return ((IDirect3DVertexDeclaration9Vtbl *)lpVtbl)->Release(this); }
    HRESULT GetDevice(IDirect3DDevice9** ppDevice) { return ((IDirect3DVertexDeclaration9Vtbl *)lpVtbl)->GetDevice(this, ppDevice); }
    HRESULT GetDeclaration(D3DVERTEXELEMENT9* pElement, UINT* pNumElements) { return ((IDirect3DVertexDeclaration9Vtbl *)lpVtbl)->GetDeclaration(this, pElement, pNumElements); }
#endif
};


typedef struct IDirect3DVertexShader9Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDirect3DVertexShader9 *This, REFIID riid, void** ppvObj);
    ULONG (STDMETHODCALLTYPE *AddRef)(IDirect3DVertexShader9 *This);
    ULONG (STDMETHODCALLTYPE *Release)(IDirect3DVertexShader9 *This);
    HRESULT (STDMETHODCALLTYPE *GetDevice)(IDirect3DVertexShader9 *This, IDirect3DDevice9** ppDevice);
    HRESULT (STDMETHODCALLTYPE *GetFunction)(IDirect3DVertexShader9 *This, void*,UINT* pSizeOfData);
} IDirect3DVertexShader9Vtbl;
struct IDirect3DVertexShader9 {
    IDirect3DVertexShader9Vtbl *lpVtbl;
#ifdef __cplusplus
    HRESULT QueryInterface(REFIID riid, void** ppvObj) { return ((IDirect3DVertexShader9Vtbl *)lpVtbl)->QueryInterface(this, riid, ppvObj); }
    ULONG AddRef(void) { return ((IDirect3DVertexShader9Vtbl *)lpVtbl)->AddRef(this); }
    ULONG Release(void) { return ((IDirect3DVertexShader9Vtbl *)lpVtbl)->Release(this); }
    HRESULT GetDevice(IDirect3DDevice9** ppDevice) { return ((IDirect3DVertexShader9Vtbl *)lpVtbl)->GetDevice(this, ppDevice); }
    HRESULT GetFunction(void* a0, UINT* pSizeOfData) { return ((IDirect3DVertexShader9Vtbl *)lpVtbl)->GetFunction(this, a0, pSizeOfData); }
#endif
};


typedef struct IDirect3DPixelShader9Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDirect3DPixelShader9 *This, REFIID riid, void** ppvObj);
    ULONG (STDMETHODCALLTYPE *AddRef)(IDirect3DPixelShader9 *This);
    ULONG (STDMETHODCALLTYPE *Release)(IDirect3DPixelShader9 *This);
    HRESULT (STDMETHODCALLTYPE *GetDevice)(IDirect3DPixelShader9 *This, IDirect3DDevice9** ppDevice);
    HRESULT (STDMETHODCALLTYPE *GetFunction)(IDirect3DPixelShader9 *This, void*,UINT* pSizeOfData);
} IDirect3DPixelShader9Vtbl;
struct IDirect3DPixelShader9 {
    IDirect3DPixelShader9Vtbl *lpVtbl;
#ifdef __cplusplus
    HRESULT QueryInterface(REFIID riid, void** ppvObj) { return ((IDirect3DPixelShader9Vtbl *)lpVtbl)->QueryInterface(this, riid, ppvObj); }
    ULONG AddRef(void) { return ((IDirect3DPixelShader9Vtbl *)lpVtbl)->AddRef(this); }
    ULONG Release(void) { return ((IDirect3DPixelShader9Vtbl *)lpVtbl)->Release(this); }
    HRESULT GetDevice(IDirect3DDevice9** ppDevice) { return ((IDirect3DPixelShader9Vtbl *)lpVtbl)->GetDevice(this, ppDevice); }
    HRESULT GetFunction(void* a0, UINT* pSizeOfData) { return ((IDirect3DPixelShader9Vtbl *)lpVtbl)->GetFunction(this, a0, pSizeOfData); }
#endif
};


typedef struct IDirect3DTexture9Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDirect3DTexture9 *This, REFIID riid, void** ppvObj);
    ULONG (STDMETHODCALLTYPE *AddRef)(IDirect3DTexture9 *This);
    ULONG (STDMETHODCALLTYPE *Release)(IDirect3DTexture9 *This);
    HRESULT (STDMETHODCALLTYPE *GetDevice)(IDirect3DTexture9 *This, IDirect3DDevice9** ppDevice);
    HRESULT (STDMETHODCALLTYPE *SetPrivateData)(IDirect3DTexture9 *This, REFGUID refguid,CONST void* pData,DWORD SizeOfData,DWORD Flags);
    HRESULT (STDMETHODCALLTYPE *GetPrivateData)(IDirect3DTexture9 *This, REFGUID refguid,void* pData,DWORD* pSizeOfData);
    HRESULT (STDMETHODCALLTYPE *FreePrivateData)(IDirect3DTexture9 *This, REFGUID refguid);
    DWORD (STDMETHODCALLTYPE *SetPriority)(IDirect3DTexture9 *This, DWORD PriorityNew);
    DWORD (STDMETHODCALLTYPE *GetPriority)(IDirect3DTexture9 *This);
    void (STDMETHODCALLTYPE *PreLoad)(IDirect3DTexture9 *This);
    D3DRESOURCETYPE (STDMETHODCALLTYPE *GetType)(IDirect3DTexture9 *This);
    DWORD (STDMETHODCALLTYPE *SetLOD)(IDirect3DTexture9 *This, DWORD LODNew);
    DWORD (STDMETHODCALLTYPE *GetLOD)(IDirect3DTexture9 *This);
    DWORD (STDMETHODCALLTYPE *GetLevelCount)(IDirect3DTexture9 *This);
    HRESULT (STDMETHODCALLTYPE *SetAutoGenFilterType)(IDirect3DTexture9 *This, D3DTEXTUREFILTERTYPE FilterType);
    D3DTEXTUREFILTERTYPE (STDMETHODCALLTYPE *GetAutoGenFilterType)(IDirect3DTexture9 *This);
    void (STDMETHODCALLTYPE *GenerateMipSubLevels)(IDirect3DTexture9 *This);
    HRESULT (STDMETHODCALLTYPE *GetLevelDesc)(IDirect3DTexture9 *This, UINT Level,D3DSURFACE_DESC *pDesc);
    HRESULT (STDMETHODCALLTYPE *GetSurfaceLevel)(IDirect3DTexture9 *This, UINT Level,IDirect3DSurface9** ppSurfaceLevel);
    HRESULT (STDMETHODCALLTYPE *LockRect)(IDirect3DTexture9 *This, UINT Level,D3DLOCKED_RECT* pLockedRect,CONST RECT* pRect,DWORD Flags);
    HRESULT (STDMETHODCALLTYPE *UnlockRect)(IDirect3DTexture9 *This, UINT Level);
    HRESULT (STDMETHODCALLTYPE *AddDirtyRect)(IDirect3DTexture9 *This, CONST RECT* pDirtyRect);
} IDirect3DTexture9Vtbl;
#ifdef __cplusplus
struct IDirect3DTexture9 : public IDirect3DBaseTexture9 {
#else
struct IDirect3DTexture9 {
    IDirect3DTexture9Vtbl *lpVtbl;
#endif
#ifdef __cplusplus
    HRESULT QueryInterface(REFIID riid, void** ppvObj) { return ((IDirect3DTexture9Vtbl *)lpVtbl)->QueryInterface(this, riid, ppvObj); }
    ULONG AddRef(void) { return ((IDirect3DTexture9Vtbl *)lpVtbl)->AddRef(this); }
    ULONG Release(void) { return ((IDirect3DTexture9Vtbl *)lpVtbl)->Release(this); }
    HRESULT GetDevice(IDirect3DDevice9** ppDevice) { return ((IDirect3DTexture9Vtbl *)lpVtbl)->GetDevice(this, ppDevice); }
    HRESULT SetPrivateData(REFGUID refguid, CONST void* pData, DWORD SizeOfData, DWORD Flags) { return ((IDirect3DTexture9Vtbl *)lpVtbl)->SetPrivateData(this, refguid, pData, SizeOfData, Flags); }
    HRESULT GetPrivateData(REFGUID refguid, void* pData, DWORD* pSizeOfData) { return ((IDirect3DTexture9Vtbl *)lpVtbl)->GetPrivateData(this, refguid, pData, pSizeOfData); }
    HRESULT FreePrivateData(REFGUID refguid) { return ((IDirect3DTexture9Vtbl *)lpVtbl)->FreePrivateData(this, refguid); }
    DWORD SetPriority(DWORD PriorityNew) { return ((IDirect3DTexture9Vtbl *)lpVtbl)->SetPriority(this, PriorityNew); }
    DWORD GetPriority(void) { return ((IDirect3DTexture9Vtbl *)lpVtbl)->GetPriority(this); }
    void PreLoad(void) { ((IDirect3DTexture9Vtbl *)lpVtbl)->PreLoad(this); }
    D3DRESOURCETYPE GetType(void) { return ((IDirect3DTexture9Vtbl *)lpVtbl)->GetType(this); }
    DWORD SetLOD(DWORD LODNew) { return ((IDirect3DTexture9Vtbl *)lpVtbl)->SetLOD(this, LODNew); }
    DWORD GetLOD(void) { return ((IDirect3DTexture9Vtbl *)lpVtbl)->GetLOD(this); }
    DWORD GetLevelCount(void) { return ((IDirect3DTexture9Vtbl *)lpVtbl)->GetLevelCount(this); }
    HRESULT SetAutoGenFilterType(D3DTEXTUREFILTERTYPE FilterType) { return ((IDirect3DTexture9Vtbl *)lpVtbl)->SetAutoGenFilterType(this, FilterType); }
    D3DTEXTUREFILTERTYPE GetAutoGenFilterType(void) { return ((IDirect3DTexture9Vtbl *)lpVtbl)->GetAutoGenFilterType(this); }
    void GenerateMipSubLevels(void) { ((IDirect3DTexture9Vtbl *)lpVtbl)->GenerateMipSubLevels(this); }
    HRESULT GetLevelDesc(UINT Level, D3DSURFACE_DESC *pDesc) { return ((IDirect3DTexture9Vtbl *)lpVtbl)->GetLevelDesc(this, Level, pDesc); }
    HRESULT GetSurfaceLevel(UINT Level, IDirect3DSurface9** ppSurfaceLevel) { return ((IDirect3DTexture9Vtbl *)lpVtbl)->GetSurfaceLevel(this, Level, ppSurfaceLevel); }
    HRESULT LockRect(UINT Level, D3DLOCKED_RECT* pLockedRect, CONST RECT* pRect, DWORD Flags) { return ((IDirect3DTexture9Vtbl *)lpVtbl)->LockRect(this, Level, pLockedRect, pRect, Flags); }
    HRESULT UnlockRect(UINT Level) { return ((IDirect3DTexture9Vtbl *)lpVtbl)->UnlockRect(this, Level); }
    HRESULT AddDirtyRect(CONST RECT* pDirtyRect) { return ((IDirect3DTexture9Vtbl *)lpVtbl)->AddDirtyRect(this, pDirtyRect); }
#endif
};


typedef struct IDirect3DVolumeTexture9Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDirect3DVolumeTexture9 *This, REFIID riid, void** ppvObj);
    ULONG (STDMETHODCALLTYPE *AddRef)(IDirect3DVolumeTexture9 *This);
    ULONG (STDMETHODCALLTYPE *Release)(IDirect3DVolumeTexture9 *This);
    HRESULT (STDMETHODCALLTYPE *GetDevice)(IDirect3DVolumeTexture9 *This, IDirect3DDevice9** ppDevice);
    HRESULT (STDMETHODCALLTYPE *SetPrivateData)(IDirect3DVolumeTexture9 *This, REFGUID refguid,CONST void* pData,DWORD SizeOfData,DWORD Flags);
    HRESULT (STDMETHODCALLTYPE *GetPrivateData)(IDirect3DVolumeTexture9 *This, REFGUID refguid,void* pData,DWORD* pSizeOfData);
    HRESULT (STDMETHODCALLTYPE *FreePrivateData)(IDirect3DVolumeTexture9 *This, REFGUID refguid);
    DWORD (STDMETHODCALLTYPE *SetPriority)(IDirect3DVolumeTexture9 *This, DWORD PriorityNew);
    DWORD (STDMETHODCALLTYPE *GetPriority)(IDirect3DVolumeTexture9 *This);
    void (STDMETHODCALLTYPE *PreLoad)(IDirect3DVolumeTexture9 *This);
    D3DRESOURCETYPE (STDMETHODCALLTYPE *GetType)(IDirect3DVolumeTexture9 *This);
    DWORD (STDMETHODCALLTYPE *SetLOD)(IDirect3DVolumeTexture9 *This, DWORD LODNew);
    DWORD (STDMETHODCALLTYPE *GetLOD)(IDirect3DVolumeTexture9 *This);
    DWORD (STDMETHODCALLTYPE *GetLevelCount)(IDirect3DVolumeTexture9 *This);
    HRESULT (STDMETHODCALLTYPE *SetAutoGenFilterType)(IDirect3DVolumeTexture9 *This, D3DTEXTUREFILTERTYPE FilterType);
    D3DTEXTUREFILTERTYPE (STDMETHODCALLTYPE *GetAutoGenFilterType)(IDirect3DVolumeTexture9 *This);
    void (STDMETHODCALLTYPE *GenerateMipSubLevels)(IDirect3DVolumeTexture9 *This);
    HRESULT (STDMETHODCALLTYPE *GetLevelDesc)(IDirect3DVolumeTexture9 *This, UINT Level,D3DVOLUME_DESC *pDesc);
    HRESULT (STDMETHODCALLTYPE *GetVolumeLevel)(IDirect3DVolumeTexture9 *This, UINT Level,IDirect3DVolume9** ppVolumeLevel);
    HRESULT (STDMETHODCALLTYPE *LockBox)(IDirect3DVolumeTexture9 *This, UINT Level,D3DLOCKED_BOX* pLockedVolume,CONST D3DBOX* pBox,DWORD Flags);
    HRESULT (STDMETHODCALLTYPE *UnlockBox)(IDirect3DVolumeTexture9 *This, UINT Level);
    HRESULT (STDMETHODCALLTYPE *AddDirtyBox)(IDirect3DVolumeTexture9 *This, CONST D3DBOX* pDirtyBox);
} IDirect3DVolumeTexture9Vtbl;
#ifdef __cplusplus
struct IDirect3DVolumeTexture9 : public IDirect3DBaseTexture9 {
#else
struct IDirect3DVolumeTexture9 {
    IDirect3DVolumeTexture9Vtbl *lpVtbl;
#endif
#ifdef __cplusplus
    HRESULT QueryInterface(REFIID riid, void** ppvObj) { return ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->QueryInterface(this, riid, ppvObj); }
    ULONG AddRef(void) { return ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->AddRef(this); }
    ULONG Release(void) { return ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->Release(this); }
    HRESULT GetDevice(IDirect3DDevice9** ppDevice) { return ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->GetDevice(this, ppDevice); }
    HRESULT SetPrivateData(REFGUID refguid, CONST void* pData, DWORD SizeOfData, DWORD Flags) { return ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->SetPrivateData(this, refguid, pData, SizeOfData, Flags); }
    HRESULT GetPrivateData(REFGUID refguid, void* pData, DWORD* pSizeOfData) { return ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->GetPrivateData(this, refguid, pData, pSizeOfData); }
    HRESULT FreePrivateData(REFGUID refguid) { return ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->FreePrivateData(this, refguid); }
    DWORD SetPriority(DWORD PriorityNew) { return ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->SetPriority(this, PriorityNew); }
    DWORD GetPriority(void) { return ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->GetPriority(this); }
    void PreLoad(void) { ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->PreLoad(this); }
    D3DRESOURCETYPE GetType(void) { return ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->GetType(this); }
    DWORD SetLOD(DWORD LODNew) { return ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->SetLOD(this, LODNew); }
    DWORD GetLOD(void) { return ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->GetLOD(this); }
    DWORD GetLevelCount(void) { return ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->GetLevelCount(this); }
    HRESULT SetAutoGenFilterType(D3DTEXTUREFILTERTYPE FilterType) { return ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->SetAutoGenFilterType(this, FilterType); }
    D3DTEXTUREFILTERTYPE GetAutoGenFilterType(void) { return ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->GetAutoGenFilterType(this); }
    void GenerateMipSubLevels(void) { ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->GenerateMipSubLevels(this); }
    HRESULT GetLevelDesc(UINT Level, D3DVOLUME_DESC *pDesc) { return ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->GetLevelDesc(this, Level, pDesc); }
    HRESULT GetVolumeLevel(UINT Level, IDirect3DVolume9** ppVolumeLevel) { return ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->GetVolumeLevel(this, Level, ppVolumeLevel); }
    HRESULT LockBox(UINT Level, D3DLOCKED_BOX* pLockedVolume, CONST D3DBOX* pBox, DWORD Flags) { return ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->LockBox(this, Level, pLockedVolume, pBox, Flags); }
    HRESULT UnlockBox(UINT Level) { return ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->UnlockBox(this, Level); }
    HRESULT AddDirtyBox(CONST D3DBOX* pDirtyBox) { return ((IDirect3DVolumeTexture9Vtbl *)lpVtbl)->AddDirtyBox(this, pDirtyBox); }
#endif
};


typedef struct IDirect3DCubeTexture9Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDirect3DCubeTexture9 *This, REFIID riid, void** ppvObj);
    ULONG (STDMETHODCALLTYPE *AddRef)(IDirect3DCubeTexture9 *This);
    ULONG (STDMETHODCALLTYPE *Release)(IDirect3DCubeTexture9 *This);
    HRESULT (STDMETHODCALLTYPE *GetDevice)(IDirect3DCubeTexture9 *This, IDirect3DDevice9** ppDevice);
    HRESULT (STDMETHODCALLTYPE *SetPrivateData)(IDirect3DCubeTexture9 *This, REFGUID refguid,CONST void* pData,DWORD SizeOfData,DWORD Flags);
    HRESULT (STDMETHODCALLTYPE *GetPrivateData)(IDirect3DCubeTexture9 *This, REFGUID refguid,void* pData,DWORD* pSizeOfData);
    HRESULT (STDMETHODCALLTYPE *FreePrivateData)(IDirect3DCubeTexture9 *This, REFGUID refguid);
    DWORD (STDMETHODCALLTYPE *SetPriority)(IDirect3DCubeTexture9 *This, DWORD PriorityNew);
    DWORD (STDMETHODCALLTYPE *GetPriority)(IDirect3DCubeTexture9 *This);
    void (STDMETHODCALLTYPE *PreLoad)(IDirect3DCubeTexture9 *This);
    D3DRESOURCETYPE (STDMETHODCALLTYPE *GetType)(IDirect3DCubeTexture9 *This);
    DWORD (STDMETHODCALLTYPE *SetLOD)(IDirect3DCubeTexture9 *This, DWORD LODNew);
    DWORD (STDMETHODCALLTYPE *GetLOD)(IDirect3DCubeTexture9 *This);
    DWORD (STDMETHODCALLTYPE *GetLevelCount)(IDirect3DCubeTexture9 *This);
    HRESULT (STDMETHODCALLTYPE *SetAutoGenFilterType)(IDirect3DCubeTexture9 *This, D3DTEXTUREFILTERTYPE FilterType);
    D3DTEXTUREFILTERTYPE (STDMETHODCALLTYPE *GetAutoGenFilterType)(IDirect3DCubeTexture9 *This);
    void (STDMETHODCALLTYPE *GenerateMipSubLevels)(IDirect3DCubeTexture9 *This);
    HRESULT (STDMETHODCALLTYPE *GetLevelDesc)(IDirect3DCubeTexture9 *This, UINT Level,D3DSURFACE_DESC *pDesc);
    HRESULT (STDMETHODCALLTYPE *GetCubeMapSurface)(IDirect3DCubeTexture9 *This, D3DCUBEMAP_FACES FaceType,UINT Level,IDirect3DSurface9** ppCubeMapSurface);
    HRESULT (STDMETHODCALLTYPE *LockRect)(IDirect3DCubeTexture9 *This, D3DCUBEMAP_FACES FaceType,UINT Level,D3DLOCKED_RECT* pLockedRect,CONST RECT* pRect,DWORD Flags);
    HRESULT (STDMETHODCALLTYPE *UnlockRect)(IDirect3DCubeTexture9 *This, D3DCUBEMAP_FACES FaceType,UINT Level);
    HRESULT (STDMETHODCALLTYPE *AddDirtyRect)(IDirect3DCubeTexture9 *This, D3DCUBEMAP_FACES FaceType,CONST RECT* pDirtyRect);
} IDirect3DCubeTexture9Vtbl;
#ifdef __cplusplus
struct IDirect3DCubeTexture9 : public IDirect3DBaseTexture9 {
#else
struct IDirect3DCubeTexture9 {
    IDirect3DCubeTexture9Vtbl *lpVtbl;
#endif
#ifdef __cplusplus
    HRESULT QueryInterface(REFIID riid, void** ppvObj) { return ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->QueryInterface(this, riid, ppvObj); }
    ULONG AddRef(void) { return ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->AddRef(this); }
    ULONG Release(void) { return ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->Release(this); }
    HRESULT GetDevice(IDirect3DDevice9** ppDevice) { return ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->GetDevice(this, ppDevice); }
    HRESULT SetPrivateData(REFGUID refguid, CONST void* pData, DWORD SizeOfData, DWORD Flags) { return ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->SetPrivateData(this, refguid, pData, SizeOfData, Flags); }
    HRESULT GetPrivateData(REFGUID refguid, void* pData, DWORD* pSizeOfData) { return ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->GetPrivateData(this, refguid, pData, pSizeOfData); }
    HRESULT FreePrivateData(REFGUID refguid) { return ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->FreePrivateData(this, refguid); }
    DWORD SetPriority(DWORD PriorityNew) { return ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->SetPriority(this, PriorityNew); }
    DWORD GetPriority(void) { return ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->GetPriority(this); }
    void PreLoad(void) { ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->PreLoad(this); }
    D3DRESOURCETYPE GetType(void) { return ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->GetType(this); }
    DWORD SetLOD(DWORD LODNew) { return ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->SetLOD(this, LODNew); }
    DWORD GetLOD(void) { return ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->GetLOD(this); }
    DWORD GetLevelCount(void) { return ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->GetLevelCount(this); }
    HRESULT SetAutoGenFilterType(D3DTEXTUREFILTERTYPE FilterType) { return ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->SetAutoGenFilterType(this, FilterType); }
    D3DTEXTUREFILTERTYPE GetAutoGenFilterType(void) { return ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->GetAutoGenFilterType(this); }
    void GenerateMipSubLevels(void) { ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->GenerateMipSubLevels(this); }
    HRESULT GetLevelDesc(UINT Level, D3DSURFACE_DESC *pDesc) { return ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->GetLevelDesc(this, Level, pDesc); }
    HRESULT GetCubeMapSurface(D3DCUBEMAP_FACES FaceType, UINT Level, IDirect3DSurface9** ppCubeMapSurface) { return ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->GetCubeMapSurface(this, FaceType, Level, ppCubeMapSurface); }
    HRESULT LockRect(D3DCUBEMAP_FACES FaceType, UINT Level, D3DLOCKED_RECT* pLockedRect, CONST RECT* pRect, DWORD Flags) { return ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->LockRect(this, FaceType, Level, pLockedRect, pRect, Flags); }
    HRESULT UnlockRect(D3DCUBEMAP_FACES FaceType, UINT Level) { return ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->UnlockRect(this, FaceType, Level); }
    HRESULT AddDirtyRect(D3DCUBEMAP_FACES FaceType, CONST RECT* pDirtyRect) { return ((IDirect3DCubeTexture9Vtbl *)lpVtbl)->AddDirtyRect(this, FaceType, pDirtyRect); }
#endif
};


typedef struct IDirect3DVertexBuffer9Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDirect3DVertexBuffer9 *This, REFIID riid, void** ppvObj);
    ULONG (STDMETHODCALLTYPE *AddRef)(IDirect3DVertexBuffer9 *This);
    ULONG (STDMETHODCALLTYPE *Release)(IDirect3DVertexBuffer9 *This);
    HRESULT (STDMETHODCALLTYPE *GetDevice)(IDirect3DVertexBuffer9 *This, IDirect3DDevice9** ppDevice);
    HRESULT (STDMETHODCALLTYPE *SetPrivateData)(IDirect3DVertexBuffer9 *This, REFGUID refguid,CONST void* pData,DWORD SizeOfData,DWORD Flags);
    HRESULT (STDMETHODCALLTYPE *GetPrivateData)(IDirect3DVertexBuffer9 *This, REFGUID refguid,void* pData,DWORD* pSizeOfData);
    HRESULT (STDMETHODCALLTYPE *FreePrivateData)(IDirect3DVertexBuffer9 *This, REFGUID refguid);
    DWORD (STDMETHODCALLTYPE *SetPriority)(IDirect3DVertexBuffer9 *This, DWORD PriorityNew);
    DWORD (STDMETHODCALLTYPE *GetPriority)(IDirect3DVertexBuffer9 *This);
    void (STDMETHODCALLTYPE *PreLoad)(IDirect3DVertexBuffer9 *This);
    D3DRESOURCETYPE (STDMETHODCALLTYPE *GetType)(IDirect3DVertexBuffer9 *This);
    HRESULT (STDMETHODCALLTYPE *Lock)(IDirect3DVertexBuffer9 *This, UINT OffsetToLock,UINT SizeToLock,void** ppbData,DWORD Flags);
    HRESULT (STDMETHODCALLTYPE *Unlock)(IDirect3DVertexBuffer9 *This);
    HRESULT (STDMETHODCALLTYPE *GetDesc)(IDirect3DVertexBuffer9 *This, D3DVERTEXBUFFER_DESC *pDesc);
} IDirect3DVertexBuffer9Vtbl;
#ifdef __cplusplus
struct IDirect3DVertexBuffer9 : public IDirect3DResource9 {
#else
struct IDirect3DVertexBuffer9 {
    IDirect3DVertexBuffer9Vtbl *lpVtbl;
#endif
#ifdef __cplusplus
    HRESULT QueryInterface(REFIID riid, void** ppvObj) { return ((IDirect3DVertexBuffer9Vtbl *)lpVtbl)->QueryInterface(this, riid, ppvObj); }
    ULONG AddRef(void) { return ((IDirect3DVertexBuffer9Vtbl *)lpVtbl)->AddRef(this); }
    ULONG Release(void) { return ((IDirect3DVertexBuffer9Vtbl *)lpVtbl)->Release(this); }
    HRESULT GetDevice(IDirect3DDevice9** ppDevice) { return ((IDirect3DVertexBuffer9Vtbl *)lpVtbl)->GetDevice(this, ppDevice); }
    HRESULT SetPrivateData(REFGUID refguid, CONST void* pData, DWORD SizeOfData, DWORD Flags) { return ((IDirect3DVertexBuffer9Vtbl *)lpVtbl)->SetPrivateData(this, refguid, pData, SizeOfData, Flags); }
    HRESULT GetPrivateData(REFGUID refguid, void* pData, DWORD* pSizeOfData) { return ((IDirect3DVertexBuffer9Vtbl *)lpVtbl)->GetPrivateData(this, refguid, pData, pSizeOfData); }
    HRESULT FreePrivateData(REFGUID refguid) { return ((IDirect3DVertexBuffer9Vtbl *)lpVtbl)->FreePrivateData(this, refguid); }
    DWORD SetPriority(DWORD PriorityNew) { return ((IDirect3DVertexBuffer9Vtbl *)lpVtbl)->SetPriority(this, PriorityNew); }
    DWORD GetPriority(void) { return ((IDirect3DVertexBuffer9Vtbl *)lpVtbl)->GetPriority(this); }
    void PreLoad(void) { ((IDirect3DVertexBuffer9Vtbl *)lpVtbl)->PreLoad(this); }
    D3DRESOURCETYPE GetType(void) { return ((IDirect3DVertexBuffer9Vtbl *)lpVtbl)->GetType(this); }
    HRESULT Lock(UINT OffsetToLock, UINT SizeToLock, void** ppbData, DWORD Flags) { return ((IDirect3DVertexBuffer9Vtbl *)lpVtbl)->Lock(this, OffsetToLock, SizeToLock, ppbData, Flags); }
    HRESULT Unlock(void) { return ((IDirect3DVertexBuffer9Vtbl *)lpVtbl)->Unlock(this); }
    HRESULT GetDesc(D3DVERTEXBUFFER_DESC *pDesc) { return ((IDirect3DVertexBuffer9Vtbl *)lpVtbl)->GetDesc(this, pDesc); }
#endif
};


typedef struct IDirect3DIndexBuffer9Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDirect3DIndexBuffer9 *This, REFIID riid, void** ppvObj);
    ULONG (STDMETHODCALLTYPE *AddRef)(IDirect3DIndexBuffer9 *This);
    ULONG (STDMETHODCALLTYPE *Release)(IDirect3DIndexBuffer9 *This);
    HRESULT (STDMETHODCALLTYPE *GetDevice)(IDirect3DIndexBuffer9 *This, IDirect3DDevice9** ppDevice);
    HRESULT (STDMETHODCALLTYPE *SetPrivateData)(IDirect3DIndexBuffer9 *This, REFGUID refguid,CONST void* pData,DWORD SizeOfData,DWORD Flags);
    HRESULT (STDMETHODCALLTYPE *GetPrivateData)(IDirect3DIndexBuffer9 *This, REFGUID refguid,void* pData,DWORD* pSizeOfData);
    HRESULT (STDMETHODCALLTYPE *FreePrivateData)(IDirect3DIndexBuffer9 *This, REFGUID refguid);
    DWORD (STDMETHODCALLTYPE *SetPriority)(IDirect3DIndexBuffer9 *This, DWORD PriorityNew);
    DWORD (STDMETHODCALLTYPE *GetPriority)(IDirect3DIndexBuffer9 *This);
    void (STDMETHODCALLTYPE *PreLoad)(IDirect3DIndexBuffer9 *This);
    D3DRESOURCETYPE (STDMETHODCALLTYPE *GetType)(IDirect3DIndexBuffer9 *This);
    HRESULT (STDMETHODCALLTYPE *Lock)(IDirect3DIndexBuffer9 *This, UINT OffsetToLock,UINT SizeToLock,void** ppbData,DWORD Flags);
    HRESULT (STDMETHODCALLTYPE *Unlock)(IDirect3DIndexBuffer9 *This);
    HRESULT (STDMETHODCALLTYPE *GetDesc)(IDirect3DIndexBuffer9 *This, D3DINDEXBUFFER_DESC *pDesc);
} IDirect3DIndexBuffer9Vtbl;
#ifdef __cplusplus
struct IDirect3DIndexBuffer9 : public IDirect3DResource9 {
#else
struct IDirect3DIndexBuffer9 {
    IDirect3DIndexBuffer9Vtbl *lpVtbl;
#endif
#ifdef __cplusplus
    HRESULT QueryInterface(REFIID riid, void** ppvObj) { return ((IDirect3DIndexBuffer9Vtbl *)lpVtbl)->QueryInterface(this, riid, ppvObj); }
    ULONG AddRef(void) { return ((IDirect3DIndexBuffer9Vtbl *)lpVtbl)->AddRef(this); }
    ULONG Release(void) { return ((IDirect3DIndexBuffer9Vtbl *)lpVtbl)->Release(this); }
    HRESULT GetDevice(IDirect3DDevice9** ppDevice) { return ((IDirect3DIndexBuffer9Vtbl *)lpVtbl)->GetDevice(this, ppDevice); }
    HRESULT SetPrivateData(REFGUID refguid, CONST void* pData, DWORD SizeOfData, DWORD Flags) { return ((IDirect3DIndexBuffer9Vtbl *)lpVtbl)->SetPrivateData(this, refguid, pData, SizeOfData, Flags); }
    HRESULT GetPrivateData(REFGUID refguid, void* pData, DWORD* pSizeOfData) { return ((IDirect3DIndexBuffer9Vtbl *)lpVtbl)->GetPrivateData(this, refguid, pData, pSizeOfData); }
    HRESULT FreePrivateData(REFGUID refguid) { return ((IDirect3DIndexBuffer9Vtbl *)lpVtbl)->FreePrivateData(this, refguid); }
    DWORD SetPriority(DWORD PriorityNew) { return ((IDirect3DIndexBuffer9Vtbl *)lpVtbl)->SetPriority(this, PriorityNew); }
    DWORD GetPriority(void) { return ((IDirect3DIndexBuffer9Vtbl *)lpVtbl)->GetPriority(this); }
    void PreLoad(void) { ((IDirect3DIndexBuffer9Vtbl *)lpVtbl)->PreLoad(this); }
    D3DRESOURCETYPE GetType(void) { return ((IDirect3DIndexBuffer9Vtbl *)lpVtbl)->GetType(this); }
    HRESULT Lock(UINT OffsetToLock, UINT SizeToLock, void** ppbData, DWORD Flags) { return ((IDirect3DIndexBuffer9Vtbl *)lpVtbl)->Lock(this, OffsetToLock, SizeToLock, ppbData, Flags); }
    HRESULT Unlock(void) { return ((IDirect3DIndexBuffer9Vtbl *)lpVtbl)->Unlock(this); }
    HRESULT GetDesc(D3DINDEXBUFFER_DESC *pDesc) { return ((IDirect3DIndexBuffer9Vtbl *)lpVtbl)->GetDesc(this, pDesc); }
#endif
};


typedef struct IDirect3DSurface9Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDirect3DSurface9 *This, REFIID riid, void** ppvObj);
    ULONG (STDMETHODCALLTYPE *AddRef)(IDirect3DSurface9 *This);
    ULONG (STDMETHODCALLTYPE *Release)(IDirect3DSurface9 *This);
    HRESULT (STDMETHODCALLTYPE *GetDevice)(IDirect3DSurface9 *This, IDirect3DDevice9** ppDevice);
    HRESULT (STDMETHODCALLTYPE *SetPrivateData)(IDirect3DSurface9 *This, REFGUID refguid,CONST void* pData,DWORD SizeOfData,DWORD Flags);
    HRESULT (STDMETHODCALLTYPE *GetPrivateData)(IDirect3DSurface9 *This, REFGUID refguid,void* pData,DWORD* pSizeOfData);
    HRESULT (STDMETHODCALLTYPE *FreePrivateData)(IDirect3DSurface9 *This, REFGUID refguid);
    DWORD (STDMETHODCALLTYPE *SetPriority)(IDirect3DSurface9 *This, DWORD PriorityNew);
    DWORD (STDMETHODCALLTYPE *GetPriority)(IDirect3DSurface9 *This);
    void (STDMETHODCALLTYPE *PreLoad)(IDirect3DSurface9 *This);
    D3DRESOURCETYPE (STDMETHODCALLTYPE *GetType)(IDirect3DSurface9 *This);
    HRESULT (STDMETHODCALLTYPE *GetContainer)(IDirect3DSurface9 *This, REFIID riid,void** ppContainer);
    HRESULT (STDMETHODCALLTYPE *GetDesc)(IDirect3DSurface9 *This, D3DSURFACE_DESC *pDesc);
    HRESULT (STDMETHODCALLTYPE *LockRect)(IDirect3DSurface9 *This, D3DLOCKED_RECT* pLockedRect,CONST RECT* pRect,DWORD Flags);
    HRESULT (STDMETHODCALLTYPE *UnlockRect)(IDirect3DSurface9 *This);
    HRESULT (STDMETHODCALLTYPE *GetDC)(IDirect3DSurface9 *This, HDC *phdc);
    HRESULT (STDMETHODCALLTYPE *ReleaseDC)(IDirect3DSurface9 *This, HDC hdc);
} IDirect3DSurface9Vtbl;
#ifdef __cplusplus
struct IDirect3DSurface9 : public IDirect3DResource9 {
#else
struct IDirect3DSurface9 {
    IDirect3DSurface9Vtbl *lpVtbl;
#endif
#ifdef __cplusplus
    HRESULT QueryInterface(REFIID riid, void** ppvObj) { return ((IDirect3DSurface9Vtbl *)lpVtbl)->QueryInterface(this, riid, ppvObj); }
    ULONG AddRef(void) { return ((IDirect3DSurface9Vtbl *)lpVtbl)->AddRef(this); }
    ULONG Release(void) { return ((IDirect3DSurface9Vtbl *)lpVtbl)->Release(this); }
    HRESULT GetDevice(IDirect3DDevice9** ppDevice) { return ((IDirect3DSurface9Vtbl *)lpVtbl)->GetDevice(this, ppDevice); }
    HRESULT SetPrivateData(REFGUID refguid, CONST void* pData, DWORD SizeOfData, DWORD Flags) { return ((IDirect3DSurface9Vtbl *)lpVtbl)->SetPrivateData(this, refguid, pData, SizeOfData, Flags); }
    HRESULT GetPrivateData(REFGUID refguid, void* pData, DWORD* pSizeOfData) { return ((IDirect3DSurface9Vtbl *)lpVtbl)->GetPrivateData(this, refguid, pData, pSizeOfData); }
    HRESULT FreePrivateData(REFGUID refguid) { return ((IDirect3DSurface9Vtbl *)lpVtbl)->FreePrivateData(this, refguid); }
    DWORD SetPriority(DWORD PriorityNew) { return ((IDirect3DSurface9Vtbl *)lpVtbl)->SetPriority(this, PriorityNew); }
    DWORD GetPriority(void) { return ((IDirect3DSurface9Vtbl *)lpVtbl)->GetPriority(this); }
    void PreLoad(void) { ((IDirect3DSurface9Vtbl *)lpVtbl)->PreLoad(this); }
    D3DRESOURCETYPE GetType(void) { return ((IDirect3DSurface9Vtbl *)lpVtbl)->GetType(this); }
    HRESULT GetContainer(REFIID riid, void** ppContainer) { return ((IDirect3DSurface9Vtbl *)lpVtbl)->GetContainer(this, riid, ppContainer); }
    HRESULT GetDesc(D3DSURFACE_DESC *pDesc) { return ((IDirect3DSurface9Vtbl *)lpVtbl)->GetDesc(this, pDesc); }
    HRESULT LockRect(D3DLOCKED_RECT* pLockedRect, CONST RECT* pRect, DWORD Flags) { return ((IDirect3DSurface9Vtbl *)lpVtbl)->LockRect(this, pLockedRect, pRect, Flags); }
    HRESULT UnlockRect(void) { return ((IDirect3DSurface9Vtbl *)lpVtbl)->UnlockRect(this); }
    HRESULT GetDC(HDC *phdc) { return ((IDirect3DSurface9Vtbl *)lpVtbl)->GetDC(this, phdc); }
    HRESULT ReleaseDC(HDC hdc) { return ((IDirect3DSurface9Vtbl *)lpVtbl)->ReleaseDC(this, hdc); }
#endif
};


typedef struct IDirect3DQuery9Vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IDirect3DQuery9 *This, REFIID riid, void** ppvObj);
    ULONG (STDMETHODCALLTYPE *AddRef)(IDirect3DQuery9 *This);
    ULONG (STDMETHODCALLTYPE *Release)(IDirect3DQuery9 *This);
    HRESULT (STDMETHODCALLTYPE *GetDevice)(IDirect3DQuery9 *This, IDirect3DDevice9** ppDevice);
    D3DQUERYTYPE (STDMETHODCALLTYPE *GetType)(IDirect3DQuery9 *This);
    DWORD (STDMETHODCALLTYPE *GetDataSize)(IDirect3DQuery9 *This);
    HRESULT (STDMETHODCALLTYPE *Issue)(IDirect3DQuery9 *This, DWORD dwIssueFlags);
    HRESULT (STDMETHODCALLTYPE *GetData)(IDirect3DQuery9 *This, void* pData,DWORD dwSize,DWORD dwGetDataFlags);
} IDirect3DQuery9Vtbl;
struct IDirect3DQuery9 {
    IDirect3DQuery9Vtbl *lpVtbl;
#ifdef __cplusplus
    HRESULT QueryInterface(REFIID riid, void** ppvObj) { return ((IDirect3DQuery9Vtbl *)lpVtbl)->QueryInterface(this, riid, ppvObj); }
    ULONG AddRef(void) { return ((IDirect3DQuery9Vtbl *)lpVtbl)->AddRef(this); }
    ULONG Release(void) { return ((IDirect3DQuery9Vtbl *)lpVtbl)->Release(this); }
    HRESULT GetDevice(IDirect3DDevice9** ppDevice) { return ((IDirect3DQuery9Vtbl *)lpVtbl)->GetDevice(this, ppDevice); }
    D3DQUERYTYPE GetType(void) { return ((IDirect3DQuery9Vtbl *)lpVtbl)->GetType(this); }
    DWORD GetDataSize(void) { return ((IDirect3DQuery9Vtbl *)lpVtbl)->GetDataSize(this); }
    HRESULT Issue(DWORD dwIssueFlags) { return ((IDirect3DQuery9Vtbl *)lpVtbl)->Issue(this, dwIssueFlags); }
    HRESULT GetData(void* pData, DWORD dwSize, DWORD dwGetDataFlags) { return ((IDirect3DQuery9Vtbl *)lpVtbl)->GetData(this, pData, dwSize, dwGetDataFlags); }
#endif
};

#ifndef DAISY_WIN32_DECL_D3D9
#ifdef __cplusplus
extern "C" {
#endif
__declspec(dllimport) IDirect3D9 *__stdcall Direct3DCreate9(UINT SDKVersion);
#ifdef __cplusplus
}
#endif
#endif
