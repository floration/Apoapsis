#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

layout(push_constant) uniform Push {
    mat4 model;
    vec4 color;
} pc;

layout(location = 0) in vec3 v_world_pos;
layout(location = 1) in vec3 v_normal;

layout(location = 0) out vec4 out_color;

void main() {
    vec3 n = normalize(v_normal);
    vec3 l = frame.sun_dir.xyz;
    vec3 v = normalize(frame.camera_pos.xyz - v_world_pos);

    // Soft two-band toon diffuse, a sky/ground ambient, a little specular and a rim light
    // so silhouettes stay readable against the dark sky.
    float ndl = dot(n, l);
    float diffuse = smoothstep(-0.05, 0.05, ndl) * 0.75 + max(ndl, 0.0) * 0.25;
    float hemi = n.y * 0.5 + 0.5;
    vec3 ambient = frame.ambient.rgb * mix(0.55, 1.0, hemi);
    vec3 h = normalize(l + v);
    float spec = pow(max(dot(n, h), 0.0), 48.0) * step(0.0, ndl) * 0.35;
    float rim = pow(1.0 - max(dot(n, v), 0.0), 3.0) * 0.25;

    vec3 albedo = pc.color.rgb;
    vec3 color = albedo * (ambient + frame.sun_color.rgb * diffuse) + frame.sun_color.rgb * spec + rim * albedo;
    out_color = vec4(color, 1.0);
}
