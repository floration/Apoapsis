#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// Bloom downsample: 4 bilinear taps (a 4x4 box). The first pass (params.x > 0) also applies a
// soft threshold and a Karis average so single hot pixels do not flicker.
layout(push_constant) uniform PostPush {
    uint src;        // texture slot to read
    uint src2;       // second texture slot (composite: bloom)
    vec2 texel;      // 1 / source size
    vec4 params;     // pass specific
} pc;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

vec3 tap(vec2 uv) { return texture(textures[pc.src], uv).rgb; }

void main() {
    vec2 t = pc.texel;
    vec3 a = tap(v_uv + t * vec2(-1, -1)), b = tap(v_uv + t * vec2(1, -1));
    vec3 c = tap(v_uv + t * vec2(-1, 1)), d = tap(v_uv + t * vec2(1, 1));
    vec3 col;
    if (pc.params.x > 0.0) {
        vec4 w = vec4(1.0 / (1.0 + dot(a, vec3(0.2126, 0.7152, 0.0722))), 1.0 / (1.0 + dot(b, vec3(0.2126, 0.7152, 0.0722))),
                      1.0 / (1.0 + dot(c, vec3(0.2126, 0.7152, 0.0722))), 1.0 / (1.0 + dot(d, vec3(0.2126, 0.7152, 0.0722))));
        col = (a * w.x + b * w.y + c * w.z + d * w.w) / (w.x + w.y + w.z + w.w);
        float bright = max(col.r, max(col.g, col.b));
        float knee = pc.params.x * 0.5;
        float soft = clamp(bright - pc.params.x + knee, 0.0, 2.0 * knee);
        soft = soft * soft / (4.0 * knee + 1e-4);
        float contrib = max(soft, bright - pc.params.x) / max(bright, 1e-4);
        col *= contrib;
    } else {
        col = (a + b + c + d) * 0.25;
    }
    out_color = vec4(col, 1.0);
}
