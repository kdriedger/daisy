#version 450
// The pixel half of ff_xyzrhw_diffuse_tex1.vert: the same D3D9 default texture stage, MODULATE, so
// the texture is multiplied by the vertex's diffuse colour. Dear ImGui sends white for glyphs it
// wants the atlas colour of, and a tinted colour for the rest.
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
