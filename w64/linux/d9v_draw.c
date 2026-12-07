/* Drawing: the fixed-function pipeline, the vertex streams, and the pipeline cache.
 *
 * Milestone f2 fills this in. Until then a draw is accepted and does nothing, which keeps a program
 * running long enough for the rest of the device to be exercised.
 */
#include "linux/d9v.h"

static void note(const char *what, d9v_dev *d) {
    if (d9v_trace()) fprintf(stderr, "d3d9: %s: no pipeline yet (%d vertices' worth of state set)\n", what, d->fvf != 0);
}

uint64_t d9v_draw_prim(d9v_dev *d, int kind, uint32_t start, uint32_t count) {
    (void)kind; (void)start; (void)count; note("DrawPrimitive", d);
    return D3D_OK;
}

uint64_t d9v_draw_indexed(d9v_dev *d, int kind, int32_t basevert, uint32_t minindex, uint32_t numverts, uint32_t start, uint32_t count) {
    (void)kind; (void)basevert; (void)minindex; (void)numverts; (void)start; (void)count; note("DrawIndexedPrimitive", d);
    return D3D_OK;
}

uint64_t d9v_draw_up(d9v_dev *d, int kind, uint32_t count, const void *verts, uint32_t stride) {
    (void)kind; (void)count; (void)verts; (void)stride; note("DrawPrimitiveUP", d);
    return D3D_OK;
}

uint64_t d9v_draw_indexed_up(d9v_dev *d, int kind, uint32_t minindex, uint32_t numverts, uint32_t count, const void *idx,
                             uint32_t idxfmt, const void *verts, uint32_t stride) {
    (void)kind; (void)minindex; (void)numverts; (void)count; (void)idx; (void)idxfmt; (void)verts; (void)stride;
    note("DrawIndexedPrimitiveUP", d);
    return D3D_OK;
}
