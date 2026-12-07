/* Drawing: the fixed-function pipeline, the vertex streams, and the pipeline cache.
 *
 * A D3D9 program reaches a draw one of two ways. With a shader set, the bytecode is the program's own
 * and this file has no business translating it - that is the bake path (f3). With no shader set, the
 * pipeline is the fixed-function one: the device's own transform, the vertex's diffuse colour,
 * whatever the texture stages make of it. Those few programs are compiled at build time, by
 * tools/d9v_shaders.py, into SPIR-V this file only ever loads.
 *
 * Topology, cull, depth and blend come from the render state the program set; the matrices come from
 * SetTransform. The pipeline is cached by all of it, because the driver's pipeline compile is the
 * expensive thing in a frame and D3D9 programs switch state constantly.
 */
#include "linux/d9v.h"
#include <stdarg.h>
#include "linux/d9v_spv.inc"

static void say(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    fputs("d3d9: ", stderr); vfprintf(stderr, fmt, ap); fputc('\n', stderr);
    va_end(ap);
}

static VkShaderModule shader(const uint32_t *spv, size_t words) {
    VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = words * 4; ci.pCode = spv;
    VkShaderModule m = 0;
    if (vkCreateShaderModule(g_vk.dev, &ci, 0, &m) != VK_SUCCESS) { say("vkCreateShaderModule"); return 0; }
    return m;
}

/* D3DPT_* -> VkPrimitiveTopology */
static VkPrimitiveTopology topo(int kind) {
    switch (kind) {
    case 2: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    case 3: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
    case 4: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    case 5: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    case 6: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
    default: return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    }
}

/* A draw in D3D9 counts primitives, not vertices: three vertices per triangle, two per line. */
static uint32_t vtcs(int kind, uint32_t prims) {
    switch (kind) {
    case 1: return prims;                 /* D3DPT_POINTLIST */
    case 2: return prims * 2;             /* D3DPT_LINELIST */
    case 3: return prims + 1;             /* D3DPT_LINESTRIP */
    case 5: case 6: return prims + 2;     /* D3DPT_TRIANGLESTRIP / TRIANGLEFAN */
    default: return prims * 3;            /* D3DPT_TRIANGLELIST */
    }
}

static VkCompareOp cmp(uint32_t f) {
    switch (f) {
    case 1: return VK_COMPARE_OP_NEVER;
    case 2: return VK_COMPARE_OP_LESS;
    case 3: return VK_COMPARE_OP_EQUAL;
    case 4: return VK_COMPARE_OP_LESS_OR_EQUAL;
    case 5: return VK_COMPARE_OP_GREATER;
    case 6: return VK_COMPARE_OP_NOT_EQUAL;
    case 7: return VK_COMPARE_OP_GREATER_OR_EQUAL;
    default: return VK_COMPARE_OP_ALWAYS;
    }
}

/* D3DBLEND_* -> VkBlendFactor */
static VkBlendFactor blend(uint32_t f) {
    switch (f) {
    case 1: return VK_BLEND_FACTOR_ZERO;
    case 3: return VK_BLEND_FACTOR_SRC_COLOR;
    case 4: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case 5: return VK_BLEND_FACTOR_SRC_ALPHA;
    case 6: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case 7: return VK_BLEND_FACTOR_DST_ALPHA;
    case 8: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case 9: return VK_BLEND_FACTOR_DST_COLOR;
    case 10: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case 11: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    default: return VK_BLEND_FACTOR_ONE;
    }
}

/* ---- the fixed-function vertex layouts ------------------------------------------------------- */

#define D3DFVF_POSITION_MASK 0x00e
#define D3DFVF_XYZ           0x002
#define D3DFVF_NORMAL        0x010
#define D3DFVF_DIFFUSE       0x040
#define D3DFVF_TEXCOUNT_MASK 0xf00

/* Only the layouts the compiled fixed-function shader declares. A FVF outside this set is traced and
 * drawn as nothing rather than as something wrong: a plausible-looking triangle in the wrong place is
 * harder to notice than no triangle at all. */
