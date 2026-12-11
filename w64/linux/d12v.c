/* Direct3D 12 on Vulkan: device, command queue, command lists, descriptor heaps, swap chain.
 *
 * Rung i1 (docs/PHASE5.md) needs exactly this much: D3D12CreateDevice, an IDXGIFactory swap chain
 * whose buffers are VkImages, a render target descriptor heap, a command allocator and list, a
 * clear, and Present. Rung i2 adds root signatures and pipeline state (d12v_pipe.c). Everything a
 * program can name and this file does not answer is traced once, by interface and method, and
 * returns E_NOTIMPL: a fixture that reaches too far says so instead of failing on a shifted slot.
 *
 * Two shapes differ from Direct3D 11 and are the point of this rung:
 *   - a command list is recorded, closed, executed on a queue, and the queue is waited on before
 *     Present; the frame still reaches phase 4 as pixels because Present reads the back buffer back
 *     (that readback is how Present works here, not a test hook)
 *   - a resource's image layout is tracked per resource, and a D3D12 barrier moves it. The
 *     StateBefore a program names is not trusted to describe the image: a clear leaves the image in
 *     TRANSFER_DST, which no D3D12 state names, so every transition starts from the tracked layout.
 */
#include "linux/d12v_int.h"
#include <stdarg.h>
#include "d12v_vtbl.inc"

/* a KERNEL32 export the window layer answers natively: the swap chain's waitable object is a real
 * event, made by the same code a program's own CreateEventW lands in. */
void *w64_native_fn(const char *, const char *);

#define DXGI_ERROR_INVALID_CALL 0x887A0001u
#define DXGI_ERROR_UNSUPPORTED 0x887A0004u
#define E_OUTOFMEMORY_ 0x8007000Eu

/* The DXGI format map lives in d11v_api.c: a D3D12 texture must mean the same Vulkan format a
 * D3D11 one does, so there is one table, not two that could disagree. */
VkFormat d11v_vkfmt(uint32_t f);

void d12v_say(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    fputs("d3d12: ", stderr); vfprintf(stderr, fmt, ap); fputc('\n', stderr);
    va_end(ap);
}
static uint32_t rd32(const void *p, size_t off) { uint32_t v; memcpy(&v, (const char *)p + off, 4); return v; }
static uint64_t rd64(const void *p, size_t off) { uint64_t v; memcpy(&v, (const char *)p + off, 8); return v; }
static void wr64(void *p, size_t off, uint64_t v) { memcpy((char *)p + off, &v, 8); }

/* ---- objects ---- */
/* The objects themselves are in d12v_int.h: d12v_pipe.c answers the same ones. */

static void *obj_new(uint32_t kind, uint32_t iface, void *const *vt, size_t n) {
    d12_obj *o = calloc(1, n);
    if (!o) return 0;
    o->hdr.vtbl = (void **)vt; o->hdr.ref = 1; o->hdr.kind = kind; o->iface = iface;
    return o;
}
static uint32_t obj_addref(d9v_obj *o) { return ++o->ref; }

static void res_free(d12_res *r);
static void obj_destroy(d9v_obj *o) {
    if (d9v_trace() && o->kind == D12_RES) {
        d12_res *r = (d12_res *)o;
        d12v_say("destroy res %p ref %u buf %p bsize %llu va %llx host %p",
                 (void *)r, o->ref, (void *)r->buf, (unsigned long long)r->bsize,
                 (unsigned long long)r->va, r->host);
    }
    switch (o->kind) {
    case D12_RES:
        /* res_free frees the object itself: the swap chain's buffers go through it directly.
         * Falling through to free(o) below freed the same chunk twice. */
        res_free((d12_res *)o);
        return;
    case D12_DHEAP: {
        d12_heap *h = (d12_heap *)o;
        free(h->slots);
        break;
    }
    case D12_LIST: {
        d12_list *l = (d12_list *)o;
        if (l->cmd) vkFreeCommandBuffers(g_vk.dev, g_vk.pool, 1, &l->cmd);
        break;
    }
    case D12_SWAP: {
        d12_swap *s = (d12_swap *)o;
        for (uint32_t i = 0; i < s->n; i++) if (s->bb[i]) { s->bb[i]->o.hdr.ref = 1; res_free(s->bb[i]); }
        if (s->rbuf) { vkDestroyBuffer(g_vk.dev, s->rbuf, 0); vkFreeMemory(g_vk.dev, s->rmem, 0); }
        break;
    }
    case D12_RS: d12v_rs_free((d12_rs *)o); break;
    case D12_PSO: d12v_pso_free((d12_pso *)o); break;
    default: break;
    }
    free(o);
}
static uint32_t obj_release(d9v_obj *o) {
    if (!o) return 0;
    if (--o->ref) return o->ref;
    obj_destroy(o);
    return 0;
}

/* Does this object answer to that interface name? A QI is answered with the object's own vtable,
 * which is the most derived one it has, so every base interface it inherits from must be listed. */
static int accepts(d9v_obj *o, const char *want) {
    const char *mine = d12v_ifaces[((d12_obj *)o)->iface].iface;
    if (!strcmp(mine, want)) return 1;
    if (!strncmp(want, "ID3D12Object", 12) || !strncmp(want, "ID3D12DeviceChild", 17) ||
        !strncmp(want, "ID3D12Pageable", 14))
        return 1;
    if (o->kind == D12_SWAP)
        return !strncmp(want, "IDXGISwapChain", 14) || !strncmp(want, "IDXGIObject", 11) ||
               !strncmp(want, "IDXGIDeviceSubObject", 20);
    if (o->kind == D12_FACTORY)
        return !strncmp(want, "IDXGIFactory", 12) || !strncmp(want, "IDXGIObject", 11);
    return 0;
}

/* The interface table is generated, so the numbers live in d12v_vtbl.inc and only d12v.c includes
 * it; d12v_pipe.c asks for the vtable and the IID by the interface's own name. */
static uint32_t iface_at(const char *name) {
    for (uint32_t i = 0; i < D12V_IF_COUNT; i++)
        if (!strcmp(d12v_ifaces[i].iface, name)) return i;
    return D12V_IF_COUNT;
}

void *const *d12v_vtbl_of(const char *name) {
    uint32_t i = iface_at(name);
    return i < D12V_IF_COUNT ? d12v_ifaces[i].vt : 0;
}

uint32_t d12v_iface_number(const char *name) { return iface_at(name); }

const void *d12v_iid_of(const char *name) {
    uint32_t i = iface_at(name);
    return i < D12V_IF_COUNT ? d12v_iids[i].g : 0;
}

static uint64_t obj_qi(d9v_obj *o, const void *iid, void **out, uint32_t self) {
    (void)self;
    if (!out) return E_NOINTERFACE;
    *out = 0;
    if (!iid) return E_NOINTERFACE;
    for (int i = 0; i < D12V_IF_COUNT; i++) {
        if (memcmp(d12v_iids[i].g, iid, 16)) continue;
        if (accepts(o, d12v_iids[i].name)) { *out = o; obj_addref(o); return 0; }
    }
    return E_NOINTERFACE;
}

