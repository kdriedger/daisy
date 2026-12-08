/* Direct3D 11 on Vulkan: shaders, input layouts, vertex buffers, and the pipeline a Draw needs.
 *
 * Rung h2 (docs/PHASE5.md) is a triangle: a vertex shader and a pixel shader a program compiled to
 * DXBC, an input layout, one vertex buffer, a viewport, and Draw(3).  Nothing here compiles a
 * shader: d11v_spv.inc holds the SPIR-V that tools/d11v_dxbc.py made from each recorded DXBC blob
 * at build time, keyed by a hash of the blob's bytes, and a shader object is a lookup into it.  A
 * blob the bake never saw produces a shader object with no SPIR-V and a traced line, so the draw it
 * would feed is dropped rather than approximated - the same contract phase 5's d3d9 side keeps.
 *
 * Two things a program cannot see, and why they are the way they are:
 *
 *   - Vertices are staged at draw time.  The frame's command buffer is not executed until Present,
 *     so a draw that read a vertex buffer in place would see every earlier draw's rewrite of it.
 *     Each draw copies its slice into one host-visible staging buffer and remembers the offset.
 *
 *   - The pipeline is made on the first draw that needs it and kept.  Vulkan wants the whole state
 *     up front; D3D11 hands it over piecemeal.  The key is the state that actually changes the
 *     pipeline - the two shaders, the input layout, the topology, the target formats - so a program
 *     that sets the same state twice costs one pipeline.
 *
 * The default state a fresh D3D11 context has is emulated, not approximated: cull back, front faces
 * clockwise on screen, depth test less with writes on when a depth target is bound, no blend.
 * D3D's clip space is y-up and Vulkan's is y-down, so the flip lives in the baked vertex shader
 * (one negated gl_Position.y) and the viewport here is the program's, unconverted.
 */
#include "linux/d11v.h"
#include "d11v_spv.inc"

#include <stdarg.h>

static void say(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    fputs("d3d11: ", stderr); vfprintf(stderr, fmt, ap); fputc('\n', stderr);
    va_end(ap);
}

static uint32_t rd32(const void *p, size_t off) { uint32_t v; memcpy(&v, (const char *)p + off, 4); return v; }
static const void *rdp(const void *p, size_t off) { void *v; memcpy(&v, (const char *)p + off, 8); return v; }

/* D3D11_BUFFER_DESC, by offset: the same numbers the fixture asserts at compile time */
#define BD_BYTES 0
#define BD_USAGE 4
#define BD_BIND 8
#define BD_CPU 12
#define BD_MISC 16
#define BD_STRIDE 20

/* D3D11_INPUT_ELEMENT_DESC, by offset (32 bytes each) */
#define IE_SEM 0
#define IE_INDEX 8
#define IE_FMT 12
#define IE_SLOT 16
#define IE_OFF 20
#define IE_CLASS 24
#define IE_STEP 28

#define APPEND_ALIGNED 0xffffffffu                      /* D3D11_APPEND_ALIGNED_ELEMENT */

/* ---- the hash the bake keyed each blob by: FNV-1a 64 over its bytes ---- */
static uint64_t fnv1a(const void *p, uint64_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    const uint8_t *b = (const uint8_t *)p;
    for (uint64_t i = 0; i < n; i++) { h ^= b[i]; h *= 0x100000001b3ull; }
    return h;
}

static const d11v_spvblob *blob_find(uint64_t h, int ps) {
    for (uint32_t i = 0; i < d11v_nspvs; i++)
        if (d11v_spvs[i].hash == h && (int)d11v_spvs[i].ps == ps) return &d11v_spvs[i];
    return 0;
}

