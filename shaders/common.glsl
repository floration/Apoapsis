// Shared declarations. Must match FrameUniforms / MeshPush in code/render/vk_renderer.cpp.

layout(set = 0, binding = 0) uniform FrameData {
    mat4 view_proj;
    mat4 inv_view_proj;
    mat4 light_view_proj;  // sun shadow map (orthographic, depth 0..1)
    vec4 camera_pos;
    vec4 sun_dir;    // xyz: unit vector toward the sun
    vec4 sun_color;  // rgb
    vec4 ambient;    // rgb
    vec4 sky_up;     // xyz: the camera's up (body up), for the sky gradient
    vec4 shadow;     // x: texel size in uv, y: depth bias, z: strength (0 = off), w: normal offset (m)
} frame;

layout(set = 0, binding = 1) uniform sampler2D textures[1024];

#define TEX_FONT 0
#define TEX_SHADOW 1
