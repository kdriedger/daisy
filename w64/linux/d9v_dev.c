/* IDirect3DDevice9 on Vulkan: the frame, the render target, Clear, and the state the program sets.
 *
 * The frame is a command buffer opened by the first thing that needs it in a frame (a Clear or a
 * draw) and closed by Present, which reads the back buffer back into the SDL window's pixels. A
 * render scope is opened lazily too, so Clear can be called before BeginScene or between draws, as
 * the API allows, without a render pass object to hold it open.
 */
#include "linux/d9v.h"
#include <stdarg.h>

static void say(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    fputs("d3d9: ", stderr); vfprintf(stderr, fmt, ap); fputc('\n', stderr);
    va_end(ap);
}

typedef struct { d9v_obj hdr; d9v_dev *dev; } d9v_devh;

VkFormat d9v_vkfmt(uint32_t f) {
    switch (f) {
    case 20: case 21: case 22: return VK_FORMAT_B8G8R8A8_UNORM;   /* R8G8B8 (alpha ignored), A8R8G8B8, X8R8G8B8 */
    case 26: return VK_FORMAT_B4G4R4A4_UNORM_PACK16;               /* A4R4G4B4 */
    case 23: return VK_FORMAT_R5G6B5_UNORM_PACK16;
    case 24: case 25: return VK_FORMAT_A1R5G5B5_UNORM_PACK16;
    case 28: return VK_FORMAT_R8_UNORM;                            /* A8: one byte, the alpha */
    case 32: return VK_FORMAT_R8G8B8A8_UNORM;                      /* A8B8G8R8: bytes in R,G,B,A order */
    case 50: return VK_FORMAT_R8_UNORM;                            /* L8 */
    case 51: return VK_FORMAT_R8G8_UNORM;                          /* A8L8 */
    case 75: return VK_FORMAT_D24_UNORM_S8_UINT;
    case 80: return VK_FORMAT_D16_UNORM;
    case 71: case 77: return VK_FORMAT_D32_SFLOAT;
    default: return VK_FORMAT_UNDEFINED;
    }
}

