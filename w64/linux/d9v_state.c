/* Device state: transforms, the texture/stage bindings, and the buffers a draw reads.
 *
 * D3D9 matrices are row-major and multiply row-vector-first: p' = p * World * View * Projection. The
 * device keeps the three the program set and composes them once per draw (d9v_draw.c), so a program
 * that sets World every frame does not pay for a composition it does not use.
 */
#include "linux/d9v.h"

void d9v_identity(float *m) {
    memset(m, 0, 64);
    m[0] = m[5] = m[10] = m[15] = 1.0f;
}

/* o = a * b, row-major, row-vector convention */
void d9v_matmul(float *o, const float *a, const float *b) {
    float t[16];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a[i * 4 + k] * b[k * 4 + j];
            t[i * 4 + j] = s;
        }
    memcpy(o, t, 64);
}

void d9v_set_transform(d9v_dev *d, uint32_t t, const float *m) {
    switch (t) {
    case 2: memcpy(d->view, m, 64); break;      /* D3DTS_VIEW */
    case 3: memcpy(d->proj, m, 64); break;      /* D3DTS_PROJECTION */
    case 4: break;                              /* D3DTS_VIEWPROJ is read-only in practice */
    case 256: memcpy(d->world, m, 64); break;   /* D3DTS_WORLD */
    default:
        if (t >= 16 && t < 24) memcpy(d->texm[t - 16], m, 64);      /* D3DTS_TEXTURE0..7 */
        else if (d9v_trace()) fprintf(stderr, "d3d9: SetTransform(%u) has no home yet\n", t);
    }
}

const float *d9v_get_transform(d9v_dev *d, uint32_t t) {
    switch (t) {
    case 2: return d->view;
    case 3: return d->proj;
    case 256: return d->world;
    default:
        if (t >= 16 && t < 24) return d->texm[t - 16];
        return 0;
    }
}

void d9v_set_texture(d9v_dev *d, uint32_t stage, uintptr_t tex) {
    if (stage < 8) d->tex[stage] = (d9v_res *)tex;
}

uint64_t d9v_get_texture(d9v_dev *d, uint32_t stage) {
    return stage < 8 ? (uint64_t)(uintptr_t)d->tex[stage] : 0;
}

uint64_t d9v_set_stream(d9v_dev *d, uint32_t n, uintptr_t vb, uint32_t off, uint32_t stride) {
    if (n >= 16) return D3DERR_INVALIDCALL;
    d->stream[n] = (d9v_res *)vb;
    d->stream_off[n] = off;
    d->stream_stride[n] = stride;
    return D3D_OK;
}

uint64_t d9v_set_indices(d9v_dev *d, uintptr_t ib) {
    d->indices = (d9v_res *)ib;
    return D3D_OK;
}

/* ---- vertex and index buffers, and vertex declarations ---------------------------------------
 *
 * A program locks a buffer, writes bytes into it and unlocks. There is no Vulkan buffer behind
 * d9v_res: the bytes are the program's, and a draw copies the range it needs into the staging
 * buffer. A fixture's triangle list is 48 bytes and a per-resource device allocation plus a fence to
 * go with it would cost more than the copy; when a program's upload cost starts to matter, this is
 * the function to change and the place it changes in.
 */
static d9v_res *buf_new(d9v_dev *d, uint32_t iface, uint32_t kind, uint32_t length) {
    d9v_res *r = d9v_new(iface, kind, sizeof *r);
    if (!r) return 0;
    r->dev = d;
    r->size = length;
    r->data = calloc(1, length ? length : 1);
    if (!r->data) { free(r); return 0; }
    return r;
}

uint64_t d9v_vb_new(d9v_dev *d, const uint64_t *a) {
    d9v_res *r = buf_new(d, D9V_IF_IDirect3DVertexBuffer9, K_VB, (uint32_t)a[1]);
    if (!r) return D3DERR_OUTOFVIDEOMEMORY;
    r->usage = (uint32_t)a[2];
    r->fvf = (uint32_t)a[3];
    r->pool = (uint32_t)a[4];
    *(uint64_t *)(uintptr_t)a[5] = (uint64_t)(uintptr_t)r;
    if (d9v_trace()) fprintf(stderr, "d3d9: vertex buffer %u bytes, FVF %#x\n", (unsigned)r->size, (unsigned)r->fvf);
    return D3D_OK;
}

uint64_t d9v_ib_new(d9v_dev *d, const uint64_t *a) {
    d9v_res *r = buf_new(d, D9V_IF_IDirect3DIndexBuffer9, K_IB, (uint32_t)a[1]);
    if (!r) return D3DERR_OUTOFVIDEOMEMORY;
    r->usage = (uint32_t)a[2];
    r->fmt = (uint32_t)a[3];
    r->pool = (uint32_t)a[4];
    *(uint64_t *)(uintptr_t)a[5] = (uint64_t)(uintptr_t)r;
    if (d9v_trace()) fprintf(stderr, "d3d9: index buffer %u bytes, format %u\n", (unsigned)r->size, (unsigned)r->fmt);
    return D3D_OK;
}

