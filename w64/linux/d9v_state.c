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