static int fvf_layout(uint32_t fvf, uint32_t *stride, int *has_color) {
    if ((fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZ) return 0;
    if (fvf & D3DFVF_NORMAL) return 0;
    if ((fvf & D3DFVF_TEXCOUNT_MASK) >> 8) return 0;
    *has_color = (fvf & D3DFVF_DIFFUSE) != 0;
    *stride = 12 + (*has_color ? 4 : 0);
    return 1;
}

/* A vertex declaration that describes the same two attributes is the same layout: a program that
 * prefers IDirect3DVertexDeclaration9 over SetFVF gets the fixed-function path too. D3DVERTEXELEMENT9
 * is (stream, offset, type, method, usage, usageindex), six uint16s per element. */
static uint32_t decl_as_fvf(const d9v_res *decl) {
    if (!decl || !decl->nelem || !decl->elems) return 0;
    uint32_t fvf = 0;
    for (uint32_t i = 0; i < decl->nelem; i++) {
        const uint16_t *e = decl->elems + i * 6;
        uint32_t stream = e[0], off = e[1], type = e[2], method = e[3], usage = e[4], uidx = e[5];
        if (stream || method != 0 || off > 12) return 0;
        if (usage == 0 && uidx == 0 && type == 2 && off == 0) fvf |= D3DFVF_XYZ;            /* POSITION, D3DDECLTYPE_FLOAT3 */
        else if (usage == 10 && uidx == 0 && type == 5 && off == 12) fvf |= D3DFVF_DIFFUSE; /* COLOR, D3DDECLTYPE_UBYTE4 */
        else return 0;
    }
    return fvf;
}

/* ---- staging ---------------------------------------------------------------------------------- */

/* Carve n bytes out of this frame's arena: the buffer to bind, the offset into it, and where to
 * write. A new arena is started only when the last one is full, and the old one stays alive because
 * commands already recorded point into it. */
static int stage(d9v_dev *d, VkDeviceSize n, VkBuffer *buf, VkDeviceSize *off, void **map) {
    n = (n + 15) & ~(VkDeviceSize)15;                    /* 4 is D3D's minimum, 16 keeps the slices apart */
    if (n < 16) n = 16;
    for (int i = 0; i < d->narena; i++) {
        d9v_arena *a = &d->arena[i];
        if (a->cap - a->used >= n) {
            *buf = a->buf; *off = a->used; *map = (uint8_t *)a->map + a->used;
            a->used += n;
            return 1;
        }
    }
    d9v_arena *na = realloc(d->arena, (size_t)(d->narena + 1) * sizeof *na);
    if (!na) return 0;
    d->arena = na;
    d9v_arena *a = &d->arena[d->narena];
    memset(a, 0, sizeof *a);
    a->cap = n + (n >> 1) + (1u << 20);                  /* one arena per megabyte of geometry */
    a->buf = d9v_buffer(a->cap, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT, &a->mem);
    if (!a->buf) return 0;
    if (vkMapMemory(g_vk.dev, a->mem, 0, VK_WHOLE_SIZE, 0, &a->map) != VK_SUCCESS) { a->map = 0; return 0; }
    d->narena++;
    *buf = a->buf; *off = 0; *map = a->map;
    a->used = n;
    return 1;
}

/* ---- the pipeline ----------------------------------------------------------------------------- */

static VkPipelineLayout layout(d9v_dev *d) {
    if (d->playout) return d->playout;
    VkPushConstantRange r = {VK_SHADER_STAGE_VERTEX_BIT, 0, 64};
    VkPipelineLayoutCreateInfo ci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    ci.pushConstantRangeCount = 1; ci.pPushConstantRanges = &r;
    if (vkCreatePipelineLayout(g_vk.dev, &ci, 0, &d->playout) != VK_SUCCESS) { say("vkCreatePipelineLayout"); d->playout = 0; }
    return d->playout;
}

static VkPipeline make_pipeline(d9v_dev *d, VkPrimitiveTopology top, uint32_t stride, int has_color, uint64_t key) {
    VkPipelineLayout pl = layout(d);
    if (!pl) return 0;
    VkShaderModule vs = shader(d9v_spv_ff_xyz_diffuse_vert, sizeof d9v_spv_ff_xyz_diffuse_vert / 4);
    VkShaderModule fs = shader(d9v_spv_ff_xyz_diffuse_frag, sizeof d9v_spv_ff_xyz_diffuse_frag / 4);
    if (!vs || !fs) {
        if (vs) vkDestroyShaderModule(g_vk.dev, vs, 0);
        if (fs) vkDestroyShaderModule(g_vk.dev, fs, 0);
        return 0;
    }

    VkPipelineShaderStageCreateInfo st[2] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main"},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main"},
    };
    VkVertexInputBindingDescription vb = {0, stride, VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription at[2] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
        {1, 0, VK_FORMAT_B8G8R8A8_UNORM, 12},
    };
    VkPipelineVertexInputStateCreateInfo vin = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vin.vertexBindingDescriptionCount = 1; vin.pVertexBindingDescriptions = &vb;
    vin.vertexAttributeDescriptionCount = (uint32_t)(has_color ? 2 : 1); vin.pVertexAttributeDescriptions = at;

    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = top; ia.primitiveRestartEnable = VK_FALSE;

    VkPipelineViewportStateCreateInfo vps = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vps.viewportCount = 1; vps.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.lineWidth = 1.0f;
    /* D3D9's default is CULL_CCW: counter-clockwise faces are culled, so a clockwise triangle is
       the one a program expects to see. The winding the rasteriser sees is the winding after the
       vertex shader's y flip, and measured against a fixture's clockwise rect that is clockwise
       here too - so front face maps straight across, and only which side is culled changes. */
    switch (d->rs[22]) {                       /* D3DRS_CULLMODE */
    case 1: rs.cullMode = VK_CULL_MODE_NONE; break;                                   /* D3DCULL_NONE */
    case 2: rs.cullMode = VK_CULL_MODE_BACK_BIT; rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE; break;
    default: rs.cullMode = VK_CULL_MODE_BACK_BIT; rs.frontFace = VK_FRONT_FACE_CLOCKWISE; break;
    }

    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = (d->rs[7] & 1) && d->depv;
    ds.depthWriteEnable = d->rs[14] && d->depv;
    ds.depthCompareOp = cmp(d->rs[23]);
    ds.stencilTestEnable = VK_FALSE;

    VkPipelineColorBlendAttachmentState cb = {0};
    cb.blendEnable = d->rs[27] & 1;
    cb.srcColorBlendFactor = blend(d->rs[19]);
    cb.dstColorBlendFactor = blend(d->rs[20]);
    cb.colorBlendOp = VK_BLEND_OP_ADD;
    cb.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    cb.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    cb.alphaBlendOp = VK_BLEND_OP_ADD;
    cb.colorWriteMask = d->rs[168] & 0xf;
    VkPipelineColorBlendStateCreateInfo cbs = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cbs.attachmentCount = 1; cbs.pAttachments = &cb;

    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dsc = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dsc.dynamicStateCount = 2; dsc.pDynamicStates = dyn;

    VkPipelineRenderingCreateInfo rci = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rci.colorAttachmentCount = 1; rci.pColorAttachmentFormats = &d->vfmt;
    rci.depthAttachmentFormat = d->depv ? d->dfmt : VK_FORMAT_UNDEFINED;

    VkGraphicsPipelineCreateInfo ci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    ci.pNext = &rci;
    ci.stageCount = 2; ci.pStages = st;
    ci.pVertexInputState = &vin; ci.pInputAssemblyState = &ia;
    ci.pViewportState = &vps; ci.pRasterizationState = &rs;
    ci.pMultisampleState = &ms; ci.pDepthStencilState = &ds;
    ci.pColorBlendState = &cbs; ci.pDynamicState = &dsc;
    ci.layout = pl;
    VkPipeline p = 0;
    VkResult r = vkCreateGraphicsPipelines(g_vk.dev, 0, 1, &ci, 0, &p);
    vkDestroyShaderModule(g_vk.dev, vs, 0);
    vkDestroyShaderModule(g_vk.dev, fs, 0);
    if (r != VK_SUCCESS) { say("vkCreateGraphicsPipelines: %d (key %#llx)", r, (unsigned long long)key); return 0; }
    return p;
}