/* ---- memory ---- */
static uint32_t mem_type(uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(g_vk.phys, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return 0;
}

static VkFormat vkfmt_of(uint32_t f) { return d11v_vkfmt(f); }

/* A resource is on the device's list from the moment it exists until it is freed: a vertex-buffer
 * view names its buffer by GPU address, and the draw path has nothing else to go on. */
void d12v_res_link(d12_dev *d, d12_res *r) {
    r->rnext = d->resv; d->resv = r;
}

d12_res *d12v_res_by_va(d12_dev *d, uint64_t va) {
    for (d12_res *r = d->resv; r; r = r->rnext)
        if (r->is_buf && va >= r->va && va < r->va + r->bsize) return r;
    return 0;
}

static void res_unlink(d12_dev *d, d12_res *r) {
    for (d12_res **p = &d->resv; *p; p = &(*p)->rnext)
        if (*p == r) { *p = r->rnext; return; }
}

static d12_res *res_buffer(d12_dev *d, VkDeviceSize n, VkBufferUsageFlags use, int host) {
    d12_res *r = obj_new(D12_RES, D12V_IF_ID3D12Resource, d12v_vt_ID3D12Resource, sizeof *r);
    if (!r) return 0;
    r->dev = d; r->is_buf = 1; r->bsize = n;
    r->buf = d9v_buffer(n, use, &r->bmem);
    if (!r->buf) { free(r); return 0; }
    if (host) {
        void *m = 0;
        if (vkMapMemory(g_vk.dev, r->bmem, 0, VK_WHOLE_SIZE, 0, &m) != VK_SUCCESS) {
            vkDestroyBuffer(g_vk.dev, r->buf, 0); vkFreeMemory(g_vk.dev, r->bmem, 0);
            free(r); return 0;
        }
        r->host = m;
    }
    r->va = d->next_va; d->next_va += (n + 0xffff) & ~0xffffull;
    d12v_res_link(d, r);
    return r;
}

static VkImageAspectFlags aspect_of(const d12_res *r);

/* vf overrides the Vulkan format the DXGI format would map to; a swap chain buffer needs it, because
 * the pixels Present reads back are the window's AARRGGBB dwords (B8G8R8A8 in memory) whatever
 * 32-bit DXGI format the program named. Zero means "the format the program asked for". */
static d12_res *res_image(d12_dev *d, uint32_t w, uint32_t h, uint32_t fmt, VkFormat vf, VkImageUsageFlags use) {
    d12_res *r = obj_new(D12_RES, D12V_IF_ID3D12Resource, d12v_vt_ID3D12Resource, sizeof *r);
    if (!r) return 0;
    r->dev = d; r->w = w; r->h = h; r->fmt = fmt; r->vfmt = vf ? vf : vkfmt_of(fmt);
    r->img = d9v_image(w, h, r->vfmt, use, &r->imem);
    if (!r->img) { free(r); return 0; }
    /* the view's aspect is the format's: a depth attachment sampled or cleared as a colour one is
     * not a thing Vulkan allows, and d9v_view is the one place that decides it */
    r->view = d9v_view(r->img, r->vfmt);
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = r->img; b.subresourceRange = (VkImageSubresourceRange){aspect_of(r), 0, 1, 0, 1};
    b.dstAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    VkCommandBuffer cb; d9v_one_shot(&cb);
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
                         0, 0, 0, 0, 1, &b);
    d9v_submit(cb);
    r->layout = VK_IMAGE_LAYOUT_GENERAL;
    d12v_res_link(d, r);
    return r;
}

static void res_free(d12_res *r) {
    res_unlink(r->dev, r);
    if (r->host) vkUnmapMemory(g_vk.dev, r->bmem);
    if (r->buf) { vkDestroyBuffer(g_vk.dev, r->buf, 0); vkFreeMemory(g_vk.dev, r->bmem, 0); }
    if (r->img) {
        if (r->view) vkDestroyImageView(g_vk.dev, r->view, 0);
        vkDestroyImage(g_vk.dev, r->img, 0); vkFreeMemory(g_vk.dev, r->imem, 0);
    }
    free(r);
}

/* Which layout a D3D12 state means. PRESENT and COMMON both leave the image addressable in
 * GENERAL: the runtime never presents through a surface, it reads the pixels back and lets the
 * window layer own the presentation. */
static VkImageLayout layout_of(uint32_t st) {
    if (st & 4) return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;          /* RENDER_TARGET */
    if (st & (0x10 | 0x20)) return VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    if (st & 0xC0) return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;       /* (non-)PIXEL_SHADER_RESOURCE */
    if (st & 0x400) return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;          /* COPY_DEST */
    if (st & 0x800) return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;          /* COPY_SOURCE */
    return VK_IMAGE_LAYOUT_GENERAL;
}

/* A depth format's aspect is DEPTH, not COLOR, and every barrier and clear of the image has to
 * agree with the view d9v_view made for it. */
static VkImageAspectFlags aspect_of(const d12_res *r) {
    return (r->vfmt == VK_FORMAT_D32_SFLOAT || r->vfmt == VK_FORMAT_D24_UNORM_S8_UINT ||
            r->vfmt == VK_FORMAT_D16_UNORM) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
}

void d12v_image_to(VkCommandBuffer cmd, d12_res *r, VkImageLayout to) {
    if (!r || r->layout == to) return;
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout = r->layout; b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = r->img;
    b.subresourceRange = (VkImageSubresourceRange){aspect_of(r), 0, 1, 0, 1};
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         0, 0, 0, 0, 0, 1, &b);
    r->layout = to;
}

/* ---- descriptor heaps ---- */
/* A descriptor handle is the address of a slot in memory this backend owns, exactly as it is a
 * pointer into a heap the driver owns on Windows. A program adds increments to it and the device
 * writes where it points, so the increment is the slot size and nothing else has to be true. */
d12_slot *d12v_slot_of(d12_dev *d, uint64_t ptr) {
    for (int i = 0; i < d->nheap; i++) {
        d12_heap *h = d->heaps[i];
        uint64_t base = (uint64_t)(uintptr_t)h->slots;
        if (ptr >= base && ptr < base + (uint64_t)h->n * h->inc) {
            uint64_t off = ptr - base;
            if (off % h->inc == 0) return (d12_slot *)(uintptr_t)ptr;
        }
    }
    return 0;
}

/* A GPU handle is the value a program adds increments to; it is not an address here, so the heap
 * that owns a range decides which slot it names.  Each heap's range is disjoint by construction
 * (next_gpu), because two heaps of different lengths used to be able to overlap. */
d12_slot *d12v_slot_of_gpu(d12_dev *d, uint64_t gpu) {
    for (int i = 0; i < d->nheap; i++) {
        d12_heap *h = d->heaps[i];
        if (gpu >= h->gpu && gpu < h->gpu + (uint64_t)h->n * h->inc) {
            uint64_t k = (gpu - h->gpu) / h->inc;
            return k < h->n ? &h->slots[k] : 0;
        }
    }
    return 0;
}

/* ---- device ---- */
static d12_swap *swap_ref(d12_dev *d) { return d->sw; }

static void queue_run(d12_queue *q, uint32_t n, void *const *lists) {
    for (uint32_t i = 0; i < n; i++) {
        d12_list *l = (d12_list *)lists[i];
        if (!l || !l->cmd) continue;
        if (l->recording) { d12v_say("ExecuteCommandLists: list %p was never closed", (void *)l); continue; }
        VkCommandBuffer cb = l->cmd;
        VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1; si.pCommandBuffers = &cb;
        VkResult vr = vkQueueSubmit(g_vk.q, 1, &si, 0);
        if (vr != VK_SUCCESS) d12v_say("vkQueueSubmit failed (%d)", (int)vr);
        vkQueueWaitIdle(g_vk.q);      /* correct before fast: Present reads the result back */
    }
    (void)q;
}

