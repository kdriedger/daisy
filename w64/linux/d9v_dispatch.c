/* The dispatcher: the generated thunks (d9v_vtbl.inc) all land here.
 *
 * D3D9 methods are a vtable index, so the switch is on the index and the constants come from the
 * generated header - D9V_M_IDirect3DDevice9_Clear, not 43. Anything not implemented yet is either a
 * setter (which returns D3D_OK: the state is stored, it simply has no effect on a draw yet) or it is
 * named once on stderr under DAISY_D3D_TRACE and answers E_NOTIMPL, which is what a real driver
 * answers for a method it does not have.
 */
#include "linux/d9v.h"

void *d9v_new(uint32_t iface, uint32_t kind, size_t bytes) {
    d9v_obj *o = calloc(1, bytes ? bytes : 16);
    if (!o) return 0;
    o->vtbl = (void **)d9v_vtbl_of(iface);
    o->ref = 1;
    o->kind = kind;
    return o;
}

uint64_t d9v_create_device(const uint64_t *a) {
    d9v_dev *d = d9v_new(D9V_IF_IDirect3DDevice9, K_DEV, sizeof *d);
    if (!d) return D3DERR_OUTOFVIDEOMEMORY;
    if (!d9v_dev_create(d, (const void *)(uintptr_t)a[5], a[3])) { free(d); return D3DERR_NOTAVAILABLE; }
    *(uint64_t *)(uintptr_t)a[6] = (uint64_t)(uintptr_t)d;
    if (d9v_trace()) fprintf(stderr, "d3d9: device %dx%d format %#x%s\n", d->w, d->h,
                             (unsigned)((const uint32_t *)(uintptr_t)a[5])[2], d->win ? " on a window" : " (no window)");
    return D3D_OK;
}

