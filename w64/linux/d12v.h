/* Direct3D 12 on Vulkan: the Linux backend.
 *
 * Same contract as d9v (Direct3D 9) and d11v (Direct3D 11): the program's own COM vtables are
 * answered in-process, the frame is an image this backend owns, and Present hands the pixels to the
 * phase-4 window layer. There is no translation layer of any kind and nothing is compiled while a
 * program runs: a shader reaches this device as DXIL, and the SPIR-V it runs was made at build time
 * by tools/d12v_dxil.py from that same DXIL, keyed by the hash of its bytes.
 *
 * The Vulkan device is shared with Direct3D 9/11 (#include "d9v.h"): one device per process, and a
 * D3D12 program is exactly the Direct3D 11 shape with a queue and command lists made explicit.
 */
#pragma once
#include "d9v.h"

enum { D12_DEV = 200, D12_FACTORY, D12_QUEUE, D12_ALLOC, D12_LIST, D12_FENCE, D12_RES, D12_DHEAP,
       D12_RS, D12_PSO, D12_SWAP, D12_BLOB };

typedef struct d12_dev d12_dev;
typedef struct d12_res d12_res;

/* A thunk reads the xmm registers as doubles, so a float argument sits in the low half of the
 * double's bit pattern; this is what turns one back into the bits it was holding. Nothing in
 * Direct3D 12 takes a float by value except a clear's depth, and that one is handled the same way
 * Direct3D 11's is. */
static inline uint64_t d12v_dblbits(double d) {
    union { double d; uint64_t u; } c;
    c.d = d;
    return c.u;
}

/* a[] is the integer argument registers, x[] the eight xmm ones as bit patterns. The thunks are
 * ms_abi, so a[] is the Windows register file as the callee sees it: a[0] is the receiver (rcx),
 * a[1] the first argument after it (rdx), a[2] the second (r8), and so on. A site that indexes
 * one slot too high reads the IID as the out pointer and faults on a write, which is how rung i1
 * found this: d12v_call is reached through a thunk, not through a method with a name. */
uint64_t d12v_call(void *s, uint32_t iface, uint32_t m, uint64_t *a, uint64_t *x);

/* D3D12CreateDevice and friends: the exports (d12v_thunks.c) forward here. */
int32_t d12v_create_device(void *adapter, uint32_t minlevel, const void *iid, void **out);
int32_t d12v_create_factory(uint32_t flags, const void *iid, void **out);
int32_t d12v_serialize_root_signature(const void *desc, uint32_t version, void **blob, void **err);

/* An ID3DBlob over bytes the runtime does not own (the bake's DXIL): D3DCompile answers with this,
 * so the program is handed the exact bytes CreateGraphicsPipelineState looks its SPIR-V up by. */
void *d12v_blob_static(const unsigned char *p, uint64_t n);
