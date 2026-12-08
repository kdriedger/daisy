/* Shaders and textures on Vulkan: the bake path the fixed-function one leaves open.
 *
 * A program hands this device bytecode it was compiled with. The device may not translate it - that
 * is the whole difference between DAISY and a compatibility layer - so all it does here is look the
 * bytecode's hash up in the table a build-time tool made from the shaders a learn run recorded
 * (tools/d9v_bake.py -> w64/linux/d9v_bake.inc) and keep the SPIR-V that came back. Bytecode with no
 * SPIR-V is a build defect, and it is reported as one: named once, then the draw it belonged to
 * draws nothing, because a wrong picture is harder to see than a missing one.
 *
 * Textures follow the same rule. A program locks a level, writes its bytes, unlocks: the lock hands
 * it the CPU copy this file owns, the unlock is when the bytes go to the image. Nothing is read back
 * and nothing is converted on the way.
 */
#include "linux/d9v.h"
#include <stdarg.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include "linux/d9v_bake.inc"

static void say(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    fputs("d3d9: ", stderr); vfprintf(stderr, fmt, ap); fputc('\n', stderr);
    va_end(ap);
}

/* ---- the constant block -----------------------------------------------------------------------
 * Both stages see one buffer, laid out exactly as tools/d9v_bake.py's CONST_BLOCK says: 480 float4
 * constants (vertex c0..c255, pixel c0..c223 at 256), 32 int4 (vertex i0..i15, pixel i0..i15 at 16)
 * and 32 int4 for the booleans. std140: every member is 16-byte aligned, so the offsets are the
 * running sizes.
 */
#define D9V_CB_C 480
#define D9V_CB_I 64
#define D9V_CB_B 64
#define D9V_CB_BYTES ((D9V_CB_C + D9V_CB_I + D9V_CB_B) * 16)

static void const_block(d9v_dev *d, uint8_t *out) {
    memcpy(out, d->vsf, 256 * 16);
    memcpy(out + 256 * 16, d->psf, 224 * 16);
    memcpy(out + D9V_CB_C * 16, d->vsi, 16 * 16);
    memcpy(out + D9V_CB_C * 16 + 16 * 16, d->psi, 16 * 16);
    int32_t *b = (int32_t *)(out + (D9V_CB_C + D9V_CB_I) * 16);
    for (int i = 0; i < 16; i++) b[i * 4] = d->vsb[i] ? 1 : 0;
    for (int i = 0; i < 16; i++) b[(16 + i) * 4] = d->psb[i] ? 1 : 0;
}

/* ---- samplers ---------------------------------------------------------------------------------- */

/* D3DTADDRESS_WRAP = 1, MIRROR = 2, CLAMP = 3, BORDER = 4: a border sampler needs an extension
 * Vulkan 1.3 does not require, so a border reads as clamped instead. */