/* ---- IDirect3DDevice9 ------------------------------------------------------------------------ */
static uint64_t dev9_call(d9v_dev *d, uint32_t idx, const uint64_t *a) {
    switch (idx) {
    case D9V_M_IDirect3DDevice9_QueryInterface: return E_NOINTERFACE;
    case D9V_M_IDirect3DDevice9_AddRef: return ++d->hdr.ref;
    case D9V_M_IDirect3DDevice9_Release: return --d->hdr.ref;
    case D9V_M_IDirect3DDevice9_TestCooperativeLevel: return D3D_OK;
    case D9V_M_IDirect3DDevice9_GetAvailableTextureMem: return 256u << 20;
    case D9V_M_IDirect3DDevice9_EvictManagedResources: return D3D_OK;
    case D9V_M_IDirect3DDevice9_GetDirect3D: *(uint64_t *)(uintptr_t)a[1] = d9v_d3d_obj(); return D3D_OK;
    case D9V_M_IDirect3DDevice9_GetDeviceCaps: {
        uint32_t *c = (uint32_t *)(uintptr_t)a[1];
        d9v_caps(c);
        c[0] = 1;                                            /* D3DDEVTYPE_HAL */
        return D3D_OK;
    }
    case D9V_M_IDirect3DDevice9_GetDisplayMode: {
        /* GetDisplayMode(SwapChain, pMode): the out parameter is the second argument after `this` */
        uint32_t *m = (uint32_t *)(uintptr_t)a[2];
        if (!m) return D3DERR_INVALIDCALL;
        m[0] = (uint32_t)d->w; m[1] = (uint32_t)d->h; m[2] = 60; m[3] = d->vfmt == VK_FORMAT_B8G8R8A8_UNORM ? 22 : 21;
        return D3D_OK;
    }
    case D9V_M_IDirect3DDevice9_GetCreationParameters: {
        uint8_t *p = (uint8_t *)(uintptr_t)a[1];
        *(uint32_t *)p = 0;                                  /* AdapterOrdinal */
        *(uint32_t *)(p + 4) = 1;                            /* D3DDEVTYPE_HAL */
        *(uint64_t *)(p + 8) = d->win ? (uint64_t)(uintptr_t)d->win : 0;
        *(uint32_t *)(p + 16) = 0x40;                        /* D3DCREATE_HARDWARE_VERTEXPROCESSING */
        return D3D_OK;
    }
    case D9V_M_IDirect3DDevice9_Reset: {
        d9v_dev_reset(d, (const void *)(uintptr_t)a[1]);
        return D3D_OK;
    }
    case D9V_M_IDirect3DDevice9_Present: d9v_present(d); return D3D_OK;
    case D9V_M_IDirect3DDevice9_BeginScene: d->in_scene = 1; return D3D_OK;
    case D9V_M_IDirect3DDevice9_EndScene: d->in_scene = 0; return D3D_OK;
    case D9V_M_IDirect3DDevice9_Clear:
        /* Clear(This, Count, pRects, Flags, Color, Z, Stencil): Z is a float passed by value */
        d9v_clear(d, (uint32_t)a[3], (const int32_t *)(uintptr_t)a[2], (uint32_t)a[4], *(const float *)&a[5], (uint32_t)a[6]);
        return D3D_OK;
    case D9V_M_IDirect3DDevice9_SetRenderState:
        if (a[1] < 256) d->rs[a[1]] = (uint32_t)a[2];
        return D3D_OK;
    case D9V_M_IDirect3DDevice9_GetRenderState:
        *(uint32_t *)(uintptr_t)a[2] = a[1] < 256 ? d->rs[a[1]] : 0;
        return D3D_OK;
    case D9V_M_IDirect3DDevice9_SetTextureStageState:
        if (a[1] < 8 && a[2] < 33) d->tss[a[1]][a[2]] = (uint32_t)a[3];
        return D3D_OK;
    case D9V_M_IDirect3DDevice9_GetTextureStageState:
        *(uint32_t *)(uintptr_t)a[3] = (a[1] < 8 && a[2] < 33) ? d->tss[a[1]][a[2]] : 0;
        return D3D_OK;
    case D9V_M_IDirect3DDevice9_SetSamplerState:
        if (a[1] < 8 && a[2] < 14) d->samp[a[1]][a[2]] = (uint32_t)a[3];
        return D3D_OK;
    case D9V_M_IDirect3DDevice9_GetSamplerState:
        *(uint32_t *)(uintptr_t)a[3] = (a[1] < 8 && a[2] < 14) ? d->samp[a[1]][a[2]] : 0;
        return D3D_OK;
    case D9V_M_IDirect3DDevice9_SetTexture: d9v_set_texture(d, (uint32_t)a[1], (uintptr_t)a[2]); return D3D_OK;
    case D9V_M_IDirect3DDevice9_GetTexture: *(uint64_t *)(uintptr_t)a[2] = d9v_get_texture(d, (uint32_t)a[1]); return D3D_OK;
    case D9V_M_IDirect3DDevice9_SetTransform: d9v_set_transform(d, (uint32_t)a[1], (const float *)(uintptr_t)a[2]); return D3D_OK;
    case D9V_M_IDirect3DDevice9_GetTransform: {
        const float *src = d9v_get_transform(d, (uint32_t)a[1]);
        if (src) memcpy((void *)(uintptr_t)a[2], src, 64);
        return src ? D3D_OK : D3DERR_INVALIDCALL;
    }
    case D9V_M_IDirect3DDevice9_SetViewport: {
        const uint32_t *v = (const uint32_t *)(uintptr_t)a[1];
        memcpy(d->vp, v, sizeof d->vp);
        d->viewport[0] = (float)v[0]; d->viewport[1] = (float)v[1];
        d->viewport[2] = (float)v[2]; d->viewport[3] = (float)v[3];
        d->viewport[4] = *(const float *)&v[4]; d->viewport[5] = *(const float *)&v[5];
        return D3D_OK;
    }
    case D9V_M_IDirect3DDevice9_GetViewport: memcpy((void *)(uintptr_t)a[1], d->vp, sizeof d->vp); return D3D_OK;
    case D9V_M_IDirect3DDevice9_SetScissorRect: memcpy(d->scissor, (const void *)(uintptr_t)a[1], sizeof d->scissor); return D3D_OK;
    case D9V_M_IDirect3DDevice9_GetScissorRect: memcpy((void *)(uintptr_t)a[1], d->scissor, sizeof d->scissor); return D3D_OK;
    case D9V_M_IDirect3DDevice9_SetVertexShaderConstantF:
        if (a[1] + a[3] <= 256) memcpy(&d->vsf[a[1]][0], (const void *)(uintptr_t)a[2], (size_t)a[3] * 16);
        return D3D_OK;
    case D9V_M_IDirect3DDevice9_SetPixelShaderConstantF:
        if (a[1] + a[3] <= 224) memcpy(&d->psf[a[1]][0], (const void *)(uintptr_t)a[2], (size_t)a[3] * 16);
        return D3D_OK;
    case D9V_M_IDirect3DDevice9_SetVertexShaderConstantI:
        if (a[1] + a[3] <= 16) memcpy(&d->vsi[a[1]][0], (const void *)(uintptr_t)a[2], (size_t)a[3] * 16);
        return D3D_OK;
    case D9V_M_IDirect3DDevice9_SetPixelShaderConstantI:
        if (a[1] + a[3] <= 16) memcpy(&d->psi[a[1]][0], (const void *)(uintptr_t)a[2], (size_t)a[3] * 16);
        return D3D_OK;
    case D9V_M_IDirect3DDevice9_SetVertexShaderConstantB:
        for (uint32_t i = 0; i < a[3] && a[1] + i < 16; i++) d->vsb[a[1] + i] = ((const uint32_t *)(uintptr_t)a[2])[i] != 0;
        return D3D_OK;
    case D9V_M_IDirect3DDevice9_SetPixelShaderConstantB:
        for (uint32_t i = 0; i < a[3] && a[1] + i < 16; i++) d->psb[a[1] + i] = ((const uint32_t *)(uintptr_t)a[2])[i] != 0;
        return D3D_OK;
    case D9V_M_IDirect3DDevice9_CreateTexture: return d9v_create_texture(d, a);
    case D9V_M_IDirect3DDevice9_CreateVertexShader: return d9v_shader_new(d, 0, a);
    case D9V_M_IDirect3DDevice9_CreatePixelShader: return d9v_shader_new(d, 1, a);
    case D9V_M_IDirect3DDevice9_CreateVertexBuffer: return d9v_vb_new(d, a);
    case D9V_M_IDirect3DDevice9_CreateIndexBuffer: return d9v_ib_new(d, a);
    case D9V_M_IDirect3DDevice9_CreateVertexDeclaration: return d9v_decl_new(d, a);
    case D9V_M_IDirect3DDevice9_SetStreamSource: return d9v_set_stream(d, (uint32_t)a[1], (uintptr_t)a[2], (uint32_t)a[3], (uint32_t)a[4]);
    case D9V_M_IDirect3DDevice9_SetIndices: return d9v_set_indices(d, (uintptr_t)a[1]);
    case D9V_M_IDirect3DDevice9_SetVertexDeclaration: d->decl = (d9v_res *)(uintptr_t)a[1]; return D3D_OK;
    case D9V_M_IDirect3DDevice9_SetFVF: d->fvf = (uint32_t)a[1]; d->decl = 0; return D3D_OK;
    case D9V_M_IDirect3DDevice9_GetFVF: *(uint32_t *)(uintptr_t)a[1] = d->fvf; return D3D_OK;
    case D9V_M_IDirect3DDevice9_SetVertexShader: d->vs = (d9v_res *)(uintptr_t)a[1]; return D3D_OK;
    case D9V_M_IDirect3DDevice9_SetPixelShader: d->ps = (d9v_res *)(uintptr_t)a[1]; return D3D_OK;
    case D9V_M_IDirect3DDevice9_GetVertexShader: *(uint64_t *)(uintptr_t)a[1] = (uint64_t)(uintptr_t)d->vs; return D3D_OK;
    case D9V_M_IDirect3DDevice9_GetPixelShader: *(uint64_t *)(uintptr_t)a[1] = (uint64_t)(uintptr_t)d->ps; return D3D_OK;
    case D9V_M_IDirect3DDevice9_DrawPrimitive:
        return d9v_draw_prim(d, (int)a[1], (uint32_t)a[2], (uint32_t)a[3]);
    case D9V_M_IDirect3DDevice9_DrawIndexedPrimitive:
        return d9v_draw_indexed(d, (int)a[1], (int32_t)a[2], (uint32_t)a[3], (uint32_t)a[4], (uint32_t)a[5], (uint32_t)a[6]);
    case D9V_M_IDirect3DDevice9_DrawPrimitiveUP:
        return d9v_draw_up(d, (int)a[1], (uint32_t)a[2], (const void *)(uintptr_t)a[3], (uint32_t)a[4]);
    case D9V_M_IDirect3DDevice9_DrawIndexedPrimitiveUP:
        return d9v_draw_indexed_up(d, (int)a[1], (uint32_t)a[2], (uint32_t)a[3], (uint32_t)a[4], (const void *)(uintptr_t)a[5],
                                   (uint32_t)a[6], (const void *)(uintptr_t)a[7], (uint32_t)a[8]);
    case D9V_M_IDirect3DDevice9_CreateStateBlock: {
        /* CreateStateBlock(Type, IDirect3DStateBlock9**): the block is born empty; Capture fills it */
        uint64_t sb = d9v_sb_new(d, (uint32_t)a[1]);
        if ((int32_t)(uint32_t)sb < 0) return (uint32_t)sb;         /* an HRESULT, not a pointer */
        if (a[2]) *(uint64_t *)(uintptr_t)a[2] = sb;
        return D3D_OK;
    }
    case D9V_M_IDirect3DDevice9_ValidateDevice: *(uint32_t *)(uintptr_t)a[1] = 1; return D3D_OK;
    case D9V_M_IDirect3DDevice9_SetSoftwareVertexProcessing: return D3D_OK;
    case D9V_M_IDirect3DDevice9_GetSoftwareVertexProcessing: return 0;
    case D9V_M_IDirect3DDevice9_ShowCursor: return 0;
    case D9V_M_IDirect3DDevice9_SetNPatchMode: return D3D_OK;
    default: break;
    }
    /* resource creation and the rest of the surface API arrive with the milestones that need them */
    if (d9v_trace())
        fprintf(stderr, "d3d9: IDirect3DDevice9.%s not implemented\n", d9v_ifaces[D9V_IF_IDirect3DDevice9].meths[idx]);
    return E_NOTIMPL;
}

