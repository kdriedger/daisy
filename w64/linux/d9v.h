/* Direct3D 9 on Vulkan: the Linux backend.
 *
 * The Mac runtime answers d3d9 by generating Metal Shading Language and handing it to the Metal
 * driver. This one may not: a shader reaches this device as SPIR-V that was produced by a build-time
 * tool from bytecode a learn run recorded, so a program's pipeline is made from a blob in the binary
 * and nothing is compiled or translated while it runs (docs/PHASE5.md).
 *
 * Layout, mirroring the Metal backend's:
 *   d9v_core.c     the Vulkan device, image/buffer allocation, the frame, Present and its readback
 *   d9v_api.c      IDirect3D9: the adapter, its caps, and CreateDevice
 *   d9v_dev.c      IDirect3DDevice9: state, resources, Clear, BeginScene/EndScene/Present
 *   d9v_draw.c     DrawPrimitive*, vertex streams, the fixed-function pipeline, the pipeline cache
 *   d9v_vtbl.inc   generated: one thunk per vtable slot, from tools/d9v_ifaces.txt
 *
 * A Windows program only ever sees objects whose first 8 bytes are a pointer to one of those
 * generated tables, so every struct here starts with d9v_obj.
 */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
/* w64.h first: it defines _GNU_SOURCE and its own arc4random helpers, and glibc's stdlib.h would
   collide with them if it had been read first */
#include "w64.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>
#include "linux/lgui.h"

#define D3D_OK 0
#define D3DERR_INVALIDCALL 0x8876086Cu
#define D3DERR_NOTAVAILABLE 0x8876086Au
#define D3DERR_DEVICELOST 0x88760868u
#define D3DERR_OUTOFVIDEOMEMORY 0x8876017Cu
#define E_NOINTERFACE 0x80004002u
#define E_FAIL 0x80004005u
#define E_NOTIMPL 0x80004001u

enum { K_D3D = 1, K_DEV, K_TEX, K_SURF, K_VB, K_IB, K_DECL, K_VS, K_PS, K_SB, K_SWAP, K_QUERY, K_VOL, K_CUBE };

typedef struct d9v_obj { void **vtbl; uint32_t ref; uint32_t kind; } d9v_obj;

/* ---- the Vulkan device: one per process, opened by the first Direct3DCreate9 ---- */
typedef struct d9v_ctx {
    VkInstance inst;
    VkPhysicalDevice phys;
    VkDevice dev;
    VkQueue q;
    uint32_t qfam;
    VkPhysicalDeviceMemoryProperties mp;
    VkPhysicalDeviceProperties props;
    VkCommandPool pool;
    int ok;
} d9v_ctx;
extern d9v_ctx g_vk;
int d9v_open(void);                                   /* 1 on success; prints why on failure */
int d9v_trace(void);                                  /* DAISY_D3D_TRACE */

uint32_t d9v_memtype(uint32_t bits, VkMemoryPropertyFlags want);
VkFormat d9v_vkfmt(uint32_t d3dfmt);
void d9v_identity(float *m);
void d9v_matmul(float *o, const float *a, const float *b);
void d9v_barrier(VkCommandBuffer cb, VkImage img, VkImageAspectFlags asp, VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst);
VkImage d9v_image(uint32_t w, uint32_t h, VkFormat f, VkImageUsageFlags usage, VkDeviceMemory *mem);
VkImageView d9v_view(VkImage img, VkFormat f);
VkBuffer d9v_buffer(VkDeviceSize n, VkBufferUsageFlags usage, VkDeviceMemory *mem);
void d9v_free_image(VkImage *img, VkImageView *view, VkDeviceMemory *mem);
void d9v_one_shot(VkCommandBuffer *cb);               /* begin a command buffer for a transfer */
void d9v_submit(VkCommandBuffer cb);                  /* end, submit, wait */

/* ---- the device object ---- */
typedef struct d9v_res d9v_tex;            /* a texture is a d9v_res: the name marks the role */
typedef struct d9v_res d9v_res;

