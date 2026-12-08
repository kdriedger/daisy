/* Direct3D 12 on Vulkan: root signatures, pipeline state, vertex input, and the draw.
 *
 * Rung i2 (docs/PHASE5.md) is a triangle: DXIL for two stages a program hands the device as
 * bytecode, a root signature, a pipeline state object, a vertex buffer it made itself with
 * CreateCommittedResource and wrote through Map, and DrawInstanced(3).
 *
 * Two rules from phase 5 shape this file:
 *
 *   - No shader is compiled or translated while a program runs.  A DXIL blob is looked up by the
 *     FNV-1a 64 hash of its bytes in the table tools/d12v_bake.py wrote (d12v_spv.inc); the SPIR-V
 *     in that table was made at build time.  A blob nothing recorded leaves the PSO without a
 *     module, and every draw through it is dropped with one traced line - the same contract the
 *     Direct3D 9 and 11 lanes keep.
 *
 *   - Nothing about a frame is guessed.  The viewport is the program's, the scissor is the
 *     program's, and the pipeline is built from the descriptor's own bytes, read at the offsets
 *     tests/linux/d3d12/d3d12_head.h asserts.  The one thing a descriptor cannot carry is the
 *     vertex stride - Direct3D 12 supplies that per buffer when the list binds it - so the
 *     VkPipeline is made at the first draw that binds the strides, and kept under a key of them.
 *
 * Direct3D's clip space is y-up and Vulkan's framebuffer is y-down; the flip is the negative
 * viewport height RSSetViewports writes, so the vertex shader's arithmetic is the arithmetic both
 * APIs describe and the winding the rasteriser sees is the one Direct3D 12 would have produced.
 */
#include "linux/d12v_int.h"
#include "d12v_spv.inc"

#include <stdarg.h>

static void say(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    fputs("d3d12: ", stderr); vfprintf(stderr, fmt, ap); fputc('\n', stderr);
    va_end(ap);
}

static uint32_t rd32(const void *p, size_t off) { uint32_t v; memcpy(&v, (const char *)p + off, 4); return v; }
static uint64_t rd64(const void *p, size_t off) { uint64_t v; memcpy(&v, (const char *)p + off, 8); return v; }
static float rdf32(const void *p, size_t off) { float v; memcpy(&v, (const char *)p + off, 4); return v; }

/* D3D12_GRAPHICS_PIPELINE_STATE_DESC, by offset.  The same numbers d3d12_head.h asserts at compile
 * time in the program's own copy of the structure: two readers agreeing is the check. */
#define PS_RS        0
#define PS_VS        8      /* pShaderBytecode, then BytecodeLength at +8 */
#define PS_PS        24
#define PS_BLEND     120    /* RenderTarget[0] at +8 */
#define PS_RASTER    452
#define PS_DEPTH     496
#define PS_IL        552    /* pInputElementDescs, NumElements at +8 */
#define PS_TOPO_TYPE 572
#define PS_NRT       576
#define PS_RTVFMT    580
#define PS_DSVFMT    612

/* D3D12_INPUT_ELEMENT_DESC, 32 bytes each */
#define IE_FORMAT    12
#define IE_SLOT      16
#define IE_OFFSET    20
#define IE_CLASS     24

/* ---- the bake table: hash of the DXIL bytes -> SPIR-V ---- */
static uint64_t fnv1a(const void *p, uint64_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    const uint8_t *b = (const uint8_t *)p;
    for (uint64_t i = 0; i < n; i++) { h ^= b[i]; h *= 0x100000001b3ull; }
    return h;
}

static const d12v_spvblob *blob_find(uint64_t h, int ps) {
    for (uint32_t i = 0; i < D12V_NSPV; i++)
        if (d12v_spvs[i].hash == h && (int)d12v_spvs[i].ps == ps) return &d12v_spvs[i];
    return 0;
}

/* One stage: the module the bake recorded for these bytes, or none and a traced line.  A missing
 * module is not an error a program can see - it is a draw that does not happen. */
