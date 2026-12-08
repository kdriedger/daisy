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
#include "linux/d12v.h"
#include <stdarg.h>
#include "d12v_vtbl.inc"

#define DXGI_ERROR_INVALID_CALL 0x887A0001u
#define DXGI_ERROR_UNSUPPORTED 0x887A0004u
#define E_OUTOFMEMORY_ 0x8007000Eu

/* The DXGI format map lives in d11v_api.c: a D3D12 texture must mean the same Vulkan format a
 * D3D11 one does, so there is one table, not two that could disagree. */
VkFormat d11v_vkfmt(uint32_t f);

static void say(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    fputs("d3d12: ", stderr); vfprintf(stderr, fmt, ap); fputc('\n', stderr);
    va_end(ap);
}
static uint32_t rd32(const void *p, size_t off) { uint32_t v; memcpy(&v, (const char *)p + off, 4); return v; }
static uint64_t rd64(const void *p, size_t off) { uint64_t v; memcpy(&v, (const char *)p + off, 8); return v; }
static void wr64(void *p, size_t off, uint64_t v) { memcpy((char *)p + off, &v, 8); }

/* ---- objects ---- */
typedef struct { d9v_obj hdr; uint32_t iface; } d12_obj;

typedef struct d12_dev d12_dev;
typedef struct d12_swap d12_swap;

struct d12_res {
    d12_obj o;
    d12_dev *dev;
    uint8_t desc[56];                  /* as the program asked for it, byte for byte */
    int is_buf;
    VkBuffer buf; VkDeviceMemory bmem; void *host; VkDeviceSize bsize;
    VkImage img; VkImageView view; VkDeviceMemory imem; VkFormat vfmt;
    uint32_t w, h, fmt;
    VkImageLayout layout;
    uint64_t va;
};

typedef struct { d12_res *res; uint32_t kind, fmt; void *extra; uint32_t pad[2]; } d12_slot;

typedef struct {
    d12_obj o;
    d12_dev *dev;
    uint32_t type, n, inc;
    d12_slot *slots;
    uint64_t gpu;
} d12_heap;

struct d12_dev {
    d12_obj o;
    d12_dev *self;
    uint32_t fl;
    d12_swap *sw;
    d12_heap *heaps[16]; int nheap;
    uint64_t next_va;
    uint64_t nodes;
};

typedef struct { d12_obj o; d12_dev *dev; } d12_queue;
typedef struct { d12_obj o; d12_dev *dev; } d12_alloc;
typedef struct { d12_obj o; d12_dev *dev; uint64_t value; uint64_t hint; } d12_fence;
typedef struct { d12_obj o; const void *p; uint64_t n; } d12_blob;

typedef struct d12_list {
    d12_obj o;
    d12_dev *dev;
    uint32_t type;
    VkCommandBuffer cmd;
    int recording;
    d12_res *rt[8]; int nrt;
    d12_res *ds;
} d12_list;

struct d12_swap {
    d12_obj o;
    d12_dev *dev;
    lgwin *win;
    int w, h;
    uint32_t fmt, n, cur;
    d12_res *bb[4];
    VkBuffer rbuf; VkDeviceMemory rmem; void *rhost;
    uint64_t frames;
};

typedef struct { d12_obj o; d12_dev *dev; } d12_fac;

static void *obj_new(uint32_t kind, uint32_t iface, void *const *vt, size_t n) {
    d12_obj *o = calloc(1, n);
    if (!o) return 0;
    o->hdr.vtbl = (void **)vt; o->hdr.ref = 1; o->hdr.kind = kind; o->iface = iface;
    return o;
}
static uint32_t obj_addref(d9v_obj *o) { return ++o->ref; }

