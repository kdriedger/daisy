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
    /* The frame's descriptor sets were read by the draw calls that just finished, and the queue is
     * idle by the time this runs, so the whole pool may be handed back at once. */
    if (d->dpool) vkResetDescriptorPool(g_vk.dev, d->dpool, 0);
}

static int stage_al(d11v_dev *d, const void *p, VkDeviceSize n, VkDeviceSize align,
                    VkBuffer *buf, VkDeviceSize *off) {
    if (!n) return 0;
    if (!d->sbuf) {
        d->scap = D11V_STAGE_BYTES;
        d->sbuf = d9v_buffer(d->scap, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                             &d->smem);
        if (!d->sbuf) return 0;
        if (vkMapMemory(g_vk.dev, d->smem, 0, d->scap, 0, &d->smap) != VK_SUCCESS) {
            say("no staging map"); return 0;
        }
        d->sused = 0;
    }
    VkDeviceSize at = (d->sused + (align - 1)) & ~(align - 1);
    if (at + n > d->scap) {
        /* A bigger frame than the buffer: said out loud and dropped, because the alternative is a
         * command buffer left pointing at memory the next frame overwrote. */
        say("staging is full: %llu of %llu bytes used, this draw needs %llu",
            (unsigned long long)d->sused, (unsigned long long)d->scap, (unsigned long long)n);
        return 0;
    }
    memcpy((char *)d->smap + at, p, (size_t)n);
    *buf = d->sbuf;
    *off = at;
    d->sused = at + n;
    return 1;
}

static int stage(d11v_dev *d, const void *p, VkDeviceSize n, VkBuffer *buf, VkDeviceSize *off) {
    /* sixteen, not one: a vertex buffer offset has to line up with the element sizes a program
     * uses, and every element this backend knows is 16 bytes or smaller */
    return stage_al(d, p, n, 16, buf, off);
}

/* ---- descriptors ----
 * D3D hands pipeline state over piecemeal and Vulkan wants it at bind time, so each draw allocates
 * one set and fills it from what that draw's shaders said they read: vertex constant buffers at
 * binding 0..3, pixel constant buffers at 8..11, textures at 16..23.  The set cannot be reused
 * inside a frame, because the command buffer is not executed until Present - a rewrite would be
 * seen by every earlier draw as well. */
#define D11V_UBO_PS 8
#define D11V_TEX_BIND 16
#define D11V_SET_MAX 1024
#define D11V_CB_LIMIT 65536u
#define D11V_CB_ALIGN 256u                                /* minUniformBufferOffsetAlignment */

