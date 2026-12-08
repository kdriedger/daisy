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
#define D3DFVF_XYZRHW        0x004
#define D3DFVF_NORMAL        0x010
#define D3DFVF_DIFFUSE       0x040
#define D3DFVF_TEX1          0x100
#define D3DFVF_TEXCOUNT_MASK 0xf00

/* Only the layouts the compiled fixed-function shader declares. A FVF outside this set is traced and
 * drawn as nothing rather than as something wrong: a plausible-looking triangle in the wrong place is
 * harder to notice than no triangle at all. The set is small on purpose - it is the number of
 * ff_xyz_* shader pairs in w64/linux/shaders, and a new layout means a new pair compiled by
 * tools/d9v_shaders.py, never a layout the runtime makes up at draw time. */
static int fvf_layout(uint32_t fvf, uint32_t *stride, int *has_color, int *has_tex, int *rhw) {
    uint32_t pos = fvf & D3DFVF_POSITION_MASK;
    if (pos != D3DFVF_XYZ && pos != D3DFVF_XYZRHW) return 0;
    if (fvf & D3DFVF_NORMAL) return 0;
    uint32_t ntex = (fvf & D3DFVF_TEXCOUNT_MASK) >> 8;
    if (ntex > 1) return 0;
    *rhw = pos == D3DFVF_XYZRHW;
    if (*rhw && ntex != 1) return 0;    /* the one pre-transformed pair ff_xyzrhw_diffuse_tex1 */
    *has_color = (fvf & D3DFVF_DIFFUSE) != 0;
    *has_tex = ntex == 1;
    *stride = (*rhw ? 16 : 12) + (*has_color ? 4 : 0) + (*has_tex ? 8 : 0);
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
        if (stream || method != 0 || off > 16) return 0;
        if (usage == 0 && uidx == 0 && type == 2 && off == 0) fvf |= D3DFVF_XYZ;            /* POSITION, D3DDECLTYPE_FLOAT3 */
        else if (usage == 10 && uidx == 0 && type == 5 && off == 12) fvf |= D3DFVF_DIFFUSE; /* COLOR, D3DDECLTYPE_UBYTE4 */
        else if (usage == 5 && uidx == 0 && type == 1 && (off == 12 || off == 16)) fvf |= D3DFVF_TEX1; /* TEXCOORD, FLOAT2 */
        else return 0;
    }
    return fvf;
}

/* ---- staging ---------------------------------------------------------------------------------- */

/* Carve n bytes out of this frame's arena: the buffer to bind, the offset into it, and where to
 * write. A new arena is started only when the last one is full, and the old one stays alive because
 * commands already recorded point into it. */
static int stage_raw(d9v_dev *d, VkDeviceSize n, VkBuffer *buf, VkDeviceSize *off, void **map) {
    /* 256, not 16: a uniform buffer's offset must satisfy minUniformBufferOffsetAlignment, and every
       slice here can be one */
    n = (n + 255) & ~(VkDeviceSize)255;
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
    a->buf = d9v_buffer(a->cap, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT
                                 | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &a->mem);
    if (!a->buf) return 0;
    if (vkMapMemory(g_vk.dev, a->mem, 0, VK_WHOLE_SIZE, 0, &a->map) != VK_SUCCESS) { a->map = 0; return 0; }
    d->narena++;
    *buf = a->buf; *off = 0; *map = a->map;
    a->used = n;
    return 1;
}

/* Copy bytes into this frame's staging memory; the draw binds the buffer and offset it returns. */
int d9v_stage(d9v_dev *d, const void *p, VkDeviceSize n, VkBuffer *buf, VkDeviceSize *off, void **map) {
    void *m = 0;
    if (!stage_raw(d, n, buf, off, &m)) return 0;
    if (p) memcpy(m, p, (size_t)n);
    if (map) *map = m;
    return 1;
}

/* ---- the pipeline ----------------------------------------------------------------------------- */

