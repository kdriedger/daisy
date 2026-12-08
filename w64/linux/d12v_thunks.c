/* d3d12.dll and dxgi.dll on the Linux host: the entry points a program imports by name.
 *
 * A Direct3D 12 program reaches everything else through the COM vtables (d12v_vtbl.inc), so this
 * file is the whole export surface: create a device, create a factory, serialize a root signature.
 * The compiler is not here at all - shaders are DXIL compiled at build time, and
 * tools/d12v_dxil.py turns that DXIL into SPIR-V, so nothing a program can call compiles source.
 */
#include "linux/d12v.h"
#include "linux/d12v_hlsl.inc"     /* the source hashes D3DCompile answers from */
#include <sys/stat.h>

W64(d3d12, D3D12CreateDevice, int32_t, const void *adapter, uint32_t minlevel, const void *iid, void **dev) {
    return d12v_create_device((void *)adapter, minlevel, iid, dev);
}

W64(d3d12, D3D12SerializeRootSignature, int32_t, const void *desc, uint32_t version, void **blob, void **err) {
    return d12v_serialize_root_signature(desc, version, blob, err);
}

W64(d3d12, D3D12GetDebugInterface, int32_t, const void *iid, void **dbg) {
    if (dbg) *dbg = 0;
    fprintf(stderr, "d3d12: D3D12GetDebugInterface is not implemented\n");
    return 0x80004002u;                       /* E_NOINTERFACE */
}

/* ---- d3dcompiler_47.dll: D3DCompile is answered from a bake, never by a compiler ---------------
 * Dear ImGui's DX12 back end keeps its two programs as HLSL text and compiles them when its device
 * objects are made; its example links D3DCompile for exactly that.  This lane may not compile while
 * a program runs, so text is treated the way the Direct3D 11 lane treats it: a run with
 * DAISY_LEARN_DIR set writes each (entry, target, source) down, a build transcribes that source once
 * into a DXIL module and bakes it to SPIR-V, and the table keyed by the hash of the same three
 * answers the call with the DXIL bytes whose SPIR-V the device already holds.
 *
 * A source no bake knows is E_FAIL with its hash traced, never S_OK with a null blob: a program that
 * checks FAILED() would pass that check and then release nothing.
 */
#define D12_E_FAIL        0x80004005u
#define D12_E_NOTIMPL     0x80004001u
#define D12_E_INVALIDARG  0x80070057u
#define D12_E_OUTOFMEMORY 0x8007000eu

static uint64_t hlsl_mix(uint64_t h, const void *p, uint64_t n) {
    for (const uint8_t *b = (const uint8_t *)p, *e = b + n; b < e; b++) {
        h ^= *b;
        h *= 0x100000001b3ull;
    }
    return h;
}

W64(d3dcompiler_47, D3DCompile, int32_t, const void *src, uint64_t n, const char *name,
    const void *defines, void *include, const char *entry, const char *target, uint32_t flags1,
    uint32_t flags2, void **code, void **errs) {
    (void)name; (void)defines; (void)include; (void)flags1; (void)flags2;
    if (code) *code = 0;
    if (errs) *errs = 0;
    if (!src || !n || !entry || !target) return (int32_t)D12_E_INVALIDARG;
    uint64_t h = 0xcbf29ce484222325ull;
    h = hlsl_mix(h, entry, strlen(entry) + 1);
    h = hlsl_mix(h, target, strlen(target) + 1);
    h = hlsl_mix(h, src, n);
    /* the bake first: a source it saw is answered with the DXIL transcribed from it at build time */
    for (size_t i = 0; i < D12V_NHLSL; i++) {
        if (d12v_hlsl_baked[i].hash != h) continue;
        if (!code) return (int32_t)D12_E_INVALIDARG;
        void *b = d12v_blob_static(d12v_hlsl_baked[i].data, d12v_hlsl_baked[i].len);
        if (!b) return (int32_t)D12_E_OUTOFMEMORY;
        *code = b;
        fprintf(stderr, "d3d12: D3DCompile %s (%s) hash %016llx from the bake (%s, %u bytes)\n",
                entry, target, (unsigned long long)h, d12v_hlsl_baked[i].name,
                d12v_hlsl_baked[i].len);
        return 0;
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
            fprintf(stderr, "d3d12: learned HLSL %016llx (%s %s, %u bytes) in %s\n",
                    (unsigned long long)h, entry, target, n32, path);
        } else {
            fprintf(stderr, "d3d12: cannot write %s\n", path);
        }
    }
    fprintf(stderr, "d3d12: D3DCompile %s (%s) hash %016llx has no DXIL in the bake: nothing is "
                    "compiled at run time, so this source is E_FAIL\n",
            entry, target, (unsigned long long)h);
    return (int32_t)D12_E_FAIL;
}

/* the blob a compile would be handed to write into: not built yet, and saying so is the honest
 * answer a program can act on */
W64(d3dcompiler_47, D3DCreateBlob, int32_t, uint64_t size, void **blob) {
    (void)size;
    if (blob) *blob = 0;
    fprintf(stderr, "d3d12: D3DCreateBlob has no writer yet\n");
    return (int32_t)D12_E_NOTIMPL;
}

W64(dxgi, CreateDXGIFactory2, int32_t, uint32_t flags, const void *iid, void **out) {
    return d12v_create_factory(flags, iid, out);
}

/* CreateDXGIFactory1 is the older spelling a DirectX 12 example still uses: same factory, no flags,
 * and it asks for IDXGIFactory5 by name rather than IDXGIFactory4. */
W64(dxgi, CreateDXGIFactory1, int32_t, const void *iid, void **out) {
    return d12v_create_factory(0, iid, out);
}