/* the pending frame: one command buffer, opened on demand */
static void frame_open(d9v_dev *d) {
    if (d->open) return;
    VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = g_vk.pool; ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount = 1;
    vkAllocateCommandBuffers(g_vk.dev, &ai, &d->cmd);
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(d->cmd, &bi);
    /* the back buffer starts undefined; every frame after the first finds it a colour attachment, which is
       where Present leaves it */
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout = d->open_once ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
    b.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = d->img;
    b.subresourceRange = (VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    b.srcAccessMask = 0; b.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    vkCmdPipelineBarrier(d->cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &b);
    if (d->depv) {
        /* the depth buffer has the same first-use problem and one more: nothing else ever moves it,
           so without this barrier every frame renders against an image in an undefined layout */
        VkImageMemoryBarrier db = b;
        db.image = d->dep;
        db.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
        db.oldLayout = d->open_once ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
        db.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        db.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
        vkCmdPipelineBarrier(d->cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &db);
    }
    d->open_once = 1;
    d->open = 1;
    /* the previous frame was submitted and waited on before its command buffer was freed, so the
       upload arenas it read from are free to be written again */
    for (int i = 0; i < d->narena; i++) d->arena[i].used = 0;
}

void d9v_scope_open(d9v_dev *d) {
    if (d->scope) return;
    frame_open(d);
    VkRenderingAttachmentInfo ca = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    ca.imageView = d->imgv; ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ca.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingAttachmentInfo da = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    if (d->depv) {
        da.imageView = d->depv; da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        da.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; da.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    }
    VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = (VkRect2D){{0, 0}, {(uint32_t)d->w, (uint32_t)d->h}};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1; ri.pColorAttachments = &ca;
    if (d->depv) { ri.pDepthAttachment = &da; }
    vkCmdBeginRendering(d->cmd, &ri);
    d->scope = 1;
}

void d9v_scope_close(d9v_dev *d) {
    if (!d->scope) return;
    vkCmdEndRendering(d->cmd);
    d->scope = 0;
}

void d9v_dev_resize(d9v_dev *d, int w, int h) {
    if (w <= 0) w = 1;
    if (h <= 0) h = 1;
    if (w == d->w && h == d->h && d->img) return;
    if (d->open) { d9v_scope_close(d); vkEndCommandBuffer(d->cmd); vkFreeCommandBuffers(g_vk.dev, g_vk.pool, 1, &d->cmd); d->open = 0; }
    d9v_free_image(&d->img, &d->imgv, &d->imgm);
    d9v_free_image(&d->dep, &d->depv, &d->depm);
    d->w = w; d->h = h;
    d->img = d9v_image(w, h, d->vfmt, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &d->imgm);
    d->imgv = d9v_view(d->img, d->vfmt);
    if (d->dfmt) {
        d->dep = d9v_image(w, h, d->dfmt, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, &d->depm);
        d->depv = d9v_view(d->dep, d->dfmt);
    }
    if (d->rbuf) { vkDestroyBuffer(g_vk.dev, d->rbuf, 0); vkFreeMemory(g_vk.dev, d->rmem, 0); }
    d->rbuf = d9v_buffer((VkDeviceSize)w * h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &d->rmem);
    vkMapMemory(g_vk.dev, d->rmem, 0, VK_WHOLE_SIZE, 0, &d->rhost);
    d->open_once = 0;
}

int d9v_dev_create(d9v_dev *d, const void *pp, uint64_t hwnd) {
    const uint32_t *p = pp;
    /* D3DPRESENT_PARAMETERS, 64-bit: the HWND is 8 bytes at dword 7, so the tail shifts by one */
    uint32_t bw = p[0], bh = p[1], bfmt = p[2];
    uint64_t phwnd;
    memcpy(&phwnd, (const uint8_t *)pp + 32, 8);        /* HWND is 8-aligned, after seven dwords */
    uint32_t autods = *(const uint32_t *)((const uint8_t *)pp + 44);
    uint32_t dsfmt = *(const uint32_t *)((const uint8_t *)pp + 48);
    if (!phwnd) phwnd = hwnd;
    d->win = phwnd ? lg_win((void *)(uintptr_t)phwnd) : 0;
    int cw = 0, ch = 0;
    if (d->win) lg_client_size(d->win, &cw, &ch);
    if (!bw) bw = cw ? cw : 640;
    if (!bh) bh = ch ? ch : 480;
    d->vfmt = bfmt ? d9v_vkfmt(bfmt) : VK_FORMAT_B8G8R8A8_UNORM;
    if (d->vfmt == VK_FORMAT_UNDEFINED) d->vfmt = VK_FORMAT_B8G8R8A8_UNORM;
    d->dfmt = autods ? d9v_vkfmt(dsfmt) : 0;
    if (d->dfmt == VK_FORMAT_UNDEFINED) d->dfmt = VK_FORMAT_D24_UNORM_S8_UINT;
    /* defaults, as a fresh device has them: depth test and write on, cull back faces (clockwise front),
       lighting off, no blend, less-or-equal depth function */
    d->rs[7] = 1;    /* D3DRS_ZENABLE */
    d->rs[14] = 1;   /* D3DRS_ZWRITEENABLE */
    d->rs[22] = 3;   /* D3DRS_CULLMODE = D3DCULL_CCW */
    d->rs[137] = 0;  /* D3DRS_LIGHTING */
    d->rs[27] = 0;   /* D3DRS_ALPHABLENDENABLE = FALSE */
    d->rs[19] = 2;   /* D3DRS_SRCBLEND = ONE */
    d->rs[20] = 1;   /* D3DRS_DESTBLEND = ZERO */
    d->rs[23] = 4;   /* D3DRS_ZFUNC = LESSEQUAL */
    d->rs[24] = 0;   /* D3DRS_ALPHAREF */
    d->rs[25] = 8;   /* D3DRS_ALPHAFUNC = ALWAYS */
    d->rs[168] = 0xF; /* D3DRS_COLORWRITEENABLE = all four channels */
    d->rs[174] = 0;  /* D3DRS_SCISSORTESTENABLE = FALSE */
    for (int i = 0; i < 8; i++) {
        /* stage 0 blends the texture with the vertex colour; stages 1..7 are off (DISABLE) */
        d->tss[i][1] = i == 0 ? 4 : 1;   /* D3DTSS_COLOROP: MODULATE, then DISABLE */
        d->tss[i][4] = i == 0 ? 2 : 1;   /* D3DTSS_ALPHAOP: SELECTARG1, then DISABLE */
        d->tss[i][2] = 2;                /* D3DTSS_COLORARG1 = D3DTA_TEXTURE */
        d->tss[i][3] = 0;                /* D3DTSS_COLORARG2 = D3DTA_DIFFUSE */
        d->tss[i][5] = 2;                /* D3DTSS_ALPHAARG1 = D3DTA_TEXTURE */
        d->tss[i][6] = 0;                /* D3DTSS_ALPHAARG2 = D3DTA_DIFFUSE */
        d->samp[i][6] = 3;               /* D3DSAMP_MINFILTER = D3DTEXF_LINEAR */
        d->samp[i][5] = 3;               /* D3DSAMP_MAGFILTER = D3DTEXF_LINEAR */
        d->samp[i][7] = 1;               /* D3DSAMP_MIPFILTER = D3DTEXF_POINT */
        d->samp[i][1] = 1;               /* D3DSAMP_ADDRESSU = D3DTADDRESS_WRAP */
        d->samp[i][2] = 1;               /* D3DSAMP_ADDRESSV */
        d->samp[i][3] = 1;               /* D3DSAMP_ADDRESSW */
    }
    d9v_dev_resize(d, (int)bw, (int)bh);
    if (!d->img || !d->imgv) return 0;
    d9v_identity(d->world); d9v_identity(d->view); d9v_identity(d->proj);
    for (int i = 0; i < 8; i++) d9v_identity(d->texm[i]);
    d->viewport[0] = 0; d->viewport[1] = 0; d->viewport[2] = (float)d->w; d->viewport[3] = (float)d->h;
    d->viewport[4] = 0.0f; d->viewport[5] = 1.0f;
    d->scissor[0] = d->scissor[1] = 0; d->scissor[2] = d->w; d->scissor[3] = d->h;
    return 1;
}

void d9v_frame_begin(d9v_dev *d) { frame_open(d); }

void d9v_clear(d9v_dev *d, uint32_t flags, const int32_t *rect, uint32_t color, float z, uint32_t stencil) {
    if (!d->img) return;
    d9v_scope_open(d);
    int32_t r[4] = {0, 0, d->w, d->h};
    if (rect) memcpy(r, rect, sizeof r);
    /* D3D's clear rect is inclusive; Vulkan's is exclusive-in-width/height */
    int x = r[0] < 0 ? 0 : r[0], y = r[1] < 0 ? 0 : r[1];
    int w = (r[2] - r[0] + 1), h = (r[3] - r[1] + 1);
    if (x + w > d->w) w = d->w - x;
    if (y + h > d->h) h = d->h - y;
    if (w <= 0 || h <= 0) return;
    VkClearAttachment ca[2];
    uint32_t n = 0;
    if (flags & 1) {   /* D3DCLEAR_TARGET */
        ca[n].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; ca[n].colorAttachment = 0;
        ca[n].clearValue.color = (VkClearColorValue){{((color >> 16) & 0xff) / 255.0f, ((color >> 8) & 0xff) / 255.0f,
                                                     (color & 0xff) / 255.0f, ((color >> 24) & 0xff) / 255.0f}};
        n++;
    }
    if ((flags & 6) && d->depv) {   /* D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL */
        ca[n].aspectMask = (flags & 2 ? VK_IMAGE_ASPECT_DEPTH_BIT : 0) | (flags & 4 ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
        ca[n].colorAttachment = 0;
        ca[n].clearValue.depthStencil = (VkClearDepthStencilValue){z, stencil};
        n++;
    }
    if (!n) return;
    VkClearRect cr = {{{x, y}, {(uint32_t)w, (uint32_t)h}}, 0, 1};
    vkCmdClearAttachments(d->cmd, n, ca, 1, &cr);
}

void d9v_present(d9v_dev *d) {
    if (!d->img) return;
    frame_open(d);
    d9v_scope_close(d);
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = d->img;
    b.subresourceRange = (VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    b.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT; b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(d->cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &b);
    VkBufferImageCopy cp = {0};
    cp.imageSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    cp.imageExtent = (VkExtent3D){(uint32_t)d->w, (uint32_t)d->h, 1};
    vkCmdCopyImageToBuffer(d->cmd, d->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, d->rbuf, 1, &cp);
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    b.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    b.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT; b.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    vkCmdPipelineBarrier(d->cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &b);

    VkCommandBuffer cb = d->cmd;
    vkEndCommandBuffer(cb);
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1; si.pCommandBuffers = &cb;
    vkQueueSubmit(g_vk.q, 1, &si, 0);
    vkQueueWaitIdle(g_vk.q);
    vkFreeCommandBuffers(g_vk.dev, g_vk.pool, 1, &cb);
    d->open = 0; d->cmd = 0;
    /* the queue has been waited on, so every descriptor set this frame allocated is idle too */
    if (d->dpool) vkResetDescriptorPool(g_vk.dev, d->dpool, 0);

    /* B8G8R8A8 in memory is A,R,G,B by dword: exactly the 0xAARRGGBB this layer's surfaces use */
    if (d->win) lp_frame_argb(d->win, d->rhost, d->w, d->h);
    else lp_frame_snap(d->rhost, d->w, d->h);     /* no window: the frame still has to reach a shot */
    if (d9v_trace()) {
        /* A frame the GPU dropped shows up here and nowhere else: the command stream can be
         * identical and the pixels still differ, so the readback itself has to be compared. */
        const uint8_t *b = (const uint8_t *)d->rhost;
        size_t nb = (size_t)d->w * d->h * 4;
        uint32_t h1 = 2166136261u, h2 = 0;
        for (size_t i = 0; i < nb; i++) { h1 = (h1 ^ b[i]) * 16777619u; h2 = (h2 + b[i]) * 16777619u; }
        say("frame %ld readback fnv %08x/%08x", (long)d->frames + 1, h1, h2);
    }
    d->frames++;
}