static VkPipeline pipeline(d9v_dev *d, uint32_t fvf, VkPrimitiveTopology top, uint32_t stride, int has_color) {
    uint64_t key = fvf | ((uint64_t)top << 20) | ((uint64_t)d->rs[22] << 32) | ((uint64_t)(d->rs[7] & 1) << 36)
                 | ((uint64_t)(d->rs[14] ? 1 : 0) << 37) | ((uint64_t)d->rs[23] << 40) | ((uint64_t)(d->rs[27] & 1) << 44)
                 | ((uint64_t)d->rs[19] << 45) | ((uint64_t)d->rs[20] << 49) | ((uint64_t)(d->rs[168] & 0xf) << 53)
                 | ((uint64_t)(d->depv ? 1 : 0) << 57) | ((uint64_t)(d->dfmt & 0xff) << 58);
    for (int i = 0; i < d->npipes; i++) if (d->pipes[i].key == key) return d->pipes[i].p;
    VkPipeline p = make_pipeline(d, top, stride, has_color, key);
    if (!p) return 0;
    struct d9v_pipe *np = realloc(d->pipes, (size_t)(d->npipes + 1) * sizeof *np);
    if (!np) return p;
    d->pipes = np;
    d->pipes[d->npipes].key = key;
    d->pipes[d->npipes].p = p;
    d->npipes++;
    return p;
}

