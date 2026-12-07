#version 450
// The fixed-function pipeline, position and diffuse colour.
//
// D3DFVF_XYZ means the vertex is already in clip space once the program's world, view and projection
// matrices have been applied - a default device has three identity matrices, so a fixture that sets
// none gets its coordinates back unchanged. The matrices arrive as D3D stores them, row-major, and
// the product below is a row-vector product, which is the same matrix read the other way round: no
// transpose anywhere in this path.
//
// D3D's clip space has y up and Vulkan's viewport puts y down, so the sign flips here rather than in
// a negative-height viewport, where a program's own viewport rectangle would need rewriting too.
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aColor;
layout(push_constant) uniform PC { mat4 wvp; } pc;
layout(location = 0) out vec4 vColor;

void main() {
    vec4 p = vec4(aPos, 1.0) * pc.wvp;
    gl_Position = vec4(p.x, -p.y, p.z, p.w);
    vColor = aColor;
}