static VkPipelineLayout layout(d9v_dev *d) {
    if (d->playout) return d->playout;
    VkPushConstantRange r = {VK_SHADER_STAGE_VERTEX_BIT, 0, 96};   /* wvp, then viewport, then depth range */
    VkDescriptorSetLayout dsl = d9v_desc_layout(d);       /* constants + samplers, for both kinds of draw */
    VkPipelineLayoutCreateInfo ci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    ci.pushConstantRangeCount = 1; ci.pPushConstantRanges = &r;
    if (dsl) { ci.setLayoutCount = 1; ci.pSetLayouts = &dsl; }
    if (vkCreatePipelineLayout(g_vk.dev, &ci, 0, &d->playout) != VK_SUCCESS) { say("vkCreatePipelineLayout"); d->playout = 0; }
    return d->playout;
}

/* The pipeline a draw gets, once the two modules and the vertex attributes are known: the state on
 * both sides of them is the same whether the program's shaders came from the bake table or the
 * fixed-function pipeline was compiled at build time. The caller hands its modules in and does not
 * keep them. */
static VkPipeline build_pipeline(d9v_dev *d, VkPrimitiveTopology top, uint32_t stride,
                                 const VkVertexInputAttributeDescription *at, uint32_t nat,
                                 VkShaderModule vs, VkShaderModule fs, uint64_t key) {
    VkPipelineLayout pl = layout(d);
    if (!pl || !vs || !fs) return 0;

    VkPipelineShaderStageCreateInfo st[2] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main"},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main"},
    };
    VkVertexInputBindingDescription vb = {0, stride, VK_VERTEX_INPUT_RATE_VERTEX};
    VkPipelineVertexInputStateCreateInfo vin = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vin.vertexBindingDescriptionCount = 1; vin.pVertexBindingDescriptions = &vb;
    vin.vertexAttributeDescriptionCount = nat; vin.pVertexAttributeDescriptions = at;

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

/* the fixed-function program: one vertex layout, XYZ, an optional diffuse colour and an optional
 * texture coordinate (fvf_layout) */
static VkPipeline make_pipeline(d9v_dev *d, VkPrimitiveTopology top, uint32_t stride, int has_color,
                                int has_tex, int rhw, uint64_t key) {
    const uint32_t *vsc, *fsc; uint32_t vsn, fsn;
    if (rhw) {                                    /* pre-transformed: D3DFVF_XYZRHW vertices */
        vsc = d9v_spv_ff_xyzrhw_diffuse_tex1_vert; fsc = d9v_spv_ff_xyzrhw_diffuse_tex1_frag;
        vsn = sizeof d9v_spv_ff_xyzrhw_diffuse_tex1_vert / 4;
        fsn = sizeof d9v_spv_ff_xyzrhw_diffuse_tex1_frag / 4;
    } else {
        vsc = has_tex ? d9v_spv_ff_xyz_diffuse_tex1_vert : d9v_spv_ff_xyz_diffuse_vert;
        fsc = has_tex ? d9v_spv_ff_xyz_diffuse_tex1_frag : d9v_spv_ff_xyz_diffuse_frag;
        vsn = has_tex ? sizeof d9v_spv_ff_xyz_diffuse_tex1_vert / 4 : sizeof d9v_spv_ff_xyz_diffuse_vert / 4;
        fsn = has_tex ? sizeof d9v_spv_ff_xyz_diffuse_tex1_frag / 4 : sizeof d9v_spv_ff_xyz_diffuse_frag / 4;
    }
    VkShaderModule vs = shader(vsc, vsn);
    VkShaderModule fs = shader(fsc, fsn);
    if (!vs || !fs) {
        if (vs) vkDestroyShaderModule(g_vk.dev, vs, 0);
        if (fs) vkDestroyShaderModule(g_vk.dev, fs, 0);
        return 0;
    }
    /* the offsets are fvf_layout's stride: position, then the dword colour, then the two floats of
     * the texture coordinate - the layout D3D's FVF packs and the one the demo's struct declares.
     * XYZRHW's position is four floats, so colour and texture move up by one. */
    uint32_t coff = rhw ? 16 : 12, toff = rhw ? 20 : 16;
    VkVertexInputAttributeDescription at[3] = {
        {0, 0, rhw ? VK_FORMAT_R32G32B32A32_SFLOAT : VK_FORMAT_R32G32B32_SFLOAT, 0},
        {1, 0, VK_FORMAT_B8G8R8A8_UNORM, coff},
        {2, 0, VK_FORMAT_R32G32_SFLOAT, toff},
    };
    return build_pipeline(d, top, stride, at, (uint32_t)(1 + (has_color ? 1 : 0) + (has_tex ? 1 : 0)), vs, fs, key);
}