typedef struct d9v_dev {
    d9v_obj hdr;
    VkCommandBuffer cmd;
    VkBuffer rbuf; VkDeviceMemory rmem; void *rhost;
    VkImage img, dep; VkImageView imgv, depv; VkDeviceMemory imgm, depm;
    VkFormat vfmt, dfmt;
    int w, h;
    lgwin *win;
    int in_scene, open, scope, open_once, dirty;
    uint64_t frames;
    int rty;                                          /* render target is a surface the program made */
    uint32_t rt_obj;                                  /* that surface (0 = the swapchain's) */
    uint32_t rs[256];
    uint32_t tss[8][33], samp[8][14];
    d9v_res *tex[8];
    d9v_res *rt, *ds;
    /* transforms, as D3D stores them: row-major 4x4 */
    float world[16], view[16], proj[16], texm[8][16];
    float viewport[6];                                /* x, y, w, h, minz, maxz */
    int32_t scissor[4];
    float vsf[256][4], psf[224][4];
    int32_t vsi[16][4], psi[16][4];
    uint32_t vsb[16], psb[16];
    d9v_res *stream[16]; uint32_t stream_off[16], stream_stride[16];
    d9v_res *indices; uint32_t index_base, index_stride;
    d9v_res *decl, *vs, *ps;
    VkDescriptorSetLayout dsl;                        /* one set: constants + eight samplers */
    VkDescriptorPool dpool;
    VkSampler sampc[16]; uint32_t sampkey[16]; int nsamp;
    d9v_res *white;                                   /* 1x1 the stage reads when nothing is bound */
    uint32_t fvf;
    uint32_t vp[6];                                   /* viewport as the program set it */
    struct d9v_arena *arena; int narena;              /* staging: every upload this frame, appended */
    VkPipelineLayout playout;
    struct d9v_pipe *pipes; int npipes;
} d9v_dev;

/* Upload memory for one frame. The command buffer is not executed until Present, so a draw that
 * reused one buffer would have every vertex read the last copy written into it: each draw takes its
 * own slice of an arena instead, and the slices are only rewound once the frame has been submitted
 * and waited on. A frame that fills an arena starts another one, which keeps commands already
 * recorded pointing at memory that stays alive. */
typedef struct d9v_arena {
    VkBuffer buf; VkDeviceMemory mem; void *map; VkDeviceSize cap, used;
} d9v_arena;

/* one rendered pipeline: the fixed-function program for a FVF and the state that changes its shape */
struct d9v_pipe {
    uint64_t key;
    VkPipeline p;
};

typedef struct d9v_surf {                             /* an IDirect3DSurface9 */
    d9v_obj hdr;
    d9v_dev *dev;
    d9v_tex *tex;                                     /* the texture it is a level/face of, or 0 */
    uint32_t level, face;
    VkImage img; VkImageView view; VkDeviceMemory mem;
    VkFormat vfmt;
    uint32_t fmt, w, h;
    uint8_t *shadow; int pitch;                       /* CPU copy while the program holds a lock */
    int own;                                          /* owns img/view/mem (a render target or offscreen) */
} d9v_surf;

struct d9v_res {
    d9v_obj hdr;
    d9v_dev *dev;
    uint32_t fmt, usage, pool, w, h, d, levels, faces;
    VkImage img; VkImageView view; VkDeviceMemory mem; VkFormat vfmt; uint32_t bpp;
    d9v_surf *surf;                                   /* textures: level 0 surface chain */
    uint8_t *shadow; int pitch;
    uint32_t size, fvf; uint8_t *data;                /* vertex/index buffers */
    uint32_t *code; uint32_t ncode;                   /* shader bytecode as given */
    uint32_t nelem, stride; uint16_t *elems;          /* vertex declaration */
    int lockcount, lockoff, lockflags;
    const struct d9v_baked *baked;                    /* the SPIR-V this bytecode became at build time */
};

typedef struct d9v_surf d9v_surf;

/* An IDirect3DStateBlock9: a snapshot of the device state a program took with Capture and can put
 * back with Apply. Dear ImGui's DX9 backend takes one of these per draw list, so the state its draw
 * sets up cannot leak into the next program state or out of the frame. The snapshot is the same
 * arrays the device keeps, copied whole - a state block that captured axes of it selectively would
 * be a second definition of "the state" to keep in step. */
typedef struct d9v_sb {
    d9v_obj hdr;
    d9v_dev *dev;
    uint32_t type;                                    /* D3DSBT_ALL / _PIXELSTATE / _VERTEXSTATE */
    int captured;
    uint32_t rs[256], tss[8][33], samp[8][14];
    d9v_tex *tex[8];
    float world[16], view[16], proj[16], texm[8][16];
    float viewport[6];
    int32_t scissor[4];
    uint32_t fvf;
    d9v_res *decl, *vs, *ps;
    d9v_res *stream[16]; uint32_t stream_off[16], stream_stride[16];
    d9v_res *indices; uint32_t index_base, index_stride;
} d9v_sb;