static VkShaderModule stage_module(const void *code, uint64_t len, int ps) {
    if (!code || !len) return 0;
    uint64_t h = fnv1a(code, len);
    const d12v_spvblob *b = blob_find(h, ps);
    if (!b) {
        say("%s shader: %llu bytes of DXIL (%016llx) were never recorded, so there is no SPIR-V for "
            "them; draws through this state are dropped", ps ? "pixel" : "vertex",
            (unsigned long long)len, (unsigned long long)h);
        return 0;
    }
    VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = (size_t)b->n * 4; ci.pCode = b->code;
    VkShaderModule m = 0;
    if (vkCreateShaderModule(g_vk.dev, &ci, 0, &m) != VK_SUCCESS) {
        say("%s shader: Vulkan refused the baked module", ps ? "pixel" : "vertex");
        return 0;
    }
    if (d9v_trace()) say("%s shader %016llx: %u words of SPIR-V", ps ? "pixel" : "vertex",
                         (unsigned long long)h, b->n);
    return m;
}

/* ---- root signatures ---- */
/* D3D12SerializeRootSignature (d12v.c) writes a DXBC container whose RTS0 part holds the parameter
 * count and then the parameters; CreateRootSignature reads it back and makes the pipeline layout
 * every pipeline under it shares.  A signature with no parameters - what i2's shaders need - makes
 * an empty layout.  Parameters that name a descriptor table need a descriptor set layout, which is
 * rung i3's work; until then a signature that names one is traced rather than silently mis-bound. */
static VkPipelineLayout rs_layout(d12_rs *r) {
    if (r->layout) return r->layout;
    VkPipelineLayoutCreateInfo ci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    if (vkCreatePipelineLayout(g_vk.dev, &ci, 0, &r->layout) != VK_SUCCESS) {
        say("CreateRootSignature: no pipeline layout");
        r->layout = 0;
    }
    return r->layout;
}

uint64_t d12v_root_signature_new(d12_dev *d, uint32_t node_mask, const void *blob, uint64_t n,
                                 const void *iid, void **out) {
    (void)node_mask;
    if (out) *out = 0;
    if (!blob || n < 68 || memcmp(blob, "DXBC", 4) || memcmp((const char *)blob + 36, "RTS0", 4)) {
        say("CreateRootSignature: the blob is not a serialized root signature (%llu bytes)",
            (unsigned long long)n);
        return 0x80070057u;
    }
    if (iid && memcmp(d12v_iid_of("ID3D12RootSignature"), iid, 16)) return E_NOINTERFACE;
    d12_rs *r = calloc(1, sizeof *r);
    if (!r) return 0x80070002u;
    r->o.hdr.vtbl = (void **)d12v_vtbl_of("ID3D12RootSignature");
    r->o.hdr.ref = 1; r->o.hdr.kind = D12_RS; r->o.iface = d12v_iface_number("ID3D12RootSignature");
    r->dev = d;
    r->version = rd32(blob, 44);
    r->nparams = rd32(blob, 48);
    r->blobn = (uint32_t)n;
    r->blob = malloc((size_t)n);
    if (r->blob) memcpy(r->blob, blob, (size_t)n);
    if (r->nparams) {
        say("CreateRootSignature: %u parameter(s); descriptors and constants are rung i3's work, so "
            "this layout is empty", r->nparams);
    }
    if (!rs_layout(r)) { free(r->blob); free(r); return 0x80004005u; }
    if (d9v_trace()) say("root signature %u parameter(s), version %u", r->nparams, r->version);
    if (out) *out = r;
    return 0;
}

void d12v_rs_free(d12_rs *r) {
    if (r->layout) vkDestroyPipelineLayout(g_vk.dev, r->layout, 0);
    free(r->blob);
}

/* ---- pipeline state ---- */
/* DXGI_FORMAT -> the Vulkan format the same vertex element is.  The texture formats come from the
 * one table Direct3D 11 shares; these are the element formats a vertex buffer uses. */
static VkFormat elem_fmt(uint32_t f) {
    switch (f) {
    case 2:  return VK_FORMAT_R32G32B32A32_SFLOAT;
    case 6:  return VK_FORMAT_R32G32B32_SFLOAT;
    case 10: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case 11: return VK_FORMAT_R16G16B16A16_UNORM;
    case 13: return VK_FORMAT_R32G32B32A32_UINT;
    case 16: return VK_FORMAT_R32G32_SFLOAT;
    case 17: return VK_FORMAT_R32G32_UINT;
    case 28: return VK_FORMAT_R8G8B8A8_UNORM;
    case 41: return VK_FORMAT_R32_SFLOAT;
    case 42: return VK_FORMAT_R32_UINT;
    case 45: return VK_FORMAT_D24_UNORM_S8_UINT;
    case 57: return VK_FORMAT_R16_UINT;
    case 61: return VK_FORMAT_R8_UNORM;
    case 87: return VK_FORMAT_B8G8R8A8_UNORM;
    default: return VK_FORMAT_UNDEFINED;
    }
}

