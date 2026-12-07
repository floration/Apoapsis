#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// Atmosphere shell around a planet (drawn additively over a slightly larger sphere): a fresnel
// rim lit from the sun side, so planets read clearly against the dark sky. pc.color.rgb is the
// atmosphere colour, pc.color.a its strength.
layout(push_constant) uniform Push {
    mat4 model;
    vec4 color;
} pc;

layout(location = 0) in vec3 v_world_pos;
layout(location = 1) in vec3 v_normal;
layout(location = 0) out vec4 out_color;

void main() {
    vec3 n = normalize(v_normal);
    vec3 v = normalize(frame.camera_pos.xyz - v_world_pos);
    float facing = clamp(dot(n, v), 0.0, 1.0);
    float rim = pow(1.0 - facing, 3.0) * smoothstep(0.0, 0.25, facing);
    float lit = 0.35 + 0.65 * clamp(dot(n, frame.sun_dir.xyz) * 0.5 + 0.6, 0.0, 1.0);
    out_color = vec4(pc.color.rgb * rim * lit * pc.color.a, 1.0);
}