static int32_t swap_present(d12_swap *s) {
    if (!s->n) return DXGI_ERROR_INVALID_CALL;
    d12_res *r = s->bb[s->cur];
    VkCommandBuffer cb; d9v_one_shot(&cb);
    d12v_image_to(cb, r, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy cp = {0};
    cp.imageSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    cp.imageExtent = (VkExtent3D){(uint32_t)s->w, (uint32_t)s->h, 1};
    vkCmdCopyImageToBuffer(cb, r->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->rbuf, 1, &cp);
    d9v_submit(cb);
    if (s->win) lp_frame_argb(s->win, s->rhost, s->w, s->h);
    else lp_frame_snap(s->rhost, s->w, s->h);
    if (d9v_trace()) d12v_say("present %dx%d buffer %u frame %ld readback %08x", s->w, s->h, s->cur,
                         (long)s->frames + 1,
                         ((uint32_t *)s->rhost)[(size_t)s->w * (s->h / 2) + s->w / 2]);
    s->frames++;
    s->cur = (s->cur + 1) % s->n;
    return 0;
}

static d12_res *res_ref(d12_res *r) { if (r) r->o.hdr.ref++; return r; }

static d12_swap *swap_new(d12_dev *d, void *hwnd, const void *desc1) {
    d12_swap *s = obj_new(D12_SWAP, D12V_IF_IDXGISwapChain3, d12v_vt_IDXGISwapChain3, sizeof *s);
    if (!s) return 0;
    s->dev = d;
    s->win = lg_win(hwnd);
    int cw = 0, ch = 0;
    if (s->win) lg_client_size(s->win, &cw, &ch);
    uint32_t w = desc1 ? rd32(desc1, 0) : 0, h = desc1 ? rd32(desc1, 4) : 0;
    uint32_t fmt = desc1 ? rd32(desc1, 8) : 0;
    uint32_t n = desc1 ? rd32(desc1, 28) : 1;
    if (!w) w = cw ? (uint32_t)cw : 320;
    if (!h) h = ch ? (uint32_t)ch : 200;
    if (!n) n = 1;
    if (n > 4) n = 4;
    if (!fmt) fmt = 28;
    s->w = (int)w; s->h = (int)h; s->fmt = fmt; s->n = n;
    for (uint32_t i = 0; i < n; i++) {
        VkFormat vf = (fmt == 28 || fmt == 29) ? VK_FORMAT_B8G8R8A8_UNORM : 0;
        s->bb[i] = res_image(d, w, h, fmt, vf, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        if (!s->bb[i]) { d12v_say("swap chain: buffer %u did not become an image", i); return s; }
        s->bb[i]->desc[0] = 3; wr64(s->bb[i]->desc, 16, w); memcpy(s->bb[i]->desc + 24, &h, 4);
        wr64(s->bb[i]->desc, 32, fmt);
    }
    VkDeviceSize want = (VkDeviceSize)w * h * 4;
    s->rbuf = d9v_buffer(want, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &s->rmem);
    if (s->rbuf) {
        void *m = 0;
        if (vkMapMemory(g_vk.dev, s->rmem, 0, VK_WHOLE_SIZE, 0, &m) == VK_SUCCESS) s->rhost = m;
    }
    d->sw = s;
    if (d9v_trace()) d12v_say("swap chain %ux%u format %u buffers %u window %p", w, h, fmt, n, (void *)s->win);
    return s;
}

int32_t d12v_create_device(void *adapter, uint32_t minlevel, const void *iid, void **out) {
    (void)adapter;
    if (out) *out = 0;
    if (!out) return 0x80070057u;
    if (!iid || memcmp(d12v_iids[D12V_IF_ID3D12Device].g, iid, 16)) return E_NOINTERFACE;
    if (minlevel > 0xc000) return DXGI_ERROR_UNSUPPORTED;
    if (!d9v_open()) return DXGI_ERROR_UNSUPPORTED;
    d12_dev *d = obj_new(D12_DEV, D12V_IF_ID3D12Device, d12v_vt_ID3D12Device, sizeof *d);
    if (!d) return E_OUTOFMEMORY_;
    d->fl = minlevel ? minlevel : 0xb000;
    d->next_va = 0x100000000ull;
    d->nodes = 1;
    /* one pool for every root signature's tables: a program that rebinds a table each frame
     * allocates a set for it here, and 64 of each kind is more than a rung needs */
    VkDescriptorPoolSize ps[5] = {
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 64}, {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 64},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 64}, {VK_DESCRIPTOR_TYPE_SAMPLER, 64},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 16} };
    VkDescriptorPoolCreateInfo pi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets = 64; pi.poolSizeCount = 5; pi.pPoolSizes = ps;
    if (vkCreateDescriptorPool(g_vk.dev, &pi, 0, &d->dpool) != VK_SUCCESS) {
        d12v_say("device: no descriptor pool for root signature tables");
        return E_OUTOFMEMORY_;
    }
    *out = d;
    if (d9v_trace()) d12v_say("device feature level 0x%x", d->fl);
    return 0;
}

static d12_fac *factory_new(void) {
    /* IDXGIFactory5 is the interface this factory answers: CreateDXGIFactory1 is asked for it by
     * name, and its one own method - CheckFeatureSupport - is the one a swap chain's tearing flag
     * is decided by.  Everything it inherits is the IDXGIFactory4 table's slots. */
    d12_fac *f = obj_new(D12_FACTORY, D12V_IF_IDXGIFactory5, d12v_vt_IDXGIFactory5, sizeof *f);
    return f;
}

int32_t d12v_create_factory(uint32_t flags, const void *iid, void **out) {
    (void)flags;
    if (!out) return 0x80070057u;
    *out = 0;
    d12_fac *f = factory_new();
    if (!f) return E_OUTOFMEMORY_;
    if (iid && memcmp(d12v_iids[D12V_IF_IDXGIFactory5].g, iid, 16) &&
        memcmp(d12v_iids[D12V_IF_IDXGIFactory4].g, iid, 16)) {
        free(f);
        return E_NOINTERFACE;
    }
    *out = f;
    return 0;
}

/* ---- the exports' miss list ---- */
static uint8_t said[D12V_IF_COUNT][1024];
static void miss(uint32_t iface, uint32_t m) {
    const char *name = d12v_ifaces[iface].m[m];
    if (m < 1024 && said[iface][m]) return;
    if (m < 1024) said[iface][m] = 1;
    d12v_say("%s::%s is not implemented", d12v_ifaces[iface].iface, name ? name : "?");
}

