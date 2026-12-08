#version 450
/* im's vertex stage: Dear ImGui's own vertex program for its DX12 back end, as imgui_impl_dx12.cpp
 * states it in HLSL - a position in pixels, a colour and a texture coordinate, placed by the
 * sixteen root constants in b0.
 *
 * The HLSL says `mul(ProjectionMatrix, float4(pos, 0, 1))`, which is Direct3D's column-vector
 * product: each clip component is the dot product of the vector with a COLUMN of the matrix.  GLSL
 * reads the same sixteen floats as four columns, so `k.m * v` is that product without touching a
 * byte of the block.
 *
 * The z remap is the one thing that is not arithmetic: Direct3D clips z in -w..w and Vulkan in
 * 0..w.  The y flip belongs to the viewport, as in i3, so it is not repeated here. */
layout(location = 0) in vec2 pos;
layout(location = 1) in vec2 uv;
layout(location = 2) in vec4 col;

layout(push_constant) uniform b0 { mat4 m; } k;

layout(location = 0) out vec4 vcol;
layout(location = 1) out vec2 vuv;

void main() {
    vec4 c = k.m * vec4(pos, 0.0, 1.0);
    gl_Position = vec4(c.x, c.y, (c.z + c.w) * 0.5, c.w);
    vcol = col;
    vuv = uv;
}
