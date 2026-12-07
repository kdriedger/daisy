#version 450
// The fixed-function pipeline for pre-transformed vertices: D3DFVF_XYZRHW | D3DFVF_DIFFUSE |
// D3DFVF_TEX1, the layout Dear ImGui's Direct3D 9 backend uses. It sends its draw lists through the
// CPU instead of a world/view/projection, so the vertices arrive in screen space.
//
// XYZRHW means the transform is already done: x and y are pixels in the viewport, z is depth in the
// viewport's MinZ..MaxZ range, w is ignored. There is no matrix and no y flip here - the viewport
// transform is the one left, spelled out from the same numbers the command buffer sets as the
// Vulkan viewport, so a draw lands on the pixels the program named.
layout(location = 0) in vec4 aPos;              // x, y, z, rhw
layout(location = 1) in vec4 aColor;
layout(location = 2) in vec2 aUV;
layout(push_constant) uniform PC { mat4 wvp; vec4 vp; vec4 depth; } pc;   // wvp: unused on this path
layout(location = 0) out vec4 vColor;
layout(location = 1) out vec2 vUV;

void main() {
    vec2 ndc = vec2(2.0 * (aPos.x - pc.vp.x) / pc.vp.z - 1.0,
                    2.0 * (aPos.y - pc.vp.y) / pc.vp.w - 1.0);
    gl_Position = vec4(ndc, mix(pc.depth.x, pc.depth.y, aPos.z), 1.0);
    vColor = aColor;
    vUV = aUV;
}
