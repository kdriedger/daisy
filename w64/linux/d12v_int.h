/* Direct3D 12 on Vulkan: the objects d12v.c and d12v_pipe.c both reach into.
 *
 * d12v.c owns the ABI - one thunk per vtable slot, dispatch, the miss list - and the parts of the
 * device every rung needs: memory, images, descriptor heaps, the queue, Present. d12v_pipe.c owns
 * what a *draw* needs: root signatures, pipeline state, vertex input, and the rendering scope.
 * Both answer calls for the same objects, so the objects are defined once, here, and each file
 * carries only the helpers it uses (say, rd32) as statics.
 *
 * Nothing in this header is visible to a program: it is the backend's own view of the objects whose
 * first eight bytes are the program's vtable pointer.
 */
#pragma once
#include "linux/d12v.h"

typedef struct { d9v_obj hdr; uint32_t iface; } d12_obj;

typedef struct d12_dev d12_dev;
typedef struct d12_swap d12_swap;
typedef struct d12_rs d12_rs;
typedef struct d12_pso d12_pso;

/* A resource: a buffer, or a two-dimensional image. `desc` is the program's D3D12_RESOURCE_DESC,
 * 56 bytes, kept byte for byte because Create*View and GetDesc read it back. `va` is the GPU virtual
 * address a vertex-buffer view names, and it is how the draw path finds this resource again. */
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
    d12_res *rnext;                    /* the device's live-resource list, for va lookups */
};

/* One descriptor. A CPU handle is the address of this slot, so `inc` is its size and a program's
 * arithmetic on its handles lands in the next slot with nothing else to keep in step. */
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
    d12_res *resv;                     /* every live resource, newest first */
    uint64_t next_va;
    uint64_t nodes;
};

typedef struct { d12_obj o; d12_dev *dev; } d12_queue;
typedef struct { d12_obj o; d12_dev *dev; } d12_alloc;
typedef struct { d12_obj o; d12_dev *dev; uint64_t value; uint64_t hint; } d12_fence;
typedef struct { d12_obj o; const void *p; uint64_t n; } d12_blob;
typedef struct { d12_obj o; d12_dev *dev; } d12_fac;

/* A root signature: the blob CreateRootSignature was handed, parsed as far as this backend uses it,
 * and the Vulkan pipeline layout every pipeline made under it shares. */
struct d12_rs {
    d12_obj o;
    d12_dev *dev;
    uint32_t nparams;
    uint32_t version;
    VkPipelineLayout layout;           /* 0 until a pipeline needs it */
    uint8_t *blob; uint32_t blobn;
};

/* One VkPipeline a PSO made, under the key of the strides and target formats it was built for. */
typedef struct { uint64_t key; VkPipeline p; } d12_pipe;

/* A pipeline state object.  Direct3D 12 hands the whole state over at creation, which is the shape
 * Vulkan wants - except for one thing it cannot know: the vertex strides, which Direct3D 12 supplies
 * per buffer when the list binds it.  So the descriptor is parsed and the shader modules made here,
 * and the VkPipeline is made at the first draw that binds the strides, keyed by them (and by the
 * topology and target formats, the other state a list can still change when the PSO did not). */
struct d12_pso {
    d12_obj o;
    d12_dev *dev;
    uint8_t desc[656];
    VkShaderModule vs, ps;             /* 0 when the blob was never recorded (the draw is dropped) */
    d12_rs *rs;
    uint32_t topo_type, nrt;
    uint32_t rtvfmt[8], dsvfmt;
    VkVertexInputAttributeDescription at[16]; int nat;
    uint32_t slot[16];                 /* each attribute's input slot, so the draw knows the strides */
    d12_pipe *pipes; int npipes;
};

/* A bound vertex buffer, as IASetVertexBuffers left it: the resource it came from, the byte offset
 * the view's GPU address names, and the stride the pipeline has to be built with. */
typedef struct { d12_res *res; uint64_t off; uint32_t stride, size; } d12_vb;

typedef struct d12_list {
    d12_obj o;
    d12_dev *dev;
    uint32_t type;
    VkCommandBuffer cmd;
    int recording;
    d12_res *rt[8]; int nrt;
    d12_res *ds;
    d12_pso *pso;
    d12_rs *rs;
    uint32_t topo;                     /* D3D_PRIMITIVE_TOPOLOGY from the list, 0 = the PSO's type */
    d12_vb vb[8]; int nvb;
    VkViewport vp[4]; int nvp;         /* RSSetViewports, already flipped for Vulkan */
    VkRect2D sc[4]; int nsc;
    int in_render;                     /* a rendering scope is open on this list's buffer */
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

/* ---- d12v.c, for d12v_pipe.c ---- */
void d12v_say(const char *fmt, ...);
/* the generated vtable for an interface, so a second file can make an object without a second copy
 * of 220 KB of thunks */
void *const *d12v_vtbl_of(const char *iface);
const void *d12v_iid_of(const char *iface);
uint32_t d12v_iface_number(const char *iface);
d12_slot *d12v_slot_of(d12_dev *d, uint64_t ptr);
void d12v_image_to(VkCommandBuffer cmd, d12_res *r, VkImageLayout to);
void d12v_res_link(d12_dev *d, d12_res *r);
d12_res *d12v_res_by_va(d12_dev *d, uint64_t va);

/* ---- d12v_pipe.c, for d12v.c ---- */
uint64_t d12v_root_signature_new(d12_dev *d, uint32_t node_mask, const void *blob, uint64_t n,
                                 const void *iid, void **out);
uint64_t d12v_pso_new(d12_dev *d, const void *desc, const void *iid, void **out);
int d12v_draw(d12_list *l, uint32_t nverts, uint32_t ninst, uint32_t first_vertex,
              uint32_t first_instance);
int d12v_draw_indexed(d12_list *l, uint32_t nindices, uint32_t ninst);
void d12v_scope_close(d12_list *l);
void d12v_pso_free(d12_pso *p);
void d12v_rs_free(d12_rs *r);
