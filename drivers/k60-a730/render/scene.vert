#version 450
// SPDX-License-Identifier: GPL-2.0-only
void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(2.0*p - 1.0, 0.0, 1.0);
}
