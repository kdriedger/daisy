/* The Vulkan device under Direct3D 9: one instance, one device, one command buffer.
 *
 * No surface and no swapchain: a D3D9 back buffer is an image this file owns, and Present reads it
 * back and hands the pixels to the SDL window the phase-4 platform layer already presents. That is
 * also what makes the tests possible - the frame a desktop sees is the frame pngcheck.py reads.
 *
 * One frame is one command buffer, submitted and waited on at Present. Correct before fast: a demo
 * that runs at 20 fps does not need three frames in flight, and a wait here is the difference
 * between a race that shows up once a week and no race at all.
 */
#include "linux/d9v.h"
#include <stdarg.h>

d9v_ctx g_vk;

int d9v_trace(void) { static int t = -1; if (t < 0) t = getenv("DAISY_D3D_TRACE") != 0; return t; }

static void say(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    fputs("d3d9: ", stderr); vfprintf(stderr, fmt, ap); fputc('\n', stderr);
    va_end(ap);
}

uint32_t d9v_memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < g_vk.mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (g_vk.mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

int d9v_open(void) {
    if (g_vk.ok) return 1;
    if (g_vk.inst) return 0;                       /* a previous attempt failed: do not spin on it */

    VkApplicationInfo ai = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    ai.pApplicationName = "daisy";
    ai.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &ai;
    VkResult r = vkCreateInstance(&ici, 0, &g_vk.inst);
    if (r != VK_SUCCESS) { say("vkCreateInstance: %d", r); g_vk.inst = 0; return 0; }

    uint32_t n = 0;
    vkEnumeratePhysicalDevices(g_vk.inst, &n, 0);
    if (!n) { say("no Vulkan device (is a driver installed?)"); return 0; }
    VkPhysicalDevice pd[16];
    if (n > 16) n = 16;
    vkEnumeratePhysicalDevices(g_vk.inst, &n, pd);
    /* a real GPU over a software rasteriser, a discrete one over an integrated one: the same order a
       game's own adapter enumeration would pick, and tests can still force lavapipe with
       VK_ICD_FILENAMES when that is what they mean to exercise */
    int best = -1, bestscore = -1;
    for (uint32_t i = 0; i < n; i++) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(pd[i], &p);
        int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 300 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 200
                  : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU ? 100 : 10;
        if (p.apiVersion < VK_API_VERSION_1_3) score = 0;
        if (d9v_trace()) say("device %u: %s type %d api %u.%u score %d", i, p.deviceName, p.deviceType,
                             VK_VERSION_MAJOR(p.apiVersion), VK_VERSION_MINOR(p.apiVersion), score);
        if (score > bestscore) { bestscore = score; best = (int)i; }
    }
    if (best < 0) { say("no Vulkan 1.3 device: dynamic rendering is what Present is built on"); return 0; }
    g_vk.phys = pd[best];
    vkGetPhysicalDeviceProperties(g_vk.phys, &g_vk.props);
    vkGetPhysicalDeviceMemoryProperties(g_vk.phys, &g_vk.mp);

    uint32_t qn = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(g_vk.phys, &qn, 0);
    VkQueueFamilyProperties *qf = calloc(qn ? qn : 1, sizeof *qf);
    vkGetPhysicalDeviceQueueFamilyProperties(g_vk.phys, &qn, qf);
    g_vk.qfam = UINT32_MAX;
    for (uint32_t i = 0; i < qn; i++) if ((qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && qf[i].queueCount) { g_vk.qfam = i; break; }
    free(qf);
    if (g_vk.qfam == UINT32_MAX) { say("%s has no graphics queue", g_vk.props.deviceName); return 0; }

    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = g_vk.qfam; qci.queueCount = 1; qci.pQueuePriorities = &prio;
    VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    f13.dynamicRendering = VK_TRUE;
    f13.synchronization2 = VK_FALSE;
    VkPhysicalDeviceFeatures f10 = {0};
    f10.fillModeNonSolid = VK_TRUE;
    f10.wideLines = VK_TRUE;
    VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.pNext = &f13; dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;
    dci.pEnabledFeatures = &f10;
    r = vkCreateDevice(g_vk.phys, &dci, 0, &g_vk.dev);
    if (r != VK_SUCCESS) { say("vkCreateDevice: %d", r); return 0; }
    vkGetDeviceQueue(g_vk.dev, g_vk.qfam, 0, &g_vk.q);

    VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = g_vk.qfam;
    if (vkCreateCommandPool(g_vk.dev, &pci, 0, &g_vk.pool) != VK_SUCCESS) { say("vkCreateCommandPool failed"); return 0; }

    VkPhysicalDeviceMemoryProperties *mp = &g_vk.mp;
    (void)mp;
    g_vk.ok = 1;
    if (d9v_trace()) say("Vulkan device: %s (%u.%u), queue family %u", g_vk.props.deviceName,
                         VK_VERSION_MAJOR(g_vk.props.apiVersion), VK_VERSION_MINOR(g_vk.props.apiVersion), g_vk.qfam);
    return 1;
}

VkImage d9v_image(uint32_t w, uint32_t h, VkFormat f, VkImageUsageFlags usage, VkDeviceMemory *mem) {
    if (!w) w = 1;
    if (!h) h = 1;
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = f; ci.extent.width = w; ci.extent.height = h; ci.extent.depth = 1;
    ci.mipLevels = 1; ci.arrayLayers = 1; ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = usage;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImage img;
    if (vkCreateImage(g_vk.dev, &ci, 0, &img) != VK_SUCCESS) { say("vkCreateImage %ux%u", w, h); return 0; }
    VkMemoryRequirements mr;
    vkGetImageMemoryRequirements(g_vk.dev, img, &mr);
    VkMemoryAllocateInfo mi = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mi.allocationSize = mr.size;
    mi.memoryTypeIndex = d9v_memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mi.memoryTypeIndex == UINT32_MAX) mi.memoryTypeIndex = d9v_memtype(mr.memoryTypeBits, 0);
    if (vkAllocateMemory(g_vk.dev, &mi, 0, mem) != VK_SUCCESS) { say("vkAllocateMemory %llu", (unsigned long long)mr.size); return 0; }
    vkBindImageMemory(g_vk.dev, img, *mem, 0);
    return img;
}