/* ---- shaders ---- */
uint64_t d11v_shader_new(d11v_dev *d, int ps, const void *code, uint64_t len, void **out) {
    if (!out) return 0x80004003u;                        /* E_POINTER */
    *out = 0;
    if (!code || !len) return 0x80070057u;               /* E_INVALIDARG */
    uint64_t h = fnv1a(code, len);
    const d11v_spvblob *b = blob_find(h, ps);
    d11v_shader *s = d11v_obj_of(sizeof *s, ps ? K_D11_PS : K_D11_VS);
    s->dev = d; s->blob = b;
    if (!b) {
        /* not a failure: the object is what a program tracks.  What it cannot do is draw. */
        say("Create%sShader: %llu bytes of bytecode (%016llx) were never recorded, so there is no "
            "SPIR-V for them; draws through this shader will be dropped", ps ? "Pixel" : "Vertex",
            (unsigned long long)len, (unsigned long long)h);
        *out = s;
        return 0;
    }
    if (!g_vk.ok && !d9v_open()) { free(s); return 0x80004005u; }
    VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = (size_t)b->n * 4; ci.pCode = b->code;
    if (vkCreateShaderModule(g_vk.dev, &ci, 0, &s->mod) != VK_SUCCESS) {
        say("Create%sShader: Vulkan refused the baked module", ps ? "Pixel" : "Vertex");
        free(s); return 0x80004005u;
    }
    if (d9v_trace()) say("Create%sShader: %016llx, %u words of SPIR-V", ps ? "Pixel" : "Vertex",
                         (unsigned long long)h, b->n);
    *out = s;
    return 0;
}

/* ---- input layouts ---- */
static uint32_t fmtsize(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R32G32B32A32_SFLOAT: case VK_FORMAT_R32G32B32A32_UINT: return 16;
    case VK_FORMAT_R32G32B32_SFLOAT: return 12;
    case VK_FORMAT_R16G16B16A16_SFLOAT: case VK_FORMAT_R16G16B16A16_UNORM: return 8;
    case VK_FORMAT_R32G32_SFLOAT: return 8;
    case VK_FORMAT_R32_SFLOAT: case VK_FORMAT_R32_UINT: case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_UNORM: return 4;
    case VK_FORMAT_R8_UNORM: return 1;
    case VK_FORMAT_R16_UINT: return 2;
    default: return 0;
    }
}

/* D3D compares semantics without regard to case; the blob's are upper case as the compiler wrote
 * them.  The semantic index is not part of the match: the input signature already gave each
 * semantic its own register, and an index would only matter for a name used twice. */