static VkPipeline pipeline(d9v_dev *d, uint32_t fvf, VkPrimitiveTopology top, uint32_t stride, int has_color,
                           int has_tex, int rhw) {
    uint64_t key = fvf | ((uint64_t)top << 20) | ((uint64_t)d->rs[22] << 32) | ((uint64_t)(d->rs[7] & 1) << 36)
                 | ((uint64_t)(d->rs[14] ? 1 : 0) << 37) | ((uint64_t)d->rs[23] << 40) | ((uint64_t)(d->rs[27] & 1) << 44)
                 | ((uint64_t)d->rs[19] << 45) | ((uint64_t)d->rs[20] << 49) | ((uint64_t)(d->rs[168] & 0xf) << 53)
                 | ((uint64_t)(d->depv ? 1 : 0) << 57) | ((uint64_t)(d->dfmt & 0xff) << 58);
    for (int i = 0; i < d->npipes; i++) if (d->pipes[i].key == key) return d->pipes[i].p;
    VkPipeline p = make_pipeline(d, top, stride, has_color, has_tex, rhw, key);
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
    if (d9v_trace()) say("viewport %g %g %g %g, depth %g..%g (device %dx%d)", d->viewport[0], d->viewport[1],
                         d->viewport[2], d->viewport[3], d->viewport[4], d->viewport[5], d->w, d->h);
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
    if (d9v_trace())
        say("wvp   %g %g %g %g | %g %g %g %g | %g %g %g %g | %g %g %g %g",
            wvp[0], wvp[1], wvp[2], wvp[3], wvp[4], wvp[5], wvp[6], wvp[7],
            wvp[8], wvp[9], wvp[10], wvp[11], wvp[12], wvp[13], wvp[14], wvp[15]);
    vkCmdPushConstants(d->cmd, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, 64, wvp);
}

/* The viewport and depth range for a pre-transformed (D3DFVF_XYZRHW) draw: those vertices are already
 * in screen space, so the vertex shader needs the mapping the fixed function would have applied. */
static void push_viewport(d9v_dev *d, VkPipelineLayout pl) {
    float v[8] = {d->viewport[0], d->viewport[1], d->viewport[2], d->viewport[3],
                  d->viewport[4], d->viewport[5], 0.0f, 0.0f};
    vkCmdPushConstants(d->cmd, pl, VK_SHADER_STAGE_VERTEX_BIT, 64, sizeof v, v);
}

/* ---- a draw with the program's own shaders ----------------------------------------------------- */

static VkFormat elem_fmt(uint32_t t) {
    switch (t) {
    case 0: return VK_FORMAT_R32_SFLOAT;              /* D3DDECLTYPE_FLOAT1 */
    case 1: return VK_FORMAT_R32G32_SFLOAT;           /* FLOAT2 */
    case 2: return VK_FORMAT_R32G32B32_SFLOAT;        /* FLOAT3 */
    case 3: return VK_FORMAT_R32G32B32A32_SFLOAT;     /* FLOAT4 */
    case 4: return VK_FORMAT_B8G8R8A8_UNORM;          /* D3DCOLOR, 0xAARRGGBB in a dword */
    case 5: return VK_FORMAT_R8G8B8A8_UNORM;          /* UBYTE4, bytes in R,G,B,A order */
    default: return VK_FORMAT_UNDEFINED;
    }
}

