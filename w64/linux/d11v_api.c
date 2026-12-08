/* Direct3D 11 on Vulkan: the device, the DXGI swap chain, textures, views, the context, Present.
 *
 * Rung h1 (docs/PHASE5.md) needs exactly this much: a swap chain whose buffer 0 is a Vulkan image,
 * a render target view onto it, ClearRenderTargetView, and Present. Everything a program can name
 * and we do not answer yet is traced once and returns E_NOTIMPL, so a fixture that reaches too far
 * says so by name instead of failing on a shifted vtable slot.
 *
 * Descriptors are read out of the program's memory by offset (rd32/rd64), and the offsets are the
 * ones the SDK defines for 64-bit Windows: h1's fixture asserts them at compile time, so a wrong
 * number here breaks the build, not the image.
 */
#include "linux/d11v.h"
#include <stdarg.h>
#include "d11v_vtbl.inc"

static void say(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    fputs("d3d11: ", stderr); vfprintf(stderr, fmt, ap); fputc('\n', stderr);
    va_end(ap);
}

/* ---- the program's structures, by offset ---- */
static uint32_t rd32(const void *p, size_t off) { uint32_t v; memcpy(&v, (const char *)p + off, 4); return v; }
static uint64_t rd64(const void *p, size_t off) { uint64_t v; memcpy(&v, (const char *)p + off, 8); return v; }
static void wr32(void *p, size_t off, uint32_t v) { memcpy((char *)p + off, &v, 4); }
static void wr64(void *p, size_t off, uint64_t v) { memcpy((char *)p + off, &v, 8); }

#define SW_DESC_W 0            /* DXGI_SWAP_CHAIN_DESC: BufferDesc.Width */
#define SW_DESC_H 4
#define SW_DESC_FMT 16         /* BufferDesc.Format */
#define SW_DESC_SAMPLES 28
#define SW_DESC_USAGE 36
#define SW_DESC_COUNT 40
#define SW_DESC_HWND 48
#define SW_DESC_WINDOWED 56
#define SW_DESC_SWAPEFFECT 60
#define SW_DESC_FLAGS 64

#define T2D_W 0                /* D3D11_TEXTURE2D_DESC */
#define T2D_H 4
#define T2D_MIPS 8
#define T2D_ARRAY 12
#define T2D_FMT 16
#define T2D_USAGE 28
#define T2D_BIND 32
#define T2D_CPU 36
#define T2D_MISC 40
#define T2D_SAMPLES 20

#define VP_W 8                 /* D3D11_VIEWPORT */
#define VP_H 12
#define VP_MINZ 16
#define VP_MAXZ 20

/* ---- formats ---- */
VkFormat d11v_vkfmt(uint32_t f) {
    switch (f) {
    case 28: case 29: return VK_FORMAT_R8G8B8A8_UNORM;   /* the program's byte order, byte for byte */
    case 87: return VK_FORMAT_B8G8R8A8_UNORM;
    case 2: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case 6: return VK_FORMAT_R32G32B32_SFLOAT;
    case 10: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case 11: return VK_FORMAT_R16G16B16A16_UNORM;
    case 16: return VK_FORMAT_R32G32_SFLOAT;
    case 40: return VK_FORMAT_D32_SFLOAT;
    case 41: return VK_FORMAT_R32_SFLOAT;
    case 42: return VK_FORMAT_R32_UINT;
    case 45: return VK_FORMAT_D24_UNORM_S8_UINT;
    case 57: return VK_FORMAT_R16_UINT;
    case 61: return VK_FORMAT_R8_UNORM;
    default: return VK_FORMAT_UNDEFINED;
    }
}

/* Bytes per texel of a Vulkan image format this backend makes.  Used where a texture arrives as
 * rows of bytes and the pitch is not given, which is every A8B8G8R8 font atlas. */
uint32_t d11v_vkfmt_bytes(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R8_UNORM: return 1;
    case VK_FORMAT_R16_UINT: return 2;
    case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB:
    case VK_FORMAT_B8G8R8A8_UNORM: case VK_FORMAT_B8G8R8A8_SRGB:
    case VK_FORMAT_B5G6R5_UNORM_PACK16: case VK_FORMAT_B4G4R4A4_UNORM_PACK16:
    case VK_FORMAT_R16G16_UNORM: case VK_FORMAT_R32_SFLOAT:
        return 4;
    case VK_FORMAT_R32G32_SFLOAT: return 8;
    case VK_FORMAT_R32G32B32A32_SFLOAT: return 16;
    default: return 0;
    }
}

static VkImageAspectFlags aspect_of(VkFormat f) {
    return (f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_D32_SFLOAT) ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                                          : VK_IMAGE_ASPECT_COLOR_BIT;
}

/* ---- object lifetimes ---- */
void *d11v_obj_new(size_t n, uint32_t kind, void *const *vt) {
    d9v_obj *o = calloc(1, n);
    o->vtbl = (void **)vt; o->ref = 1; o->kind = kind;
    return o;
}

/* The pipeline file makes its own objects too, and the generated vtable table belongs to this file
 * alone, so it asks for a kind rather than naming a vtable. */
void *d11v_obj_of(size_t n, uint32_t kind) {
    switch (kind) {
    case K_D11_BUF: return d11v_obj_new(n, kind, d11v_vt_ID3D11Buffer);
    case K_D11_VS:  return d11v_obj_new(n, kind, d11v_vt_ID3D11VertexShader);
    case K_D11_PS:  return d11v_obj_new(n, kind, d11v_vt_ID3D11PixelShader);
    case K_D11_IL:  return d11v_obj_new(n, kind, d11v_vt_ID3D11InputLayout);
    case K_D11_SRV: return d11v_obj_new(n, kind, d11v_vt_ID3D11ShaderResourceView);
    case K_D11_SAMP: return d11v_obj_new(n, kind, d11v_vt_ID3D11SamplerState);
    default: return 0;
    }
}

static uint32_t obj_addref(d9v_obj *o) { return ++o->ref; }

static uint32_t obj_release(d9v_obj *o) {
    if (!o) return 0;
    if (--o->ref) return o->ref;
    /* the last reference goes: give back what Vulkan memory this object holds. A texture the swap
     * chain owns is not freed here, because the swap chain made it and will outlive it. */
    if (o->kind == K_D11_RTV || o->kind == K_D11_DSV) {
        d11v_view *v = (d11v_view *)o;
        if (v->vkview) vkDestroyImageView(g_vk.dev, v->vkview, 0);
    }
    if (o->kind == K_D11_SRV) {
        d11v_srv *sv = (d11v_srv *)o;
        if (sv->vkview) vkDestroyImageView(g_vk.dev, sv->vkview, 0);
    }
    if (o->kind == K_D11_SAMP) {
        d11v_samp *sp = (d11v_samp *)o;
        if (sp->s) vkDestroySampler(g_vk.dev, sp->s, 0);
    }
    if (o->kind == K_D11_VS || o->kind == K_D11_PS) {
        d11v_shader *sh = (d11v_shader *)o;
        if (sh->mod) vkDestroyShaderModule(g_vk.dev, sh->mod, 0);
    }
    if (o->kind == K_D11_BUF) free(((d11v_buf *)o)->data);
    /* a pipeline outlives neither the device nor its shaders, so it goes with the device */
    if (o->kind == K_D11_DEV && g_vk.ok) d11v_pipe_free((d11v_dev *)o);
    if (o->kind == K_D11_TEX) {
        d11v_tex *t = (d11v_tex *)o;
        if (t->own && t->img) d9v_free_image(&t->img, &t->view, &t->mem);
    }
    if (o->kind == K_D11_SWAP) {
        d11v_swap *s = (d11v_swap *)o;
        if (s->rhost) vkUnmapMemory(g_vk.dev, s->rmem);
        if (s->rbuf) vkDestroyBuffer(g_vk.dev, s->rbuf, 0);
        if (s->rmem) vkFreeMemory(g_vk.dev, s->rmem, 0);
        d9v_free_image(&s->img, &s->view, &s->mem);
    }
    free(o);
    return 0;
}

