#version 450

layout(push_constant) uniform Push {
    vec2 screen_size;  // pixels
    uint texture_index;
} pc;

layout(location = 0) in vec2 in_pos;  // pixels from the top-left
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec4 in_color;

layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_color;

void main() {
    v_uv = in_uv;
    v_color = in_color;
    // Vulkan clip space has y pointing down, matching pixel coordinates.
    gl_Position = vec4(in_pos / pc.screen_size * 2.0 - 1.0, 0.0, 1.0);
}