static uint32_t elem_bytes(uint32_t t) {
    switch (t) {
    case 0: return 4;
    case 1: return 8;
    case 2: return 12;
    case 3: return 16;
    case 4: case 5: return 4;
    default: return 0;
    }
}

/* The locations the bake tool gives a declaration (tools/d9v_bake.py, gen_vs): POSITION0 = 0,
 * NORMAL0 = 1, COLOR0 = 2, TEXCOORD0..7 = 3..10. Same table in both languages; docs/PHASE5.md says
 * so, and a change here that is not there is a bug. */
static int elem_loc(uint32_t usage, uint32_t idx, uint32_t *loc) {
    if (usage == 0 && idx == 0) { *loc = 0; return 1; }
    if (usage == 3 && idx == 0) { *loc = 1; return 1; }
    if (usage == 10 && idx == 0) { *loc = 2; return 1; }
    if (usage == 5 && idx <= 7) { *loc = 3 + idx; return 1; }
    return 0;
}

/* The vertex declaration as Vulkan sees it, plus the stride it implies when the program left the
 * stream's stride at zero. */
static int decl_attrs(d9v_dev *d, VkVertexInputAttributeDescription *at, uint32_t *nat, uint32_t *need) {
    const d9v_res *decl = d->decl;
    if (!decl || !decl->elems || !decl->nelem) {
        if (d9v_trace()) say("a program shader with no vertex declaration: nothing drawn");
        return 0;
    }
    uint32_t n = 0, end = 0;
    for (uint32_t i = 0; i < decl->nelem && n < 16; i++) {
        const uint16_t *e = decl->elems + i * 6;
        uint32_t stream = e[0], off = e[1], type = e[2], method = e[3], usage = e[4], idx = e[5];
        VkFormat f = elem_fmt(type);
        uint32_t bytes = elem_bytes(type), loc = 0;
        if (stream || method != 0 || f == VK_FORMAT_UNDEFINED || !elem_loc(usage, idx, &loc)) {
            if (d9v_trace())
                say("vertex element (stream %u, type %u, usage %u%d) is not a layout this draws with", stream, type, usage, idx);
            return 0;
        }
        at[n].location = loc; at[n].binding = 0; at[n].format = f; at[n].offset = off;
        n++;
        if (off + bytes > end) end = off + bytes;
    }
    if (!n) return 0;
    *nat = n; *need = end;
    return 1;
}

static void mixk(uint64_t *h, uint64_t v) { *h ^= v; *h *= 0x100000001b3ull; }

/* The pipeline for a pair of baked shaders: everything the program's state contributes, hashed, so a
 * frame that changes one render state builds one pipeline and not one per draw. */
static VkPipeline pipe_shader(d9v_dev *d, VkPrimitiveTopology top, const VkVertexInputAttributeDescription *at,
                              uint32_t nat, uint32_t stride, const d9v_baked *vsb, const d9v_baked *psb) {
    uint64_t key = 0xcbf29ce484222325ull;
    mixk(&key, vsb->hash); mixk(&key, psb->hash); mixk(&key, (uint64_t)top);
    mixk(&key, d->rs[22]); mixk(&key, d->rs[7] & 1); mixk(&key, d->rs[14] ? 1 : 0); mixk(&key, d->rs[23]);
    mixk(&key, d->rs[27] & 1); mixk(&key, d->rs[19]); mixk(&key, d->rs[20]); mixk(&key, d->rs[168] & 0xf);
    mixk(&key, d->depv ? 1 : 0); mixk(&key, d->dfmt); mixk(&key, stride); mixk(&key, nat);
    for (uint32_t i = 0; i < nat; i++) { mixk(&key, at[i].location); mixk(&key, at[i].format); mixk(&key, at[i].offset); }
    for (int i = 0; i < d->npipes; i++) if (d->pipes[i].key == key) return d->pipes[i].p;
    VkShaderModule vs = shader(vsb->code, vsb->n), fs = shader(psb->code, psb->n);
    if (!vs || !fs) {
        if (vs) vkDestroyShaderModule(g_vk.dev, vs, 0);
        if (fs) vkDestroyShaderModule(g_vk.dev, fs, 0);
        return 0;
    }
    VkPipeline p = build_pipeline(d, top, stride, at, nat, vs, fs, key);
    if (!p) return 0;
    struct d9v_pipe *np = realloc(d->pipes, (size_t)(d->npipes + 1) * sizeof *np);
    if (!np) return p;
    d->pipes = np;
    d->pipes[d->npipes].key = key;
    d->pipes[d->npipes].p = p;
    d->npipes++;
    return p;
}

