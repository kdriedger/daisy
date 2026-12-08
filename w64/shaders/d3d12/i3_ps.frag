#version 450
/* i3's pixel stage: one texture read at the interpolated coordinate.  The root signature pairs the
 * SRV t0 with the static sampler s0, so the two Direct3D objects arrive here as the one combined
 * sampler Vulkan wants - the bake recorded that pairing when it built the set layout. */
layout(location = 0) in vec2 vuv;

layout(set = 0, binding = 0) uniform sampler2D tex;

layout(location = 0) out vec4 o;

void main() {
    o = texture(tex, vuv);
}
