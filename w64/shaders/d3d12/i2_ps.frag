#version 450
/* i2's pixel stage: the colour the vertex stage interpolated, straight to the target. */
layout(location = 0) in vec4 vcol;

layout(location = 0) out vec4 o;

void main() {
    o = vcol;
}