/* D3DVERTEXELEMENT9 is (stream, offset, type, method, usage, usageindex), six uint16s, closed by the
 * D3DDECL_END marker; the marker is not an element and is not copied. */
uint64_t d9v_decl_new(d9v_dev *d, const uint64_t *a) {
    const uint16_t *el = (const uint16_t *)(uintptr_t)a[1];
    if (!el) return D3DERR_INVALIDCALL;
    uint32_t n = 0;
    while (n < 64 && !(el[n * 6] == 0xff && el[n * 6 + 4] == 0 && el[n * 6 + 5] == 0)) n++;
    d9v_res *r = d9v_new(D9V_IF_IDirect3DVertexDeclaration9, K_DECL, sizeof *r);
    if (!r) return D3DERR_OUTOFVIDEOMEMORY;
    r->dev = d;
    r->nelem = n;
    r->elems = calloc(n ? n * 6 : 1, sizeof *r->elems);
    if (!r->elems) { free(r); return D3DERR_OUTOFVIDEOMEMORY; }
    for (uint32_t i = 0; i < n * 6; i++) r->elems[i] = el[i];
    *(uint64_t *)(uintptr_t)a[2] = (uint64_t)(uintptr_t)r;
    if (d9v_trace()) fprintf(stderr, "d3d9: vertex declaration with %u elements\n", (unsigned)n);
    return D3D_OK;
}

uint64_t d9v_buf_call(void *self, uint32_t idx, const uint64_t *a) {
    d9v_res *r = self;
    uint32_t lock = r->hdr.kind == K_IB ? D9V_M_IDirect3DIndexBuffer9_Lock : D9V_M_IDirect3DVertexBuffer9_Lock;
    if (idx == lock) {
        if (!a[3]) return D3DERR_INVALIDCALL;
        uint32_t off = (uint32_t)a[1];
        if (off > r->size) return D3DERR_INVALIDCALL;
        *(uint64_t *)(uintptr_t)a[3] = (uint64_t)(uintptr_t)(r->data + off);
        r->lockoff = (int)off;
        r->lockflags = (int)(uint32_t)a[4];
        r->lockcount++;
        return D3D_OK;
    }
    if (idx == lock + 1) {                       /* Unlock */
        if (r->lockcount > 0) r->lockcount--;
        return D3D_OK;
    }
    if (idx == 0) return E_NOINTERFACE;
    if (idx == 1) return ++r->hdr.ref;
    if (idx == 2) {
        if (r->hdr.ref > 1) return --r->hdr.ref;
        free(r->data);
        free(r);
        return 0;
    }
    if (idx == 13) {                             /* GetDesc */
        uint32_t *desc = (uint32_t *)(uintptr_t)a[1];
        memset(desc, 0, 24);
        desc[2] = r->usage; desc[3] = r->pool; desc[4] = r->size; desc[5] = r->fvf;
        return D3D_OK;
    }
    if (d9v_trace())
        fprintf(stderr, "d3d9: %s.%s not implemented\n", d9v_ifaces[r->hdr.kind == K_IB ? D9V_IF_IDirect3DIndexBuffer9
                                 : D9V_IF_IDirect3DVertexBuffer9].name, d9v_ifaces[r->hdr.kind == K_IB
                                 ? D9V_IF_IDirect3DIndexBuffer9 : D9V_IF_IDirect3DVertexBuffer9].meths[idx]);
    return E_NOTIMPL;
}

uint64_t d9v_decl_call(void *self, uint32_t idx, const uint64_t *a) {
    d9v_res *r = self;
    (void)a;
    if (idx == D9V_M_IDirect3DVertexDeclaration9_QueryInterface) return E_NOINTERFACE;
    if (idx == D9V_M_IDirect3DVertexDeclaration9_AddRef) return ++r->hdr.ref;
    if (idx == D9V_M_IDirect3DVertexDeclaration9_Release) {
        if (r->hdr.ref > 1) return --r->hdr.ref;
        free(r->elems);
        free(r);
        return 0;
    }
    return D3D_OK;
}

/* ---- state blocks (IDirect3DStateBlock9) ------------------------------------------------------ */

/* D3DSBT_ALL captures everything a draw reads; _PIXELSTATE and _VERTEXSTATE the halves. This device
 * keeps one flat set of state, so the two halves are the same arrays - the type is recorded so
 * GetDevice/Apply stay honest, and Apply restores all of it either way. */
