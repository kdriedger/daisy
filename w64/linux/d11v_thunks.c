/* d3d11.dll and dxgi.dll on the Linux host: the entry points a program imports by name.
 *
 * Everything after the first call travels through the COM vtables (d11v_vtbl.inc), which is why
 * this file is short on purpose - on Windows every other export is reached from an interface
 * pointer a creation call returned.
 */
#include "linux/d11v.h"
#include <sys/stat.h>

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