static uint64_t draw_shaded(d9v_dev *d, int kind, const void *verts, uint32_t stride, uint32_t first,
                            uint32_t count, const void *idx, uint32_t idxfmt, uint32_t start,
                            uint32_t icount, uint32_t nverts) {
    if (!d->vs || !d->ps) {
        if (d9v_trace()) say("a draw has one of its shaders: vertex %s, pixel %s", d->vs ? "set" : "missing",
                             d->ps ? "set" : "missing");
        return D3D_OK;
    }
    const d9v_baked *vsb = d->vs->baked, *psb = d->ps->baked;
    if (!vsb || !psb) return D3D_OK;          /* d9v_shader_new named the shader that was never baked */
    VkVertexInputAttributeDescription at[16];
    uint32_t nat = 0, need = 0;
    if (!decl_attrs(d, at, &nat, &need)) return D3D_OK;
    if (!stride) stride = need;
    if (!verts || (!count && !icount)) return D3D_OK;

    d9v_scope_open(d);
    VkPipeline p = pipe_shader(d, topo(kind), at, nat, stride, vsb, psb);
    if (!p) return D3D_OK;

    VkDeviceSize vn = (VkDeviceSize)(nverts ? nverts : count) * stride;
    VkBuffer vbuf; VkDeviceSize voff; void *dst;
    if (!d9v_stage(d, verts, vn, &vbuf, &voff, &dst)) return D3D_OK;
    VkBuffer ibuf = 0; VkDeviceSize ioff = 0;
    if (idx) {
        VkDeviceSize in = (VkDeviceSize)icount * (idxfmt == 102 ? 4 : 2);
        if (!d9v_stage(d, idx, in, &ibuf, &ioff, 0)) return D3D_OK;
    }
    VkBuffer cbuf; VkDeviceSize coff;
    if (!d9v_build_constants(d, &cbuf, &coff)) return D3D_OK;
    VkDescriptorSet set = d9v_desc_new(d, cbuf, coff, d->tex);
    if (!set) return D3D_OK;

    if (d9v_trace())
        say("draw (baked %s + %s): %u verts, %u indices, stride %u, %d input(s)",
            vsb->what, psb->what, nverts ? nverts : count, icount, stride, (int)nat);
    vkCmdBindPipeline(d->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    set_viewport(d);
    vkCmdBindDescriptorSets(d->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout(d), 0, 1, &set, 0, 0);
    vkCmdBindVertexBuffers(d->cmd, 0, 1, &vbuf, &voff);
    if (idx) {
        vkCmdBindIndexBuffer(d->cmd, ibuf, ioff, idxfmt == 102 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16);
        vkCmdDrawIndexed(d->cmd, icount, 1, start, 0, 0);
    } else {
        vkCmdDraw(d->cmd, count, 1, first, 0);
    }
    (void)dst;
    return D3D_OK;
}

static uint64_t draw(d9v_dev *d, int kind, const void *verts, uint32_t stride, uint32_t first, uint32_t count,
                     const void *idx, uint32_t idxfmt, uint32_t start, uint32_t icount, uint32_t nverts) {
    if (d->vs || d->ps)                          /* a program's own shaders: the bake path */
        return draw_shaded(d, kind, verts, stride, first, count, idx, idxfmt, start, icount, nverts);
    uint32_t fvf = d->fvf ? d->fvf : decl_as_fvf(d->decl);
    uint32_t lstride = 0;
    int has_color = 0, has_tex = 0, rhw = 0;
    if (!fvf || !fvf_layout(fvf, &lstride, &has_color, &has_tex, &rhw)) {
        if (d9v_trace()) say("no fixed-function layout for FVF %#x: nothing drawn", (unsigned)fvf);
        return D3D_OK;
    }
    if (!stride) stride = lstride;
    if (!verts) return D3D_OK;
    if (!count && !icount) return D3D_OK;

    d9v_scope_open(d);
    VkPipelineLayout pl = layout(d);
    VkPipeline p = pipeline(d, fvf, topo(kind), lstride, has_color, has_tex, rhw);
    if (!p) return D3D_OK;

    VkDeviceSize vn = (VkDeviceSize)(nverts ? nverts : count) * stride;
    VkBuffer vbuf; VkDeviceSize voff; void *dst;
    if (!d9v_stage(d, verts, vn, &vbuf, &voff, &dst)) return D3D_OK;

    VkBuffer ibuf = 0; VkDeviceSize ioff = 0;
    if (idx) {
        VkDeviceSize in = (VkDeviceSize)icount * (idxfmt == 102 ? 4 : 2);  /* D3DFMT_INDEX32 = 102, D3DFMT_INDEX16 = 101 */
        if (!d9v_stage(d, idx, in, &ibuf, &ioff, 0)) return D3D_OK;
    }

    /* the textured layout is the only fixed-function one whose shader reads a sampler, so it is the
     * only one that needs a descriptor set; the constant buffer at binding 0 goes unwritten because
     * no fixed-function shader declares it */
    VkDescriptorSet set = 0;
    if (has_tex && !(set = d9v_desc_new(d, 0, 0, d->tex))) return D3D_OK;

    if (d9v_trace()) {
        say("draw: %u verts, %u indices, fvf %#x, stride %u, pipeline %d", nverts ? nverts : count, icount,
            (unsigned)fvf, stride, p ? 1 : 0);
        say("  state: vbuf %llu+%llu, ibuf %llu+%llu, set %llu, vp %g %g %g %g, scissor %d %d %d %d, blend %u %u/%u, z %u/%u/%u, mask %u",
            (unsigned long long)(uintptr_t)vbuf, (unsigned long long)voff,
            (unsigned long long)(uintptr_t)ibuf, (unsigned long long)ioff, (unsigned long long)(uintptr_t)set,
            d->viewport[0], d->viewport[1], d->viewport[2], d->viewport[3],
            d->scissor[0], d->scissor[1], d->scissor[2], d->scissor[3],
            (unsigned)d->rs[27], (unsigned)d->rs[19], (unsigned)d->rs[20],
            (unsigned)d->rs[7], (unsigned)d->rs[14], (unsigned)d->rs[23], (unsigned)(d->rs[168] & 0xf));
        if (dst && memcmp(dst, verts, (size_t)vn)) say("  staged copy differs from the program's vertices");
        if (rhw)
            say("  pre-transformed: viewport %g %g %g %g, depth %g..%g", d->viewport[0], d->viewport[1],
                d->viewport[2], d->viewport[3], d->viewport[4], d->viewport[5]);
        /* The first few vertices as the vertex shader will see them, through the same product it
         * makes: a fixed-function frame that lands somewhere it should not names its own cause here
         * - a row-vector product taken the wrong way round shows up as a clip w near zero. */
        const float *fv = verts;
        float w0[16], wvp0[16];
        d9v_matmul(w0, d->world, d->view);
        d9v_matmul(wvp0, w0, d->proj);
        uint32_t show = (nverts ? nverts : count);
        if (show > 4) show = 4;
        /* A pre-transformed vertex is position, a dword colour and a texture coordinate - the whole
         * of what a 2D renderer hands over - so the same four are printed here as raw bytes: a frame
         * that lost a fill shows its colour's alpha going to zero in this list, and one that lost its
         * texture shows the coordinate, not the colour, moving. */
        if (rhw) {
            const uint8_t *b0 = (const uint8_t *)verts;
            for (uint32_t i = 0; i < show; i++) {
                const float *v0 = (const float *)(b0 + (size_t)i * stride);
                uint32_t col; memcpy(&col, b0 + (size_t)i * stride + 16, 4);
                const float *uv = (const float *)(b0 + (size_t)i * stride + 20);
                say("  v%u rhw %g %g %g %g | argb %08x | uv %g %g", i, v0[0], v0[1], v0[2], v0[3],
                    col, uv[0], uv[1]);
            }
        }
        for (uint32_t i = 0; i < show && !rhw; i++) {
            const float *v0 = fv + (size_t)i * (stride / 4);
            float cl[4];
            for (int j = 0; j < 4; j++)
                cl[j] = v0[0] * wvp0[j] + v0[1] * wvp0[4 + j] + v0[2] * wvp0[8 + j] + wvp0[12 + j];
            say("  v%u raw %g %g %g | clip %g %g %g %g -> ndc %g %g", i, v0[0], v0[1], v0[2],
                cl[0], cl[1], cl[2], cl[3], cl[3] ? cl[0] / cl[3] : 0.0f, cl[3] ? cl[1] / cl[3] : 0.0f);
        }
    }
    vkCmdBindPipeline(d->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    push_wvp(d, pl);
    if (rhw) push_viewport(d, pl);
    set_viewport(d);
    if (set) vkCmdBindDescriptorSets(d->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &set, 0, 0);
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
    if (!vb || !vb->data || !ib || !ib->data) { if (d9v_trace()) say("DrawIndexedPrimitive with no stream or index buffer"); return D3D_OK; }
    /* BaseVertexIndex is a constant added to every index. The stream is staged from that vertex
     * instead, so the indices keep the values the program wrote and the shift costs nothing per
     * index. The staged window is clamped to the buffer: a program's index range is a claim, not a
     * guarantee, and reading past the vertex buffer would be a crash rather than a wrong pixel. */
    uint32_t stride = d->stream_stride[0];
    if (!stride) {
        uint32_t f = d->fvf ? d->fvf : decl_as_fvf(d->decl), s = 0; int c = 0, t = 0, r = 0;
        if (f && fvf_layout(f, &s, &c, &t, &r)) stride = s;
    }
    uint8_t *base = vb->data + d->stream_off[0], *end = vb->data + vb->size;
    if (basevert > 0 && stride) {
        if (base + (size_t)basevert * stride <= end) base += (size_t)basevert * stride;
        else base = end;
    }
    uint32_t nv = minindex + numverts;
    if (stride && base + (size_t)nv * stride > end) nv = (uint32_t)((size_t)(end - base) / stride);
    if (nv < minindex + numverts && d9v_trace())
        say("DrawIndexedPrimitive: %u of %u vertices are inside the buffer; the rest would read past it",
            nv, minindex + numverts);
    return draw(d, kind, base, d->stream_stride[0], 0, 0,
                ib->data + start * (ib->fmt == 102 ? 4 : 2), ib->fmt, 0, vtcs(kind, count), nv);
}

uint64_t d9v_draw_up(d9v_dev *d, int kind, uint32_t count, const void *verts, uint32_t stride) {
    uint32_t n = vtcs(kind, count);
    return draw(d, kind, verts, stride, 0, n, 0, 0, 0, 0, n);
}

uint64_t d9v_draw_indexed_up(d9v_dev *d, int kind, uint32_t minindex, uint32_t numverts, uint32_t count, const void *idx,
                             uint32_t idxfmt, const void *verts, uint32_t stride) {
    return draw(d, kind, verts, stride, 0, 0, idx, idxfmt, 0, vtcs(kind, count), minindex + numverts);
}
