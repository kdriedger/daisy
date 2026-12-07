#version 450
// The fixed-function pipeline, position and diffuse colour.
//
// D3DFVF_XYZ means the vertex is already in clip space once the program's world, view and projection
// matrices have been applied - a default device has three identity matrices, so a fixture that sets
// none gets its coordinates back unchanged.
//
// D3D multiplies row-vector, p' = v * W, and stores W row-major; the 16 floats below are pushed as
// they are, and a shader mat4 reads its bytes as columns, so `wvp` here holds W transposed. The
// product is therefore written with the matrix on the left, wvp * v, which is that transpose read
// the other way round and comes out as the components of v * W. Writing v * wvp instead computes
// W' * v and is only right for symmetric matrices - an identity fixture never notices, a translated
// or projected one lands somewhere else entirely.
//
// D3D's clip space has y up and Vulkan's viewport puts y down, so the sign flips here rather than in
// a negative-height viewport, where a program's own viewport rectangle would need rewriting too.
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aColor;
layout(push_constant) uniform PC { mat4 wvp; } pc;
layout(location = 0) out vec4 vColor;

void main() {
    vec4 p = pc.wvp * vec4(aPos, 1.0);
    gl_Position = vec4(p.x, -p.y, p.z, p.w);
    vColor = aColor;
}