/* Which interface names an object answers to, most derived first. QueryInterface walks it. */
static const char *const *names_of(uint32_t kind) {
    static const char *const dev[] = {"ID3D11Device", "IUnknown", 0};
    static const char *const ctx[] = {"ID3D11DeviceContext", "ID3D11DeviceChild", "IUnknown", 0};
    static const char *const tex[] = {"ID3D11Texture2D", "ID3D11Resource", "ID3D11DeviceChild", "IUnknown", 0};
    static const char *const rtv[] = {"ID3D11RenderTargetView", "ID3D11View", "ID3D11DeviceChild", "IUnknown", 0};
    static const char *const dsv[] = {"ID3D11DepthStencilView", "ID3D11View", "ID3D11DeviceChild", "IUnknown", 0};
    static const char *const swap[] = {"IDXGISwapChain", "IDXGIDeviceSubObject", "IDXGIObject", "IUnknown", 0};
    static const char *const buf[] = {"ID3D11Buffer", "ID3D11Resource", "ID3D11DeviceChild", "IUnknown", 0};
    static const char *const vs[] = {"ID3D11VertexShader", "ID3D11DeviceChild", "IUnknown", 0};
    static const char *const ps[] = {"ID3D11PixelShader", "ID3D11DeviceChild", "IUnknown", 0};
    static const char *const il[] = {"ID3D11InputLayout", "ID3D11DeviceChild", "IUnknown", 0};
    static const char *const srv[] = {"ID3D11ShaderResourceView", "ID3D11View", "ID3D11DeviceChild", "IUnknown", 0};
    static const char *const samp[] = {"ID3D11SamplerState", "ID3D11DeviceChild", "IUnknown", 0};
    static const char *const dgd[] = {"IDXGIDevice", "IDXGIObject", "IUnknown", 0};
    static const char *const dad[] = {"IDXGIAdapter", "IDXGIObject", "IUnknown", 0};
    static const char *const dfc[] = {"IDXGIFactory", "IDXGIObject", "IUnknown", 0};
    switch (kind) {
    case K_D11_DEV: return dev;
    case K_D11_CTX: return ctx;
    case K_D11_TEX: return tex;
    case K_D11_RTV: return rtv;
    case K_D11_DSV: return dsv;
    case K_D11_SWAP: return swap;
    case K_D11_BUF: return buf;
    case K_D11_VS: return vs;
    case K_D11_PS: return ps;
    case K_D11_IL: return il;
    case K_D11_SRV: return srv;
    case K_D11_SAMP: return samp;
    case K_D11_DXGIDEV: return dgd;
    case K_D11_DXGIAD: return dad;
    case K_D11_DXGIFACT: return dfc;
    case K_D11_RS: {
        static const char *const rs[] = {"ID3D11RasterizerState", "ID3D11DeviceChild", "IUnknown", 0};
        return rs;
    }
    case K_D11_BS: {
        static const char *const bs[] = {"ID3D11BlendState", "ID3D11DeviceChild", "IUnknown", 0};
        return bs;
    }
    case K_D11_DSS: {
        static const char *const ds[] = {"ID3D11DepthStencilState", "ID3D11DeviceChild", "IUnknown", 0};
        return ds;
    }
    default: return 0;
    }
}

static const uint8_t *iid_bytes(const void *iid) { return (const uint8_t *)iid; }

/* The generated vtable for one of the three pipeline-state objects.  A state is created in
 * d11v_pipe.c, where its descriptor is read, but the tables live here with the rest of the
 * generated ones, so the pipeline file gets them through this instead of a second copy. */
void *const *d11v_state_vt(uint32_t kind) {
    return kind == K_D11_RS ? d11v_vt_ID3D11RasterizerState
         : kind == K_D11_BS ? d11v_vt_ID3D11BlendState
                            : d11v_vt_ID3D11DepthStencilState;
}

/* The name a program's IID stands for, or 0 if it is not one this build knows. */
static const char *iid_name(const void *iid) {
    const uint8_t *g = iid_bytes(iid);
    if (!g) return 0;
    for (size_t i = 0; i < sizeof(d11v_iids) / sizeof(d11v_iids[0]); i++)
        if (!memcmp(d11v_iids[i].g, g, 16)) return d11v_iids[i].name;
    return 0;
}

#define E_POINTER_ ((int32_t)0x80004003u)
#define FAILED_D11(hr) (((int32_t)(hr)) < 0)

/* ---- the DXGI chain: a device, its adapter, that adapter's factory ---------------------------- */
static int32_t obj_qi(d9v_obj *o, const void *iid, void **out, const char *what);

static d11v_dxgi *dxgi_new(d11v_dev *d, uint32_t level) {
    d11v_dxgi *g = d11v_obj_new(sizeof *g,
                                level == 0 ? K_D11_DXGIDEV : level == 1 ? K_D11_DXGIAD : K_D11_DXGIFACT,
                                level == 0 ? d11v_vt_IDXGIDevice : level == 1 ? d11v_vt_IDXGIAdapter
                                                                              : d11v_vt_IDXGIFactory);
    g->dev = d; g->level = level;
    return g;
}

static d11v_dxgi *dxgi_child(d11v_dev *d, uint32_t level) {
    d11v_dxgi **slot = level == 0 ? &d->dg_dev : level == 1 ? &d->dg_ad : &d->dg_fact;
    if (!*slot) *slot = dxgi_new(d, level);
    return *slot;
}

/* GetParent is the whole walk: device -> adapter, adapter -> factory, and nothing above the
 * factory.  The program names the interface it wants, so the answer is that interface. */
static int32_t dxgi_parent(d11v_dxgi *g, const void *iid, void **out, const char *what) {
    if (!out) return E_POINTER_;
    *out = 0;
    if (g->level >= 2) {
        if (d9v_trace()) say("%s.GetParent: the factory has no parent", what);
        return 0x80004002u;                                /* E_NOINTERFACE, as DXGI answers */
    }
    d11v_dxgi *p = dxgi_child(g->dev, g->level + 1);
    int32_t hr = obj_qi(&p->hdr, iid, out, what);
    if (d9v_trace()) say("%s.GetParent -> %s %p", what, iid_name(iid) ? iid_name(iid) : "?", *out);
    return hr;
}

static int32_t obj_qi(d9v_obj *o, const void *iid, void **out, const char *what) {
    const char *want = iid_name(iid);
    const char *const *n = names_of(o->kind);
    if (!out) return E_POINTER_;
    /* A device does not carry the whole DXGI chain: the three objects are made the first time a
     * renderer asks, because that is the only moment anything knows it will walk them. */
    if (o->kind == K_D11_DEV && want && !strcmp(want, "IDXGIDevice")) {
        d11v_dev *d = (d11v_dev *)o;
        if (!d->dg_dev) d->dg_dev = dxgi_new(d, 0);
        *out = d->dg_dev; obj_addref(o) /* the chain keeps the device alive */;
        obj_addref(&d->dg_dev->hdr);
        if (d9v_trace()) say("device.QueryInterface: IDXGIDevice -> %p", (void *)d->dg_dev);
        return 0;
    }
    if (want && n)
        for (int i = 0; n[i]; i++)
            if (!strcmp(n[i], want)) { *out = o; obj_addref(o); return 0; }
    if (d9v_trace()) say("%s.QueryInterface: no %s", what, want ? want : "such IID");
    *out = 0;
    return 0x80004002u;                                    /* E_NOINTERFACE */
}

/* ---- the frame ---- */
static void frame_open(d11v_dev *d) {
    if (d->open) return;
    if (!g_vk.ok && !d9v_open()) return;
    VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = g_vk.pool; ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(g_vk.dev, &ai, &d->cmd) != VK_SUCCESS) { say("no command buffer"); return; }
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(d->cmd, &bi);
    d->open = 1;
}

static void frame_submit(d11v_dev *d) {
    if (!d->open) return;
    vkEndCommandBuffer(d->cmd);
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1; si.pCommandBuffers = &d->cmd;
    vkQueueSubmit(g_vk.q, 1, &si, 0);
    vkQueueWaitIdle(g_vk.q);
    vkFreeCommandBuffers(g_vk.dev, g_vk.pool, 1, &d->cmd);
    d->cmd = 0; d->open = 0;
    /* the frame's vertices have been read by the GPU by now, so next frame may reuse the memory */
    d11v_frame_reset(d);
}