/* D3D12_BLEND -> VkBlendFactor, D3D12_BLEND_OP -> VkBlendOp.  The two sets of names agree; their
 * numbers do not, so these are tables and not casts. */
static VkBlendFactor blend_of(uint32_t b) {
    switch (b) {
    case 1: return VK_BLEND_FACTOR_ZERO;
    case 2: return VK_BLEND_FACTOR_ONE;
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

static VkBlendOp blendop_of(uint32_t o) {
    switch (o) {
    case 1: return VK_BLEND_OP_ADD;
    case 2: return VK_BLEND_OP_SUBTRACT;
    case 3: return VK_BLEND_OP_REVERSE_SUBTRACT;
    case 4: return VK_BLEND_OP_MIN;
    case 5: return VK_BLEND_OP_MAX;
    default: return VK_BLEND_OP_ADD;
    }
}

static VkCompareOp cmp_of(uint32_t c) {
    switch (c) {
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

/* A pipeline made only when the strides are known: the descriptor's own state, plus the strides the
 * list bound for the slots the input layout names. */
static VkPipeline pipe_build(d12_list *l, uint64_t key) {
    d12_pso *p = l->pso;
    VkFormat cf = l->nrt && l->rt[0] ? l->rt[0]->vfmt : VK_FORMAT_UNDEFINED;
    VkFormat df = l->ds ? l->ds->vfmt : VK_FORMAT_UNDEFINED;
    const uint8_t *d = p->desc;
    VkPipelineLayout layout = p->rs ? rs_layout(p->rs) : 0;
    if (!layout) { say("draw: the pipeline state names no root signature"); return 0; }

    VkPipelineShaderStageCreateInfo st[2];
    memset(st, 0, sizeof st);
    int ns = 0;
    if (p->vs) { st[ns].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                 st[ns].stage = VK_SHADER_STAGE_VERTEX_BIT; st[ns].module = p->vs; st[ns].pName = "main"; ns++; }
    if (p->ps) { st[ns].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                 st[ns].stage = VK_SHADER_STAGE_FRAGMENT_BIT; st[ns].module = p->ps; st[ns].pName = "main"; ns++; }
    if (ns != 2) { say("draw: the pipeline state has no complete pair of stages"); return 0; }

    VkVertexInputBindingDescription bind[8];
    uint32_t nb = 0;
    for (int i = 0; i < p->nat; i++) {
        uint32_t slot = p->at[i].binding;
        int seen = 0;
        for (uint32_t k = 0; k < nb; k++) if (bind[k].binding == slot) seen = 1;
        if (seen) continue;
        uint32_t stride = slot < 8 ? l->vb[slot].stride : 0;
        if (!stride) { say("draw: input slot %u has no bound vertex buffer", slot); return 0; }
        bind[nb].binding = slot; bind[nb].stride = stride; bind[nb].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
        nb++;
    }
    VkPipelineVertexInputStateCreateInfo vin = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vin.vertexBindingDescriptionCount = nb; vin.pVertexBindingDescriptions = bind;
    vin.vertexAttributeDescriptionCount = (uint32_t)p->nat; vin.pVertexAttributeDescriptions = p->at;

    /* D3D12_PRIMITIVE_TOPOLOGY_TYPE decides the class the pipeline is built for; which list or strip
     * inside that class the list names at draw time, and VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY (core
     * in the Vulkan 1.3 this device already requires for dynamic rendering) applies it. */
    uint32_t tt = rd32(d, PS_TOPO_TYPE);
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = tt == 1 ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST
                : tt == 2 ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST
                          : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    if (tt == 4) say("PrimitiveTopologyType PATCH is not backed; built as triangles");

    VkPipelineViewportStateCreateInfo vps = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vps.viewportCount = 1; vps.scissorCount = 1;

    /* D3D12_RASTERIZER_DESC.  FrontCounterClockwise is Direct3D's word for which winding is front
     * in the render target; after the viewport's flip Vulkan measures the same winding. */
    uint32_t fill = rd32(d, PS_RASTER), cull = rd32(d, PS_RASTER + 4),
             fcw = rd32(d, PS_RASTER + 8), clip = rd32(d, PS_RASTER + 24);
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = fill == 2 ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
    rs.cullMode = cull == 1 ? VK_CULL_MODE_NONE : cull == 2 ? VK_CULL_MODE_FRONT_BIT
                : cull == 3 ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
    rs.frontFace = fcw ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
    rs.depthClampEnable = clip ? VK_FALSE : VK_TRUE;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    /* D3D12_DEPTH_STENCIL_DESC.  A depth test needs a depth attachment; without one it is off, which
     * is what Direct3D 12 does when DSVFormat is UNKNOWN. */
    uint32_t den = rd32(d, PS_DEPTH), dwrite = rd32(d, PS_DEPTH + 4), dfunc = rd32(d, PS_DEPTH + 8);
    VkPipelineDepthStencilStateCreateInfo dss = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    dss.depthTestEnable = (den && df != VK_FORMAT_UNDEFINED) ? VK_TRUE : VK_FALSE;
    dss.depthWriteEnable = (dwrite && df != VK_FORMAT_UNDEFINED) ? VK_TRUE : VK_FALSE;
    dss.depthCompareOp = cmp_of(dfunc);
    dss.maxDepthBounds = 1.0f;

    /* D3D12_RENDER_TARGET_BLEND_DESC for target 0.  A program that asked for no blending - which is
     * what a zeroed descriptor says - gets a write mask of 0 unless it set one, and Direct3D treats
     * a zero mask as "write nothing", so the mask is honoured exactly as written. */
    uint32_t rtb = PS_BLEND + 8;
    VkPipelineColorBlendAttachmentState cb = {0};
    cb.blendEnable = rd32(d, rtb) ? VK_TRUE : VK_FALSE;
    /* D3D12_RENDER_TARGET_BLEND_DESC: BlendEnable, LogicOpEnable, SrcBlend, DestBlend, BlendOp,
     * SrcBlendAlpha, DestBlendAlpha, BlendOpAlpha, LogicOp, RenderTargetWriteMask. */
    cb.srcColorBlendFactor = blend_of(rd32(d, rtb + 8));
    cb.dstColorBlendFactor = blend_of(rd32(d, rtb + 12));
    cb.colorBlendOp = blendop_of(rd32(d, rtb + 16));
    cb.srcAlphaBlendFactor = blend_of(rd32(d, rtb + 20));
    cb.dstAlphaBlendFactor = blend_of(rd32(d, rtb + 24));
    cb.alphaBlendOp = blendop_of(rd32(d, rtb + 28));
    cb.colorWriteMask = ((const uint8_t *)d)[rtb + 36] & 0xf;
    VkPipelineColorBlendStateCreateInfo cbs = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cbs.attachmentCount = 1; cbs.pAttachments = &cb;

    VkDynamicState dyn[3] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
                             VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY};
    VkPipelineDynamicStateCreateInfo dsc = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dsc.dynamicStateCount = 3; dsc.pDynamicStates = dyn;

    VkPipelineRenderingCreateInfo rci = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rci.colorAttachmentCount = 1; rci.pColorAttachmentFormats = &cf;
    rci.depthAttachmentFormat = df;

    VkGraphicsPipelineCreateInfo ci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    ci.pNext = &rci;
    ci.stageCount = (uint32_t)ns; ci.pStages = st;
    ci.pVertexInputState = &vin; ci.pInputAssemblyState = &ia;
    ci.pViewportState = &vps; ci.pRasterizationState = &rs;
    ci.pMultisampleState = &ms; ci.pDepthStencilState = &dss;
    ci.pColorBlendState = &cbs; ci.pDynamicState = &dsc;
    ci.layout = layout;

    VkPipeline pipe = 0;
    VkResult r = vkCreateGraphicsPipelines(g_vk.dev, 0, 1, &ci, 0, &pipe);
    if (r != VK_SUCCESS) {
        say("no pipeline (colour %d, depth %d, topology type %u, %d attribute(s)): VkResult %d",
            (int)cf, (int)df, tt, p->nat, (int)r);
        return 0;
    }
    d12_pipe *np = realloc(p->pipes, sizeof *np * (size_t)(p->npipes + 1));
    if (!np) { vkDestroyPipeline(g_vk.dev, pipe, 0); return 0; }
    p->pipes = np; p->pipes[p->npipes].key = key; p->pipes[p->npipes].p = pipe; p->npipes++;
    if (d9v_trace()) say("pipeline %016llx: %d attribute(s), colour %d", (unsigned long long)key,
                         p->nat, (int)cf);
    return pipe;
}

static VkPipeline pipe_get(d12_list *l) {
    d12_pso *p = l->pso;
    if (!p) { say("draw with no pipeline state"); return 0; }
    VkFormat cf = l->nrt && l->rt[0] ? l->rt[0]->vfmt : VK_FORMAT_UNDEFINED;
    VkFormat df = l->ds ? l->ds->vfmt : VK_FORMAT_UNDEFINED;
    uint64_t key = (uint64_t)(uintptr_t)p;
    key = key * 0x100000001b3ull ^ ((uint64_t)l->topo << 32 | (uint64_t)cf << 16 | (uint64_t)df);
    for (int i = 0; i < p->nat; i++) {
        uint32_t slot = p->at[i].binding;
        key = key * 0x100000001b3ull ^ ((uint64_t)(slot < 8 ? l->vb[slot].stride : 0) << 8 | slot);
    }
    for (int i = 0; i < p->npipes; i++) if (p->pipes[i].key == key) return p->pipes[i].p;
    return pipe_build(l, key);
}

uint64_t d12v_pso_new(d12_dev *d, const void *desc, const void *iid, void **out) {
    if (out) *out = 0;
    if (!desc) return 0x80070057u;
    if (iid && memcmp(d12v_iid_of("ID3D12PipelineState"), iid, 16)) return E_NOINTERFACE;
    d12_pso *p = calloc(1, sizeof *p);
    if (!p) return 0x80070002u;
    p->o.hdr.vtbl = (void **)d12v_vtbl_of("ID3D12PipelineState");
    p->o.hdr.ref = 1; p->o.hdr.kind = D12_PSO; p->o.iface = d12v_iface_number("ID3D12PipelineState");
    p->dev = d;
    memcpy(p->desc, desc, sizeof p->desc);
    p->rs = (d12_rs *)(uintptr_t)rd64(desc, PS_RS);
    p->topo_type = rd32(desc, PS_TOPO_TYPE);
    p->nrt = rd32(desc, PS_NRT);
    for (uint32_t i = 0; i < 8; i++) p->rtvfmt[i] = rd32(desc, PS_RTVFMT + i * 4);
    p->dsvfmt = rd32(desc, PS_DSVFMT);

    const void *vsc = (const void *)(uintptr_t)rd64(desc, PS_VS);
    const void *psc = (const void *)(uintptr_t)rd64(desc, PS_PS);
    if (vsc) p->vs = stage_module(vsc, rd64(desc, PS_VS + 8), 0);
    if (psc) p->ps = stage_module(psc, rd64(desc, PS_PS + 8), 1);

    /* The input elements, in the order the layout names them.  Direct3D matches a semantic by name
     * against the shader's signature; the SPIR-V the bake holds takes its inputs at locations 0, 1,
     * ... in the same order, so the element's position in the array is its location. */
    const uint8_t *el = (const uint8_t *)(uintptr_t)rd64(desc, PS_IL);
    uint32_t ne = rd32(desc, PS_IL + 8);
    for (uint32_t i = 0; i < ne && i < 16; i++) {
        const uint8_t *e = el + (size_t)i * 32;
        uint32_t fmt = rd32(e, IE_FORMAT), slot = rd32(e, IE_SLOT), off = rd32(e, IE_OFFSET);
        if (rd32(e, IE_CLASS) == 1) continue;                  /* per-instance data is not backed */
        if (off == 0xffffffffu) {                              /* D3D12_APPEND_ALIGNED_ELEMENT */
            off = i ? p->at[i - 1].offset + 0 : 0;
        }
        p->at[p->nat].location = i;
        p->at[p->nat].binding = slot;
        p->at[p->nat].format = elem_fmt(fmt);
        p->at[p->nat].offset = off;
        if (p->at[p->nat].format == VK_FORMAT_UNDEFINED) {
            say("pipeline: input element %u names DXGI format %u, which is not backed", i, fmt);
            continue;
        }
        p->slot[p->nat] = slot;
        p->nat++;
    }
    if (d9v_trace()) say("pipeline state: %d element(s), %u target(s), topology type %u",
                         p->nat, p->nrt, p->topo_type);
    if (out) *out = p;
    return 0;
}

void d12v_pso_free(d12_pso *p) {
    for (int i = 0; i < p->npipes; i++) vkDestroyPipeline(g_vk.dev, p->pipes[i].p, 0);
    free(p->pipes);
    if (p->vs) vkDestroyShaderModule(g_vk.dev, p->vs, 0);
    if (p->ps) vkDestroyShaderModule(g_vk.dev, p->ps, 0);
}

/* ---- the rendering scope ---- */
/* Direct3D 12 has no render pass object: the list names its attachments and draws.  Vulkan's
 * dynamic rendering is the same shape, so a scope opens at the first draw that needs one - after
 * the clears, which are transfers - and closes when the attachments move, when the targets change,
 * or when the recording ends. */
void d12v_scope_close(d12_list *l) {
    if (!l->in_render) return;
    vkCmdEndRendering(l->cmd);
    l->in_render = 0;
}

static int scope_open(d12_list *l) {
    if (l->in_render) return 1;
    d12_res *rt = l->nrt ? l->rt[0] : 0;
    if (!rt) { say("draw with no render target bound"); return 0; }
    d12v_image_to(l->cmd, rt, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    VkRenderingAttachmentInfo ca = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    ca.imageView = rt->view; ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ca.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingAttachmentInfo da = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = (VkRect2D){{0, 0}, {rt->w, rt->h}};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1; ri.pColorAttachments = &ca;
    if (l->ds) {
        d12v_image_to(l->cmd, l->ds, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
        da.imageView = l->ds->view; da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        da.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; da.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        ri.pDepthAttachment = &da;
    }
    vkCmdBeginRendering(l->cmd, &ri);
    l->in_render = 1;
    return 1;
}

/* ---- the draw ---- */
/* D3D_PRIMITIVE_TOPOLOGY -> the Vulkan topology of the same class.  0 means "the PSO's type", and
 * the pipeline was built with a list of that class. */
static VkPrimitiveTopology topo_of(uint32_t t) {
    switch (t) {
    case 1: return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    case 2: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    case 3: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
    case 4: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    case 5: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    default: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    }
}

static void bind_state(d12_list *l, VkPipeline pipe) {
    vkCmdBindPipeline(l->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    d12_res *rt = l->rt[0];
    if (l->nvp) {
        vkCmdSetViewport(l->cmd, 0, (uint32_t)l->nvp, l->vp);
    } else {
        VkViewport v = {0, (float)rt->h, (float)rt->w, -(float)rt->h, 0.0f, 1.0f};
        vkCmdSetViewport(l->cmd, 0, 1, &v);
    }
    if (l->nsc) {
        vkCmdSetScissor(l->cmd, 0, (uint32_t)l->nsc, l->sc);
    } else {
        VkRect2D s = {{0, 0}, {rt->w, rt->h}};
        vkCmdSetScissor(l->cmd, 0, 1, &s);
    }
    vkCmdSetPrimitiveTopology(l->cmd, topo_of(l->topo));
    VkBuffer bufs[8]; VkDeviceSize offs[8]; uint32_t n = 0;
    for (int i = 0; i < l->nvb; i++) {
        if (!l->vb[i].res) continue;
        bufs[n] = l->vb[i].res->buf; offs[n] = l->vb[i].off; n++;
    }
    if (n) vkCmdBindVertexBuffers(l->cmd, 0, n, bufs, offs);
}

int d12v_draw(d12_list *l, uint32_t nverts, uint32_t ninst, uint32_t first_vertex,
              uint32_t first_instance) {
    if (!l->recording) { say("DrawInstanced outside a recording list"); return 0; }
    VkPipeline p = pipe_get(l);
    if (!p) return 0;
    if (!scope_open(l)) return 0;
    bind_state(l, p);
    vkCmdDraw(l->cmd, nverts, ninst ? ninst : 1, first_vertex, first_instance);
    if (d9v_trace()) say("draw %u vertex(es), %u instance(s), start %u", nverts, ninst ? ninst : 1,
                         first_vertex);
    return 0;
}

int d12v_draw_indexed(d12_list *l, uint32_t nindices, uint32_t ninst) {
    (void)l; (void)nindices; (void)ninst;
    say("DrawIndexedInstanced is not backed yet");
    return 0;
}