/* ---- the state a draw needs, pushed into the command buffer ------------------------------------ */

static void set_viewport(d9v_dev *d) {
    VkViewport v = {d->viewport[0], d->viewport[1], d->viewport[2], d->viewport[3], d->viewport[4], d->viewport[5]};
    vkCmdSetViewport(d->cmd, 0, 1, &v);
    VkRect2D s = {{d->scissor[0], d->scissor[1]},
                  {(uint32_t)(d->scissor[2] - d->scissor[0]), (uint32_t)(d->scissor[3] - d->scissor[1])}};
    if (!(d->rs[174] & 1) || s.extent.width == 0 || s.extent.height == 0)
        s = (VkRect2D){{0, 0}, {(uint32_t)d->w, (uint32_t)d->h}};
    vkCmdSetScissor(d->cmd, 0, 1, &s);
}

/* p' = p * World * View * Projection, row-vector: one 4x4 pushed to the vertex stage */
static void push_wvp(d9v_dev *d, VkPipelineLayout pl) {
    float m[16], wvp[16];
    d9v_matmul(m, d->world, d->view);
    d9v_matmul(wvp, m, d->proj);
    vkCmdPushConstants(d->cmd, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, 64, wvp);
}

static uint64_t draw(d9v_dev *d, int kind, const void *verts, uint32_t stride, uint32_t first, uint32_t count,
                     const void *idx, uint32_t idxfmt, uint32_t start, uint32_t icount, uint32_t nverts) {
    if (d->vs || d->ps) {                       /* a program's own shader: the bake path, f3 */
        if (d9v_trace()) say("draw with a program shader is not baked yet (f3)");
        return D3D_OK;
    }
    uint32_t fvf = d->fvf ? d->fvf : decl_as_fvf(d->decl);
    uint32_t lstride = 0;
    int has_color = 0;
    if (!fvf || !fvf_layout(fvf, &lstride, &has_color)) {
        if (d9v_trace()) say("no fixed-function layout for FVF %#x: nothing drawn", (unsigned)fvf);
        return D3D_OK;
    }
    if (!stride) stride = lstride;
    if (!verts) return D3D_OK;
    if (!count && !icount) return D3D_OK;

    d9v_scope_open(d);
    VkPipelineLayout pl = layout(d);
    VkPipeline p = pipeline(d, fvf, topo(kind), lstride, has_color);
    if (!p) return D3D_OK;

    VkDeviceSize vn = (VkDeviceSize)(nverts ? nverts : count) * stride;
    VkBuffer vbuf; VkDeviceSize voff; void *dst;
    if (!stage(d, vn, &vbuf, &voff, &dst)) return D3D_OK;
    memcpy(dst, verts, (size_t)vn);

    VkBuffer ibuf = 0; VkDeviceSize ioff = 0;
    if (idx) {
        VkDeviceSize in = (VkDeviceSize)icount * (idxfmt == 102 ? 4 : 2);  /* D3DFMT_INDEX32 = 102, D3DFMT_INDEX16 = 101 */
        void *idst;
        if (!stage(d, in, &ibuf, &ioff, &idst)) return D3D_OK;
        memcpy(idst, idx, (size_t)in);
    }

    if (d9v_trace())
        say("draw: %u verts, %u indices, fvf %#x, stride %u, pipeline %d", nverts ? nverts : count, icount,
            (unsigned)fvf, stride, p ? 1 : 0);
    vkCmdBindPipeline(d->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    push_wvp(d, pl);
    set_viewport(d);
    vkCmdBindVertexBuffers(d->cmd, 0, 1, &vbuf, &voff);
    if (idx) {
        vkCmdBindIndexBuffer(d->cmd, ibuf, ioff, idxfmt == 102 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16);
        vkCmdDrawIndexed(d->cmd, icount, 1, start, 0, 0);
    } else {
        vkCmdDraw(d->cmd, count, 1, first, 0);
    }
    return D3D_OK;
}

uint64_t d9v_draw_prim(d9v_dev *d, int kind, uint32_t start, uint32_t count) {
    d9v_res *vb = d->stream[0];
    if (!vb || !vb->data) { if (d9v_trace()) say("DrawPrimitive with no stream 0"); return D3D_OK; }
    uint32_t n = vtcs(kind, count);
    return draw(d, kind, vb->data + d->stream_off[0], d->stream_stride[0], start, n, 0, 0, 0, 0, start + n);
}

uint64_t d9v_draw_indexed(d9v_dev *d, int kind, int32_t basevert, uint32_t minindex, uint32_t numverts, uint32_t start, uint32_t count) {
    d9v_res *vb = d->stream[0], *ib = d->indices;
    (void)minindex;
    if (!vb || !vb->data || !ib || !ib->data) { if (d9v_trace()) say("DrawIndexedPrimitive with no stream or index buffer"); return D3D_OK; }
    if (basevert && d9v_trace()) say("DrawIndexedPrimitive: BaseVertexIndex %d is not applied yet", basevert);
    return draw(d, kind, vb->data + d->stream_off[0], d->stream_stride[0], 0, 0,
                ib->data + start * (ib->fmt == 102 ? 4 : 2), ib->fmt, 0, vtcs(kind, count), minindex + numverts);
}

uint64_t d9v_draw_up(d9v_dev *d, int kind, uint32_t count, const void *verts, uint32_t stride) {
    uint32_t n = vtcs(kind, count);
    return draw(d, kind, verts, stride, 0, n, 0, 0, 0, 0, n);
}

uint64_t d9v_draw_indexed_up(d9v_dev *d, int kind, uint32_t minindex, uint32_t numverts, uint32_t count, const void *idx,
                             uint32_t idxfmt, const void *verts, uint32_t stride) {
    return draw(d, kind, verts, stride, 0, 0, idx, idxfmt, 0, vtcs(kind, count), minindex + numverts);
}