static void res_free(d12_res *r);
static void obj_destroy(d9v_obj *o) {
    switch (o->kind) {
    case D12_RES:
        res_free((d12_res *)o);
        break;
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
    return r;
}

/* vf overrides the Vulkan format the DXGI format would map to; a swap chain buffer needs it, because
 * the pixels Present reads back are the window's AARRGGBB dwords (B8G8R8A8 in memory) whatever
 * 32-bit DXGI format the program named. Zero means "the format the program asked for". */
static d12_res *res_image(d12_dev *d, uint32_t w, uint32_t h, uint32_t fmt, VkFormat vf, VkImageUsageFlags use) {
    d12_res *r = obj_new(D12_RES, D12V_IF_ID3D12Resource, d12v_vt_ID3D12Resource, sizeof *r);
    if (!r) return 0;
    r->dev = d; r->w = w; r->h = h; r->fmt = fmt; r->vfmt = vf ? vf : vkfmt_of(fmt);
    r->img = d9v_image(w, h, r->vfmt, use, &r->imem);
    if (!r->img) { free(r); return 0; }
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = r->img; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = r->vfmt;
    vi.subresourceRange = (VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCreateImageView(g_vk.dev, &vi, 0, &r->view);
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = r->img; b.subresourceRange = vi.subresourceRange;
    b.dstAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    VkCommandBuffer cb; d9v_one_shot(&cb);
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
                         0, 0, 0, 0, 1, &b);
    d9v_submit(cb);
    r->layout = VK_IMAGE_LAYOUT_GENERAL;
    return r;
}

static void res_free(d12_res *r) {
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
    if (st & 0x400) return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;          /* COPY_DEST */
    if (st & 0x800) return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;          /* COPY_SOURCE */
    return VK_IMAGE_LAYOUT_GENERAL;
}

static void image_to(VkCommandBuffer cmd, d12_res *r, VkImageLayout to) {
    if (!r || r->layout == to) return;
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout = r->layout; b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = r->img;
    b.subresourceRange = (VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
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
static d12_slot *slot_of(d12_dev *d, uint64_t ptr) {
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

/* ---- device ---- */
static d12_swap *swap_ref(d12_dev *d) { return d->sw; }

static void queue_run(d12_queue *q, uint32_t n, void *const *lists) {
    for (uint32_t i = 0; i < n; i++) {
        d12_list *l = (d12_list *)lists[i];
        if (!l || !l->cmd) continue;
        if (l->recording) { say("ExecuteCommandLists: list %p was never closed", (void *)l); continue; }
        VkCommandBuffer cb = l->cmd;
        VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1; si.pCommandBuffers = &cb;
        VkResult vr = vkQueueSubmit(g_vk.q, 1, &si, 0);
        if (vr != VK_SUCCESS) say("vkQueueSubmit failed (%d)", (int)vr);
        vkQueueWaitIdle(g_vk.q);      /* correct before fast: Present reads the result back */
    }
    (void)q;
}

static int32_t swap_present(d12_swap *s) {
    if (!s->n) return DXGI_ERROR_INVALID_CALL;
    d12_res *r = s->bb[s->cur];
    VkCommandBuffer cb; d9v_one_shot(&cb);
    image_to(cb, r, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy cp = {0};
    cp.imageSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    cp.imageExtent = (VkExtent3D){(uint32_t)s->w, (uint32_t)s->h, 1};
    vkCmdCopyImageToBuffer(cb, r->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->rbuf, 1, &cp);
    d9v_submit(cb);
    if (s->win) lp_frame_argb(s->win, s->rhost, s->w, s->h);
    else lp_frame_snap(s->rhost, s->w, s->h);
    if (d9v_trace()) say("present %dx%d buffer %u frame %ld readback %08x", s->w, s->h, s->cur,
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
        if (!s->bb[i]) { say("swap chain: buffer %u did not become an image", i); return s; }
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
    if (d9v_trace()) say("swap chain %ux%u format %u buffers %u window %p", w, h, fmt, n, (void *)s->win);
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
    *out = d;
    if (d9v_trace()) say("device feature level 0x%x", d->fl);
    return 0;
}

static d12_fac *factory_new(void) {
    d12_fac *f = obj_new(D12_FACTORY, D12V_IF_IDXGIFactory4, d12v_vt_IDXGIFactory4, sizeof *f);
    return f;
}

int32_t d12v_create_factory(uint32_t flags, const void *iid, void **out) {
    (void)flags;
    if (!out) return 0x80070057u;
    *out = 0;
    d12_fac *f = factory_new();
    if (!f) return E_OUTOFMEMORY_;
    if (iid && memcmp(d12v_iids[D12V_IF_IDXGIFactory4].g, iid, 16)) { free(f); return E_NOINTERFACE; }
    *out = f;
    return 0;
}

/* ---- the exports' miss list ---- */
static uint8_t said[D12V_IF_COUNT][1024];
static void miss(uint32_t iface, uint32_t m) {
    const char *name = d12v_ifaces[iface].m[m];
    if (m < 1024 && said[iface][m]) return;
    if (m < 1024) said[iface][m] = 1;
    say("%s::%s is not implemented", d12v_ifaces[iface].iface, name ? name : "?");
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
        case D12V_M_ID3D12Device_CreateCommandQueue: {
            const void *desc = (const void *)(uintptr_t)a[1];
            d12_queue *q = obj_new(D12_QUEUE, D12V_IF_ID3D12CommandQueue, d12v_vt_ID3D12CommandQueue, sizeof *q);
            if (!q) return E_OUTOFMEMORY_;
            q->dev = d;
            if (a[3]) *(void **)(uintptr_t)a[3] = q;
            if (d9v_trace()) say("command queue type %u flags %u", desc ? rd32(desc, 0) : 0,
                                 desc ? rd32(desc, 8) : 0);
            return 0;
        }
        case D12V_M_ID3D12Device_CreateDescriptorHeap: {
            const void *desc = (const void *)(uintptr_t)a[1];
            uint32_t type = desc ? rd32(desc, 0) : 0, n = desc ? rd32(desc, 4) : 0;
            if (!n) n = 1;
            d12_heap *h = obj_new(D12_DHEAP, D12V_IF_ID3D12DescriptorHeap, d12v_vt_ID3D12DescriptorHeap, sizeof *h);
            if (!h) return E_OUTOFMEMORY_;
            h->dev = d; h->type = type; h->n = n; h->inc = sizeof(d12_slot);
            h->slots = calloc(n, h->inc);
            h->gpu = 0x700000000ull + 0x10000ull * n;
            if (d->nheap < 16) d->heaps[d->nheap++] = h;
            if (a[3]) *(void **)(uintptr_t)a[3] = h;
            if (d9v_trace()) say("descriptor heap type %u count %u increment %u", type, n, h->inc);
            return 0;
        }
        case D12V_M_ID3D12Device_GetDescriptorHandleIncrementSize: {
            (void)d; return sizeof(d12_slot);
        }
        case D12V_M_ID3D12Device_CreateRenderTargetView: {
            d12_slot *sl = slot_of(d, a[3]);
            d12_res *r = (d12_res *)(uintptr_t)a[1];
            if (!sl) { say("CreateRenderTargetView: handle %llx names no slot of any heap", (unsigned long long)a[3]); return 0x80070057u; }
            if (!r) return 0x80070057u;
            sl->res = res_ref(r); sl->kind = 1; sl->fmt = r->fmt;
            if (d9v_trace()) say("rtv %p -> resource %p %ux%u format %u", (void *)sl, (void *)r, r->w, r->h, r->fmt);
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
            if (f) { f->value = f->value > a[2] ? f->value : a[2]; }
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
            if (l->recording) vkEndCommandBuffer(l->cmd);
            vkResetCommandBuffer(l->cmd, 0);
            VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            if (vkBeginCommandBuffer(l->cmd, &bi) != VK_SUCCESS) {
                say("command list: vkBeginCommandBuffer failed");
                return E_FAIL;
            }
            l->recording = 1; l->nrt = 0; l->ds = 0;
            return 0;
        }
        case D12V_M_ID3D12GraphicsCommandList_Close:
            if (!l->recording) return 0;
            vkEndCommandBuffer(l->cmd);
            l->recording = 0;
            return 0;
        case D12V_M_ID3D12GraphicsCommandList_ResourceBarrier: {
            uint32_t n = (uint32_t)a[1];
            const uint8_t *p = (const uint8_t *)(uintptr_t)a[2];
            if (!l->recording) { say("ResourceBarrier outside a recording list"); return 0; }
            for (uint32_t i = 0; i < n; i++) {
                const uint8_t *b = p + (size_t)i * 32;
                if (rd32(b, 0) != 0) continue;             /* only a transition moves an image */
                image_to(l->cmd, (d12_res *)(uintptr_t)rd64(b, 8), layout_of(rd32(b, 24)));
            }
            return 0;
        }
        case D12V_M_ID3D12GraphicsCommandList_OMSetRenderTargets: {
            uint32_t n = (uint32_t)a[1];
            const uint64_t *hd = (const uint64_t *)(uintptr_t)a[2];
            l->nrt = 0;
            for (uint32_t i = 0; i < n && i < 8; i++) {
                d12_slot *sl = slot_of(l->dev, hd[i]);
                l->rt[i] = sl && sl->kind == 1 ? sl->res : 0;
                if (l->rt[i]) l->nrt = (int)i + 1;
            }
            l->ds = 0;
            if (a[4]) {
                d12_slot *sl = slot_of(l->dev, *(const uint64_t *)(uintptr_t)a[4]);
                l->ds = sl ? sl->res : 0;
            }
            return 0;
        }
        case D12V_M_ID3D12GraphicsCommandList_ClearRenderTargetView: {
            d12_slot *sl = slot_of(l->dev, a[1]);
            d12_res *r = sl ? sl->res : 0;
            if (!r) { say("ClearRenderTargetView: handle %llx names no slot of any heap", (unsigned long long)a[1]); return 0; }
            if (!l->recording) { say("ClearRenderTargetView outside a recording list"); return 0; }
            /* A clear writes the whole image, so it needs no render pass: it is a transfer, which
             * also means a program may clear a view it never bound as a target in this list. */
            image_to(l->cmd, r, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            VkClearColorValue cv = {{0, 0, 0, 0}};
            const float *col = (const float *)(uintptr_t)a[2];
            for (int i = 0; i < 4; i++) cv.float32[i] = col ? col[i] : 0.0f;
            VkImageSubresourceRange rg = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdClearColorImage(l->cmd, r->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cv, 1, &rg);
            if (d9v_trace()) say("clear %ux%u to %g %g %g %g", r->w, r->h,
                                 cv.float32[0], cv.float32[1], cv.float32[2], cv.float32[3]);
            return 0;
        }
        default: miss(iface, m); return E_NOTIMPL;
        }
    }
    case D12V_IF_ID3D12Fence: {
        d12_fence *f = (d12_fence *)o;
        switch (m) {
        case D12V_M_ID3D12Fence_GetCompletedValue: return f->value;
        case D12V_M_ID3D12Fence_SetEventOnCompletion: return 0;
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
        case D12V_M_ID3D12Resource_GetDesc:
            if (a[1]) memcpy((void *)(uintptr_t)a[1], r->desc, 56);
            return 0;
        default: miss(iface, m); return E_NOTIMPL;
        }
    }
    case D12V_IF_ID3D12DescriptorHeap: {
        d12_heap *h = (d12_heap *)o;
        switch (m) {
        case D12V_M_ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart:
            if (a[1]) *(uint64_t *)(uintptr_t)a[1] = (uint64_t)(uintptr_t)h->slots;
            return 0;
        case D12V_M_ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart:
            if (a[1]) *(uint64_t *)(uintptr_t)a[1] = h->gpu;
            return 0;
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
        default: miss(iface, m); return E_NOTIMPL;
        }
    }
    case D12V_IF_IDXGIFactory4: {
        switch (m) {
        case D12V_M_IDXGIFactory4_CreateSwapChainForHwnd: {
            d12_dev *d = 0;
            for (int i = 0; i < 1; i++) {
                d12_obj *q = (d12_obj *)(uintptr_t)a[1];
                if (q && q->hdr.kind == D12_QUEUE) d = ((d12_queue *)q)->dev;
            }
            if (!d) { say("CreateSwapChainForHwnd: the first argument is not a command queue"); return 0x80070057u; }
            d12_swap *s = swap_new(d, (void *)(uintptr_t)a[2], (const void *)(uintptr_t)a[3]);
            if (!s) return E_OUTOFMEMORY_;
            if (a[6]) *(void **)(uintptr_t)a[6] = s;
            return 0;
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
 */
int32_t d12v_serialize_root_signature(const void *d, uint32_t version, void **blob, void **err) {
    if (err) *err = 0;
    if (!blob || !d) return 0x80070057u;
    uint32_t np = rd32(d, 0), ns = rd32(d, 16), fl = rd32(d, 32);
    const void *pp = (const void *)(uintptr_t)rd64(d, 8);
    const void *sp = (const void *)(uintptr_t)rd64(d, 24);
    uint32_t psz = np * 32, ssz = ns * 52;
    uint32_t n = 36 + 8 + 24 + psz + ssz;
    uint8_t *b = calloc(1, n);
    if (!b) return E_OUTOFMEMORY_;
    memcpy(b, "DXBC", 4);
    b[20] = 1;                                 /* version */
    uint32_t total = n; memcpy(b + 24, &total, 4);
    uint32_t parts = 1; memcpy(b + 28, &parts, 4);
    uint32_t off = 36; memcpy(b + 32, &off, 4);
    memcpy(b + 36, "RTS0", 4);
    uint32_t *h = (uint32_t *)(b + 44);
    h[0] = version ? version : 1;
    h[1] = np;
    h[2] = 24;                                 /* parameters start this far into the part */
    h[3] = ns;
    uint32_t so = 24 + psz; h[4] = so;
    h[5] = fl;
    if (np && pp) for (uint32_t i = 0; i < np; i++) {
        /* a serialized parameter: type, visibility, then the union, which is what the descriptor
         * says - copied whole because a parameter is a fixed 32 bytes on both sides */
        uint32_t t = rd32(pp, i * 32ull), vis = rd32(pp, i * 32ull + 24);
        uint8_t *q = b + 44 + 24 + i * 32;
        memcpy(q, &t, 4); memcpy(q + 4, &vis, 4);
        memcpy(q + 8, (const char *)pp + i * 32ull + 8, 24);
    }
    if (ns && sp) memcpy(b + 44 + so, sp, ssz);
    d12_blob *o = obj_new(D12_BLOB, D12V_IF_ID3D10Blob, d12v_vt_ID3D10Blob, sizeof *o);
    if (!o) { free(b); return E_OUTOFMEMORY_; }
    o->p = b; o->n = n;
    *blob = o;
    return 0;
}
