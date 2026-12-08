#version 450
/* i2's vertex stage: the vertex buffer the fixture uploads holds position and colour, and this
 * passes the colour through to the rasteriser. gl_Position is the clip-space position D3D calls
 * SV_Position; y is flipped where the viewport is set, not here, so the two APIs agree on which
 * way is up. */
layout(location = 0) in vec3 pos;
layout(location = 1) in vec4 col;

layout(location = 0) out vec4 vcol;

void main() {
    gl_Position = vec4(pos.xy, 0.0, 1.0);
    vcol = col;
}
