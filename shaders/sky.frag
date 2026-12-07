#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// Procedural space sky: a soft nebula gradient, three layers of stars and the sun.
layout(location = 0) in vec2 v_ndc;
layout(location = 0) out vec4 out_color;

float hash31(vec3 p) {
    p = fract(p * vec3(443.897, 441.423, 437.195));
    p += dot(p, p.yzx + 19.19);
    return fract((p.x + p.y) * p.z);
}

vec3 hash33(vec3 p) {
    p = fract(p * vec3(443.897, 441.423, 437.195));
    p += dot(p, p.yxz + 19.19);
    return fract((p.xxy + p.yzz) * p.zyx);
}

float value_noise(vec3 p) {
    vec3 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float n000 = hash31(i), n100 = hash31(i + vec3(1, 0, 0)), n010 = hash31(i + vec3(0, 1, 0)), n110 = hash31(i + vec3(1, 1, 0));
    float n001 = hash31(i + vec3(0, 0, 1)), n101 = hash31(i + vec3(1, 0, 1)), n011 = hash31(i + vec3(0, 1, 1)), n111 = hash31(i + vec3(1, 1, 1));
    return mix(mix(mix(n000, n100, f.x), mix(n010, n110, f.x), f.y), mix(mix(n001, n101, f.x), mix(n011, n111, f.x), f.y), f.z);
}

float stars(vec3 d, float scale, float density) {
    vec3 p = d * scale;
    vec3 cell = floor(p);
    float best = 0.0;
    // The star sits somewhere in its cell; check this cell only (cells are small on screen).
    vec3 h = hash33(cell);
    if (h.x < density) {
        vec3 star = normalize(cell + 0.2 + 0.6 * h);
        float ang = acos(clamp(dot(d, star), -1.0, 1.0)) * scale;
        float size = 0.06 + 0.12 * h.y;
        best = smoothstep(size, 0.0, ang) * (0.4 + 0.6 * h.z);
    }
    return best;
}

void main() {
    vec4 near_p = frame.inv_view_proj * vec4(v_ndc, 1.0, 1.0);
    vec3 d = normalize(near_p.xyz / near_p.w - frame.camera_pos.xyz);

    // Nebula: two slow colour layers, darker below the body's horizon.
    float n = value_noise(d * 2.5) * 0.6 + value_noise(d * 6.0) * 0.4;
    float band = pow(clamp(1.0 - abs(dot(d, normalize(vec3(0.3, 0.2, 0.9)))), 0.0, 1.0), 3.0);
    vec3 deep = vec3(0.010, 0.012, 0.030);
    vec3 neb_a = vec3(0.10, 0.04, 0.16), neb_b = vec3(0.02, 0.07, 0.14);
    float up = dot(d, frame.sky_up.xyz) * 0.5 + 0.5;
    vec3 col = deep * (0.7 + 0.6 * up);
    col += mix(neb_b, neb_a, n) * band * smoothstep(0.35, 0.85, n) * 1.4;

    float s = stars(d, 180.0, 0.22) + stars(d, 90.0, 0.12) * 1.3 + stars(d, 40.0, 0.05) * 1.8;
    col += vec3(0.9, 0.93, 1.0) * s;

    // Sun: a small hot disc with a wide soft glow.
    float sd = max(dot(d, frame.sun_dir.xyz), 0.0);
    col += frame.sun_color.rgb * (smoothstep(0.9993, 0.9997, sd) * 6.0 + pow(sd, 400.0) * 0.6 + pow(sd, 24.0) * 0.06);
    out_color = vec4(col, 1.0);
}