VkImageView d9v_view(VkImage img, VkFormat f) {
    VkImageViewCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    ci.image = img; ci.viewType = VK_IMAGE_VIEW_TYPE_2D; ci.format = f;
    ci.subresourceRange.aspectMask = (f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_D32_SFLOAT || f == VK_FORMAT_D16_UNORM)
        ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    ci.subresourceRange.levelCount = 1; ci.subresourceRange.layerCount = 1;
    VkImageView v;
    if (vkCreateImageView(g_vk.dev, &ci, 0, &v) != VK_SUCCESS) { say("vkCreateImageView"); return 0; }
    return v;
}

VkBuffer d9v_buffer(VkDeviceSize n, VkBufferUsageFlags usage, VkDeviceMemory *mem) {
    if (!n) n = 4;
    VkBufferCreateInfo ci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    ci.size = n; ci.usage = usage; ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer b;
    if (vkCreateBuffer(g_vk.dev, &ci, 0, &b) != VK_SUCCESS) { say("vkCreateBuffer %llu", (unsigned long long)n); return 0; }
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(g_vk.dev, b, &mr);
    VkMemoryAllocateInfo mi = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mi.allocationSize = mr.size;
    mi.memoryTypeIndex = d9v_memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (mi.memoryTypeIndex == UINT32_MAX) mi.memoryTypeIndex = d9v_memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    if (vkAllocateMemory(g_vk.dev, &mi, 0, mem) != VK_SUCCESS) { say("vkAllocateMemory (buffer) %llu", (unsigned long long)mr.size); return 0; }
    vkBindBufferMemory(g_vk.dev, b, *mem, 0);
    return b;
}

void d9v_free_image(VkImage *img, VkImageView *view, VkDeviceMemory *mem) {
    if (view && *view) { vkDestroyImageView(g_vk.dev, *view, 0); *view = 0; }
    if (img && *img) { vkDestroyImage(g_vk.dev, *img, 0); *img = 0; }
    if (mem && *mem) { vkFreeMemory(g_vk.dev, *mem, 0); *mem = 0; }
}

void d9v_one_shot(VkCommandBuffer *cb) {
    VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = g_vk.pool; ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount = 1;
    vkAllocateCommandBuffers(g_vk.dev, &ai, cb);
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(*cb, &bi);
}

void d9v_submit(VkCommandBuffer cb) {
    vkEndCommandBuffer(cb);
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1; si.pCommandBuffers = &cb;
    vkQueueSubmit(g_vk.q, 1, &si, 0);
    vkQueueWaitIdle(g_vk.q);
    vkFreeCommandBuffers(g_vk.dev, g_vk.pool, 1, &cb);
}

/* a barrier for one image between two layouts, outside a render scope */
void d9v_barrier(VkCommandBuffer cb, VkImage img, VkImageAspectFlags asp, VkImageLayout from, VkImageLayout to,
                 VkAccessFlags src, VkAccessFlags dst) {
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout = from; b.newLayout = to;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange.aspectMask = asp; b.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
    b.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
    b.srcAccessMask = src; b.dstAccessMask = dst;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &b);
}