uint64_t d12v_call(void *s, uint32_t iface, uint32_t m, uint64_t *a, uint64_t *x) {
    (void)x;
    d9v_obj *o = (d9v_obj *)s;
    if (!o) return 0;
    if (m == 0) return obj_qi(o, (const void *)(uintptr_t)a[1], (void **)(uintptr_t)a[2], iface);
    if (m == 1) return obj_addref(o);
    if (m == 2) return obj_release(o);
    switch (iface) {
    case D12V_IF_ID3D12Device: {
        d12_dev *d = (d12_dev *)o;
        switch (m) {
        case D12V_M_ID3D12Device_GetNodeCount: return 1;
        /* This backend never removes the device: every call it does not understand is answered with a
         * value or E_NOTIMPL, never by losing the GPU.  S_OK says so, and it is what a program's
         * recovery path (and ImGui's upload retry) reads to decide the device is still usable. */
        case D12V_M_ID3D12Device_GetDeviceRemovedReason: return 0;
        case D12V_M_ID3D12Device_CreateCommandQueue: {
            const void *desc = (const void *)(uintptr_t)a[1];
            d12_queue *q = obj_new(D12_QUEUE, D12V_IF_ID3D12CommandQueue, d12v_vt_ID3D12CommandQueue, sizeof *q);
            if (!q) return E_OUTOFMEMORY_;
            q->dev = d;
            if (a[3]) *(void **)(uintptr_t)a[3] = q;
            if (d9v_trace()) d12v_say("command queue type %u flags %u", desc ? rd32(desc, 0) : 0,
                                 desc ? rd32(desc, 8) : 0);
            return 0;
        }
        case D12V_M_ID3D12Device_CreateDescriptorHeap: {
            const void *desc = (const void *)(uintptr_t)a[1];
            uint32_t type = desc ? rd32(desc, 0) : 0, n = desc ? rd32(desc, 4) : 0;
            uint32_t flags = desc ? rd32(desc, 8) : 0;
            if (!n) n = 1;
            d12_heap *h = obj_new(D12_DHEAP, D12V_IF_ID3D12DescriptorHeap, d12v_vt_ID3D12DescriptorHeap, sizeof *h);
            if (!h) return E_OUTOFMEMORY_;
            h->dev = d; h->type = type; h->n = n; h->inc = sizeof(d12_slot); h->flags = flags;
            h->slots = calloc(n, h->inc);
            if (!d->next_gpu) d->next_gpu = 0x700000000ull;
            h->gpu = d->next_gpu; d->next_gpu += (uint64_t)n * h->inc + 0x1000;
            if (d->nheap < 16) d->heaps[d->nheap++] = h;
            if (a[3]) *(void **)(uintptr_t)a[3] = h;
            if (d9v_trace()) d12v_say("descriptor heap type %u count %u increment %u", type, n, h->inc);
            return 0;
        }
        case D12V_M_ID3D12Device_GetDescriptorHandleIncrementSize: {
            (void)d;
            if (d9v_trace()) d12v_say("descriptor handle increment size %u", (unsigned)sizeof(d12_slot));
            return sizeof(d12_slot);
        }
        case D12V_M_ID3D12Device_CreateRenderTargetView: {
            d12_slot *sl = d12v_slot_of(d, a[3]);
            d12_res *r = (d12_res *)(uintptr_t)a[1];
            if (!sl) { d12v_say("CreateRenderTargetView: handle %llx names no slot of any heap", (unsigned long long)a[3]); return 0x80070057u; }
            if (!r) return 0x80070057u;
            sl->res = res_ref(r); sl->kind = 1; sl->fmt = r->fmt;
            if (d9v_trace()) d12v_say("rtv %p -> resource %p %ux%u format %u", (void *)sl, (void *)r, r->w, r->h, r->fmt);
            return 0;
        }
        /* A descriptor heap slot names a resource, and what the slot is for is the kind: an RTV is
         * 1, an SRV/table entry 2, a depth-stencil view 3, a sampler 4 (whose VkSampler rides in
         * extra). The draw path reads these back through d12v_slot_of / d12v_slot_of_gpu. */
        case D12V_M_ID3D12Device_CreateShaderResourceView: {
            d12_slot *sl = d12v_slot_of(d, a[3]);
            d12_res *r = (d12_res *)(uintptr_t)a[1];
            if (!sl) {
                d12v_say("CreateShaderResourceView: handle %llx names no slot of %d heap(s)",
                         (unsigned long long)a[3], d->nheap);
                for (int i = 0; i < d->nheap; i++) {
                    d12_heap *h = d->heaps[i];
                    d12v_say("  heap %d type %u: %llx .. %llx (%u x %u)", i, h->type,
                             (unsigned long long)(uintptr_t)h->slots,
                             (unsigned long long)(uintptr_t)h->slots + (uint64_t)h->n * h->inc,
                             h->n, h->inc);
                }
                return 0x80070057u;
            }
            if (!r) return 0x80070057u;
            sl->res = res_ref(r); sl->kind = 2; sl->fmt = r->fmt;
            if (d9v_trace()) d12v_say("srv %p -> resource %p %ux%u format %u", (void *)sl, (void *)r, r->w, r->h, r->fmt);
            return 0;
        }
        case D12V_M_ID3D12Device_CreateDepthStencilView: {
            d12_slot *sl = d12v_slot_of(d, a[3]);
            d12_res *r = (d12_res *)(uintptr_t)a[1];
            if (!sl) { d12v_say("CreateDepthStencilView: handle %llx names no slot", (unsigned long long)a[3]); return 0x80070057u; }
            if (!r) return 0x80070057u;
            sl->res = res_ref(r); sl->kind = 3; sl->fmt = r->fmt;
            if (d9v_trace()) d12v_say("dsv %p -> resource %p %ux%u format %u", (void *)sl, (void *)r, r->w, r->h, r->fmt);
            return 0;
        }
        case D12V_M_ID3D12Device_CreateSampler: {
            d12_slot *sl = d12v_slot_of(d, a[2]);
            const void *sd = (const void *)(uintptr_t)a[1];
            if (!sl || !sd) return 0x80070057u;
            sl->kind = 4; sl->res = 0; sl->fmt = 0;
            sl->extra = (void *)(uintptr_t)d12v_sampler_new(sd);
            if (!sl->extra) return 0x80070057u;
            return 0;
        }
        /* Root signature, pipeline state and a committed resource: the three creators a rung that
         * draws needs. Each is parsed in d12v_pipe.c, which is where the descriptor offsets live
         * beside the Vulkan objects they become. */
        case D12V_M_ID3D12Device_CreateRootSignature:
            return d12v_root_signature_new(d, (uint32_t)a[1], (const void *)(uintptr_t)a[2], a[3],
                                           (const void *)(uintptr_t)a[4], (void **)(uintptr_t)a[5]);
        case D12V_M_ID3D12Device_CreateGraphicsPipelineState:
            return d12v_pso_new(d, (const void *)(uintptr_t)a[1], (const void *)(uintptr_t)a[2],
                                (void **)(uintptr_t)a[3]);
        case D12V_M_ID3D12Device_CreateCommittedResource: {
            /* HeapProperties a[1], HeapFlags a[2], pDesc a[3], InitialState a[4],
             * pOptimizedClearValue a[5], riid a[6], ppResource a[7] */
            const void *hp = (const void *)(uintptr_t)a[1];
            const void *desc = (const void *)(uintptr_t)a[3];
            uint32_t heap = hp ? rd32(hp, 0) : 0;          /* D3D12_HEAP_TYPE */
            uint32_t dim = desc ? rd32(desc, 0) : 0;
            uint64_t width = desc ? rd64(desc, 16) : 0;
            uint32_t h = desc ? rd32(desc, 24) : 0, fmt = desc ? rd32(desc, 32) : 0;
            uint32_t st = (uint32_t)a[4];
            if (!desc) return 0x80070057u;
            d12_res *r = 0;
            if (dim == 1) {                                /* D3D12_RESOURCE_DIMENSION_BUFFER */
                VkBufferUsageFlags use = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                                         VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                         VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                         VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                         VK_BUFFER_USAGE_TRANSFER_DST_BIT;
                /* D3D12_HEAP_TYPE_DEFAULT 1, UPLOAD 2, READBACK 3: only the two the CPU can
                 * write through Map are mapped; a default-heap buffer is device local */
                r = res_buffer(d, width, use, heap == 2);
            } else if (dim == 3) {                         /* TEXTURE2D */
                VkFormat vf = vkfmt_of(fmt);
                VkImageUsageFlags use = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                int depth = vf == VK_FORMAT_D32_SFLOAT || vf == VK_FORMAT_D24_UNORM_S8_UINT;
                use |= depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                             : (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
                if (h == 0) h = 1;
                r = res_image(d, (uint32_t)width, h, fmt, 0, use);
            } else {
                d12v_say("CreateCommittedResource: dimension %u is not backed", dim);
                return E_NOTIMPL;
            }
            if (!r) return E_OUTOFMEMORY_;
            memcpy(r->desc, desc, 56);
            /* A resource is born in the layout the program names, and the tracker has to say what
             * the image is actually in: res_image leaves it GENERAL, so a committed resource whose
             * InitialState is a real image layout is moved there now, in one throwaway submission,
             * rather than by writing the layout down and leaving the image elsewhere. */
            {
                VkImageLayout want = layout_of(st);
                if (r->is_buf || want == VK_IMAGE_LAYOUT_GENERAL) {
                    r->layout = want;
                } else {
                    VkCommandBuffer cb; d9v_one_shot(&cb);
                    d12v_image_to(cb, r, want);
                    d9v_submit(cb);
                }
            }
            if (a[7]) *(void **)(uintptr_t)a[7] = r;
            if (d9v_trace()) d12v_say("committed resource %ux%u format %u heap %u state %#x va %llx",
                                      r->w, r->h, r->fmt, heap, st, (unsigned long long)r->va);
            return 0;
        }
        case D12V_M_ID3D12Device_CreateCommandAllocator: {
            d12_alloc *al = obj_new(D12_ALLOC, D12V_IF_ID3D12CommandAllocator, d12v_vt_ID3D12CommandAllocator, sizeof *al);
            if (!al) return E_OUTOFMEMORY_;
            al->dev = d;
            if (a[3]) *(void **)(uintptr_t)a[3] = al;
            return 0;
        }
        case D12V_M_ID3D12Device_CreateCommandList: {
            d12_list *l = obj_new(D12_LIST, D12V_IF_ID3D12GraphicsCommandList, d12v_vt_ID3D12GraphicsCommandList, sizeof *l);
            if (!l) return E_OUTOFMEMORY_;
            l->dev = d; l->type = (uint32_t)a[2];       /* nodeMask is a[1], type a[2] */
            VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            ai.commandPool = g_vk.pool; ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount = 1;
            if (vkAllocateCommandBuffers(g_vk.dev, &ai, &l->cmd) != VK_SUCCESS) { free(l); return E_OUTOFMEMORY_; }
            if (a[6]) *(void **)(uintptr_t)a[6] = l;
            return 0;
        }
        case D12V_M_ID3D12Device_CreateFence: {
            d12_fence *f = obj_new(D12_FENCE, D12V_IF_ID3D12Fence, d12v_vt_ID3D12Fence, sizeof *f);
            if (!f) return E_OUTOFMEMORY_;
            f->dev = d; f->value = a[1];
            if (a[4]) *(void **)(uintptr_t)a[4] = f;
            return 0;
        }
        default: miss(iface, m); return E_NOTIMPL;
        }
    }
    case D12V_IF_ID3D12CommandQueue: {
        d12_queue *q = (d12_queue *)o;
        switch (m) {
        case D12V_M_ID3D12CommandQueue_ExecuteCommandLists:
            queue_run(q, (uint32_t)a[1], (void *const *)(uintptr_t)a[2]);
            return 0;
        case D12V_M_ID3D12CommandQueue_Signal: {
            d12_fence *f = (d12_fence *)(uintptr_t)a[1];
            if (f) {
                f->value = f->value > a[2] ? f->value : a[2];
                /* Execution here is synchronous (queue_run waits idle before returning), so a waiter
                 * registered by SetEventOnCompletion is due the moment the fence reaches its value. */
                if (f->wait_handle && f->value >= f->wait_value) {
                    WINAPI64 int (*set)(uint64_t) = w64_native_fn("KERNEL32.dll", "SetEvent");
                    if (set) set(f->wait_handle);
                    f->wait_handle = 0;
                }
            }
            return 0;
        }
        case D12V_M_ID3D12CommandQueue_GetTimestampFrequency:
            if (a[1]) *(uint64_t *)(uintptr_t)a[1] = 1000000000ull;
            return 0;
        default: miss(iface, m); return E_NOTIMPL;
        }
    }
    case D12V_IF_ID3D12CommandAllocator: {
        switch (m) {
        case D12V_M_ID3D12CommandAllocator_Reset: return 0;
        default: miss(iface, m); return E_NOTIMPL;
        }
    }
    case D12V_IF_ID3D12GraphicsCommandList: {
        d12_list *l = (d12_list *)o;
        switch (m) {
        case D12V_M_ID3D12GraphicsCommandList_GetType: return l->type;
        case D12V_M_ID3D12GraphicsCommandList_Reset: {
            d12v_scope_close(l);                 /* a scope cannot outlive the recording it began in */
            if (l->recording) vkEndCommandBuffer(l->cmd);
            vkResetCommandBuffer(l->cmd, 0);
            /* The descriptor sets this list allocated are recorded into the command buffer that is
             * being thrown away, and execution is synchronous, so the whole pool is recyclable here:
             * without this a program that binds one table per frame (Dear ImGui does) exhausts a
             * fixed-size pool after that many frames and every later bind fails. */
            if (l->dev && l->dev->dpool) vkResetDescriptorPool(g_vk.dev, l->dev->dpool, 0);
            VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            if (vkBeginCommandBuffer(l->cmd, &bi) != VK_SUCCESS) {
                d12v_say("command list: vkBeginCommandBuffer failed");
                return E_FAIL;
            }
            l->recording = 1; l->nrt = 0; l->ds = 0;
            l->pso = 0; l->rs = 0; l->topo = 0; l->nvb = 0; l->nvp = 0; l->nsc = 0;
            l->has_ib = 0; memset(&l->ib, 0, sizeof l->ib);
            memset(l->dset, 0, sizeof l->dset);
            return 0;
        }
        case D12V_M_ID3D12GraphicsCommandList_Close:
            if (!l->recording) return 0;
            d12v_scope_close(l);
            vkEndCommandBuffer(l->cmd);
            l->recording = 0;
            return 0;
        case D12V_M_ID3D12GraphicsCommandList_ResourceBarrier: {
            uint32_t n = (uint32_t)a[1];
            const uint8_t *p = (const uint8_t *)(uintptr_t)a[2];
            if (!l->recording) { d12v_say("ResourceBarrier outside a recording list"); return 0; }
            for (uint32_t i = 0; i < n; i++) {
                const uint8_t *b = p + (size_t)i * 32;
                if (rd32(b, 0) != 0) continue;             /* only a transition moves an image */
                d12_res *r = (d12_res *)(uintptr_t)rd64(b, 8);
                /* a target being moved cannot be the one a rendering scope is open on */
                for (int k = 0; k < l->nrt; k++) if (l->rt[k] == r) d12v_scope_close(l);
                if (r == l->ds) d12v_scope_close(l);
                d12v_image_to(l->cmd, r, layout_of(rd32(b, 24)));
            }
            return 0;
        }
        case D12V_M_ID3D12GraphicsCommandList_OMSetRenderTargets: {
            d12v_scope_close(l);                       /* the scope names its attachments */
            uint32_t n = (uint32_t)a[1];
            const uint64_t *hd = (const uint64_t *)(uintptr_t)a[2];
            l->nrt = 0;
            for (uint32_t i = 0; i < n && i < 8; i++) {
                d12_slot *sl = d12v_slot_of(l->dev, hd[i]);
                l->rt[i] = sl && sl->kind == 1 ? sl->res : 0;
                if (l->rt[i]) l->nrt = (int)i + 1;
            }
            l->ds = 0;
            if (a[4]) {
                d12_slot *sl = d12v_slot_of(l->dev, *(const uint64_t *)(uintptr_t)a[4]);
                l->ds = sl ? sl->res : 0;
            }
            return 0;
        }
        case D12V_M_ID3D12GraphicsCommandList_ClearRenderTargetView: {
            d12_slot *sl = d12v_slot_of(l->dev, a[1]);
            d12_res *r = sl ? sl->res : 0;
            if (!r) { d12v_say("ClearRenderTargetView: handle %llx names no slot of any heap", (unsigned long long)a[1]); return 0; }
            if (!l->recording) { d12v_say("ClearRenderTargetView outside a recording list"); return 0; }
            for (int k = 0; k < l->nrt; k++) if (l->rt[k] == r) d12v_scope_close(l);
            /* A clear writes the whole image, so it needs no render pass: it is a transfer, which
             * also means a program may clear a view it never bound as a target in this list. */
            d12v_image_to(l->cmd, r, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            VkClearColorValue cv = {{0, 0, 0, 0}};
            const float *col = (const float *)(uintptr_t)a[2];
            for (int i = 0; i < 4; i++) cv.float32[i] = col ? col[i] : 0.0f;
            VkImageSubresourceRange rg = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdClearColorImage(l->cmd, r->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cv, 1, &rg);
            if (d9v_trace()) d12v_say("clear %ux%u to %g %g %g %g", r->w, r->h,
                                 cv.float32[0], cv.float32[1], cv.float32[2], cv.float32[3]);
            return 0;
        }
        /* ---- the draw path: d12v_pipe.c ---- */
        case D12V_M_ID3D12GraphicsCommandList_SetPipelineState:
            l->pso = (d12_pso *)(uintptr_t)a[1];
            return 0;
        case D12V_M_ID3D12GraphicsCommandList_SetGraphicsRootSignature:
            l->rs = (d12_rs *)(uintptr_t)a[1];
            return 0;
        case D12V_M_ID3D12GraphicsCommandList_SetDescriptorHeaps:
            /* the heaps are already addressable: a descriptor handle is a pointer into one, and a
             * root parameter that names a table is answered when the table is set */
            return 0;
        case D12V_M_ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable:
            /* the table is one descriptor set: its slots are read here, at the handle the program
             * named, and the set is bound at the index this table parameter holds */
            d12v_bind_table(l, (uint32_t)a[1], a[2]);
            return 0;
        case D12V_M_ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants:
            d12v_push_constants(l, (uint32_t)a[1], (uint32_t)a[2], (const void *)(uintptr_t)a[3],
                                (uint32_t)a[4]);
            return 0;
        case D12V_M_ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstant: {
            uint32_t v = (uint32_t)a[2];
            d12v_push_constants(l, (uint32_t)a[1], 1, &v, (uint32_t)a[3]);
            return 0;
        }
        case D12V_M_ID3D12GraphicsCommandList_ClearDepthStencilView: {
            d12_slot *sl = d12v_slot_of(l->dev, a[1]);
            d12_res *r = sl ? sl->res : 0;
            if (!r) { d12v_say("ClearDepthStencilView: handle %llx names no slot of any heap", (unsigned long long)a[1]); return 0; }
            if (!l->recording) { d12v_say("ClearDepthStencilView outside a recording list"); return 0; }
            if (l->ds == r) d12v_scope_close(l);
            /* a depth clear is a transfer like a colour clear, so it needs no render pass either */
            d12v_image_to(l->cmd, r, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            VkClearDepthStencilValue cv = {0, 0};
            /* ClearDepthStencilView(pResource, ClearFlags, Depth, Stencil, NumRects, pRects): the
             * float arrives in xmm0, so it is x[0] here, while the flags and the stencil are the
             * integer registers after the view. */
            memcpy(&cv.depth, &x[0], 4);
            cv.stencil = (uint32_t)a[3] & 0xff;
            VkImageSubresourceRange rg = {aspect_of(r), 0, 1, 0, 1};
            vkCmdClearDepthStencilImage(l->cmd, r->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cv, 1, &rg);
            if (d9v_trace()) d12v_say("clear depth %ux%u to %g", r->w, r->h, cv.depth);
            return 0;
        }
        case D12V_M_ID3D12GraphicsCommandList_CopyTextureRegion: {
            /* a[1] the destination location, then the corner inside it, then a[5] the source.
             * D3D12_TEXTURE_COPY_LOCATION: pResource 0, Type 8, and the union at 16 - a placed
             * footprint is Offset 16, Format 24, Width 28, Height 32, Depth 36, RowPitch 40. */
            const uint8_t *dst = (const uint8_t *)(uintptr_t)a[1];
            const uint8_t *src = (const uint8_t *)(uintptr_t)a[5];
            d12_res *dr = dst ? (d12_res *)(uintptr_t)rd64(dst, 0) : 0;
            d12_res *sr = src ? (d12_res *)(uintptr_t)rd64(src, 0) : 0;
            if (!dr || !sr) { d12v_say("CopyTextureRegion: a location names no resource"); return 0; }
            uint32_t w = rd32(src, 28), h = rd32(src, 32), rowpitch = rd32(src, 40);
            VkBufferImageCopy c;
            memset(&c, 0, sizeof c);
            c.bufferOffset = rd64(src, 16);
            /* RowPitch is bytes and this path copies R8G8B8A8, so a texel is four of them */
            c.bufferRowLength = w ? rowpitch / 4 : 0;
            c.bufferImageHeight = 0;
            c.imageSubresource = (VkImageSubresourceLayers){aspect_of(dr), 0, 0, 1};
            c.imageOffset = (VkOffset3D){(int32_t)a[2], (int32_t)a[3], (int32_t)a[4]};
            c.imageExtent = (VkExtent3D){w, h, 1};
            d12v_image_to(l->cmd, dr, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            vkCmdCopyBufferToImage(l->cmd, sr->buf, dr->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
            if (d9v_trace()) d12v_say("copy %ux%u footprint at %llu into %ux%u at %d,%d", w, h,
                                      (unsigned long long)c.bufferOffset, dr->w, dr->h,
                                      c.imageOffset.x, c.imageOffset.y);
            return 0;
        }
        case D12V_M_ID3D12GraphicsCommandList_IASetIndexBuffer: {
            const uint8_t *v = (const uint8_t *)(uintptr_t)a[1];
            uint64_t loc = v ? rd64(v, 0) : 0;
            uint32_t fmt = v ? rd32(v, 12) : 0;
            l->ib.res = loc ? d12v_res_by_va(l->dev, loc) : 0;
            l->ib.off = l->ib.res ? loc - l->ib.res->va : 0;
            l->ib.size = v ? rd32(v, 8) : 0;
            l->ib.stride = fmt == 57 ? 2 : 4;         /* R16_UINT 57, R32_UINT 42 */
            l->has_ib = l->ib.res != 0;
            if (loc && !l->ib.res)
                d12v_say("IASetIndexBuffer: address %llx names no live buffer", (unsigned long long)loc);
            return 0;
        }
        case D12V_M_ID3D12GraphicsCommandList_IASetPrimitiveTopology:
            l->topo = (uint32_t)a[1];
            return 0;
        case D12V_M_ID3D12GraphicsCommandList_IASetVertexBuffers: {
            uint32_t slot = (uint32_t)a[1], n = (uint32_t)a[2];
            const uint8_t *v = (const uint8_t *)(uintptr_t)a[3];
            for (uint32_t i = 0; v && i < n && slot + i < 8; i++) {
                const uint8_t *e = v + (size_t)i * 16;      /* D3D12_VERTEX_BUFFER_VIEW */
                uint64_t loc = rd64(e, 0);
                uint32_t size = rd32(e, 8), stride = rd32(e, 12);
                d12_vb *b = &l->vb[slot + i];
                b->res = loc ? d12v_res_by_va(l->dev, loc) : 0;
                b->off = b->res ? loc - b->res->va : 0;
                b->stride = stride; b->size = size;
                if (slot + i + 1 > (uint32_t)l->nvb) l->nvb = (int)(slot + i + 1);
                if (loc && !b->res)
                    d12v_say("IASetVertexBuffers: address %llx names no live buffer", (unsigned long long)loc);
            }
            return 0;
        }
        case D12V_M_ID3D12GraphicsCommandList_RSSetViewports: {
            uint32_t n = (uint32_t)a[1];
            const float *v = (const float *)(uintptr_t)a[2];
            l->nvp = 0;
            for (uint32_t i = 0; v && i < n && i < 4; i++) {
                /* D3D12_VIEWPORT: TopLeftX, TopLeftY, Width, Height, MinDepth, MaxDepth. Direct3D's
                 * clip space is y-up and Vulkan's is y-down; i2's shader is the arithmetic both APIs
                 * share, so the flip is here, as the negative height Vulkan expects for it. */
                const float *p6 = v + (size_t)i * 6;
                l->vp[i].x = p6[0];
                l->vp[i].y = p6[1] + p6[3];
                l->vp[i].width = p6[2];
                l->vp[i].height = -p6[3];
                l->vp[i].minDepth = p6[4];
                l->vp[i].maxDepth = p6[5];
                l->nvp = (int)i + 1;
            }
            return 0;
        }
        case D12V_M_ID3D12GraphicsCommandList_RSSetScissorRects: {
            uint32_t n = (uint32_t)a[1];
            const int32_t *r = (const int32_t *)(uintptr_t)a[2];
            l->nsc = 0;
            for (uint32_t i = 0; r && i < n && i < 4; i++) {
                const int32_t *q = r + (size_t)i * 4;       /* left, top, right, bottom */
                l->sc[i].offset = (VkOffset2D){q[0], q[1]};
                l->sc[i].extent = (VkExtent2D){(uint32_t)(q[2] - q[0]), (uint32_t)(q[3] - q[1])};
                l->nsc = (int)i + 1;
            }
            return 0;
        }
        case D12V_M_ID3D12GraphicsCommandList_OMSetBlendFactor:
            /* The constant blend factor only matters when a pipeline state was built with
             * OutputDescriptor's blend constant enabled, and no pipeline this backend builds is:
             * ImGui and the fixtures do not use it.  A no-op that returns success is the whole
             * honest behaviour; the value is not carried anywhere. */
            return 0;
        case D12V_M_ID3D12GraphicsCommandList_OMSetStencilRef:
            return 0;
        case D12V_M_ID3D12GraphicsCommandList_DrawInstanced:
            return d12v_draw(l, (uint32_t)a[1], (uint32_t)a[2], (uint32_t)a[3], (uint32_t)a[4]);
        case D12V_M_ID3D12GraphicsCommandList_DrawIndexedInstanced:
            return d12v_draw_indexed(l, (uint32_t)a[1], (uint32_t)a[2], (uint32_t)a[3],
                                     (int32_t)a[4], (uint32_t)a[5]);
        default: miss(iface, m); return E_NOTIMPL;
        }
    }
    case D12V_IF_ID3D12Fence: {
        d12_fence *f = (d12_fence *)o;
        switch (m) {
        case D12V_M_ID3D12Fence_GetCompletedValue: return f->value;
        /* SetEventOnCompletion(Value, hEvent): the caller waits on hEvent until the fence reaches
         * Value.  If it already has, signal at once; otherwise remember the waiter and Signal
         * delivers it (execution is synchronous, so that is the next thing to happen). */
        case D12V_M_ID3D12Fence_SetEventOnCompletion: {
            uint64_t v = a[1], h = a[2];
            if (f->value >= v) {
                WINAPI64 int (*set)(uint64_t) = w64_native_fn("KERNEL32.dll", "SetEvent");
                if (set && h) set(h);
            } else if (h) {
                f->wait_value = v; f->wait_handle = h;
            }
            if (d9v_trace()) d12v_say("fence %p SetEventOnCompletion %llu (value %llu) event %llx",
                                      (void *)f, (unsigned long long)v, (unsigned long long)f->value,
                                      (unsigned long long)h);
            return 0;
        }
        default: miss(iface, m); return E_NOTIMPL;
        }
    }
    case D12V_IF_ID3D12Resource: {
        d12_res *r = (d12_res *)o;
        switch (m) {
        case D12V_M_ID3D12Resource_GetGPUVirtualAddress: return r->va;
        case D12V_M_ID3D12Resource_Map:            /* Subresource a[1], pReadRange a[2], ppData a[3] */
            if (a[3]) *(void **)(uintptr_t)a[3] = r->host;
            return r->host ? 0 : E_FAIL;
        case D12V_M_ID3D12Resource_Unmap: return 0;
        /* GetDesc returns its 56-byte struct through the pointer the caller passes as the second
         * argument (a[1]), and rax hands that same pointer back. */
        case D12V_M_ID3D12Resource_GetDesc:
            if (a[1]) memcpy((void *)(uintptr_t)a[1], r->desc, 56);
            return a[1];
        default: miss(iface, m); return E_NOTIMPL;
        }
    }
    case D12V_IF_ID3D12DescriptorHeap: {
        d12_heap *h = (d12_heap *)o;
        switch (m) {
        /* Both of these name an eight-byte handle through the caller's out-parameter: mingw - the
         * headers every program here is built against - declares them `handle *Get...Start(heap,
         * handle *__ret)`, so a[1] is the storage and rax hands that same pointer back.  A program
         * that read rax as the handle itself would chase a stack address; that was rung i4's crash,
         * where ImGui walked its own local as a vtable. */
        case D12V_M_ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart:
            if (a[1]) *(uint64_t *)(uintptr_t)a[1] = (uint64_t)(uintptr_t)h->slots;
            if (d9v_trace()) d12v_say("heap %p cpustart %llx", (void *)h, (unsigned long long)(uintptr_t)h->slots);
            return a[1];
        case D12V_M_ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart:
            if (a[1]) *(uint64_t *)(uintptr_t)a[1] = h->gpu;
            if (d9v_trace()) d12v_say("heap %p gpustart %llx", (void *)h, (unsigned long long)h->gpu);
            return a[1];
        /* D3D12_DESCRIPTOR_HEAP_DESC { Type, NumDescriptors, Flags, NodeMask }: the heap is the
         * only node and has no other flags to report, so type, count and flags are what it was
         * made with. */
        case D12V_M_ID3D12DescriptorHeap_GetDesc: {
            if (a[1]) {
                uint32_t *o2 = (uint32_t *)(uintptr_t)a[1];
                o2[0] = h->type; o2[1] = h->n; o2[2] = h->flags; o2[3] = 0;
            }
            if (d9v_trace()) d12v_say("heap %p getdesc -> type %u n %u flags %u at %p", (void *)h,
                                      h->type, h->n, h->flags, (void *)(uintptr_t)a[1]);
            return a[1];
        }
        default: miss(iface, m); return E_NOTIMPL;
        }
    }
    case D12V_IF_IDXGISwapChain3: {
        d12_swap *s = (d12_swap *)o;
        switch (m) {
        case D12V_M_IDXGISwapChain3_Present: return swap_present(s);
        case D12V_M_IDXGISwapChain3_GetBuffer: {
            uint32_t i = (uint32_t)a[1];
            if (i >= s->n || !s->bb[i]) return DXGI_ERROR_INVALID_CALL;
            if (a[3]) { res_ref(s->bb[i]); *(void **)(uintptr_t)a[3] = s->bb[i]; }
            else return DXGI_ERROR_INVALID_CALL;
            return 0;
        }
        case D12V_M_IDXGISwapChain3_GetCurrentBackBufferIndex: return s->cur;
        /* DXGI_SWAP_CHAIN_DESC1, 48 bytes through the caller's pointer: the size and format it was
         * created with, one sample, a buffer count, STRETCH scaling and FLIP_DISCARD - the only swap
         * effect this runtime presents with - and no flags, since tearing was reported unsupported. */
        case D12V_M_IDXGISwapChain3_GetDesc1: {
            if (a[1]) {
                uint32_t *o2 = (uint32_t *)(uintptr_t)a[1];
                memset(o2, 0, 48);
                o2[0] = (uint32_t)s->w; o2[1] = (uint32_t)s->h; o2[2] = s->fmt;
                o2[4] = 1;                                   /* SampleDesc.Count */
                o2[6] = 32;                                  /* BufferUsage: RENDER_TARGET_OUTPUT */
                o2[7] = s->n; o2[9] = 4;                     /* BufferCount, SwapEffect FLIP_DISCARD */
            }
            return a[1];
        }
        /* Frame-latency pacing is the swap chain's own ability to hold a frame until the display
         * asks for it; this one presents when the program says Present, so the count is recorded
         * and nothing waits on it.  The waitable object is a manual-reset event that is already
         * signalled: a program that waits for a frame to be consumed waits for nothing and proceeds,
         * which is the truth here rather than a hang. */
        case D12V_M_IDXGISwapChain3_SetMaximumFrameLatency:
            if (d9v_trace()) d12v_say("swap chain frame latency %u (presenting is not paced)", (uint32_t)a[1]);
            return 0;
        case D12V_M_IDXGISwapChain3_GetMaximumFrameLatency:
            if (a[1]) *(uint32_t *)(uintptr_t)a[1] = 1;
            return 0;
        case D12V_M_IDXGISwapChain3_GetFrameLatencyWaitableObject: {
            if (!s->lat_event) {
                /* WINAPI64 is not decoration: w64_native_fn hands back a runtime function declared
                 * with the Windows calling convention, and called through a plain C pointer its
                 * arguments land in the wrong registers. */
                WINAPI64 void *(*create)(void *, int, int, const void *) =
                    w64_native_fn("KERNEL32.dll", "CreateEventW");
                if (create) s->lat_event = create(0, 1, 1, 0);   /* manual reset, signalled */
            }
            return (uint64_t)(uintptr_t)s->lat_event;
        }
        default: miss(iface, m); return E_NOTIMPL;
        }
    }
    case D12V_IF_IDXGIFactory5: {
        switch (m) {
        case D12V_M_IDXGIFactory5_CreateSwapChainForHwnd: {
            d12_dev *d = 0;
            for (int i = 0; i < 1; i++) {
                d12_obj *q = (d12_obj *)(uintptr_t)a[1];
                if (q && q->hdr.kind == D12_QUEUE) d = ((d12_queue *)q)->dev;
            }
            if (!d) { d12v_say("CreateSwapChainForHwnd: the first argument is not a command queue"); return 0x80070057u; }
            d12_swap *s = swap_new(d, (void *)(uintptr_t)a[2], (const void *)(uintptr_t)a[3]);
            if (!s) return E_OUTOFMEMORY_;
            if (a[6]) *(void **)(uintptr_t)a[6] = s;
            return 0;
        }
        /* MakeWindowAssociation is how a program says "do not let the user's Alt+Enter change my
         * mode" and "do not send WM_SIZE on mode changes".  This runtime never changes the mode and
         * never resizes on the user's behalf, so the request is already true and is answered S_OK. */
        case D12V_M_IDXGIFactory5_MakeWindowAssociation: return 0;
        /* DXGI_FEATURE_PRESENT_ALLOW_TEARING: a swap chain here presents to the frame the runtime
         * owns, never to a display it could tear against, so support is FALSE.  An example reads the
         * flag and leaves the tearing bit off the swap chain, which is the behaviour that matters. */
        case D12V_M_IDXGIFactory5_CheckFeatureSupport: {
            if (a[1] == 1 && a[2] && a[3] >= 4) { *(uint32_t *)(uintptr_t)a[2] = 0; return 0; }
            return 0x887A0004u;                            /* DXGI_ERROR_UNSUPPORTED */
        }
        default: miss(iface, m); return E_NOTIMPL;
        }
    }
    case D12V_IF_ID3D10Blob: {
        d12_blob *b = (d12_blob *)o;
        switch (m) {
        case D12V_M_ID3D10Blob_GetBufferPointer: return (uint64_t)(uintptr_t)b->p;
        case D12V_M_ID3D10Blob_GetBufferSize: return b->n;
        default: miss(iface, m); return E_NOTIMPL;
        }
    }
    default: miss(iface, m); return E_NOTIMPL;
    }
}

/* SerializeRootSignature: the root signature a program passes to CreateRootSignature is the bytes
 * it was given, in Microsoft's container - a DXBC header, then an RTS0 part holding the parameters
 * and the static samplers. Writing the real container means a blob taken from this runtime is the
 * same shape a Windows program's blob has, and CreateRootSignature (d12v_pipe.c) reads it back.
 *
 * The one thing the container cannot carry as Microsoft writes it is a pointer: a parameter that
 * names descriptor ranges holds the program's address for them, and by the time a second call reads
 * the blob that stack may be gone.  So a signature with parameters is written as version 2, whose
 * body has four more header words (ranges offset and count) and a flattened range table after the
 * samplers; a table parameter's pointer field holds the index of its first range there.  A
 * signature with nothing in it stays version 1, byte for byte what i2 was handed.
 */
int32_t d12v_serialize_root_signature(const void *d, uint32_t version, void **blob, void **err) {
    if (err) *err = 0;
    if (!blob || !d) return 0x80070057u;
    uint32_t np = rd32(d, 0), ns = rd32(d, 16), fl = rd32(d, 32);
    const void *pp = (const void *)(uintptr_t)rd64(d, 8);
    const void *sp = (const void *)(uintptr_t)rd64(d, 24);
    uint32_t psz = np * 32, ssz = ns * 52;
    uint32_t nrr = 0;
    for (uint32_t i = 0; i < np && pp; i++)
        if (rd32(pp, i * 32ull) == 0) nrr += rd32(pp, i * 32ull + 8);   /* DESCRIPTOR_TABLE */
    int v2 = (np || ns) && version;
    uint32_t hdr = v2 ? 32 : 24;
    uint32_t n = 36 + 8 + hdr + psz + ssz + nrr * 20;
    uint8_t *b = calloc(1, n);
    if (!b) return E_OUTOFMEMORY_;
    memcpy(b, "DXBC", 4);
    b[20] = 1;                                 /* version */
    uint32_t total = n; memcpy(b + 24, &total, 4);
    uint32_t parts = 1; memcpy(b + 28, &parts, 4);
    uint32_t off = 36; memcpy(b + 32, &off, 4);
    memcpy(b + 36, "RTS0", 4);
    uint32_t *h = (uint32_t *)(b + 44);
    /* The word is the shape of the container that was written, not the version the caller asked
     * for: a signature with parameters is serialized in the version-2 body (its part header
     * carries the range table), and CreateRootSignature has to read it as one. */
    h[0] = v2 ? 2 : (version ? version : 1);
    h[1] = np;
    h[2] = hdr;                                /* parameters start this far into the part */
    h[3] = ns;
    uint32_t so = hdr + psz; h[4] = so;
    h[5] = fl;
    if (v2) {
        h[6] = so + ssz;                       /* the flattened range table */
        h[7] = nrr;
    }
    uint32_t ri = 0;
    if (np && pp) for (uint32_t i = 0; i < np; i++) {
        /* a serialized parameter: type, visibility, then the union, which is what the descriptor
         * says - copied whole because a parameter is a fixed 32 bytes on both sides */
        uint32_t t = rd32(pp, i * 32ull), vis = rd32(pp, i * 32ull + 24);
        uint8_t *q = b + 44 + hdr + i * 32;
        memcpy(q, &t, 4); memcpy(q + 4, &vis, 4);
        memcpy(q + 8, (const char *)pp + i * 32ull + 8, 16);
        memcpy(q + 24, &vis, 4);
        if (t == 0 && v2) {                    /* the range pointer becomes a range index */
            uint32_t nr = rd32(pp, i * 32ull + 8);
            const uint8_t *rp = (const uint8_t *)(uintptr_t)rd64(pp, i * 32ull + 16);
            uint32_t start = ri; memcpy(q + 16, &start, 4);
            for (uint32_t k = 0; k < nr && rp; k++, ri++)
                memcpy(b + 44 + h[6] + ri * 20, rp + (size_t)k * 20, 20);
        }
    }
    if (ns && sp) memcpy(b + 44 + so, sp, ssz);
    d12_blob *o = obj_new(D12_BLOB, D12V_IF_ID3D10Blob, d12v_vt_ID3D10Blob, sizeof *o);
    if (!o) { free(b); return E_OUTOFMEMORY_; }
    o->p = b; o->n = n;
    *blob = o;
    return 0;
}

/* A blob over bytes this runtime does not own: the bake's DXIL, which lives in .rodata for the life
 * of the process.  It is the same object SerializeRootSignature hands back - a program's ID3DBlob is
 * an ID3DBlob - and Release frees the object and not the bytes, which is why D12_BLOB has no case in
 * obj_destroy: a serialized signature's bytes leak with their object rather than be freed twice.
 */
void *d12v_blob_static(const unsigned char *p, uint64_t n) {
    d12_blob *o = obj_new(D12_BLOB, D12V_IF_ID3D10Blob, d12v_vt_ID3D10Blob, sizeof *o);
    if (!o) return 0;
    o->p = p; o->n = n;
    return o;
}