uint64_t d9v_call(void *self, uint32_t iface, uint32_t idx, const uint64_t *a) {
    if (iface == D9V_IF_IDirect3D9) return d9v_api9_call(self, idx, a);
    if (iface == D9V_IF_IDirect3DDevice9) return dev9_call((d9v_dev *)self, idx, a);
    if (iface == D9V_IF_IDirect3DVertexBuffer9 || iface == D9V_IF_IDirect3DIndexBuffer9) return d9v_buf_call(self, idx, a);
    if (iface == D9V_IF_IDirect3DVertexDeclaration9) return d9v_decl_call(self, idx, a);
    if (iface == D9V_IF_IDirect3DTexture9) return d9v_tex_call(self, idx, a);
    if (iface == D9V_IF_IDirect3DSurface9) return d9v_surf_call(self, idx, a);
    if (iface == D9V_IF_IDirect3DVertexShader9 || iface == D9V_IF_IDirect3DPixelShader9) return d9v_shader_call(self, idx, a);
    if (iface == D9V_IF_IDirect3DStateBlock9) return d9v_sb_call(self, idx, a);
    if (d9v_trace())
        fprintf(stderr, "d3d9: %s.%s not implemented\n", d9v_ifaces[iface].name, d9v_ifaces[iface].meths[idx]);
    return E_NOTIMPL;
}
