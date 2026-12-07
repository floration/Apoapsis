#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// Depth-only pass from the sun.
layout(push_constant) uniform Push {
    mat4 model;
    vec4 color;
} pc;

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_normal;

void main() {
    gl_Position = frame.light_view_proj * (pc.model * vec4(in_pos, 1.0));
}
