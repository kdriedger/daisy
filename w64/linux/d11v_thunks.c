/* d3d11.dll and dxgi.dll on the Linux host: the entry points a program imports by name.
 *
 * Everything after the first call travels through the COM vtables (d11v_vtbl.inc), which is why
 * this file is short on purpose - on Windows every other export is reached from an interface
 * pointer a creation call returned.
 */
#include "linux/d11v.h"
#include "linux/d11v_hlsl.inc"     /* the source hashes D3DCompile answers from */
#include <sys/stat.h>

/* The Direct3D 12 lane's HLSL bake: d3dcompiler_47.dll is one DLL for both lanes and its D3DCompile
 * thunk is registered here, so this is where a Direct3D 12 program's source is answered from that
 * lane's table (w64/linux/d12v_thunks.c). */
int d12v_hlsl_answer(uint64_t h, void **code);

W64(d3d11, D3D11CreateDevice, int32_t, const void *adapter, uint32_t drvtype, const void *software,
    uint32_t flags, const uint32_t *levels, uint32_t nlevels, uint32_t sdkver, void **dev,
    uint32_t *outfl, void **ctx) {
    return d11v_create_device(adapter, drvtype, software, flags, levels, nlevels, sdkver,
                              (d11v_dev **)dev, outfl, (d11v_ctxobj **)ctx);
}

W64(d3d11, D3D11CreateDeviceAndSwapChain, int32_t, const void *adapter, uint32_t drvtype,
    const void *software, uint32_t flags, const uint32_t *levels, uint32_t nlevels, uint32_t sdkver,
    const void *sdesc, void **swap, void **dev, uint32_t *outfl, void **ctx) {
    return d11v_create_device_swap(adapter, drvtype, software, flags, levels, nlevels, sdkver, sdesc,
                                   (d11v_swap **)swap, (d11v_dev **)dev, outfl, (d11v_ctxobj **)ctx);
}

/* ---- d3dcompiler_47.dll: D3DCompile is answered from a bake, never by a compiler ---------------
 * A Direct3D 11 program's shaders can arrive as HLSL text and a compile call. This lane may not
 * compile anything while a program runs, so text is treated the way f3 treats bytecode: a run with
 * DAISY_LEARN_DIR set writes each (source, entry, target) down, a build assembles that source once
 * into DXBC and bakes that to SPIR-V, and the table keyed by the hash of the same three answers the
 * call at run time.
 *
 * What it must not do is what the loader's missing stub did: answer S_OK with a null blob. A
 * program checks FAILED(hr), the check passes, and it calls Release through nothing -
 * imgui_impl_dx11 segfaulted at imgui-dx11.exe+0xd22f1 exactly that way. Source no bake knows is
 * E_FAIL, traced with the hash the bake needs.
 */
#define DAISY_E_FAIL     0x80004005u
#define DAISY_E_NOTIMPL  0x80004001u

static uint64_t hlsl_mix(uint64_t h, const void *p, uint64_t n) {
    for (const uint8_t *b = (const uint8_t *)p, *e = b + n; b < e; b++) {
        h ^= *b;
        h *= 0x100000001b3ull;
    }
    return h;
}

/* ---- the ID3DBlob a successful compile hands back ----------------------------------------------
 * The bytes are the bake's own DXBC, never a copy of something made at run time, so the program's
 * blob and CreateVertexShader's lookup are the same bytes by construction.  The object is the
 * whole of ID3DBlob: IUnknown and the two accessors, and a program that Release()s it gets its
 * four methods answered rather than a jump through a null table.
 */
typedef struct { void **vt; uint32_t ref; const unsigned char *data; uint64_t n; } d11v_blob;

static uint64_t WINAPI64 blob_qi(void *s, const void *iid, void **out) {
    (void)s; (void)iid;
    if (out) *out = 0;
    return 0x80004002u;                                    /* E_NOINTERFACE: nothing QIs a blob */
}
static uint64_t WINAPI64 blob_addref(void *s) { return ++((d11v_blob *)s)->ref; }
static uint64_t WINAPI64 blob_release(void *s) {
    d11v_blob *b = (d11v_blob *)s;
    if (--b->ref) return b->ref;
    free(b);
    return 0;
}
static void *WINAPI64 blob_ptr(void *s) { return (void *)((d11v_blob *)s)->data; }
static uint64_t WINAPI64 blob_size(void *s) { return ((d11v_blob *)s)->n; }

