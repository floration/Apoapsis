#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(push_constant) uniform Push {
    mat4 model;
    vec4 color;
} pc;

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_normal;

layout(location = 0) out vec3 v_world_pos;
layout(location = 1) out vec3 v_normal;

void main() {
    vec4 world = pc.model * vec4(in_pos, 1.0);
    v_world_pos = world.xyz;
    // Fine for rotation + uniform scale; switch to a normal matrix if non-uniform scale arrives.
    v_normal = mat3(pc.model) * in_normal;
    gl_Position = frame.view_proj * world;
}
