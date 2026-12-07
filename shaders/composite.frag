#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// Final composite: HDR scene + bloom, exposure, ACES-fitted tonemap. The swapchain is sRGB, so
// the output stays linear. params: x bloom strength, y exposure.
layout(push_constant) uniform PostPush {
    uint src;        // texture slot to read
    uint src2;       // second texture slot (composite: bloom)
    vec2 texel;      // 1 / source size
    vec4 params;     // pass specific
} pc;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

vec3 aces(vec3 x) { return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0); }

void main() {
    vec3 hdr = texture(textures[pc.src], v_uv).rgb;
    vec3 bloom = texture(textures[pc.src2], v_uv).rgb;
    vec3 col = (hdr + bloom * pc.params.x) * pc.params.y;
    out_color = vec4(aces(col), 1.0);
}
