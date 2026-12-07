// Shared declarations. Must match FrameUniforms / MeshPush in code/render/vk_renderer.cpp.

layout(set = 0, binding = 0) uniform FrameData {
    mat4 view_proj;
    vec4 camera_pos;
    vec4 sun_dir;    // xyz: unit vector toward the sun
    vec4 sun_color;  // rgb
    vec4 ambient;    // rgb
} frame;

layout(set = 0, binding = 1) uniform sampler2D textures[1024];
