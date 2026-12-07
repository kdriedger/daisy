#version 450
// The fixed-function pipeline, position, diffuse colour and one texture coordinate:
// D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1, the layout most sample code uses.
//
// Same two notes as ff_xyz_diffuse.vert: wvp is the program's world, view and projection pushed as
// D3D stores them, which makes it a transpose, so the product is written matrix-on-the-left; and y
// flips here because D3D's clip space has y up while Vulkan's viewport puts it down.
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aColor;
layout(location = 2) in vec2 aUV;
layout(push_constant) uniform PC { mat4 wvp; } pc;
layout(location = 0) out vec4 vColor;
layout(location = 1) out vec2 vUV;

void main() {
    vec4 p = pc.wvp * vec4(aPos, 1.0);
    gl_Position = vec4(p.x, -p.y, p.z, p.w);
    vColor = aColor;
    vUV = aUV;
}
