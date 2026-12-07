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

// Box-filtered checker (Inigo Quilez): no shimmer at grazing angles or at speed.
float filtered_checker(vec2 p) {
    vec2 w = max(fwidth(p), vec2(1e-4));
    vec2 i = 2.0 * (abs(fract((p - 0.5 * w) * 0.5) - 0.5) - abs(fract((p + 0.5 * w) * 0.5) - 0.5)) / w;
    return 0.5 - 0.5 * i.x * i.y;
}

// Sun shadow: 3x3 PCF on the shadow map, with a normal offset against acne. 1 = lit.
float sun_shadow(vec3 world, vec3 n) {
    if (frame.shadow.z <= 0.0) return 1.0;
    vec4 lp = frame.light_view_proj * vec4(world + n * frame.shadow.w, 1.0);
    vec3 p = lp.xyz / lp.w;
    vec2 uv = p.xy * 0.5 + 0.5;
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0 || p.z > 1.0) return 1.0;
    float lit = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            float d = texture(textures[TEX_SHADOW], uv + vec2(x, y) * frame.shadow.x).r;
            lit += (p.z - frame.shadow.y <= d) ? 1.0 : 0.0;
        }
    lit /= 9.0;
    // Fade out toward the edge of the map so the boundary never shows.
    vec2 edge = smoothstep(vec2(0.0), vec2(0.08), uv) * smoothstep(vec2(0.0), vec2(0.08), 1.0 - uv);
    return mix(1.0, lit, edge.x * edge.y * frame.shadow.z);
}

void main() {
    vec3 n = normalize(v_normal);

    // World-space 1 m checker on the two axes across the surface, with a fainter 4 m one, so
    // speed and distance read at a glance. pc.color.a sets the strength (0 = plain).
    vec3 an = abs(n);
    vec2 uv = an.y > an.x && an.y > an.z ? v_world_pos.xz : (an.x > an.z ? v_world_pos.yz : v_world_pos.xy);
    float pattern = filtered_checker(uv) * 0.6 + filtered_checker(uv * 0.25) * 0.4;
    float shade = 1.0 - 0.22 * pc.color.a * pattern;
    vec3 l = frame.sun_dir.xyz;
    vec3 v = normalize(frame.camera_pos.xyz - v_world_pos);

    // Soft two-band toon diffuse, a sky/ground ambient, a little specular and a rim light
    // so silhouettes stay readable against the dark sky.
    float ndl = dot(n, l);
    float sh = ndl > 0.0 ? sun_shadow(v_world_pos, n) : 1.0;
    float diffuse = (smoothstep(-0.05, 0.05, ndl) * 0.75 + max(ndl, 0.0) * 0.25) * sh;
    float hemi = n.y * 0.5 + 0.5;
    vec3 ambient = frame.ambient.rgb * mix(0.55, 1.0, hemi);
    vec3 h = normalize(l + v);
    float spec = pow(max(dot(n, h), 0.0), 48.0) * step(0.0, ndl) * 0.35 * sh;
    float rim = pow(1.0 - max(dot(n, v), 0.0), 3.0) * 0.25;

    vec3 albedo = pc.color.rgb * shade;
    vec3 color = albedo * (ambient + frame.sun_color.rgb * diffuse) + frame.sun_color.rgb * spec + rim * albedo;
    out_color = vec4(color, 1.0);
}
