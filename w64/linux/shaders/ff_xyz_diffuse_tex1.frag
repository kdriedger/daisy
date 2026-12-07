#version 450
// The fixed-function pipeline with texture stage 0: D3D9's default stage op is MODULATE, so the
// texture is multiplied by the vertex's diffuse colour. A white diffuse (0xFFFFFFFF) gives the
// texture back unchanged, which is what a sample that only wants its texture expects.
//
// binding 1 is stage 0's sampler: the descriptor set is d9v_desc_layout's, where 1..8 are the eight
// texture stages and 0 is the shader-constant buffer this pipeline does not read.
layout(location = 0) in vec4 vColor;
layout(location = 1) in vec2 vUV;
layout(set = 0, binding = 1) uniform sampler2D s0;
layout(location = 0) out vec4 oColor;

void main() {
    oColor = vColor * texture(s0, vUV);
}
