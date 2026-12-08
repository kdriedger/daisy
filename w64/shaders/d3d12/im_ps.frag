#version 450
/* im's pixel stage: Dear ImGui's own pixel program for its DX12 back end - one bilinear sample of
 * the font atlas at the interpolated coordinate, tinted by the vertex colour.  The root signature
 * pairs the SRV t0 with the static sampler s0, so the two Direct3D objects arrive here as the one
 * combined sampler Vulkan wants, exactly as in i3. */
layout(location = 0) in vec4 vcol;
layout(location = 1) in vec2 vuv;

layout(set = 0, binding = 0) uniform sampler2D tex;

layout(location = 0) out vec4 o;

void main() {
    o = vcol * texture(tex, vuv);
}