static void *const d11v_blob_vt[] = {(void *)blob_qi, (void *)blob_addref, (void *)blob_release,
                                     (void *)blob_ptr, (void *)blob_size};

W64(d3dcompiler_47, D3DCompile, int32_t, const void *src, uint64_t n, const char *name,
    const void *defines, void *include, const char *entry, const char *target, uint32_t flags1,
    uint32_t flags2, void **code, void **errs) {
    (void)name; (void)defines; (void)include; (void)flags1; (void)flags2;
    if (code) *code = 0;
    if (errs) *errs = 0;
    if (!src || !n || !entry || !target) return (int32_t)E_INVALIDARG;
    uint64_t h = 0xcbf29ce484222325ull;
    h = hlsl_mix(h, entry, strlen(entry) + 1);
    h = hlsl_mix(h, target, strlen(target) + 1);
    h = hlsl_mix(h, src, n);
    /* the bake first: a source it saw is answered with the DXBC assembled from it at build time */
    for (size_t i = 0; i < sizeof(d11v_hlsl_baked) / sizeof(d11v_hlsl_baked[0]); i++) {
        if (d11v_hlsl_baked[i].hash != h) continue;
        if (!code) return (int32_t)E_INVALIDARG;
        d11v_blob *b = calloc(1, sizeof *b);
        if (!b) return (int32_t)E_OUTOFMEMORY;
        b->vt = (void **)d11v_blob_vt; b->ref = 1;
        b->data = d11v_hlsl_baked[i].data; b->n = d11v_hlsl_baked[i].len;
        *code = b;
        fprintf(stderr, "d3d11: D3DCompile %s (%s) hash %016llx from the bake (%s, %u bytes)\n",
                entry, target, (unsigned long long)h, d11v_hlsl_baked[i].name,
                d11v_hlsl_baked[i].len);
        return 0;
    }
    {
        void *b = 0;
        int hit = d12v_hlsl_answer(h, &b);
        if (hit < 0) return (int32_t)E_OUTOFMEMORY;
        if (hit > 0) { *code = b; return 0; }      /* a Direct3D 12 source, from that lane's bake */
    }
    const char *dir = getenv("DAISY_LEARN_DIR");
    if (dir && *dir) {
        mkdir(dir, 0755);
        char path[512];
        snprintf(path, sizeof path, "%s/%016llx.hlsl", dir, (unsigned long long)h);
        FILE *f = fopen(path, "wb");
        if (f) {
            uint32_t n32 = n > 0xffffffffu ? 0xffffffffu : (uint32_t)n;
            fprintf(f, "DAISY-HLSL 1\nentry %s\ntarget %s\nbytes %u\n", entry, target, n32);
            fwrite(src, 1, n32, f);
            fclose(f);
            fprintf(stderr, "d3d11: learned HLSL %016llx (%s %s, %u bytes) in %s\n",
                    (unsigned long long)h, entry, target, n32, path);
        } else {
            fprintf(stderr, "d3d11: cannot write %s\n", path);
        }
    }
    fprintf(stderr, "d3d11: D3DCompile %s (%s) hash %016llx has no blob in the bake: nothing is "
                    "compiled at run time, so this source is E_FAIL\n",
            entry, target, (unsigned long long)h);
    return (int32_t)DAISY_E_FAIL;
}

/* the blob object a successful compile would hand back: not built yet, and saying so is the honest
 * answer a program can act on */
W64(d3dcompiler_47, D3DCreateBlob, int32_t, uint64_t size, void **blob) {
    (void)size;
    if (blob) *blob = 0;
    fprintf(stderr, "d3d11: D3DCreateBlob has no writer yet\n");
    return (int32_t)DAISY_E_NOTIMPL;
}
