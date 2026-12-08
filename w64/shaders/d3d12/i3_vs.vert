#version 450
/* i3's vertex stage: one cube, and the matrix that places it arrives as sixteen root constants in
 * b0.  Direct3D's clip space is row-vector - clip.x is the dot product of (x,y,z,1) with the first
 * ROW of the matrix - and the program writes those rows into b0 in that order, so the product here
 * is vec4 * mat4: GLSL reads the same sixteen floats as four COLUMNS, which turns a row-wise
 * constant block into a row-wise product without touching a byte of it.
 *
 * The one thing that is not arithmetic lives here because only the shader sees clip space:
 * Direct3D's z runs from -w to w and Vulkan clips at 0, so the half-space is mapped on the way out.
 * The y flip belongs to the viewport (RSSetViewports is handed to Vulkan with a negative height),
 * so the shader does not repeat it. */
layout(location = 0) in vec3 pos;
layout(location = 1) in vec2 uv;

layout(push_constant) uniform b0 { mat4 m; } k;

layout(location = 0) out vec2 vuv;

void main() {
    vec4 c = vec4(pos, 1.0) * k.m;
    gl_Position = vec4(c.x, c.y, (c.z + c.w) * 0.5, c.w);
    vuv = uv;
}
