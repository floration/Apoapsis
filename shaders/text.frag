#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(push_constant) uniform Push {
    vec2 screen_size;
    uint texture_index;
} pc;

layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;

layout(location = 0) out vec4 out_color;

void main() {
    float coverage = texture(textures[pc.texture_index], v_uv).r;
    out_color = vec4(v_color.rgb, v_color.a * coverage);
}