static int desc_layout(d11v_dev *d) {
    if (d->dsl) return 1;
    VkDescriptorSetLayoutBinding b[16];
    memset(b, 0, sizeof b);
    uint32_t nb = 0;
    for (uint32_t i = 0; i < 4; i++, nb++) {
        b[nb].binding = i;
        b[nb].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        b[nb].descriptorCount = 1;
        b[nb].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    for (uint32_t i = 0; i < 4; i++, nb++) {
        b[nb].binding = D11V_UBO_PS + i;
        b[nb].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        b[nb].descriptorCount = 1;
        b[nb].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    for (uint32_t i = 0; i < 8; i++, nb++) {
        b[nb].binding = D11V_TEX_BIND + i;
        b[nb].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b[nb].descriptorCount = 1;
        b[nb].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo li = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = nb; li.pBindings = b;
    if (vkCreateDescriptorSetLayout(g_vk.dev, &li, 0, &d->dsl) != VK_SUCCESS) {
        say("no descriptor set layout"); return 0;
    }
    VkDescriptorPoolSize ps[2] = {
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 8 * D11V_SET_MAX},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8 * D11V_SET_MAX},
    };
    VkDescriptorPoolCreateInfo pi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets = D11V_SET_MAX; pi.poolSizeCount = 2; pi.pPoolSizes = ps;
    if (vkCreateDescriptorPool(g_vk.dev, &pi, 0, &d->dpool) != VK_SUCCESS) {
        say("no descriptor pool"); vkDestroyDescriptorSetLayout(g_vk.dev, d->dsl, 0); d->dsl = 0; return 0;
    }
    VkPipelineLayoutCreateInfo pl = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1; pl.pSetLayouts = &d->dsl;
    if (vkCreatePipelineLayout(g_vk.dev, &pl, 0, &d->lplain) != VK_SUCCESS) {
        say("no pipeline layout"); return 0;
    }
    return 1;
}

/* How many bytes of a constant buffer a shader may read: the whole buffer, in 16-byte units, and
 * never more than Vulkan's guaranteed uniform range. */
static VkDeviceSize cb_span(d11v_buf *b) {
    VkDeviceSize n = b->bytes & ~(VkDeviceSize)15u;
    return n > D11V_CB_LIMIT ? D11V_CB_LIMIT : n;
}

/* One draw's descriptors: the constants staged at draw time (a program may rewrite a constant
 * buffer between two draws, and the frame is not executed until Present) and the texture/sampler
 * pairs the pixel shader's own instructions named. */
static VkDescriptorSet desc_for(d11v_ctxobj *c) {
    d11v_dev *d = c->dev;
    if (!desc_layout(d)) return 0;
    VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = d->dpool; ai.descriptorSetCount = 1; ai.pSetLayouts = &d->dsl;
    VkDescriptorSet set = 0;
    if (vkAllocateDescriptorSets(g_vk.dev, &ai, &set) != VK_SUCCESS) {
        say("descriptor pool is out of sets after %d draws in one frame", D11V_SET_MAX);
        return 0;
    }
    VkDescriptorBufferInfo bi[8]; VkDescriptorImageInfo ii[8];
    VkWriteDescriptorSet wr[16];
    memset(bi, 0, sizeof bi); memset(ii, 0, sizeof ii); memset(wr, 0, sizeof wr);
    uint32_t nw = 0, nu = 0, ni = 0;

    const d11v_spvblob *both[2] = {c->vs->blob, c->ps->blob};
    for (int stage = 0; stage < 2; stage++) {
        uint32_t base = stage == 0 ? 0 : D11V_UBO_PS;
        for (uint32_t i = 0; i < both[stage]->ncb; i++) {
            uint32_t slot = both[stage]->cbs[i];
            d11v_buf *b = stage == 0 ? c->vcb[slot] : c->pcb[slot];
            if (!b) {
                say("Draw: the %s shader reads cb%u, and no buffer is bound there",
                    stage == 0 ? "vertex" : "pixel", slot);
                return 0;
            }
            VkDeviceSize n = cb_span(b), at = 0;
            if (!n) { say("Draw: cb%u is %u bytes, too small to read", slot, b->bytes); return 0; }
            VkBuffer sb = 0;
            if (!stage_al(d, b->data, n, D11V_CB_ALIGN, &sb, &at)) return 0;
            bi[nu].buffer = sb; bi[nu].offset = at; bi[nu].range = n;
            if (d9v_trace()) {
                const float *f = (const float *)b->data;
                say("cb%u bind %u of %u bytes at %llu, row0 %.3f %.3f %.3f %.3f, row3 %.3f %.3f %.3f %.3f",
                    slot, base + slot, (unsigned)b->bytes, (unsigned long long)at,
                    f[0], f[1], f[2], f[3], f[12], f[13], f[14], f[15]);
            }
            wr[nw].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            wr[nw].dstSet = set; wr[nw].dstBinding = base + slot;
            wr[nw].descriptorCount = 1;
            wr[nw].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            wr[nw].pBufferInfo = &bi[nu];
            nw++; nu++;
        }
    }
    for (uint32_t i = 0; i < c->ps->blob->ntex; i++) {
        uint32_t slot = c->ps->blob->ts[i * 2], sslot = c->ps->blob->ts[i * 2 + 1];
        d11v_srv *sv = c->srv[slot];
        d11v_samp *sp = c->samp[sslot];
        if (!sv || !sv->tex) { say("Draw: the pixel shader reads t%u, and no view is bound", slot); return 0; }
        if (!sp || !sp->s) { say("Draw: t%u is sampled through s%u, and no sampler is bound", slot, sslot); return 0; }
        ii[ni].imageView = sv->vkview ? sv->vkview : sv->tex->view;
        ii[ni].sampler = sp->s;
        ii[ni].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        wr[nw].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        wr[nw].dstSet = set; wr[nw].dstBinding = D11V_TEX_BIND + slot;
        wr[nw].descriptorCount = 1;
        wr[nw].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        wr[nw].pImageInfo = &ii[ni];
        nw++; ni++;
    }
    if (nw) vkUpdateDescriptorSets(g_vk.dev, nw, wr, 0, 0);
    return set;
}

/* A sampled image has to be in the one layout a descriptor says it is in.  A texture that arrived
 * with initial data was left in it at upload; one that has been a target or was never written is
 * moved here. */
static void tex_ready(d11v_dev *d, d11v_tex *t) {
    if (t->layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) return;
    d9v_barrier(d->cmd, t->img, VK_IMAGE_ASPECT_COLOR_BIT, t->layout,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_MEMORY_WRITE_BIT,
                VK_ACCESS_SHADER_READ_BIT);
    t->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

/* ---- state objects ---- */
/* One creator for the three: each descriptor is read here, in the SDK's layout, and what the
 * pipeline needs is kept as numbers. */
uint64_t d11v_state_new(d11v_dev *d, uint32_t kind, const void *desc, void **out) {
    if (!desc || !out) return 0x80070057u;
    void *const *vt = d11v_state_vt(kind);
    d11v_state *s = d11v_obj_new(sizeof *s, kind, vt);
    s->dev = d;
    if (kind == K_D11_RS) {
        /* D3D11_RASTERIZER_DESC: FillMode 0, CullMode 4, FrontCounterClockwise 8, ...,
         * DepthClipEnable 24, ScissorEnable 28 */
        s->a[0] = rd32(desc, 0); s->a[1] = rd32(desc, 4);
        s->a[2] = rd32(desc, 24); s->a[3] = rd32(desc, 28);
        say("CreateRasterizerState: fill %u, cull %u, depth clip %u, scissor %u",
            s->a[0], s->a[1], s->a[2], s->a[3]);
    } else if (kind == K_D11_BS) {
        /* D3D11_BLEND_DESC: AlphaToCoverage 0, IndependentBlend 4, then eight 32-byte targets;
         * this backend blends target 0 only, which is what a single-target frame uses */
        s->a[0] = rd32(desc, 8);                       /* BlendEnable */
        s->a[1] = rd32(desc, 12);                      /* SrcBlend */
        s->a[2] = rd32(desc, 16);                      /* DestBlend */
        s->a[3] = rd32(desc, 20);                      /* BlendOp */
        s->a[4] = rd32(desc, 24);                      /* SrcBlendAlpha */
        s->a[5] = rd32(desc, 28);                      /* DestBlendAlpha */
        s->a[6] = rd32(desc, 32);                      /* BlendOpAlpha */
        s->a[7] = rd32(desc, 36) & 0xf;                /* RenderTargetWriteMask */
        say("CreateBlendState: %s, src %u dst %u op %u, alpha %u %u %u, mask %#x",
            s->a[0] ? "on" : "off", s->a[1], s->a[2], s->a[3], s->a[4], s->a[5], s->a[6], s->a[7]);
    } else {
        /* D3D11_DEPTH_STENCIL_DESC: DepthEnable 0, DepthWriteMask 4, DepthFunc 8 */
        s->a[0] = rd32(desc, 0); s->a[1] = rd32(desc, 4); s->a[2] = rd32(desc, 8);
        say("CreateDepthStencilState: depth %s, write %u, func %u",
            s->a[0] ? "on" : "off", s->a[1], s->a[2]);
    }
    *out = s;
    return 0;
}

/* D3D11_BLEND -> VkBlendFactor.  The two enums agree on the common names but not on their
 * numbers, so this is a table and not a cast. */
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
    key = key * 0x100000001b3ull ^ (uint64_t)(uintptr_t)c->rs;
    key = key * 0x100000001b3ull ^ (uint64_t)(uintptr_t)c->bs;
    key = key * 0x100000001b3ull ^ (uint64_t)(uintptr_t)c->dss;
    for (int i = 0; i < d->npipes; i++) if (d->pipes[i].key == key) return d->pipes[i].p;

    if (!desc_layout(d)) return 0;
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
     * Screen space is y-down in both APIs, so after the vertex shader's flip the two agree.
     * A bound rasterizer state replaces those defaults field by field. */
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_BACK_BIT;
    rs.frontFace = VK_FRONT_FACE_CLOCKWISE;
    rs.lineWidth = 1.0f;
    if (c->rs) {
        uint32_t fill = c->rs->a[0], cull = c->rs->a[1];
        rs.polygonMode = fill == 2 ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
        rs.cullMode = cull == 1 ? VK_CULL_MODE_NONE
                    : cull == 2 ? VK_CULL_MODE_FRONT_BIT
                    : cull == 3 ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
        rs.depthClampEnable = c->rs->a[2] ? VK_FALSE : VK_TRUE;   /* DepthClipEnable */
    }

    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    /* D3D11's default depth-stencil state: test on, write on, less; nothing when no target is bound */
    VkPipelineDepthStencilStateCreateInfo dss = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    dss.depthTestEnable = c->ds ? VK_TRUE : VK_FALSE;
    dss.depthWriteEnable = c->ds ? VK_TRUE : VK_FALSE;
    dss.depthCompareOp = VK_COMPARE_OP_LESS;
    dss.maxDepthBounds = 1.0f;
    if (c->dss) {
        dss.depthTestEnable = c->dss->a[0] ? VK_TRUE : VK_FALSE;
        dss.depthWriteEnable = c->dss->a[1] ? VK_TRUE : VK_FALSE;
        dss.depthCompareOp = c->dss->a[2] == 1 ? VK_COMPARE_OP_NEVER
                           : c->dss->a[2] == 2 ? VK_COMPARE_OP_LESS
                           : c->dss->a[2] == 3 ? VK_COMPARE_OP_EQUAL
                           : c->dss->a[2] == 4 ? VK_COMPARE_OP_LESS_OR_EQUAL
                           : c->dss->a[2] == 5 ? VK_COMPARE_OP_GREATER
                           : c->dss->a[2] == 7 ? VK_COMPARE_OP_ALWAYS
                           : VK_COMPARE_OP_LESS;
    }

    VkPipelineColorBlendAttachmentState cb = {0};
    cb.colorWriteMask = 0xf;                             /* D3D11 default: all four channels written */
    cb.blendEnable = VK_FALSE;
    if (c->bs) {
        cb.blendEnable = c->bs->a[0] ? VK_TRUE : VK_FALSE;
        cb.srcColorBlendFactor = blend_of(c->bs->a[1]);
        cb.dstColorBlendFactor = blend_of(c->bs->a[2]);
        cb.colorBlendOp = blendop_of(c->bs->a[3]);
        cb.srcAlphaBlendFactor = blend_of(c->bs->a[4]);
        cb.dstAlphaBlendFactor = blend_of(c->bs->a[5]);
        cb.alphaBlendOp = blendop_of(c->bs->a[6]);
        cb.colorWriteMask = c->bs->a[7];
    }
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

/* ---- UpdateSubresource into a texture ---- */
/* D3D11 lets a program rewrite a texture without a map: the font atlas arrives exactly once, as
 * rows of A8B8G8R8 with a pitch, and everything that draws text reads it afterwards.  The rows go
 * through a staging buffer and one copy; the image is left where a sampler wants it. */
uint64_t d11v_tex_update(d11v_ctxobj *c, d11v_tex *t, uint32_t sub, const void *box,
                         const void *data, uint32_t rowpitch) {
    if (!t || !data) return 0x80070057u;
    if (sub) { say("UpdateSubresource: texture subresource %u is not backed", sub); return 0; }
    if (c && c->dev && c->dev->scope) {
        say("UpdateSubresource: into a texture while a render pass is open is not backed");
        return 0;
    }
    uint32_t l = 0, top = 0, r = t->w, bo = t->h;
    if (box) {
        memcpy(&l, (const char *)box + 0, 4);
        memcpy(&top, (const char *)box + 4, 4);
        memcpy(&r, (const char *)box + 12, 4);
        memcpy(&bo, (const char *)box + 16, 4);
        if (r > t->w || bo > t->h || r < l || bo < top) {
            say("UpdateSubresource: box %u,%u..%u,%u is outside a %ux%u texture", l, top, r, bo, t->w, t->h);
            return 0x80070057u;
        }
    }
    uint32_t w = r - l, h = bo - top;
    if (!w || !h) return 0;
    uint32_t bpp = d11v_vkfmt_bytes(t->vfmt);           /* 4 for the atlas, 2 for 565/4444, 1 for R8 */
    if (!bpp) { say("UpdateSubresource: texture format %u has no bytes per texel here", t->fmt); return 0; }
    if (!rowpitch) rowpitch = w * bpp;
    VkDeviceSize nb = (VkDeviceSize)rowpitch * h;
    VkDeviceMemory sm;
    VkBuffer sb = d9v_buffer(nb, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &sm);
    if (!sb) return 0x8007000Eu;
    void *map = 0;
    if (vkMapMemory(g_vk.dev, sm, 0, nb, 0, &map) != VK_SUCCESS) { say("no staging map"); return 0x8007000Eu; }
    memcpy(map, data, (size_t)nb);
    vkUnmapMemory(g_vk.dev, sm);
    VkCommandBuffer cb;
    d9v_one_shot(&cb);
    d9v_barrier(cb, t->img, VK_IMAGE_ASPECT_COLOR_BIT, t->layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy cp = {0};
    cp.bufferRowLength = (rowpitch == w * bpp) ? 0 : rowpitch / bpp;
    cp.imageSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    cp.imageOffset = (VkOffset3D){(int32_t)l, (int32_t)top, 0};
    cp.imageExtent = (VkExtent3D){w, h, 1};
    vkCmdCopyBufferToImage(cb, sb, t->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
    d9v_barrier(cb, t->img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_ACCESS_SHADER_READ_BIT);
    t->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    d9v_submit(cb);
    vkDestroyBuffer(g_vk.dev, sb, 0);
    vkFreeMemory(g_vk.dev, sm, 0);
    say("UpdateSubresource: %ux%u at %u,%u into a %ux%u texture, pitch %u", w, h, l, top, t->w, t->h, rowpitch);
    return 0;
}

/* ---- Draw ---- */
/* One body for both draws: D3D's indexed draw differs from its plain one only in where the
 * vertices come from and that the index buffer is staged beside them. */
static uint64_t draw_body(d11v_ctxobj *c, uint32_t count, uint32_t start, uint32_t indexed, int32_t base) {
    d11v_dev *d = c->dev;
    if (!count) return 0;
    if (!c->vs || !c->ps || !c->il) {
        if (d9v_trace()) say("%s: no %s bound, dropped", indexed ? "DrawIndexed" : "Draw",
                             !c->vs ? "vertex shader" : !c->ps ? "pixel shader" : "input layout");
        return 0;
    }
    if (!c->nvp) { say("%s: no viewport was set, so nothing is rendered", indexed ? "DrawIndexed" : "Draw"); return 0; }
    VkPipeline p = pipe_get(c);
    if (!p) return 0;
    if (!c->nvb || !c->vb[0]) { say("Draw: no vertex buffer bound"); return 0; }
    d11v_buf *b = c->vb[0];
    uint32_t stride = c->vb_stride[0] ? c->vb_stride[0] : c->il->stride;
    /* A plain draw starts at vertex `start`; an indexed draw starts at index `start` and leaves the
     * vertex buffer at its own beginning, because its indices are the offsets. */
    VkDeviceSize off = (VkDeviceSize)c->vb_off[0] + (indexed ? 0 : (VkDeviceSize)start * stride);
    VkDeviceSize bytes = indexed ? b->bytes - off : (VkDeviceSize)count * stride;
    if (!indexed && off + bytes > b->bytes) {
        say("Draw: %u vertices at %llu with stride %u need %llu bytes, the buffer holds %u",
            count, (unsigned long long)off, stride, (unsigned long long)(off + bytes), b->bytes);
        return 0;
    }
    VkBuffer ibs = 0; VkDeviceSize iboff = 0; VkIndexType itype = VK_INDEX_TYPE_UINT16;
    uint32_t isz = 2;
    if (indexed) {
        if (!c->ib) { say("DrawIndexed: no index buffer bound, dropped"); return 0; }
        isz = c->ib_fmt == 57 ? 2 : 4;                  /* R16_UINT, else R32_UINT */
        itype = isz == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
        VkDeviceSize ioff = (VkDeviceSize)c->ib_off + (VkDeviceSize)start * isz;
        VkDeviceSize ineed = (VkDeviceSize)count * isz;
        if (ioff + ineed > c->ib->bytes) {
            say("DrawIndexed: %u indices at %llu need %llu bytes, the buffer holds %u",
                count, (unsigned long long)ioff, (unsigned long long)(ioff + ineed), c->ib->bytes);
            return 0;
        }
        if (!stage(d, c->ib->data + ioff, ineed, &ibs, &iboff)) return 0;
    }
    VkBuffer sb = 0; VkDeviceSize soff = 0;
    if (!stage(d, b->data + off, bytes, &sb, &soff)) return 0;
    if (d9v_trace() && bytes >= 20) {
        /* the first vertex, as the program wrote it: two floats of position, two of uv, then the
         * packed colour.  A draw that lands nowhere usually answers here first. */
        const char *v = (const char *)(b->data + off);
        float px, py, ux, uy; uint32_t col;
        memcpy(&px, v, 4); memcpy(&py, v + 4, 4);
        memcpy(&ux, v + 8, 4); memcpy(&uy, v + 12, 4);
        memcpy(&col, v + 16, 4);
        say("%s: vertex 0 pos %g,%g uv %g,%g colour %08x (stride %u)",
            indexed ? "DrawIndexed" : "Draw", px, py, ux, uy, col, stride);
    }

    d11v_scope_open(d);
    if (!d->scope) return 0;
    vkCmdBindPipeline(d->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    vkCmdSetViewport(d->cmd, 0, c->nvp > 16 ? 16 : c->nvp, c->vp);
    /* A scissor rect the program set wins over the whole target, which is what D3D does when the
     * rasterizer state has ScissorEnable: ImGui clips every draw command to its own window. */
    VkRect2D sc = {{0, 0}, {d->scope_w, d->scope_h}};
    if (c->nscissor) {
        /* D3D11_RECT is left, top, right, bottom; a VkRect2D is an offset and an extent.  ImGui
         * scissor-clips every draw command to the window it belongs to, so a rect read as
         * (right, bottom) would be a rectangle four times too wide and never what was asked. */
        int32_t r = c->scissor[0][2], bo = c->scissor[0][3];
        sc.offset.x = c->scissor[0][0]; sc.offset.y = c->scissor[0][1];
        if (r > (int32_t)d->scope_w) r = (int32_t)d->scope_w;
        if (bo > (int32_t)d->scope_h) bo = (int32_t)d->scope_h;
        if (r < sc.offset.x) r = sc.offset.x;
        if (bo < sc.offset.y) bo = sc.offset.y;
        if (sc.offset.x < 0) sc.offset.x = 0;
        if (sc.offset.y < 0) sc.offset.y = 0;
        sc.extent.width = (uint32_t)(r - sc.offset.x);
        sc.extent.height = (uint32_t)(bo - sc.offset.y);
    }
    vkCmdSetScissor(d->cmd, 0, 1, &sc);
    vkCmdBindVertexBuffers(d->cmd, 0, 1, &sb, &soff);
    if (indexed) vkCmdBindIndexBuffer(d->cmd, ibs, iboff, itype);
    /* The set is built after the pass opens, so a texture that has to change layout gets its
     * barrier inside the pass; an image barrier is legal there as long as the image is not one of
     * the pass's own attachments, and a sampled texture never is. */
    for (uint32_t i = 0; i < c->ps->blob->ntex; i++) {
        d11v_srv *sv = c->srv[c->ps->blob->ts[i * 2]];
        if (sv && sv->tex) tex_ready(d, sv->tex);
    }
    VkDescriptorSet set = desc_for(c);
    if (!set) return 0;
    vkCmdBindDescriptorSets(d->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, d->lplain, 0, 1, &set, 0, 0);
    if (indexed) {
        vkCmdDrawIndexed(d->cmd, count, 1, 0, base, 0);
        if (d9v_trace())
            say("DrawIndexed: %u indices from %u (%u-byte), base %d, scissor %d,%d %ux%u", count,
                start, isz, base, sc.offset.x, sc.offset.y, sc.extent.width, sc.extent.height);
    } else {
        vkCmdDraw(d->cmd, count, 1, 0, 0);
        if (d9v_trace()) say("Draw: %u vertices from %u, staged at %llu", count, start, (unsigned long long)soff);
    }
    return 0;
}

uint64_t d11v_draw(d11v_ctxobj *c, uint32_t count, uint32_t start) {
    return draw_body(c, count, start, 0, 0);
}

uint64_t d11v_draw_indexed(d11v_ctxobj *c, uint32_t count, uint32_t start, int32_t base) {
    return draw_body(c, count, start, 1, base);
}

void d11v_pipe_free(d11v_dev *d) {
    for (int i = 0; i < d->npipes; i++) vkDestroyPipeline(g_vk.dev, d->pipes[i].p, 0);
    free(d->pipes); d->pipes = 0; d->npipes = 0;
    if (d->dpool) { vkDestroyDescriptorPool(g_vk.dev, d->dpool, 0); d->dpool = 0; }
    if (d->dsl) { vkDestroyDescriptorSetLayout(g_vk.dev, d->dsl, 0); d->dsl = 0; }
    if (d->lplain) { vkDestroyPipelineLayout(g_vk.dev, d->lplain, 0); d->lplain = 0; }
    if (d->smap) { vkUnmapMemory(g_vk.dev, d->smem); d->smap = 0; }
    if (d->sbuf) vkDestroyBuffer(g_vk.dev, d->sbuf, 0);
    if (d->smem) vkFreeMemory(g_vk.dev, d->smem, 0);
    d->sbuf = 0; d->smem = 0; d->sused = 0;
}
