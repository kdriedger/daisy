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

/* ---- d3dcompiler_47.dll: HLSL is answered from a bake, never by a compiler ---------------------
 * Dear ImGui's DX12 back end holds its two programs as HLSL text and calls D3DCompile on them when
 * its device objects are made.  Nothing is compiled while a program runs, so a run with
 * DAISY_LEARN_DIR set records each (entry, target, source), a build transcribes that source once
 * into a DXIL module and bakes it to SPIR-V (tools/d12v_bake.py), and w64/shaders/d3d12/hlsl.map
 * keys that module by the hash of the same three (tools/d12v_hlslh.py).
 *
 * This file registers no D3DCompile: d3dcompiler_47.dll is one DLL for both lanes, the thunk is
 * registered once by the Direct3D 11 lane, and that thunk asks this function before it gives up -
 * so a Direct3D 12 program's source is answered from this lane's bake instead of from a table that
 * has never seen it.  A miss stays a miss: E_FAIL with the hash traced, never S_OK with a null blob,
 * which passes a program's FAILED() check and then releases through nothing.
 *
 * Returns 1 with a blob in *code on a hit, 0 on a miss, -1 when the blob cannot be made.
 */
int d12v_hlsl_answer(uint64_t h, void **code) {
    if (!code) return 0;
    for (size_t i = 0; i < D12V_NHLSL; i++) {
        if (d12v_hlsl_baked[i].hash != h) continue;
        void *b = d12v_blob_static(d12v_hlsl_baked[i].data, d12v_hlsl_baked[i].len);
        if (!b) return -1;
        *code = b;
        fprintf(stderr, "d3d12: D3DCompile hash %016llx from the bake (%s, %u bytes)\n",
                (unsigned long long)h, d12v_hlsl_baked[i].name, d12v_hlsl_baked[i].len);
        return 1;
    }
    return 0;
}

W64(dxgi, CreateDXGIFactory2, int32_t, uint32_t flags, const void *iid, void **out) {
    return d12v_create_factory(flags, iid, out);
}

/* CreateDXGIFactory1 is the older spelling a DirectX 12 example still uses: same factory, no flags,
 * and it asks for IDXGIFactory5 by name rather than IDXGIFactory4. */
W64(dxgi, CreateDXGIFactory1, int32_t, const void *iid, void **out) {
    return d12v_create_factory(0, iid, out);
}
