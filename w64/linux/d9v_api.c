/* IDirect3D9 on Vulkan: the adapter the program enumerates before it makes a device.
 *
 * The adapter reports a Shader Model 3 card - the same answer the Metal backend gives, so a 2005
 * program's capability test takes the same branch on both - and CreateDevice hands back a device
 * that draws into a Vulkan image (d9v_dev.c). Enumeration detail (modes, formats) is answered from
 * tables rather than the display, because there is no mode switch here: the window is the mode.
 */
#include "linux/d9v.h"

typedef struct { d9v_obj hdr; } d9v_d3d;
static uint64_t g_d3d_obj;

void d9v_caps(uint32_t *c) {
    memset(c, 0, 304);
    float f;
    c[0] = 1; c[2] = 0x20000; c[3] = 0x60020000; c[4] = 0x320; c[5] = 0x80000001; c[6] = 1;
    c[7] = 0x1BBFF0; c[8] = 0x1FCFF2; c[9] = 0xF732191; c[10] = 0xFF; c[11] = 0x3FFF; c[12] = 0x3FFF; c[13] = 0xFF;
    c[14] = 0x84208; c[15] = 0x1EC05; c[16] = 0x7030700; c[17] = 0x7030700; c[18] = 0x3030300; c[19] = 0x3F; c[20] = 0x3F;
    c[21] = 0x1F; c[22] = 4096; c[23] = 4096; c[24] = 512; c[25] = 8192; c[26] = 4096; c[27] = 16;
    f = 1e10f; memcpy(&c[28], &f, 4); f = -1e8f; memcpy(&c[29], &f, 4); memcpy(&c[30], &f, 4);
    f = 1e8f; memcpy(&c[31], &f, 4); memcpy(&c[32], &f, 4);
    c[34] = 0x1FF; c[35] = 0x100008; c[36] = 0x3FFFFFF; c[37] = 8; c[38] = 8; c[39] = 0x17B; c[40] = 8; c[41] = 6; c[42] = 4;
    f = 8192.0f; memcpy(&c[44], &f, 4); c[45] = 0xFFFFF; c[46] = 0xFFFFF; c[47] = 16; c[48] = 255;
    c[49] = 0xFFFE0300; c[50] = 256; c[51] = 0xFFFF0300; f = 65504.0f; memcpy(&c[52], &f, 4); c[53] = 0x51;
    c[58] = 1; c[59] = 0x30F; c[60] = 4; c[61] = 0x03000300;
    c[62] = 1; c[63] = 24; c[64] = 32; c[65] = 4;                 /* VS20Caps */
    c[66] = 0x1F; c[67] = 24; c[68] = 32; c[69] = 4; c[70] = 512; /* PS20Caps */
    c[71] = 0x01000100; c[72] = 65535; c[73] = 65535; c[74] = 512; c[75] = 512;
}

static const uint32_t MODES[][2] = {{640,480},{800,600},{1024,768},{1152,864},{1280,720},{1280,768},{1280,800},{1280,960},
                                    {1280,1024},{1360,768},{1440,900},{1600,900},{1600,1200},{1680,1050},{1920,1080}};
#define NMODES (sizeof MODES / sizeof *MODES)

uint64_t d9v_d3d_obj(void) { return g_d3d_obj; }

/* the interface is a pointer a program holds in 64 bits: a heap address that fits in 32 would be the
   exception, not the rule */
uint64_t d9v_d3d_new(void) {
    if (!d9v_open()) { fprintf(stderr, "d3d9: Direct3DCreate9 has no device to report\n"); return 0; }
    if (!g_d3d_obj) {
        d9v_d3d *o = d9v_new(D9V_IF_IDirect3D9, K_D3D, sizeof *o);
        if (!o) return 0;
        g_d3d_obj = (uint64_t)(uintptr_t)o;
    }
    return g_d3d_obj;
}

static int fmt_ok(uint32_t f) {
    switch (f) {
    case 20: case 21: case 22: case 23: case 24: case 25: case 26: case 28: case 31: case 32: case 34: case 36:
    case 50: case 51: case 60: case 63: case 70: case 71: case 75: case 77: case 80: case 101: case 102:
    case 111: case 112: case 113: case 114: case 115: case 116:
    case 0x31545844: case 0x32545844: case 0x33545844: case 0x34545844: case 0x35545844:
        return 1;
    default: return 0;
    }
}