static int sem_is(const char *a, const char *b) {
    while (*a && *b) {
        char x = (*a >= 'a' && *a <= 'z') ? (char)(*a - 32) : *a;
        char y = (*b >= 'a' && *b <= 'z') ? (char)(*b - 32) : *b;
        if (x != y) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

uint64_t d11v_il_new(d11v_dev *d, const void *elems, uint32_t n, const void *code, uint64_t len, void **out) {
    if (!out) return 0x80004003u;
    *out = 0;
    if (!elems || !n || !code || !len) return 0x80070057u;
    /* the layout is only meaningful against the vertex shader it was given with, so the shader's
     * own signature decides where each semantic lands */
    const d11v_spvblob *b = blob_find(fnv1a(code, len), 0);
    if (!b) { say("CreateInputLayout: that vertex shader's bytecode was never recorded"); return 0x80070057u; }
    if (n > 16) { say("CreateInputLayout: %u elements", n); return 0x80070057u; }
    d11v_il *il = d11v_obj_of(sizeof *il, K_D11_IL);
    il->dev = d; il->n = n;
    uint32_t running = 0;
    for (uint32_t i = 0; i < n; i++) {
        size_t at = (size_t)i * 32;
        const char *name = (const char *)rdp(elems, at + IE_SEM);
        uint32_t fmt = rd32(elems, at + IE_FMT), off = rd32(elems, at + IE_OFF);
        if (rd32(elems, at + IE_SLOT) != 0 || rd32(elems, at + IE_CLASS) != 0) {
            say("CreateInputLayout: element %u is not per-vertex slot 0 (instancing is not backed)", i);
            free(il); return 0x80070057u;
        }
        int loc = -1;
        for (uint32_t j = 0; name && j < b->nin; j++) if (sem_is(name, b->insem[j])) { loc = (int)j; break; }
        if (loc < 0) {
            say("CreateInputLayout: %s is not in the vertex shader's input signature", name ? name : "(null)");
            free(il); return 0x80070057u;
        }
        VkFormat vf = d11v_vkfmt(fmt);
        uint32_t sz = fmtsize(vf);
        if (vf == VK_FORMAT_UNDEFINED || !sz) {
            say("CreateInputLayout: format %u has no Vulkan vertex format here", fmt);
            free(il); return 0x80070057u;
        }
        if (off == APPEND_ALIGNED) off = running;
        il->at[i].location = (uint32_t)loc;
        il->at[i].binding = 0;
        il->at[i].format = vf;
        il->at[i].offset = off;
        il->bytes[i] = sz;
        if (off + sz > running) running = off + sz;
    }
    il->stride = running;
    if (d9v_trace()) say("CreateInputLayout: %u element(s), stride %u", n, il->stride);
    *out = il;
    return 0;
}

/* ---- buffers ---- */
uint64_t d11v_buf_new(d11v_dev *d, const void *desc, const void *init, void **out) {
    if (!out) return 0x80004003u;
    *out = 0;
    if (!desc) return 0x80070057u;
    uint32_t bytes = rd32(desc, BD_BYTES);
    if (!bytes) { say("CreateBuffer: ByteWidth 0"); return 0x80070057u; }
    d11v_buf *b = d11v_obj_of(sizeof *b, K_D11_BUF);
    b->dev = d; b->bytes = bytes;
    b->usage = rd32(desc, BD_USAGE); b->bind = rd32(desc, BD_BIND);
    b->cpu = rd32(desc, BD_CPU); b->misc = rd32(desc, BD_MISC); b->stride = rd32(desc, BD_STRIDE);
    b->data = calloc(1, bytes);
    if (!b->data) { free(b); return 0x8007000Eu; }
    if (init) {
        const void *sys = rdp(init, 0);
        if (sys) memcpy(b->data, sys, bytes);
    }
    if (d9v_trace()) say("CreateBuffer: %u bytes, bind %#x, usage %u", bytes, b->bind, b->usage);
    *out = b;
    return 0;
}

void d11v_buf_map(d11v_buf *b, void **pout) {
    if (!b || !pout) return;
    b->mapped++;
    *pout = b->data;                                     /* subresource 0 is the whole buffer here */
}

void d11v_buf_unmap(d11v_buf *b) { if (b && b->mapped) b->mapped--; }

/* ---- staging ---- */
#define D11V_STAGE_BYTES (1u << 20)

void d11v_frame_reset(d11v_dev *d) {
    d->sused = 0;
}

static int stage(d11v_dev *d, const void *p, VkDeviceSize n, VkBuffer *buf, VkDeviceSize *off) {
    if (!n) return 0;
    if (!d->sbuf) {
        d->scap = D11V_STAGE_BYTES;
        d->sbuf = d9v_buffer(d->scap, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &d->smem);
        if (!d->sbuf) return 0;
        if (vkMapMemory(g_vk.dev, d->smem, 0, d->scap, 0, &d->smap) != VK_SUCCESS) {
            say("no staging map"); return 0;
        }
        d->sused = 0;
    }
    if (d->sused + n > d->scap) {
        /* A bigger frame than the buffer: said out loud and dropped, because the alternative is a
         * command buffer left pointing at memory the next frame overwrote. */
        say("staging is full: %llu of %llu bytes used, this draw needs %llu",
            (unsigned long long)d->sused, (unsigned long long)d->scap, (unsigned long long)n);
        return 0;
    }
    memcpy((char *)d->smap + d->sused, p, (size_t)n);
    *buf = d->sbuf;
    *off = d->sused;
    d->sused += n;
    return 1;
}

/* ---- the pipeline ---- */
typedef struct d11v_pipe1 { uint64_t key; VkPipeline p; } d11v_pipe1;

static VkFormat target_fmt(d11v_view *v) {
    return v->vkview ? d11v_vkfmt(v->fmt) : v->tex->vfmt;
}

static VkPipeline pipe_get(d11v_ctxobj *c) {
    d11v_dev *d = c->dev;
    d11v_shader *vs = c->vs, *ps = c->ps;
    if (!c->il || !vs || !ps || !vs->blob || !ps->blob || !c->nrt) return 0;
    VkFormat cf = target_fmt(c->rt[0]);
    VkFormat df = c->ds ? (c->ds->vkview ? d11v_vkfmt(c->ds->fmt) : c->ds->tex->vfmt) : VK_FORMAT_UNDEFINED;
    uint32_t topo = c->topo ? c->topo : 4;               /* TRIANGLELIST is the only one h2 needs */
    /* the key is the pipeline: pointers for the objects, the numbers for the state */
    uint64_t key = (uint64_t)(uintptr_t)vs->blob;
    key = key * 0x100000001b3ull ^ (uint64_t)(uintptr_t)ps->blob;
    key = key * 0x100000001b3ull ^ (uint64_t)(uintptr_t)c->il;
    key = key * 0x100000001b3ull ^ ((uint64_t)topo << 32 | (uint64_t)cf << 16 | (uint64_t)df);
    for (int i = 0; i < d->npipes; i++) if (d->pipes[i].key == key) return d->pipes[i].p;

    if (!d->lplain) {
        VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        if (vkCreatePipelineLayout(g_vk.dev, &li, 0, &d->lplain) != VK_SUCCESS) {
            say("no pipeline layout"); return 0;
        }
    }
    VkPipelineShaderStageCreateInfo st[2];
    memset(st, 0, sizeof st);
    st[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT; st[0].module = vs->mod; st[0].pName = "main";
    st[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; st[1].module = ps->mod; st[1].pName = "main";

    VkVertexInputBindingDescription bind = {0, c->il->stride, VK_VERTEX_INPUT_RATE_VERTEX};
    VkPipelineVertexInputStateCreateInfo vin = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vin.vertexBindingDescriptionCount = 1; vin.pVertexBindingDescriptions = &bind;
    vin.vertexAttributeDescriptionCount = c->il->n; vin.pVertexAttributeDescriptions = c->il->at;

    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = topo == 4 ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST
                : topo == 5 ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP
                : topo == 3 ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST
                : topo == 2 ? VK_PRIMITIVE_TOPOLOGY_LINE_STRIP
                : topo == 1 ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST
                            : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    if (ia.topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST && topo != 4 && topo != 0)
        say("IASetPrimitiveTopology %u is not backed: drawing triangles", topo);

    VkPipelineViewportStateCreateInfo vpst = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vpst.viewportCount = 1; vpst.scissorCount = 1;

    /* D3D11's default rasterizer: solid fill, cull back, front faces clockwise in screen space.
     * Screen space is y-down in both APIs, so after the vertex shader's flip the two agree. */
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_BACK_BIT;
    rs.frontFace = VK_FRONT_FACE_CLOCKWISE;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    /* D3D11's default depth-stencil state: test on, write on, less; nothing when no target is bound */
    VkPipelineDepthStencilStateCreateInfo dss = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    dss.depthTestEnable = c->ds ? VK_TRUE : VK_FALSE;
    dss.depthWriteEnable = c->ds ? VK_TRUE : VK_FALSE;
    dss.depthCompareOp = VK_COMPARE_OP_LESS;
    dss.maxDepthBounds = 1.0f;

    VkPipelineColorBlendAttachmentState cb = {0};
    cb.colorWriteMask = 0xf;                             /* D3D11 default: all four channels written */
    cb.blendEnable = VK_FALSE;
    VkPipelineColorBlendStateCreateInfo cbs = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cbs.attachmentCount = 1; cbs.pAttachments = &cb;

    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds.dynamicStateCount = 2; ds.pDynamicStates = dyn;

    VkPipelineRenderingCreateInfo ri = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    ri.colorAttachmentCount = 1; ri.pColorAttachmentFormats = &cf;
    ri.depthAttachmentFormat = df;

    VkGraphicsPipelineCreateInfo ci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    ci.pNext = &ri;
    ci.stageCount = 2; ci.pStages = st;
    ci.pVertexInputState = &vin; ci.pInputAssemblyState = &ia;
    ci.pViewportState = &vpst; ci.pRasterizationState = &rs;
    ci.pMultisampleState = &ms; ci.pDepthStencilState = &dss;
    ci.pColorBlendState = &cbs; ci.pDynamicState = &ds;
    ci.layout = d->lplain;

    VkPipeline p = 0;
    if (vkCreateGraphicsPipelines(g_vk.dev, 0, 1, &ci, 0, &p) != VK_SUCCESS) {
        say("no pipeline for this state (target format %d, depth %d)", (int)cf, (int)df);
        return 0;
    }
    d11v_pipe1 *np = realloc(d->pipes, sizeof *np * (size_t)(d->npipes + 1));
    if (!np) { vkDestroyPipeline(g_vk.dev, p, 0); return 0; }
    d->pipes = np;
    d->pipes[d->npipes].key = key;
    d->pipes[d->npipes].p = p;
    d->npipes++;
    if (d9v_trace()) say("pipeline %016llx: %u element(s), topology %u, colour %d", (unsigned long long)key,
                         c->il->n, topo, (int)cf);
    return p;
}

/* ---- Draw ---- */
uint64_t d11v_draw(d11v_ctxobj *c, uint32_t count, uint32_t start) {
    d11v_dev *d = c->dev;
    if (!count) return 0;
    if (!c->vs || !c->ps || !c->il) {
        if (d9v_trace()) say("Draw: no %s bound, dropped", !c->vs ? "vertex shader" : !c->ps ? "pixel shader"
                                                                                            : "input layout");
        return 0;
    }
    if (!c->nvp) { say("Draw: no viewport was set, so nothing is rendered"); return 0; }
    VkPipeline p = pipe_get(c);
    if (!p) return 0;
    if (!c->nvb || !c->vb[0]) { say("Draw: no vertex buffer bound"); return 0; }
    d11v_buf *b = c->vb[0];
    uint32_t stride = c->vb_stride[0] ? c->vb_stride[0] : c->il->stride;
    VkDeviceSize off = (VkDeviceSize)c->vb_off[0] + (VkDeviceSize)start * stride;
    VkDeviceSize bytes = (VkDeviceSize)count * stride;
    if (off + bytes > b->bytes) {
        say("Draw: %u vertices at %llu with stride %u need %llu bytes, the buffer holds %u",
            count, (unsigned long long)off, stride, (unsigned long long)(off + bytes), b->bytes);
        return 0;
    }
    VkBuffer sb = 0; VkDeviceSize soff = 0;
    if (!stage(d, b->data + off, bytes, &sb, &soff)) return 0;

    d11v_scope_open(d);
    if (!d->scope) return 0;
    vkCmdBindPipeline(d->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    vkCmdSetViewport(d->cmd, 0, c->nvp > 16 ? 16 : c->nvp, c->vp);
    VkRect2D sc = {{0, 0}, {d->scope_w, d->scope_h}};
    vkCmdSetScissor(d->cmd, 0, 1, &sc);
    vkCmdBindVertexBuffers(d->cmd, 0, 1, &sb, &soff);
    vkCmdDraw(d->cmd, count, 1, 0, 0);
    if (d9v_trace()) say("Draw: %u vertices from %u, staged at %llu", count, start, (unsigned long long)soff);
    return 0;
}

void d11v_pipe_free(d11v_dev *d) {
    for (int i = 0; i < d->npipes; i++) vkDestroyPipeline(g_vk.dev, d->pipes[i].p, 0);
    free(d->pipes); d->pipes = 0; d->npipes = 0;
    if (d->lplain) { vkDestroyPipelineLayout(g_vk.dev, d->lplain, 0); d->lplain = 0; }
    if (d->smap) { vkUnmapMemory(g_vk.dev, d->smem); d->smap = 0; }
    if (d->sbuf) vkDestroyBuffer(g_vk.dev, d->sbuf, 0);
    if (d->smem) vkFreeMemory(g_vk.dev, d->smem, 0);
    d->sbuf = 0; d->smem = 0; d->sused = 0;
}
