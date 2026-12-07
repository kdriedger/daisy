/* d3d9.dll's own exports on the Linux host: the entry points a Windows program imports by name.
 *
 * Everything after the first call travels through the COM vtables (d9v_vtbl.inc), so this file is
 * small on purpose: on Windows every other D3D9 export is reached from an interface pointer too.
 * D3DPERF_* live here rather than in the device because a program calls them without a device at
 * all, and a profiler that is not running answers 0.
 */
#include "linux/d9v.h"

W64(d3d9, Direct3DCreate9, uint64_t, uint32_t sdk) {
    (void)sdk;
    return d9v_d3d_new();
}

/* Direct3DCreate9Ex: same object; the Ex device is the same device (present parameters only) */
W64(d3d9, Direct3DCreate9Ex, uint32_t, uint32_t sdk, uint64_t *out) {
    (void)sdk;
    uint64_t d = d9v_d3d_new();
    if (!d) return D3DERR_NOTAVAILABLE;
    if (out) *out = d;
    return D3D_OK;
}

/* D3DPERF_*: a profiler is never attached, so the timing calls answer 0 and the markers are no-ops */
W64(d3d9, D3DPERF_BeginEvent, int, uint32_t color, const uint16_t *name) { (void)color; (void)name; return 0; }
W64(d3d9, D3DPERF_EndEvent, int) { return 0; }
W64(d3d9, D3DPERF_SetMarker, void, uint32_t color, const uint16_t *name) { (void)color; (void)name; }
W64(d3d9, D3DPERF_SetRegion, void, uint32_t color, const uint16_t *name) { (void)color; (void)name; }
W64(d3d9, D3DPERF_QueryRepeatFrame, int) { return 0; }
W64(d3d9, D3DPERF_SetOptions, void, uint32_t options) { (void)options; }
W64(d3d9, D3DPERF_GetStatus, uint32_t) { return 0; }