uint64_t d9v_api9_call(void *s, uint32_t idx, const uint64_t *a) {
    d9v_d3d *o = s;
    switch (idx) {
    case D9V_M_IDirect3D9_QueryInterface: return E_NOINTERFACE;
    case D9V_M_IDirect3D9_AddRef: return ++o->hdr.ref;
    case D9V_M_IDirect3D9_Release: return --o->hdr.ref;
    case D9V_M_IDirect3D9_RegisterSoftwareDevice: return D3D_OK;
    case D9V_M_IDirect3D9_GetAdapterCount: return 1;
    case D9V_M_IDirect3D9_GetAdapterIdentifier: {
        uint8_t *id = (uint8_t *)(uintptr_t)a[3];
        memset(id, 0, 1100);
        strcpy((char *)id, "nv4_disp.dll");
        strcpy((char *)id + 512, "NVIDIA GeForce 7800 GTX");
        strcpy((char *)id + 1024, "\\\\.\\DISPLAY1");
        /* DriverVersion 6.14.10.8198 (ForceWare 81.98): the pair the Metal backend reports, so a demo that
           checks for the 77.30 driver it shipped with takes the same path on both hosts. */
        uint32_t *v = (uint32_t *)(id + 1056);
        v[0] = (10u << 16) | 8198; v[1] = (6u << 16) | 14;
        v[2] = 0x10de; v[3] = 0x0091; v[4] = 0; v[5] = 0xa1;
        return D3D_OK;
    }
    case D9V_M_IDirect3D9_GetAdapterModeCount: return a[2] == 22 || a[2] == 23 ? NMODES : 0;
    case D9V_M_IDirect3D9_EnumAdapterModes: {
        if (a[3] >= NMODES) return D3DERR_INVALIDCALL;
        uint32_t *m = (uint32_t *)(uintptr_t)a[4];
        m[0] = MODES[a[3]][0]; m[1] = MODES[a[3]][1]; m[2] = 60; m[3] = (uint32_t)a[2];
        return D3D_OK;
    }
    case D9V_M_IDirect3D9_GetAdapterDisplayMode: {
        /* there is no display mode to report: the first top-level window's client size is the desktop a
           program can actually draw into, and 22 (X8R8G8B8) is what that window's surface holds */
        uint32_t *m = (uint32_t *)(uintptr_t)a[2];
        lgwin *w = lg_top();
        int cw = 0, ch = 0;
        if (w) lg_client_size(w, &cw, &ch);
        m[0] = cw > 0 ? (uint32_t)cw : 1920;
        m[1] = ch > 0 ? (uint32_t)ch : 1080;
        m[2] = 60; m[3] = 22;
        return D3D_OK;
    }
    case D9V_M_IDirect3D9_CheckDeviceType: return D3D_OK;
    case D9V_M_IDirect3D9_CheckDeviceFormat: {
        uint32_t r = fmt_ok((uint32_t)a[6]) ? D3D_OK : D3DERR_NOTAVAILABLE;
        if (d9v_trace()) fprintf(stderr, "d3d9: CheckDeviceFormat usage %#llx rtype %llu fmt %#llx -> %s\n",
                                 (unsigned long long)a[4], (unsigned long long)a[5], (unsigned long long)a[6], r ? "no" : "ok");
        return r;
    }
    case D9V_M_IDirect3D9_CheckDeviceMultiSampleType:
        if (a[6]) *(uint32_t *)(uintptr_t)a[6] = 1;
        return a[5] == 0 ? D3D_OK : D3DERR_NOTAVAILABLE;      /* no MSAA yet: offer none */
    case D9V_M_IDirect3D9_CheckDepthStencilMatch: return D3D_OK;
    case D9V_M_IDirect3D9_CheckDeviceFormatConversion: return D3D_OK;
    case D9V_M_IDirect3D9_GetDeviceCaps: {
        uint32_t *c = (uint32_t *)(uintptr_t)a[3];
        d9v_caps(c);
        c[0] = (uint32_t)a[2];                                /* DeviceType: the adapter answered */
        return D3D_OK;
    }
    case D9V_M_IDirect3D9_GetAdapterMonitor: return 0x00050000;
    case D9V_M_IDirect3D9_CreateDevice: return d9v_create_device(a);
    }
    if (d9v_trace()) fprintf(stderr, "d3d9: IDirect3D9.%s not implemented\n", d9v_ifaces[D9V_IF_IDirect3D9].meths[idx]);
    return E_NOTIMPL;
}