static void sb_capture(d9v_sb *b) {
    d9v_dev *d = b->dev;
    memcpy(b->rs, d->rs, sizeof b->rs);
    memcpy(b->tss, d->tss, sizeof b->tss);
    memcpy(b->samp, d->samp, sizeof b->samp);
    memcpy(b->tex, d->tex, sizeof b->tex);
    memcpy(b->world, d->world, 64); memcpy(b->view, d->view, 64); memcpy(b->proj, d->proj, 64);
    memcpy(b->texm, d->texm, sizeof b->texm);
    memcpy(b->viewport, d->viewport, sizeof b->viewport);
    memcpy(b->scissor, d->scissor, sizeof b->scissor);
    b->fvf = d->fvf; b->decl = d->decl; b->vs = d->vs; b->ps = d->ps;
    memcpy(b->stream, d->stream, sizeof b->stream);
    memcpy(b->stream_off, d->stream_off, sizeof b->stream_off);
    memcpy(b->stream_stride, d->stream_stride, sizeof b->stream_stride);
    b->indices = d->indices; b->index_base = d->index_base; b->index_stride = d->index_stride;
    b->captured = 1;
}

static void sb_apply(d9v_sb *b) {
    d9v_dev *d = b->dev;
    memcpy(d->rs, b->rs, sizeof b->rs);
    memcpy(d->tss, b->tss, sizeof b->tss);
    memcpy(d->samp, b->samp, sizeof b->samp);
    memcpy(d->tex, b->tex, sizeof b->tex);
    memcpy(d->world, b->world, 64); memcpy(d->view, b->view, 64); memcpy(d->proj, b->proj, 64);
    memcpy(d->texm, b->texm, sizeof b->texm);
    memcpy(d->viewport, b->viewport, sizeof b->viewport);
    memcpy(d->scissor, b->scissor, sizeof b->scissor);
    d->fvf = b->fvf; d->decl = b->decl; d->vs = b->vs; d->ps = b->ps;
    memcpy(d->stream, b->stream, sizeof b->stream);
    memcpy(d->stream_off, b->stream_off, sizeof b->stream_off);
    memcpy(d->stream_stride, b->stream_stride, sizeof b->stream_stride);
    d->indices = b->indices; d->index_base = b->index_base; d->index_stride = b->index_stride;
}

uint64_t d9v_sb_new(d9v_dev *d, uint32_t type) {
    d9v_sb *b = d9v_new(D9V_IF_IDirect3DStateBlock9, K_SB, sizeof *b);
    if (!b) return D3DERR_OUTOFVIDEOMEMORY;
    b->dev = d; b->type = type;
    return (uint64_t)(uintptr_t)b;
}

uint64_t d9v_sb_call(void *self, uint32_t idx, const uint64_t *a) {
    d9v_sb *b = self;
    switch (idx) {
    case D9V_M_IDirect3DStateBlock9_QueryInterface: return E_NOINTERFACE;
    case D9V_M_IDirect3DStateBlock9_AddRef: return ++b->hdr.ref;
    case D9V_M_IDirect3DStateBlock9_Release:
        if (b->hdr.ref > 1) return --b->hdr.ref;
        free(b);
        return 0;
    case D9V_M_IDirect3DStateBlock9_GetDevice:
        if (a[1]) *(uint64_t *)(uintptr_t)a[1] = (uint64_t)(uintptr_t)b->dev;
        return D3D_OK;
    case D9V_M_IDirect3DStateBlock9_Capture: sb_capture(b); return D3D_OK;
    case D9V_M_IDirect3DStateBlock9_Apply:
        if (!b->captured) return D3DERR_INVALIDCALL;
        sb_apply(b);
        return D3D_OK;
    }
    return E_NOTIMPL;
}

/* Reset: same window, possibly a new back buffer size/format */
void d9v_dev_reset(d9v_dev *d, const void *pp) {
    const uint32_t *p = pp;
    uint32_t bw = p[0], bh = p[1], bfmt = p[2];
    uint32_t autods = *(const uint32_t *)((const uint8_t *)pp + 44);
    uint32_t dsfmt = *(const uint32_t *)((const uint8_t *)pp + 48);
    int cw = 0, ch = 0;
    if (d->win) lg_client_size(d->win, &cw, &ch);
    if (!bw) bw = cw ? cw : d->w;
    if (!bh) bh = ch ? ch : d->h;
    if (bfmt) { VkFormat f = d9v_vkfmt(bfmt); if (f != VK_FORMAT_UNDEFINED) d->vfmt = f; }
    d->dfmt = autods ? d9v_vkfmt(dsfmt) : 0;
    if (d->dfmt == VK_FORMAT_UNDEFINED) d->dfmt = VK_FORMAT_D24_UNORM_S8_UINT;
    d->w = 0; d->h = 0;
    d9v_dev_resize(d, (int)bw, (int)bh);
}
