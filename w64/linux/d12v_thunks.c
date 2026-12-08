/* d3d12.dll and dxgi.dll on the Linux host: the entry points a program imports by name.
 *
 * A Direct3D 12 program reaches everything else through the COM vtables (d12v_vtbl.inc), so this
 * file is the whole export surface: create a device, create a factory, serialize a root signature.
 * The compiler is not here at all - shaders are DXIL compiled at build time, and
 * tools/d12v_dxil.py turns that DXIL into SPIR-V, so nothing a program can call compiles source.
 */
#include "linux/d12v.h"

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

W64(dxgi, CreateDXGIFactory2, int32_t, uint32_t flags, const void *iid, void **out) {
    return d12v_create_factory(flags, iid, out);
}
