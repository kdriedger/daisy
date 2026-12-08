/* d3d11.dll and dxgi.dll on the Linux host: the entry points a program imports by name.
 *
 * Everything after the first call travels through the COM vtables (d11v_vtbl.inc), which is why
 * this file is short on purpose - on Windows every other export is reached from an interface
 * pointer a creation call returned.
 */
#include "linux/d11v.h"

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
