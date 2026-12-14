#version 450
// SPDX-License-Identifier: GPL-2.0-only
layout(push_constant) uniform Paint { vec4 rgba; } paint;
layout(location=0) out vec4 pixel;
void main() {
    pixel = paint.rgba;
}