static VkSamplerAddressMode addr(uint32_t m) {
    switch (m) {
    case 1: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case 2: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    default: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
}

/* D3DTEXF_* and D3DTADDRESS_* -> one Vulkan sampler per distinct state, cached: a program sets
 * these once and draws a thousand times. */
static VkSampler sampler(d9v_dev *d, uint32_t stage) {
    uint32_t s[14];
    memcpy(s, d->samp[stage < 8 ? stage : 0], sizeof s);
    uint32_t key = (s[5] & 0xf) | ((s[6] & 0xf) << 4) | ((s[7] & 0xf) << 8)
                 | ((s[1] & 0xf) << 12) | ((s[2] & 0xf) << 16) | ((s[3] & 0xf) << 20);
    for (int i = 0; i < d->nsamp; i++) if (d->sampkey[i] == key) return d->sampc[i];
    VkSamplerCreateInfo ci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    VkFilter lin = VK_FILTER_LINEAR, near = VK_FILTER_NEAREST;
    /* D3DTEXF_NONE = 0, POINT = 1, LINEAR = 2, ANISOTROPIC = 3: the two point filters and NONE are
       nearest, everything else is linear (anisotropy is not asked for, and Mesa treats it as linear) */
    ci.minFilter = (s[5] == 3 || s[5] == 0) ? lin : near;      /* D3DSAMP_MINFILTER */
    ci.magFilter = (s[6] == 3 || s[6] == 0) ? lin : near;      /* D3DSAMP_MAGFILTER */
    ci.mipmapMode = (s[7] == 2 || s[7] == 3) ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    ci.addressModeU = addr(s[1]);                               /* D3DSAMP_ADDRESSU/V/W */
    ci.addressModeV = addr(s[2]);
    ci.addressModeW = addr(s[3]);
    ci.maxLod = 16;
    VkSampler v = 0;
    if (vkCreateSampler(g_vk.dev, &ci, 0, &v) != VK_SUCCESS) { say("vkCreateSampler"); return 0; }
    if (d->nsamp < 16) { d->sampkey[d->nsamp] = key; d->sampc[d->nsamp] = v; d->nsamp++; }
    return v;
}

/* ---- the descriptor set ------------------------------------------------------------------------ */

VkDescriptorSetLayout d9v_desc_layout(d9v_dev *d) {
    if (d->dsl) return d->dsl;
    VkDescriptorSetLayoutBinding b[9];
    memset(b, 0, sizeof b);
    b[0].binding = 0;
    b[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    b[0].descriptorCount = 1;
    b[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    for (int i = 0; i < 8; i++) {
        b[1 + i].binding = 1 + i;
        b[1 + i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b[1 + i].descriptorCount = 1;
        b[1 + i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo ci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    ci.bindingCount = 9; ci.pBindings = b;
    if (vkCreateDescriptorSetLayout(g_vk.dev, &ci, 0, &d->dsl) != VK_SUCCESS) { say("vkCreateDescriptorSetLayout"); d->dsl = 0; }
    return d->dsl;
}

static int desc_pool(d9v_dev *d) {
    if (d->dpool) return 1;
    VkDescriptorPoolSize ps[2] = {
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 512},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 512 * 8},
    };
    VkDescriptorPoolCreateInfo ci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    ci.maxSets = 512; ci.poolSizeCount = 2; ci.pPoolSizes = ps;
    if (vkCreateDescriptorPool(g_vk.dev, &ci, 0, &d->dpool) != VK_SUCCESS) { say("vkCreateDescriptorPool"); d->dpool = 0; return 0; }
    return 1;
}

/* One set per draw. The commands in a frame are not executed until Present, so a set that the next
 * draw overwrote would be read with the next draw's textures: each draw gets its own, and the pool
 * is reset only after the queue has been waited on. */
VkDescriptorSet d9v_desc_new(d9v_dev *d, VkBuffer cbuf, VkDeviceSize coff, d9v_res **tex) {
    if (!d9v_desc_layout(d) || !desc_pool(d)) return 0;
    VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = d->dpool; ai.descriptorSetCount = 1;
    VkDescriptorSetLayout l = d->dsl;
    ai.pSetLayouts = &l;
    VkDescriptorSet set = 0;
    VkResult r = vkAllocateDescriptorSets(g_vk.dev, &ai, &set);
    if (r != VK_SUCCESS) { if (d9v_trace()) say("vkAllocateDescriptorSets: %d", r); return 0; }

    VkDescriptorBufferInfo bi = {cbuf, coff, D9V_CB_BYTES};
    VkWriteDescriptorSet w[9];
    memset(w, 0, sizeof w);
    int nw = 0;
    if (cbuf) {          /* a set for a draw with no constant buffer leaves binding 0 unwritten: its
                          * shaders do not declare it, and writing a null buffer would be invalid */
        w[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[0].dstSet = set; w[0].dstBinding = 0; w[0].descriptorCount = 1;
        w[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; w[0].pBufferInfo = &bi;
        nw = 1;
    }
    VkDescriptorImageInfo ii[8];
    memset(ii, 0, sizeof ii);
    for (int i = 0; i < 8; i++) {
        VkImageView v = d9v_tex_view(d, tex ? tex[i] : 0);
        VkSampler s = sampler(d, (uint32_t)i);
        if (!v || !s) continue;
        ii[i].imageView = v; ii[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; ii[i].sampler = s;
        w[nw].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[nw].dstSet = set; w[nw].dstBinding = (uint32_t)(1 + i); w[nw].descriptorCount = 1;
        w[nw].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[nw].pImageInfo = &ii[i];
        nw++;
    }
    vkUpdateDescriptorSets(g_vk.dev, (uint32_t)nw, w, 0, 0);
    return set;
}

/* ---- textures ---------------------------------------------------------------------------------- */

/* the white 1x1 a stage reads when the program set no texture there: binding a sampler to nothing is
 * invalid, and a program's shader that reads s0 without a texture means white, not UB */
static d9v_res *white(d9v_dev *d) {
    if (d->white) return d->white;
    uint64_t ptr = 0;
    uint64_t args[8] = {0, 1, 1, 1, 0, 21, 1, (uint64_t)(uintptr_t)&ptr};   /* this, 1x1, A8R8G8B8, MANAGED */
    if (d9v_create_texture(d, args)) return 0;
    d9v_res *t = (d9v_res *)(uintptr_t)ptr;
    if (!t) return 0;
    memset(t->shadow, 0xff, 4);
    d9v_tex_upload(t);
    d->white = t;
    return t;
}

VkImageView d9v_tex_view(d9v_dev *d, d9v_res *t) {
    if (!t) { t = white(d); return t ? t->view : 0; }
    if (!t->view && t->shadow) d9v_tex_upload(t);   /* locked and never unlocked: upload what is there */
    return t->view;
}

/* CreateTexture(Width, Height, Levels, Usage, Format, Pool, ppTexture); a[0] is the interface
 * itself, as in every other helper here - the thunks hand the dispatcher `this` in slot zero */
uint64_t d9v_create_texture(d9v_dev *d, const uint64_t *a) {
    uint32_t w = (uint32_t)a[1], h = (uint32_t)a[2], levels = (uint32_t)a[3];
    uint32_t usage = (uint32_t)a[4], fmt = (uint32_t)a[5], pool = (uint32_t)a[6];
    if (!w || !h) return D3DERR_INVALIDCALL;
    if (levels != 1 && d9v_trace()) say("CreateTexture: %u levels, only level 0 is stored", levels);
    VkFormat vf = d9v_vkfmt(fmt);
    if (vf == VK_FORMAT_UNDEFINED) { say("CreateTexture: format %u has no Vulkan format", fmt); return D3DERR_INVALIDCALL; }
    d9v_res *r = d9v_new(D9V_IF_IDirect3DTexture9, K_TEX, sizeof *r);
    if (!r) return D3DERR_OUTOFVIDEOMEMORY;
    r->dev = d; r->w = w; r->h = h; r->fmt = fmt; r->usage = usage; r->pool = pool;
    r->levels = levels ? levels : 0;
    r->vfmt = vf;
    r->bpp = 4;                                        /* the formats this layer answers are all 32-bit */
    r->pitch = (int)(w * 4);
    r->shadow = calloc(1, (size_t)r->pitch * h);
    if (!r->shadow) { free(r); return D3DERR_OUTOFVIDEOMEMORY; }
    *(uint64_t *)(uintptr_t)a[7] = (uint64_t)(uintptr_t)r;
    if (d9v_trace()) say("texture %ux%u format %u, %u level(s)", w, h, fmt, r->levels);
    return D3D_OK;
}

/* The unlock is what moves the bytes: one transfer command buffer, submitted and waited on, then the
 * image is left in the layout a sampler needs. A texture that never unlocks is uploaded on first
 * bind instead (d9v_tex_view), because a program that leaks its lock still meant to draw it. */
void d9v_tex_upload(d9v_res *t) {
    d9v_dev *d = t->dev;
    if (!t->shadow || !t->w || !t->h) return;
    if (!t->img) {
        t->img = d9v_image(t->w, t->h, t->vfmt,
                           VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &t->mem);
        if (!t->img) return;
        t->view = d9v_view(t->img, t->vfmt);
        if (!t->view) return;
    }
    size_t n = (size_t)t->pitch * t->h;
    VkDeviceMemory smem = 0;
    VkBuffer sbuf = d9v_buffer((VkDeviceSize)n, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &smem);
    if (!sbuf) return;
    void *p = 0;
    if (vkMapMemory(g_vk.dev, smem, 0, VK_WHOLE_SIZE, 0, &p) != VK_SUCCESS) {
        vkDestroyBuffer(g_vk.dev, sbuf, 0); vkFreeMemory(g_vk.dev, smem, 0); return;
    }
    memcpy(p, t->shadow, n);
    vkUnmapMemory(g_vk.dev, smem);

    VkCommandBuffer cb;
    d9v_one_shot(&cb);
    d9v_barrier(cb, t->img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                0, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy cp = {0};
    cp.imageSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    cp.imageExtent = (VkExtent3D){t->w, t->h, 1};
    vkCmdCopyBufferToImage(cb, sbuf, t->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
    d9v_barrier(cb, t->img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    d9v_submit(cb);
    vkDestroyBuffer(g_vk.dev, sbuf, 0);
    vkFreeMemory(g_vk.dev, smem, 0);
    (void)d;
}

/* D3DLOCKED_RECT is { INT Pitch; void *pBits; } with the pointer 8-aligned in the 64-bit ABI.
 *
 * pBits is the corner of the *locked rectangle*, not of the texture: the caller writes its first row
 * there and walks on by Pitch, which is the texture's own row stride and not the rectangle's width.
 * A sub-rectangle lock is how a program updates part of a texture - Dear ImGui 1.93 does exactly
 * that, one rectangle per glyph batch on its font atlas - so a pBits that ignores the rectangle
 * makes every one of those batches overwrite the atlas' top-left corner instead of the cell it was
 * meant for. The atlas then depends on which glyphs the demo happened to touch, which is why the
 * frame that came out of it differed from run to run while the command stream did not. */
static uint64_t lock_rect(d9v_res *t, const uint64_t *a) {
    uint32_t level = (uint32_t)a[1];
    uint32_t *out = (uint32_t *)(uintptr_t)a[2];
    const int32_t *rect = (const int32_t *)(uintptr_t)a[3];      /* RECT *pRect, or null for all of it */
    if (!out || level) return D3DERR_INVALIDCALL;
    int32_t x = 0, y = 0;
    if (rect) { x = rect[0]; y = rect[1]; }
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > t->w) x = t->w;
    if (y > t->h) y = t->h;
    out[0] = (uint32_t)t->pitch;
    *(uint64_t *)(out + 2) = (uint64_t)(uintptr_t)((uint8_t *)t->shadow + (size_t)y * (size_t)t->pitch
                                                  + (size_t)x * 4);
    t->lockcount++;
    return D3D_OK;
}

uint64_t d9v_tex_call(void *self, uint32_t idx, const uint64_t *a) {
    d9v_res *t = self;
    switch (idx) {
    case D9V_M_IDirect3DTexture9_QueryInterface: return E_NOINTERFACE;
    case D9V_M_IDirect3DTexture9_AddRef: return ++t->hdr.ref;
    case D9V_M_IDirect3DTexture9_Release:
        if (t->hdr.ref > 1) return --t->hdr.ref;
        d9v_free_image(&t->img, &t->view, &t->mem);
        free(t->shadow);
        free(t);
        return 0;
    case D9V_M_IDirect3DTexture9_GetType: return 3;                 /* D3DRTYPE_TEXTURE */
    case D9V_M_IDirect3DTexture9_GetLevelCount: return 1;
    case D9V_M_IDirect3DTexture9_GetLevelDesc: {
        /* D3DSURFACE_DESC: Format, Type, Usage, Pool, MultiSampleType, Quality, Width, Height */
        uint32_t *desc = (uint32_t *)(uintptr_t)a[2];
        if (!desc) return D3DERR_INVALIDCALL;
        memset(desc, 0, 32);
        desc[0] = t->fmt; desc[1] = 3; desc[2] = t->usage; desc[3] = t->pool; desc[6] = t->w; desc[7] = t->h;
        return D3D_OK;
    }
    case D9V_M_IDirect3DTexture9_GetSurfaceLevel: {
        uint32_t level = (uint32_t)a[1];
        if (level) return D3DERR_INVALIDCALL;          /* only level 0 is stored */
        d9v_surf *s = d9v_new(D9V_IF_IDirect3DSurface9, K_SURF, sizeof *s);
        if (!s) return D3DERR_OUTOFVIDEOMEMORY;
        s->dev = t->dev; s->tex = t; s->level = 0;
        s->fmt = t->fmt; s->w = t->w; s->h = t->h;
        s->shadow = t->shadow; s->pitch = t->pitch;    /* the level's bytes are the texture's */
        *(uint64_t *)(uintptr_t)a[2] = (uint64_t)(uintptr_t)s;
        return D3D_OK;
    }
    case D9V_M_IDirect3DTexture9_LockRect: return lock_rect(t, a);
    case D9V_M_IDirect3DTexture9_UnlockRect:
        if (t->lockcount > 0) t->lockcount--;
        d9v_tex_upload(t);
        return D3D_OK;
    case D9V_M_IDirect3DTexture9_SetLOD: case D9V_M_IDirect3DTexture9_GetLOD: return 0;
    default: break;
    }
    if (d9v_trace()) say("IDirect3DTexture9.%s not implemented", d9v_ifaces[D9V_IF_IDirect3DTexture9].meths[idx]);
    return E_NOTIMPL;
}

uint64_t d9v_surf_call(void *self, uint32_t idx, const uint64_t *a) {
    d9v_surf *s = self;
    switch (idx) {
    case D9V_M_IDirect3DSurface9_QueryInterface: return E_NOINTERFACE;
    case D9V_M_IDirect3DSurface9_AddRef: return ++s->hdr.ref;
    case D9V_M_IDirect3DSurface9_Release: return s->hdr.ref > 1 ? --s->hdr.ref : 0;
    case D9V_M_IDirect3DSurface9_GetDesc: {
        uint32_t *desc = (uint32_t *)(uintptr_t)a[1];
        if (!desc) return D3DERR_INVALIDCALL;
        memset(desc, 0, 32);
        desc[0] = s->fmt; desc[1] = 1; desc[6] = s->w; desc[7] = s->h;
        return D3D_OK;
    }
    case D9V_M_IDirect3DSurface9_LockRect: {
        uint32_t *out = (uint32_t *)(uintptr_t)a[1];
        const int32_t *rect = (const int32_t *)(uintptr_t)a[2];  /* RECT *pRect, or null for all of it */
        if (!out || !s->shadow) return D3DERR_INVALIDCALL;
        int32_t x = 0, y = 0;
        if (rect) { x = rect[0]; y = rect[1]; }
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        if (x > s->w) x = s->w;
        if (y > s->h) y = s->h;
        out[0] = (uint32_t)s->pitch;
        *(uint64_t *)(out + 2) = (uint64_t)(uintptr_t)((uint8_t *)s->shadow + (size_t)y * (size_t)s->pitch
                                                      + (size_t)x * 4);
        return D3D_OK;
    }
    case D9V_M_IDirect3DSurface9_UnlockRect:
        if (s->tex) d9v_tex_upload(s->tex);
        return D3D_OK;
    default: break;
    }
    if (d9v_trace()) say("IDirect3DSurface9.%s not implemented", d9v_ifaces[D9V_IF_IDirect3DSurface9].meths[idx]);
    return E_NOTIMPL;
}

/* ---- shaders ----------------------------------------------------------------------------------- */

static uint64_t fnv(const uint32_t *w, uint32_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t x = w[i];
        for (int b = 0; b < 4; b++) { h ^= (uint8_t)(x >> (b * 8)); h *= 0x100000001b3ull; }
    }
    return h;
}

/* The bytecode carries no length: walk its instruction lengths to the END token. */
static uint32_t nwords(const uint32_t *code) {
    uint32_t i = 1;
    while (i < 4096 && (code[i] & 0xffffu) != 0xffffu) {
        uint32_t len = (code[i] >> 24) & 0xf;
        i += 1 + len;
    }
    return i < 4096 ? i + 1 : 0;
}

static const d9v_baked *find(uint64_t h) {
    for (unsigned i = 0; i < d9v_nbakes; i++) if (d9v_bakes[i].hash == h) return &d9v_bakes[i];
    return 0;
}

/* The learn run: a program's own shaders, written down under DAISY_LEARN_DIR so a build can bake
 * them. The file name is the bytecode's hash, which is what the bake table is keyed by. */
static void record(uint64_t h, int ps, const uint32_t *code, uint32_t n) {
    const char *dir = getenv("DAISY_LEARN_DIR");
    if (!dir || !*dir) return;
    mkdir(dir, 0755);
    char path[512];
    snprintf(path, sizeof path, "%s/%016llx.bin", dir, (unsigned long long)h);
    FILE *f = fopen(path, "wb");
    if (!f) { say("cannot write %s", path); return; }
    uint32_t hdr[3] = {0x4439424Bu, ps ? 1u : 0u, n};
    fwrite(hdr, 4, 3, f);
    fwrite(code, 4, n, f);
    fclose(f);
    say("learned %s shader %016llx (%u words)", ps ? "pixel" : "vertex", (unsigned long long)h, n);
}

uint64_t d9v_shader_new(d9v_dev *d, int ps, const uint64_t *a) {
    const uint32_t *code = (const uint32_t *)(uintptr_t)a[1];
    if (!code) return D3DERR_INVALIDCALL;
    uint32_t n = nwords(code);
    if (!n) { say("shader bytecode has no END token: refused"); return D3DERR_INVALIDCALL; }
    uint64_t h = fnv(code, n);
    record(h, ps, code, n);
    uint32_t major = (code[0] >> 8) & 0xff, minor = code[0] & 0xff;
    const d9v_baked *b = find(h);
    d9v_res *r = d9v_new(ps ? D9V_IF_IDirect3DPixelShader9 : D9V_IF_IDirect3DVertexShader9, ps ? K_PS : K_VS, sizeof *r);
    if (!r) return D3DERR_OUTOFVIDEOMEMORY;
    r->dev = d;
    r->code = malloc((size_t)n * 4);
    if (!r->code) { free(r); return D3DERR_OUTOFVIDEOMEMORY; }
    memcpy(r->code, code, (size_t)n * 4);
    r->ncode = n;
    r->baked = b;
    *(uint64_t *)(uintptr_t)a[2] = (uint64_t)(uintptr_t)r;
    if (!b)
        say("%s shader %016llx (sm %u.%u, %u words) has no SPIR-V: no learn run recorded it, or the build did not bake it",
            ps ? "pixel" : "vertex", (unsigned long long)h, major, minor, n);
    else if (d9v_trace())
        say("%s shader %016llx (sm %u.%u) -> %s, %u words of SPIR-V", ps ? "pixel" : "vertex",
            (unsigned long long)h, major, minor, b->what, b->n);
    return D3D_OK;
}

uint64_t d9v_shader_call(void *self, uint32_t idx, const uint64_t *a) {
    d9v_res *r = self;
    int ps = r->hdr.kind == K_PS;
    uint32_t base = ps ? D9V_IF_IDirect3DPixelShader9 : D9V_IF_IDirect3DVertexShader9;
    switch (idx) {
    case D9V_M_IDirect3DVertexShader9_QueryInterface: return E_NOINTERFACE;
    case D9V_M_IDirect3DVertexShader9_AddRef: return ++r->hdr.ref;
    case D9V_M_IDirect3DVertexShader9_Release:
        if (r->hdr.ref > 1) return --r->hdr.ref;
        free(r->code);
        free(r);
        return 0;
    case D9V_M_IDirect3DVertexShader9_GetFunction: {
        uint32_t *n = (uint32_t *)(uintptr_t)a[1];
        uint32_t *out = (uint32_t *)(uintptr_t)a[2];
        if (n) *n = r->ncode * 4;
        if (out) memcpy(out, r->code, (size_t)r->ncode * 4);
        return D3D_OK;
    }
    default: break;
    }
    (void)base;
    if (d9v_trace()) say("%s.%s not implemented", d9v_ifaces[ps ? D9V_IF_IDirect3DPixelShader9
                                                           : D9V_IF_IDirect3DVertexShader9].name,
                         d9v_ifaces[ps ? D9V_IF_IDirect3DPixelShader9 : D9V_IF_IDirect3DVertexShader9].meths[idx]);
    return E_NOTIMPL;
}

/* Called before a shader draw: the constant block, in this frame's staging memory. */
int d9v_build_constants(d9v_dev *d, VkBuffer *buf, VkDeviceSize *off) {
    uint8_t blk[D9V_CB_BYTES];
    const_block(d, blk);
    void *map = 0;
    if (!d9v_stage(d, blk, sizeof blk, buf, off, &map)) return 0;
    memcpy(map, blk, sizeof blk);
    return 1;
}
