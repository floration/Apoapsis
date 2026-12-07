#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// Bloom upsample: 3x3 tent filter of the smaller level, added onto this level (additive blend).
layout(push_constant) uniform PostPush {
    uint src;        // texture slot to read
    uint src2;       // second texture slot (composite: bloom)
    vec2 texel;      // 1 / source size
    vec4 params;     // pass specific
} pc;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

void main() {
    vec2 t = pc.texel;
    vec3 s = texture(textures[pc.src], v_uv).rgb * 4.0;
    s += (texture(textures[pc.src], v_uv + vec2(-t.x, 0)).rgb + texture(textures[pc.src], v_uv + vec2(t.x, 0)).rgb +
          texture(textures[pc.src], v_uv + vec2(0, -t.y)).rgb + texture(textures[pc.src], v_uv + vec2(0, t.y)).rgb) * 2.0;
    s += texture(textures[pc.src], v_uv + vec2(-t.x, -t.y)).rgb + texture(textures[pc.src], v_uv + vec2(t.x, -t.y)).rgb +
         texture(textures[pc.src], v_uv + vec2(-t.x, t.y)).rgb + texture(textures[pc.src], v_uv + vec2(t.x, t.y)).rgb;
    out_color = vec4(s / 16.0, 1.0);
}