void d11v_scope_open(d11v_dev *d) {
    if (d->scope || !d->ctx || !d->ctx->nrt) return;
    frame_open(d);
    if (!d->open) return;
    VkRenderingAttachmentInfo ca[8];
    memset(ca, 0, sizeof ca);
    uint32_t n = d->ctx->nrt > 8 ? 8 : d->ctx->nrt;
    for (uint32_t i = 0; i < n; i++) {
        d11v_view *v = d->ctx->rt[i];
        ca[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        ca[i].imageView = v->vkview ? v->vkview : v->tex->view;
        ca[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        ca[i].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        ca[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    }
    VkRenderingAttachmentInfo da = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    int has_ds = d->ctx->ds != 0;
    if (has_ds) {
        da.imageView = d->ctx->ds->vkview ? d->ctx->ds->vkview : d->ctx->ds->tex->view;
        da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        da.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; da.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    }
    VkImageMemoryBarrier bar[9];
    memset(bar, 0, sizeof bar);
    VkImageMemoryBarrier *b = bar;
    uint32_t nb = 0;
    for (uint32_t i = 0; i < n; i++, b++, nb++) {
        d11v_tex *t = d->ctx->rt[i]->tex;
        b->sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b->oldLayout = t->layout; b->newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        b->srcQueueFamilyIndex = b->dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b->image = t->img; b->subresourceRange = (VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        /* anything the image already holds was written by whatever last had it: a transfer clear, a
         * previous pass.  Naming MEMORY_WRITE rather than 0 is what makes those writes visible to the
         * load that is about to read them; with 0 the driver is free to discard them and a cleared
         * image arrives at the pass as the zeros it was allocated as. */
        b->srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; b->dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        t->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }
    if (has_ds) {
        d11v_tex *t = d->ctx->ds->tex;
        b->sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b->oldLayout = t->layout; b->newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        b->srcQueueFamilyIndex = b->dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b->image = t->img; b->subresourceRange = (VkImageSubresourceRange){aspect_of(t->vfmt), 0, 1, 0, 1};
        b->srcAccessMask = 0; b->dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        t->layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        nb++;
    }
    if (nb) vkCmdPipelineBarrier(d->cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                 0, 0, 0, 0, 0, nb, bar);
    VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea.extent.width = (uint32_t)d->ctx->rt[0]->tex->w;
    ri.renderArea.extent.height = (uint32_t)d->ctx->rt[0]->tex->h;
    ri.layerCount = 1;                   /* a rendering pass with no layers is not a pass at all */
    ri.colorAttachmentCount = n; ri.pColorAttachments = ca;
    if (has_ds) { ri.pDepthAttachment = &da; ri.pStencilAttachment = &da; }
    vkCmdBeginRendering(d->cmd, &ri);
    d->scope = 1;
    d->scope_w = ri.renderArea.extent.width; d->scope_h = ri.renderArea.extent.height;
}

void d11v_scope_close(d11v_dev *d) {
    if (!d->scope) return;
    vkCmdEndRendering(d->cmd);
    d->scope = 0;
}

/* ---- textures and views ---- */
static d11v_tex *tex_new(d11v_dev *d, uint32_t fmt, int w, int h, uint32_t bind, uint32_t usage,
                         uint32_t mips, uint32_t arr) {
    VkFormat vf = d11v_vkfmt(fmt);
    if (vf == VK_FORMAT_UNDEFINED) { say("format %u has no Vulkan image here", fmt); return 0; }
    d11v_tex *t = d11v_obj_new(sizeof *t, K_D11_TEX, d11v_vt_ID3D11Texture2D);
    t->dev = d; t->fmt = fmt; t->w = (uint32_t)w; t->h = (uint32_t)h; t->vfmt = vf;
    t->bind = bind; t->usage = usage; t->mips = mips; t->arr = arr;
    VkImageUsageFlags u = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (bind & 0x8) u |= VK_IMAGE_USAGE_SAMPLED_BIT;
    if (bind & 0x20) u |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (bind & 0x40) u |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    /* a texture a program only ever samples is still a transfer target while it is created: that is
     * how its initial data gets in */
    if (!(bind & 0x28)) u |= VK_IMAGE_USAGE_SAMPLED_BIT;
    t->img = d9v_image((uint32_t)w, (uint32_t)h, vf, u, &t->mem);
    if (!t->img) { free(t); return 0; }
    t->view = d9v_view(t->img, vf);
    t->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    t->own = 1;
    return t;
}

/* The pixels a program hands CreateTexture2D. Vulkan cannot copy into an image in the layout it was
 * created in, so this runs one command buffer of its own before the frame that will read it. */
static int tex_upload(d11v_tex *t, const void *srd, uint32_t mips) {
    if (!srd) return 1;
    const void *sys = (const void *)(uintptr_t)rd64(srd, 0);
    uint32_t pitch = rd32(srd, 8);
    if (!sys) return 1;
    VkDeviceSize nb = (VkDeviceSize)pitch * t->h;
    VkDeviceMemory sm;
    VkBuffer sb = d9v_buffer(nb, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &sm);
    if (!sb) return 0;
    void *map = 0;
    if (vkMapMemory(g_vk.dev, sm, 0, nb, 0, &map) != VK_SUCCESS) { say("no staging map"); return 0; }
    memcpy(map, sys, (size_t)nb);
    vkUnmapMemory(g_vk.dev, sm);
    VkCommandBuffer cb;
    d9v_one_shot(&cb);
    d9v_barrier(cb, t->img, aspect_of(t->vfmt), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                0, VK_ACCESS_TRANSFER_WRITE_BIT);
    t->layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    VkBufferImageCopy cp = {0};
    cp.imageSubresource = (VkImageSubresourceLayers){aspect_of(t->vfmt), 0, 0, 1};
    cp.imageExtent = (VkExtent3D){t->w, t->h, 1};
    vkCmdCopyBufferToImage(cb, sb, t->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
    VkImageLayout after = (t->bind & 0x40) ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                       : (t->bind & 0x20) ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
                                          : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    d9v_barrier(cb, t->img, aspect_of(t->vfmt), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, after,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    t->layout = after;
    d9v_submit(cb);
    vkDestroyBuffer(g_vk.dev, sb, 0);
    vkFreeMemory(g_vk.dev, sm, 0);
    (void)mips;
    return 1;
}

static int32_t dev_create_tex(void *s, const void *desc, const void *init, void **out) {
    d11v_dev *d = (d11v_dev *)s;
    if (!desc || !out) return E_POINTER_;
    uint32_t fmt = rd32(desc, T2D_FMT), bind = rd32(desc, T2D_BIND), usage = rd32(desc, T2D_USAGE);
    int w = (int)rd32(desc, T2D_W), h = (int)rd32(desc, T2D_H);
    uint32_t mips = rd32(desc, T2D_MIPS), arr = rd32(desc, T2D_ARRAY);
    *out = 0;
    if (w <= 0 || h <= 0) return E_INVALIDARG;
    if (mips > 1 || (arr > 1 && arr != 0)) {
        if (d9v_trace()) say("CreateTexture2D: %d x %d, %u mip(s), %u slice(s) - only one level is backed", w, h, mips, arr);
    }
    d11v_tex *t = tex_new(d, fmt, w, h, bind, usage, mips, arr);
    if (!t) return 0x8007000Eu;                          /* E_OUTOFMEMORY */
    if (!tex_upload(t, init, mips)) { free(t); return 0x8007000Eu; }
    *out = t;
    return 0;
}

static int32_t view_new(void *s, uint32_t kind, void *res, const void *desc, void **out) {
    if (!res || !out) return E_POINTER_;
    d9v_obj *r = res;
    if (r->kind != K_D11_TEX) { say("a view of something that is not a texture 2D"); return E_INVALIDARG; }
    d11v_tex *t = (d11v_tex *)res;
    d11v_view *v = d11v_obj_new(sizeof *v, kind, kind == K_D11_RTV ? d11v_vt_ID3D11RenderTargetView
                                                              : d11v_vt_ID3D11DepthStencilView);
    v->dev = (d11v_dev *)s; v->tex = t;
    if (desc) { v->fmt = rd32(desc, 0); v->dim = rd32(desc, 4); }
    else { v->fmt = t->fmt; v->dim = kind == K_D11_RTV ? 4 : 3; }
    /* a view in another format needs its own VkImageView; the texture's own one is the common case */
    uint32_t want = v->fmt ? v->fmt : t->fmt;
    if (want != t->fmt) {
        VkFormat f = d11v_vkfmt(want);
        if (f == VK_FORMAT_UNDEFINED) { say("view format %u has no Vulkan image here", want); free(v); return E_INVALIDARG; }
        VkImageViewCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        ci.image = t->img; ci.viewType = VK_IMAGE_VIEW_TYPE_2D; ci.format = f;
        ci.subresourceRange.aspectMask = aspect_of(f);
        ci.subresourceRange.levelCount = 1; ci.subresourceRange.layerCount = 1;
        if (vkCreateImageView(g_vk.dev, &ci, 0, &v->vkview) != VK_SUCCESS) { say("no view for format %u", want); free(v); return E_FAIL; }
    }
    *out = v;
    return 0;
}

/* ---- a resource view and a sampler ---- */
uint64_t d11v_srv_new(d11v_dev *d, void *res, const void *desc, void **out) {
    if (!out) return E_POINTER_;
    *out = 0;
    if (!res) return E_INVALIDARG;
    if (((d9v_obj *)res)->kind != K_D11_TEX) { say("CreateShaderResourceView: not a texture 2D"); return E_INVALIDARG; }
    d11v_tex *t = (d11v_tex *)res;
    d11v_srv *v = d11v_obj_of(sizeof *v, K_D11_SRV);
    v->dev = d; v->tex = t;
    /* D3D11_SHADER_RESOURCE_VIEW_DESC: Format at 0, ViewDimension at 4 */
    if (desc) { v->fmt = rd32(desc, 0); v->dim = rd32(desc, 4); }
    else { v->fmt = t->fmt; v->dim = 4; }
    uint32_t want = v->fmt ? v->fmt : t->fmt;
    if (want != t->fmt) {
        VkFormat f = d11v_vkfmt(want);
        if (f == VK_FORMAT_UNDEFINED) { say("view format %u has no Vulkan image here", want); free(v); return E_INVALIDARG; }
        VkImageViewCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        ci.image = t->img; ci.viewType = VK_IMAGE_VIEW_TYPE_2D; ci.format = f;
        ci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        ci.subresourceRange.levelCount = 1; ci.subresourceRange.layerCount = 1;
        if (vkCreateImageView(g_vk.dev, &ci, 0, &v->vkview) != VK_SUCCESS) { say("no view for format %u", want); free(v); return E_FAIL; }
    }
    if (d9v_trace()) say("CreateShaderResourceView: %ux%u format %u, dimension %u", t->w, t->h, t->fmt, v->dim);
    *out = v;
    return 0;
}

/* D3D11_SAMPLER_DESC, by offset.  The filter enum packs its three axes into bits of one number:
 * 0x1 is mip linear, 0x4 is mag linear, 0x10 is min linear, so 0x15 is the usual "linear" and 0x55
 * is anisotropic. */
#define SM_FILTER 0
#define SM_U 4
#define SM_V 8
#define SM_W 12
#define SM_BIAS 16
#define SM_ANISO 20
#define SM_CMP 24
#define SM_BORDER 28
#define SM_MINLOD 44
#define SM_MAXLOD 48

static VkSamplerAddressMode addr_of(uint32_t a) {
    switch (a) {
    case 1: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case 2: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case 3: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case 4: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    case 5: return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;
    default: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
}

uint64_t d11v_samp_new(d11v_dev *d, const void *desc, void **out) {
    if (!out) return E_POINTER_;
    *out = 0;
    if (!desc) return E_INVALIDARG;
    d11v_samp *s = d11v_obj_of(sizeof *s, K_D11_SAMP);
    s->dev = d;
    s->filter = rd32(desc, SM_FILTER);
    s->u = rd32(desc, SM_U); s->v = rd32(desc, SM_V); s->w = rd32(desc, SM_W);
    s->maxaniso = rd32(desc, SM_ANISO); s->cmp = rd32(desc, SM_CMP);
    memcpy(&s->lodbias, (const char *)desc + SM_BIAS, 4);
    memcpy(s->border, (const char *)desc + SM_BORDER, 16);
    memcpy(&s->minlod, (const char *)desc + SM_MINLOD, 4);
    memcpy(&s->maxlod, (const char *)desc + SM_MAXLOD, 4);
    if (s->filter & 0x80) { say("CreateSamplerState: comparison filters are not backed"); free(s); return E_INVALIDARG; }
    VkSamplerCreateInfo ci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    int aniso = s->filter == 0x55;
    ci.magFilter = (s->filter & 0x4) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    ci.minFilter = (s->filter & 0x10) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    ci.mipmapMode = (s->filter & 0x1) ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    ci.addressModeU = addr_of(s->u); ci.addressModeV = addr_of(s->v); ci.addressModeW = addr_of(s->w);
    ci.mipLodBias = s->lodbias;
    ci.anisotropyEnable = aniso ? VK_TRUE : VK_FALSE;
    ci.maxAnisotropy = aniso ? (s->maxaniso ? (float)s->maxaniso : 1.0f) : 1.0f;
    /* the border colour a program asked for is a float4; Vulkan's custom one needs an extension, so
     * black and white are the two it can say and anything else is said out loud */
    ci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
    if (s->u == 4 || s->v == 4 || s->w == 4) {
        if (s->border[0] > 0.5f && s->border[1] > 0.5f && s->border[2] > 0.5f) ci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        else if (s->border[0] || s->border[1] || s->border[2]) say("CreateSamplerState: border colour is not black or white, using black");
    }
    ci.minLod = s->minlod; ci.maxLod = s->maxlod > 0.0f ? s->maxlod : 1000.0f;
    if (vkCreateSampler(g_vk.dev, &ci, 0, &s->s) != VK_SUCCESS) {
        say("CreateSamplerState: Vulkan refused the sampler"); free(s); return E_FAIL;
    }
    if (d9v_trace()) say("CreateSamplerState: filter %#x, address %u %u %u, lod %g..%g", s->filter, s->u, s->v,
                         s->w, s->minlod, s->maxlod);
    *out = s;
    return 0;
}

/* ---- the swap chain ---- */
static d11v_swap *swap_new(d11v_dev *d, const void *sd) {
    if (!sd) return 0;
    uint32_t fmt = rd32(sd, SW_DESC_FMT);
    int w = (int)rd32(sd, SW_DESC_W), h = (int)rd32(sd, SW_DESC_H);
    void *hwnd = (void *)(uintptr_t)rd64(sd, SW_DESC_HWND);
    if (w <= 0 || h <= 0) {
        lgwin *wnd = hwnd ? lg_win(hwnd) : 0;
        if (wnd) { w = wnd->ww; h = wnd->wh; }
    }
    if (w <= 0 || h <= 0) { say("swap chain: %dx%d is not a size", w, h); return 0; }
    if (rd32(sd, SW_DESC_SAMPLES) > 1) { say("swap chain: multisampling is not backed"); return 0; }
    /* the window's pixels are AARRGGBB dwords, which in memory is B8G8R8A8: the swap chain image is
     * declared that way whatever 32-bit format the program named, so Present hands the phase-4 layer
     * the dwords it already wants. Channel names still map, so an R8G8B8A8 program sees its red. */
    VkFormat vf = d11v_vkfmt(fmt);
    if (fmt == 28 || fmt == 29) vf = VK_FORMAT_B8G8R8A8_UNORM;
    if (vf == VK_FORMAT_UNDEFINED) { say("swap chain format %u has no Vulkan image here", fmt); return 0; }
    d11v_swap *s = d11v_obj_new(sizeof *s, K_D11_SWAP, d11v_vt_IDXGISwapChain);
    s->dev = d;
    s->w = w; s->h = h; s->fmt = fmt; s->vfmt = vf;
    s->win = hwnd ? lg_win(hwnd) : 0;
    s->img = d9v_image((uint32_t)w, (uint32_t)h, vf,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &s->mem);
    if (!s->img) { free(s); return 0; }
    s->view = d9v_view(s->img, vf);
    s->rbuf = d9v_buffer((VkDeviceSize)w * h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &s->rmem);
    if (!s->rbuf || vkMapMemory(g_vk.dev, s->rmem, 0, (VkDeviceSize)w * h * 4, 0, &s->rhost) != VK_SUCCESS) {
        say("swap chain: no readback buffer"); free(s); return 0;
    }
    VkCommandBuffer cb;
    d9v_one_shot(&cb);
    d9v_barrier(cb, s->img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    d9v_submit(cb);
    s->bb = d11v_obj_new(sizeof *s->bb, K_D11_TEX, d11v_vt_ID3D11Texture2D);
    s->bb->dev = d; s->bb->fmt = fmt; s->bb->w = (uint32_t)w; s->bb->h = (uint32_t)h; s->bb->vfmt = vf;
    s->bb->img = s->img; s->bb->view = s->view; s->bb->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    s->bb->bind = 0x20; s->bb->own = 0;
    return s;
}

int32_t d11v_create_device(const void *adapter, uint32_t drvtype, const void *software, uint32_t flags,
                           const uint32_t *levels, uint32_t nlevels, uint32_t sdkver,
                           d11v_dev **outdev, uint32_t *outfl, d11v_ctxobj **outctx) {
    (void)adapter; (void)software;
    if (sdkver > 7) { say("D3D11CreateDevice: SDK version %u", sdkver); return E_INVALIDARG; }
    if (drvtype == 0 /* UNKNOWN */) { say("D3D11CreateDevice: driver type UNKNOWN needs an adapter"); return E_INVALIDARG; }
    if (!g_vk.ok && !d9v_open()) return 0x887A0004u;       /* DXGI_ERROR_UNSUPPORTED */
    d11v_dev *d = d11v_obj_new(sizeof *d, K_D11_DEV, d11v_vt_ID3D11Device);
    d->fl = 0xb000;                                        /* 11_0: what this backend backs */
    for (uint32_t i = 0; levels && i < nlevels; i++) {
        if (levels[i] == 0xb000 || levels[i] == 0xb100 || levels[i] == 0xa100 || levels[i] == 0xa000) { d->fl = 0xa000; break; }
        if (levels[i] == 0x9300 || levels[i] == 0x9200 || levels[i] == 0x9100) { d->fl = 0x9300; break; }
    }
    /* the first level a program lists that this device can run is the one it gets, exactly as
     * Windows answers: 11_1 hardware is 11_0 here because nothing in this backend needs 11_1 */
    d->fl = 0xb000;
    d11v_ctxobj *c = d11v_obj_new(sizeof *c, K_D11_CTX, d11v_vt_ID3D11DeviceContext);
    c->dev = d; d->ctx = c;
    if (outdev) *outdev = d;
    if (outfl) *outfl = d->fl;
    if (outctx) *outctx = c;
    if (d9v_trace()) say("device: feature level %#x%s", d->fl, "");
    (void)flags;
    return 0;
}

int32_t d11v_create_device_swap(const void *adapter, uint32_t drvtype, const void *software, uint32_t flags,
                                const uint32_t *levels, uint32_t nlevels, uint32_t sdkver,
                                const void *sdesc, d11v_swap **outsc, d11v_dev **outdev,
                                uint32_t *outfl, d11v_ctxobj **outctx) {
    d11v_dev *d = 0; d11v_ctxobj *c = 0; uint32_t fl = 0;
    int32_t hr = d11v_create_device(adapter, drvtype, software, flags, levels, nlevels, sdkver, &d, &fl, &c);
    if (FAILED_D11(hr)) return hr;
    d11v_swap *s = swap_new(d, sdesc);
    if (!s) return E_INVALIDARG;
    d->sc = s;
    if (outsc) *outsc = s;
    if (outdev) *outdev = d;
    if (outfl) *outfl = fl;
    if (outctx) *outctx = c;
    return 0;
}

/* ---- Present ---- */
static int32_t swap_present(d11v_swap *s) {
    d11v_dev *d = s->dev;
    d11v_scope_close(d);
    frame_open(d);
    if (!d->open) return 0x887A0001u;                      /* DXGI_ERROR_INVALID_CALL */
    d11v_tex *t = s->bb;
    d9v_barrier(d->cmd, s->img, VK_IMAGE_ASPECT_COLOR_BIT, t->layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    t->layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    VkBufferImageCopy cp = {0};
    cp.imageSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    cp.imageExtent = (VkExtent3D){(uint32_t)s->w, (uint32_t)s->h, 1};
    vkCmdCopyImageToBuffer(d->cmd, s->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->rbuf, 1, &cp);
    d9v_barrier(d->cmd, s->img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    t->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    frame_submit(d);

    if (s->win) lp_frame_argb(s->win, s->rhost, s->w, s->h);
    else lp_frame_snap(s->rhost, s->w, s->h);
    if (d9v_trace()) say("present %dx%d frame %ld readback %08x", s->w, s->h, (long)s->frames + 1,
                         ((uint32_t *)s->rhost)[(size_t)s->w * (s->h / 2) + s->w / 2]);
    s->frames++;
    return 0;
}

/* ---- the context's clears ---- */
static void ctx_clear_rtv(d11v_ctxobj *c, d11v_view *v, const float *col) {
    if (!c || !v) return;
    d11v_dev *d = c->dev;
    /* A clear is a write to the whole image, so it does not need the render pass the draws need:
     * it is a transfer here, which also means a program may clear a view it never bound. */
    d11v_scope_close(d);
    frame_open(d);
    if (!d->open) return;
    d11v_tex *t = v->tex;
    d9v_barrier(d->cmd, t->img, VK_IMAGE_ASPECT_COLOR_BIT, t->layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    t->layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    VkClearColorValue cv = {{0, 0, 0, 0}};
    for (int i = 0; i < 4; i++) cv.float32[i] = col ? col[i] : 0.0f;
    VkImageSubresourceRange r = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(d->cmd, t->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cv, 1, &r);
    if (d9v_trace()) say("clear rtv %p to %g %g %g %g (%ux%u)", (void *)v, cv.float32[0], cv.float32[1],
                         cv.float32[2], cv.float32[3], t->w, t->h);
    (void)c;
}

static void ctx_clear_dsv(d11v_ctxobj *c, d11v_view *v, uint32_t flags, float depth, uint8_t stencil) {
    if (!c || !v) return;
    d11v_dev *d = c->dev;
    d11v_view *save = c->ds;
    if (c->ds != v) { d11v_scope_close(d); c->ds = v; }
    d11v_scope_open(d);
    if (!d->scope) { c->ds = save; return; }
    VkClearAttachment ca = {0};
    if (flags & 1) ca.aspectMask |= VK_IMAGE_ASPECT_DEPTH_BIT;
    if (flags & 2) ca.aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;
    ca.clearValue.depthStencil.depth = depth;
    ca.clearValue.depthStencil.stencil = stencil;
    VkClearRect r = {{{0, 0}, {d->scope_w, d->scope_h}}, 0, 1};
    vkCmdClearAttachments(d->cmd, 1, &ca, 1, &r);
    if (c->ds != save) { d11v_scope_close(d); c->ds = save; }
}

/* ---- dispatch ---- */
/* A single-precision argument arrives in the low thirty-two bits of an xmm register; the thunk
 * read that register as a double, so its bit pattern is a double's and the float is the bottom
 * half of it. */
static float fbits32(uint64_t v) {
    union { uint32_t u; float f; } c;
    c.u = (uint32_t)v;
    return c.f;
}

uint64_t d11v_call(void *s, uint32_t iface, uint32_t m, uint64_t *a, uint64_t *x) {
    (void)x;
    d9v_obj *o = (d9v_obj *)s;
    if (!o) return 0;
    if (m == 0) return (uint64_t)(uintptr_t)obj_qi(o, (const void *)(uintptr_t)a[1], (void **)(uintptr_t)a[2],
                                                 d11v_ifaces[iface].iface);
    if (m == 1) return obj_addref(o);
    if (m == 2) return obj_release(o);
    switch (iface) {
    case D11V_IF_ID3D11Device:
        switch (m) {
        case D11V_M_ID3D11Device_CreateTexture2D:
            return (uint64_t)(uintptr_t)dev_create_tex(o, (const void *)(uintptr_t)a[1],
                                                       (const void *)(uintptr_t)a[2], (void **)(uintptr_t)a[3]);
        case D11V_M_ID3D11Device_CreateRenderTargetView:
            return (uint64_t)(uintptr_t)view_new(o, K_D11_RTV, (void *)(uintptr_t)a[1],
                                                 (const void *)(uintptr_t)a[2], (void **)(uintptr_t)a[3]);
        case D11V_M_ID3D11Device_CreateDepthStencilView:
            return (uint64_t)(uintptr_t)view_new(o, K_D11_DSV, (void *)(uintptr_t)a[1],
                                                 (const void *)(uintptr_t)a[2], (void **)(uintptr_t)a[3]);
        case D11V_M_ID3D11Device_GetImmediateContext: {
            d11v_dev *d = (d11v_dev *)o;
            if (a[1]) { *(void **)(uintptr_t)a[1] = d->ctx; if (d->ctx) obj_addref(&d->ctx->hdr); }
            return 0;
        }
        case D11V_M_ID3D11Device_GetFeatureLevel:
            return ((d11v_dev *)o)->fl;
        case D11V_M_ID3D11Device_CreateVertexShader:
            return (uint64_t)(uintptr_t)d11v_shader_new((d11v_dev *)o, 0, (const void *)(uintptr_t)a[1],
                                                        (uint64_t)a[2], (void **)(uintptr_t)a[4]);
        case D11V_M_ID3D11Device_CreatePixelShader:
            return (uint64_t)(uintptr_t)d11v_shader_new((d11v_dev *)o, 1, (const void *)(uintptr_t)a[1],
                                                        (uint64_t)a[2], (void **)(uintptr_t)a[4]);
        case D11V_M_ID3D11Device_CreateInputLayout:
            return (uint64_t)(uintptr_t)d11v_il_new((d11v_dev *)o, (const void *)(uintptr_t)a[1], (uint32_t)a[2],
                                                    (const void *)(uintptr_t)a[3], (uint64_t)a[4],
                                                    (void **)(uintptr_t)a[5]);
        case D11V_M_ID3D11Device_CreateBuffer:
            return (uint64_t)(uintptr_t)d11v_buf_new((d11v_dev *)o, (const void *)(uintptr_t)a[1],
                                                     (const void *)(uintptr_t)a[2], (void **)(uintptr_t)a[3]);
        case D11V_M_ID3D11Device_CreateRasterizerState:
            return d11v_state_new((d11v_dev *)o, K_D11_RS, (const void *)(uintptr_t)a[1],
                                  (void **)(uintptr_t)a[2]);
        case D11V_M_ID3D11Device_CreateBlendState:
            return d11v_state_new((d11v_dev *)o, K_D11_BS, (const void *)(uintptr_t)a[1],
                                  (void **)(uintptr_t)a[2]);
        case D11V_M_ID3D11Device_CreateDepthStencilState:
            return d11v_state_new((d11v_dev *)o, K_D11_DSS, (const void *)(uintptr_t)a[1],
                                  (void **)(uintptr_t)a[2]);
        case D11V_M_ID3D11Device_CreateShaderResourceView:
            return (uint64_t)(uintptr_t)d11v_srv_new((d11v_dev *)o, (void *)(uintptr_t)a[1],
                                                     (const void *)(uintptr_t)a[2], (void **)(uintptr_t)a[3]);
        case D11V_M_ID3D11Device_CreateSamplerState:
            return (uint64_t)(uintptr_t)d11v_samp_new((d11v_dev *)o, (const void *)(uintptr_t)a[1],
                                                      (void **)(uintptr_t)a[2]);
        default: break;
        }
        break;
    case D11V_IF_ID3D11DeviceContext: {
        d11v_ctxobj *c = (d11v_ctxobj *)o;
        switch (m) {
        case D11V_M_ID3D11DeviceContext_ClearRenderTargetView:
            ctx_clear_rtv(c, (d11v_view *)(uintptr_t)a[1], (const float *)(uintptr_t)a[2]);
            return 0;
        case D11V_M_ID3D11DeviceContext_ClearDepthStencilView:
            /* the depth is a float, so it is in xmm0 and not in the integer registers at all;
             * a[3] is the stencil, which is why reading it here cleared to whatever the program
             * passed for stencil */
            ctx_clear_dsv(c, (d11v_view *)(uintptr_t)a[1], (uint32_t)a[2],
                          x ? fbits32(x[0]) : 1.0f, (uint8_t)a[3]);
            return 0;
        case D11V_M_ID3D11DeviceContext_OMSetRenderTargets: {
            uint32_t n = (uint32_t)a[1];
            void *const *rv = (void *const *)(uintptr_t)a[2];
            d11v_scope_close(c->dev);
            if (n > 8) { say("OMSetRenderTargets: %u views", n); n = 8; }
            for (uint32_t i = 0; i < n; i++) c->rt[i] = (d11v_view *)rv[i];
            for (uint32_t i = n; i < c->nrt && i < 8; i++) c->rt[i] = 0;
            c->nrt = n;
            c->ds = (d11v_view *)(uintptr_t)a[3];
            if (d9v_trace()) say("OMSetRenderTargets: %u target(s), depth %p, at %ux%u", n, (void *)c->ds,
                                 n ? c->rt[0]->tex->w : 0, n ? c->rt[0]->tex->h : 0);
            return 0;
        }
        case D11V_M_ID3D11DeviceContext_OMGetRenderTargets: {
            uint32_t n = (uint32_t)a[1];
            void **out = (void **)(uintptr_t)a[2];
            for (uint32_t i = 0; out && i < n; i++) out[i] = i < c->nrt ? (void *)c->rt[i] : 0;
            if (a[3]) *(void **)(uintptr_t)a[3] = c->ds;
            return 0;
        }
        case D11V_M_ID3D11DeviceContext_Flush:
            return 0;                       /* a frame is submitted at Present; nothing is deferred */
        case D11V_M_ID3D11DeviceContext_GetType:
            return 0;                       /* D3D11_DEVICE_CONTEXT_IMMEDIATE */
        case D11V_M_ID3D11DeviceContext_VSSetShader:
            /* a class linkage instance is not backed: h2's shaders declare none */
            c->vs = (d11v_shader *)(uintptr_t)a[1];
            return 0;
        case D11V_M_ID3D11DeviceContext_PSSetShader:
            c->ps = (d11v_shader *)(uintptr_t)a[1];
            return 0;
        case D11V_M_ID3D11DeviceContext_IASetInputLayout:
            c->il = (d11v_il *)(uintptr_t)a[1];
            return 0;
        case D11V_M_ID3D11DeviceContext_IASetVertexBuffers: {
            uint32_t start = (uint32_t)a[1], n = (uint32_t)a[2];
            void *const *bufs = (void *const *)(uintptr_t)a[3];
            const uint32_t *strides = (const uint32_t *)(uintptr_t)a[4];
            const uint32_t *offsets = (const uint32_t *)(uintptr_t)a[5];
            if (start + n > 16) { say("IASetVertexBuffers: %u from slot %u", n, start); return 0; }
            for (uint32_t i = 0; i < n; i++) {
                c->vb[start + i] = (d11v_buf *)bufs[i];
                c->vb_stride[start + i] = strides ? strides[i] : 0;
                c->vb_off[start + i] = offsets ? offsets[i] : 0;
            }
            if (start + n > c->nvb) c->nvb = start + n;
            if (d9v_trace()) say("IASetVertexBuffers: %u from slot %u, stride %u", n, start,
                                 strides ? strides[0] : 0);
            return 0;
        }
        case D11V_M_ID3D11DeviceContext_VSSetConstantBuffers:
        case D11V_M_ID3D11DeviceContext_PSSetConstantBuffers: {
            int ps = (int)(m == D11V_M_ID3D11DeviceContext_PSSetConstantBuffers);
            uint32_t start = (uint32_t)a[1], n = (uint32_t)a[2];
            void *const *b = (void *const *)(uintptr_t)a[3];
            d11v_buf **arr = ps ? c->pcb : c->vcb;
            if (start >= 4) { say("%sSetConstantBuffers: slot %u, and this backend binds four", ps ? "PS" : "VS", start); return 0; }
            if (start + n > 4) { say("%sSetConstantBuffers: %u from slot %u, clamped to four slots", ps ? "PS" : "VS", n, start); n = 4 - start; }
            for (uint32_t i = 0; i < n; i++) arr[start + i] = b ? (d11v_buf *)b[i] : 0;
            if (d9v_trace()) say("%sSetConstantBuffers: %u from slot %u", ps ? "PS" : "VS", n, start);
            return 0;
        }
        case D11V_M_ID3D11DeviceContext_VSSetShaderResources:
        case D11V_M_ID3D11DeviceContext_PSSetShaderResources: {
            int ps = (int)(m == D11V_M_ID3D11DeviceContext_PSSetShaderResources);
            uint32_t start = (uint32_t)a[1], n = (uint32_t)a[2];
            void *const *rv = (void *const *)(uintptr_t)a[3];
            if (!ps) { say("VSSetShaderResources: textures in a vertex shader are not backed"); return 0; }
            if (start >= 8) { say("PSSetShaderResources: slot %u, and this backend binds eight", start); return 0; }
            if (start + n > 8) { say("PSSetShaderResources: %u from slot %u, clamped to eight", n, start); n = 8 - start; }
            for (uint32_t i = 0; i < n; i++) c->srv[start + i] = rv ? (d11v_srv *)rv[i] : 0;
            if (d9v_trace()) say("PSSetShaderResources: %u from slot %u", n, start);
            return 0;
        }
        case D11V_M_ID3D11DeviceContext_VSSetSamplers:
        case D11V_M_ID3D11DeviceContext_PSSetSamplers: {
            int ps = (int)(m == D11V_M_ID3D11DeviceContext_PSSetSamplers);
            uint32_t start = (uint32_t)a[1], n = (uint32_t)a[2];
            void *const *sp = (void *const *)(uintptr_t)a[3];
            if (!ps) { say("VSSetSamplers: samplers in a vertex shader are not backed"); return 0; }
            if (start >= 8) { say("PSSetSamplers: slot %u, and this backend binds eight", start); return 0; }
            if (start + n > 8) { say("PSSetSamplers: %u from slot %u, clamped to eight", n, start); n = 8 - start; }
            for (uint32_t i = 0; i < n; i++) c->samp[start + i] = sp ? (d11v_samp *)sp[i] : 0;
            if (d9v_trace()) say("PSSetSamplers: %u from slot %u", n, start);
            return 0;
        }
        case D11V_M_ID3D11DeviceContext_UpdateSubresource: {
            d9v_obj *dst = (d9v_obj *)(uintptr_t)a[1];
            uint32_t sub = (uint32_t)a[2];
            const void *box = (const void *)(uintptr_t)a[3];
            const void *src = (const void *)(uintptr_t)a[4];
            if (!dst || !src) return 0;
            if (dst->kind == K_D11_TEX) {
                d11v_tex *t = (d11v_tex *)dst;
                return d11v_tex_update(c, t, sub, box, src, (uint32_t)a[6]);
            }
            if (dst->kind != K_D11_BUF) {
                say("UpdateSubresource: only a buffer is backed, not this resource kind %u", dst->kind);
                return 0;
            }
            d11v_buf *b = (d11v_buf *)dst;
            if (sub) { say("UpdateSubresource: buffer subresource %u", sub); return 0; }
            if (box) {
                /* D3D11_BOX is six UINTs: left, top, front, right, bottom, back.  For a buffer only
                 * left and right mean anything, and they are a byte range. */
                uint32_t l = rd32(box, 0), r = rd32(box, 12);
                if (l > b->bytes || r > b->bytes || r < l) { say("UpdateSubresource: bytes %u..%u of %u", l, r, b->bytes); return 0; }
                memcpy(b->data + l, src, r - l);
            } else {
                memcpy(b->data, src, b->bytes);
            }
            if (d9v_trace()) say("UpdateSubresource: %u bytes into a %u-byte buffer", box ? rd32(box, 12) - rd32(box, 0) : b->bytes, b->bytes);
            return 0;
        }
        case D11V_M_ID3D11DeviceContext_IASetPrimitiveTopology:
            c->topo = (uint32_t)a[1];
            return 0;
        case D11V_M_ID3D11DeviceContext_RSSetViewports: {
            uint32_t n = (uint32_t)a[1];
            const float *pv = (const float *)(uintptr_t)a[2];
            if (n > 16) { say("RSSetViewports: %u", n); n = 16; }
            for (uint32_t i = 0; i < n; i++) {
                const float *v = pv + i * 6;          /* D3D11_VIEWPORT: x, y, w, h, minz, maxz */
                c->vp[i].x = v[0]; c->vp[i].y = v[1];
                c->vp[i].width = v[2]; c->vp[i].height = v[3];
                c->vp[i].minDepth = v[4]; c->vp[i].maxDepth = v[5];
            }
            c->nvp = n;
            if (d9v_trace() && n) say("RSSetViewports: %g %g %g %g, depth %g..%g", pv[0], pv[1], pv[2], pv[3],
                                      pv[4], pv[5]);
            return 0;
        }
        case D11V_M_ID3D11DeviceContext_Draw:
            return d11v_draw(c, (uint32_t)a[1], (uint32_t)a[2]);
        case D11V_M_ID3D11DeviceContext_DrawIndexed:
            return d11v_draw_indexed(c, (uint32_t)a[1], (uint32_t)a[2], (int32_t)a[3]);
        case D11V_M_ID3D11DeviceContext_IASetIndexBuffer: {
            d11v_buf *ib = (d11v_buf *)(uintptr_t)a[1];
            if (ib && ib->hdr.kind != K_D11_BUF) { say("IASetIndexBuffer: not a buffer"); return E_INVALIDARG; }
            c->ib = ib; c->ib_fmt = (uint32_t)a[2]; c->ib_off = (uint32_t)a[3];
            if (d9v_trace()) say("IASetIndexBuffer: %s, format %u, offset %u", ib ? "a buffer" : "none",
                                 c->ib_fmt, c->ib_off);
            return 0;
        }
        case D11V_M_ID3D11DeviceContext_RSSetState:
            c->rs = (d11v_state *)(uintptr_t)a[1];
            if (d9v_trace()) say("RSSetState: %s", c->rs ? "a rasterizer state" : "none");
            return 0;
        case D11V_M_ID3D11DeviceContext_RSSetScissorRects: {
            uint32_t n = (uint32_t)a[1];
            const int32_t *pr = (const int32_t *)(uintptr_t)a[2];
            if (n > 16) n = 16;
            for (uint32_t i = 0; i < n && pr; i++)
                for (int k = 0; k < 4; k++) c->scissor[i][k] = pr[i * 4 + k];
            c->nscissor = pr ? n : 0;
            if (d9v_trace() && n && pr) say("RSSetScissorRects: %d,%d %dx%d", pr[0], pr[1], pr[2], pr[3]);
            return 0;
        }
        case D11V_M_ID3D11DeviceContext_OMSetBlendState:
            /* BlendFactor and SampleMask are not pipeline state here: the factors the state object
             * carries are, and the example's state uses constants only. */
            c->bs = (d11v_state *)(uintptr_t)a[1];
            if (d9v_trace()) say("OMSetBlendState: %s", c->bs ? "a blend state" : "none");
            return 0;
        case D11V_M_ID3D11DeviceContext_OMSetDepthStencilState:
            c->dss = (d11v_state *)(uintptr_t)a[1];
            return 0;
        case D11V_M_ID3D11DeviceContext_Map: {
            d11v_buf *b = (d11v_buf *)(uintptr_t)a[1];
            void *p = (void *)(uintptr_t)a[5];
            if (!b || b->hdr.kind != K_D11_BUF) return E_INVALIDARG;
            if (a[2] != 0) { say("Map: subresource %u of a buffer", (uint32_t)a[2]); return E_INVALIDARG; }
            if (!p) return E_POINTER_;
            void *q = 0;
            d11v_buf_map(b, &q);
            memset(p, 0, 16);                         /* D3D11_MAPPED_SUBRESOURCE, 16 bytes */
            wr64(p, 0, (uint64_t)(uintptr_t)q);
            wr32(p, 8, b->bytes); wr32(p, 12, b->bytes);
            return 0;
        }
        case D11V_M_ID3D11DeviceContext_Unmap: {
            d11v_buf *b = (d11v_buf *)(uintptr_t)a[1];
            if (b && b->hdr.kind == K_D11_BUF) d11v_buf_unmap(b);
            return 0;
        }
        default: break;
        }
        break;
    }
    case D11V_IF_ID3D11Texture2D: {
        d11v_tex *t = (d11v_tex *)o;
        switch (m) {
        case D11V_M_ID3D11Texture2D_GetType: return 3;   /* D3D11_RESOURCE_DIMENSION_TEXTURE2D */
        case D11V_M_ID3D11Texture2D_GetDesc: {
            void *p = (void *)(uintptr_t)a[1];
            if (!p) return E_POINTER_;
            memset(p, 0, 44);
            wr32(p, T2D_W, t->w); wr32(p, T2D_H, t->h); wr32(p, T2D_MIPS, 1);
            wr32(p, T2D_ARRAY, 1); wr32(p, T2D_FMT, t->fmt); wr32(p, T2D_SAMPLES, 1);
            wr32(p, T2D_USAGE, t->usage); wr32(p, T2D_BIND, t->bind);
            wr32(p, T2D_CPU, t->cpu); wr32(p, T2D_MISC, t->misc);
            return 0;
        }
        default: break;
        }
        break;
    }
    case D11V_IF_ID3D11RenderTargetView:
    case D11V_IF_ID3D11DepthStencilView: {
        d11v_view *v = (d11v_view *)o;
        if (m == D11V_M_ID3D11RenderTargetView_GetResource || m == D11V_M_ID3D11DepthStencilView_GetResource) {
            if (a[1]) { *(void **)(uintptr_t)a[1] = v->tex; obj_addref(&v->tex->hdr); }
            return 0;
        }
        if (m == D11V_M_ID3D11RenderTargetView_GetDesc || m == D11V_M_ID3D11DepthStencilView_GetDesc) {
            void *p = (void *)(uintptr_t)a[1];
            if (!p) return E_POINTER_;
            memset(p, 0, 24);
            wr32(p, 0, v->fmt); wr32(p, 4, v->dim);
            return 0;
        }
        break;
    }
    case D11V_IF_ID3D11ShaderResourceView: {
        d11v_srv *v = (d11v_srv *)o;
        switch (m) {
        case D11V_M_ID3D11ShaderResourceView_GetResource:
            if (a[1]) { *(void **)(uintptr_t)a[1] = v->tex; obj_addref(&v->tex->hdr); }
            return 0;
        case D11V_M_ID3D11ShaderResourceView_GetDesc: {
            void *p = (void *)(uintptr_t)a[1];
            if (!p) return E_POINTER_;
            memset(p, 0, 20);                       /* D3D11_SHADER_RESOURCE_VIEW_DESC is 20 bytes */
            wr32(p, 0, v->fmt); wr32(p, 4, v->dim);
            return 0;
        }
        default: break;
        }
        break;
    }
    case D11V_IF_ID3D11SamplerState: {
        d11v_samp *s = (d11v_samp *)o;
        if (m == D11V_M_ID3D11SamplerState_GetDesc) {
            void *p = (void *)(uintptr_t)a[1];
            if (!p) return E_POINTER_;
            memset(p, 0, 52);                       /* D3D11_SAMPLER_DESC is 52 bytes */
            wr32(p, SM_FILTER, s->filter);
            wr32(p, SM_U, s->u); wr32(p, SM_V, s->v); wr32(p, SM_W, s->w);
            memcpy((char *)p + SM_BIAS, &s->lodbias, 4);
            wr32(p, SM_ANISO, s->maxaniso); wr32(p, SM_CMP, s->cmp);
            memcpy((char *)p + SM_BORDER, s->border, 16);
            memcpy((char *)p + SM_MINLOD, &s->minlod, 4);
            memcpy((char *)p + SM_MAXLOD, &s->maxlod, 4);
            return 0;
        }
        break;
    }
    case D11V_IF_IDXGIDevice: {
        d11v_dxgi *g = (d11v_dxgi *)o;
        switch (m) {
        case D11V_M_IDXGIDevice_GetParent:
            return (uint64_t)(uintptr_t)dxgi_parent(g, (const void *)(uintptr_t)a[1], (void **)(uintptr_t)a[2],
                                                    "IDXGIDevice");
        case D11V_M_IDXGIDevice_GetAdapter: {
            d11v_dxgi *ad = dxgi_child(g->dev, 1);
            if (a[1]) { *(void **)(uintptr_t)a[1] = ad; obj_addref(&ad->hdr); }
            if (d9v_trace()) say("IDXGIDevice.GetAdapter -> %p", (void *)ad);
            return 0;
        }
        default: break;
        }
        break;
    }
    case D11V_IF_IDXGIAdapter: {
        d11v_dxgi *g = (d11v_dxgi *)o;
        switch (m) {
        case D11V_M_IDXGIAdapter_GetParent:
            return (uint64_t)(uintptr_t)dxgi_parent(g, (const void *)(uintptr_t)a[1], (void **)(uintptr_t)a[2],
                                                    "IDXGIAdapter");
        case D11V_M_IDXGIAdapter_GetDesc: {
            void *p = (void *)(uintptr_t)a[1];
            if (!p) return E_POINTER_;
            memset(p, 0, 304);                             /* DXGI_ADAPTER_DESC */
            wr32(p, 256, 0x10de); wr32(p, 260, 0x2482);    /* a name a program can print, nothing more */
            wr64(p, 272, 6442450944ull);
            wr64(p, 288, 8589934592ull);
            return 0;
        }
        default: break;
        }
        break;
    }
    case D11V_IF_IDXGIFactory: {
        d11v_dxgi *g = (d11v_dxgi *)o;
        switch (m) {
        case D11V_M_IDXGIFactory_GetParent:
            return (uint64_t)(uintptr_t)dxgi_parent(g, (const void *)(uintptr_t)a[1], (void **)(uintptr_t)a[2],
                                                    "IDXGIFactory");
        default: break;
        }
        break;
    }
    case D11V_IF_IDXGISwapChain: {
        d11v_swap *s = (d11v_swap *)o;
        switch (m) {
        case D11V_M_IDXGISwapChain_Present: return (uint64_t)(uintptr_t)swap_present(s);
        case D11V_M_IDXGISwapChain_GetBuffer: {
            uint32_t buf = (uint32_t)a[1];
            if (buf != 0) { say("GetBuffer(%u): only buffer 0 exists", buf); return E_INVALIDARG; }
            void **out = (void **)(uintptr_t)a[3];
            if (!out) return E_POINTER_;
            int32_t hr = obj_qi(&s->bb->hdr, (const void *)(uintptr_t)a[2], out, "GetBuffer");
            return (uint64_t)(uintptr_t)hr;
        }
        case D11V_M_IDXGISwapChain_GetDesc: {
            void *p = (void *)(uintptr_t)a[1];
            if (!p) return E_POINTER_;
            memset(p, 0, 72);
            wr32(p, SW_DESC_W, (uint32_t)s->w); wr32(p, SW_DESC_H, (uint32_t)s->h);
            wr32(p, SW_DESC_FMT, s->fmt); wr32(p, SW_DESC_SAMPLES, 1);
            wr32(p, SW_DESC_USAGE, 0x20); wr32(p, SW_DESC_COUNT, 1);
            wr64(p, SW_DESC_HWND, (uint64_t)(uintptr_t)s->win);
            wr32(p, SW_DESC_WINDOWED, 1);
            return 0;
        }
        default: break;
        }
        break;
    }
    default: break;
    }
    if (d9v_trace()) say("%s.%s not implemented", d11v_ifaces[iface].iface, d11v_ifaces[iface].m[m]);
    return (uint64_t)(uintptr_t)E_NOTIMPL;
}