/* a baked shader: hash of its bytecode -> SPIR-V, as tools/d9v_bake.py writes it into d9v_bake.inc */
typedef struct d9v_baked { uint64_t hash; const uint32_t *code; uint32_t n; int ps; const char *what; } d9v_baked;

/* ---- dispatch ---- */
uint64_t d9v_call(void *self, uint32_t iface, uint32_t idx, const uint64_t *a);
uint64_t d9v_api9_call(void *self, uint32_t idx, const uint64_t *a);
void *d9v_new(uint32_t iface, uint32_t kind, size_t bytes);
void d9v_identity(float *m);

#include "d9v_vtbl.inc"

/* d9v_api.c */
uint64_t d9v_d3d_new(void);
uint64_t d9v_d3d_obj(void);
void d9v_caps(uint32_t *c);
uint64_t d9v_create_device(const uint64_t *a);

/* d9v_dev.c */
int  d9v_dev_create(d9v_dev *d, const void *pp, uint64_t hwnd);
void d9v_dev_resize(d9v_dev *d, int w, int h);
void d9v_present(d9v_dev *d);
void d9v_frame_begin(d9v_dev *d);
void d9v_clear(d9v_dev *d, uint32_t flags, const int32_t *rect, uint32_t color, float z, uint32_t stencil);

/* d9v_state.c */
void d9v_dev_reset(d9v_dev *d, const void *pp);
void d9v_set_transform(d9v_dev *d, uint32_t t, const float *m);
const float *d9v_get_transform(d9v_dev *d, uint32_t t);
void d9v_set_texture(d9v_dev *d, uint32_t stage, uintptr_t tex);
uint64_t d9v_get_texture(d9v_dev *d, uint32_t stage);
uint64_t d9v_set_stream(d9v_dev *d, uint32_t n, uintptr_t vb, uint32_t off, uint32_t stride);
uint64_t d9v_vb_new(d9v_dev *d, const uint64_t *a);
uint64_t d9v_ib_new(d9v_dev *d, const uint64_t *a);
uint64_t d9v_decl_new(d9v_dev *d, const uint64_t *a);
uint64_t d9v_buf_call(void *self, uint32_t idx, const uint64_t *a);
uint64_t d9v_decl_call(void *self, uint32_t idx, const uint64_t *a);
uint64_t d9v_set_indices(d9v_dev *d, uintptr_t ib);
uint64_t d9v_sb_new(d9v_dev *d, uint32_t type);
uint64_t d9v_sb_call(void *self, uint32_t idx, const uint64_t *a);
uint64_t d9v_create_texture(d9v_dev *d, const uint64_t *a);
uint64_t d9v_create_buffer(d9v_dev *d, int ib, const uint64_t *a);
uint64_t d9v_res_lock(d9v_res *r, uint32_t off, uint32_t size, uint32_t flags, uint64_t *pp);

/* d9v_shader.c */
uint64_t d9v_create_texture(d9v_dev *d, const uint64_t *a);
uint64_t d9v_tex_call(void *self, uint32_t idx, const uint64_t *a);
uint64_t d9v_surf_call(void *self, uint32_t idx, const uint64_t *a);
uint64_t d9v_shader_new(d9v_dev *d, int ps, const uint64_t *a);
uint64_t d9v_shader_call(void *self, uint32_t idx, const uint64_t *a);
VkDescriptorSetLayout d9v_desc_layout(d9v_dev *d);
VkDescriptorSet d9v_desc_new(d9v_dev *d, VkBuffer cbuf, VkDeviceSize coff, d9v_res **tex);
VkImageView d9v_tex_view(d9v_dev *d, d9v_res *t);
void d9v_tex_upload(d9v_res *t);
int d9v_build_constants(d9v_dev *d, VkBuffer *buf, VkDeviceSize *off);

/* d9v_draw.c */
int d9v_stage(d9v_dev *d, const void *p, VkDeviceSize n, VkBuffer *buf, VkDeviceSize *off, void **map);
void d9v_scope_open(d9v_dev *d);
void d9v_scope_close(d9v_dev *d);
uint64_t d9v_draw_prim(d9v_dev *d, int kind, uint32_t start, uint32_t count);
uint64_t d9v_draw_indexed(d9v_dev *d, int kind, int32_t basevert, uint32_t minindex, uint32_t numverts, uint32_t start, uint32_t count);
uint64_t d9v_draw_up(d9v_dev *d, int kind, uint32_t count, const void *verts, uint32_t stride);
uint64_t d9v_draw_indexed_up(d9v_dev *d, int kind, uint32_t minindex, uint32_t numverts, uint32_t count, const void *idx, uint32_t idxfmt, const void *verts, uint32_t stride);
