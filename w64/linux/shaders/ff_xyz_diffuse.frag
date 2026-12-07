#version 450
// The fixed-function pipeline: the vertex colour, unlit, no texture stage. A D3D9 device with
// lighting off hands the vertex's diffuse straight to the rasteriser, which is what this does.
layout(location = 0) in vec4 vColor;
layout(location = 0) out vec4 oColor;

void main() {
    oColor = vColor;
}
