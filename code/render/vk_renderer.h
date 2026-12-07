#pragma once
// Vulkan 1.3 renderer (T-005, T-007): instance, device, swapchain with resize, validation in
// debug builds, two frames in flight, dynamic rendering + synchronization2, 4x MSAA,
// reverse-Z depth, a lit mesh pass, debug lines and debug text.

#include "core/core_arena.h"
#include "game/game_api.h"
#include "render/debug_draw.h"
#include "render/vk_memory.h"

#define MAX_FRAMES_IN_FLIGHT 2
#define MAX_SWAPCHAIN_IMAGES 8
#define MAX_TEXTURES 1024
#define SHADER_COUNT 14
#define BLOOM_LEVELS 6

struct FrameResources {
    VkCommandPool pool;
    VkCommandBuffer cmd;
    VkFence fence;
    VkSemaphore image_acquired;
    GpuBuffer frame_ubo;
    GpuBuffer line_vertices;
    GpuBuffer text_vertices;
    VkDescriptorSet set;
};

struct MeshGpu {
    GpuBuffer vertices;
    GpuBuffer indices;
    u32 index_count;
    VkIndexType index_type;  // 0 (VK_INDEX_TYPE_UINT16) for the built-in meshes
    char key[48];            // dynamic meshes: the name given to create_mesh
    vec3 bound_center;       // local bounding sphere, for frustum culling
    f32 bound_radius;
};

struct Renderer {
    VkInstance instance;
    VkDebugUtilsMessengerEXT messenger;
    VkSurfaceKHR surface;
    VkPhysicalDevice phys;
    VkPhysicalDeviceProperties phys_props;
    VkDevice device;
    u32 queue_family;
    VkQueue queue;
    bool validation;

    VkSwapchainKHR swapchain;
    VkFormat swap_format;
    VkColorSpaceKHR swap_color_space;
    VkExtent2D extent;
    VkPresentModeKHR present_mode;
    u32 image_count;
    VkImage images[MAX_SWAPCHAIN_IMAGES];
    VkImageView image_views[MAX_SWAPCHAIN_IMAGES];
    VkSemaphore render_done[MAX_SWAPCHAIN_IMAGES];
    VkPresentModeKHR wanted_present_mode;  // always IMMEDIATE; tear-free flips come from Latent Sync pacing
    u32 last_submitted_slot;
    bool has_submitted;
    bool present_pending;
    u32 present_image;
    u32 frames_in_flight;                  // frame slots (2); queue depth is decided by the frame pacer
    bool swapchain_dirty;
    bool frame_open;  // begin_frame succeeded and draw_frame has not run yet
    bool acquire_suboptimal;
    u32 image_index;

    VkSampleCountFlagBits samples;
    VkFormat depth_format;
    GpuImage color_msaa;
    GpuImage depth;

    GpuMemory mem;
    Uploader uploader;
    Arena scratch;

    FrameResources frames[MAX_FRAMES_IN_FLIGHT];
    u32 frame_slot;
    u64 frame_number;

    VkDescriptorSetLayout set_layout;
    VkDescriptorPool descriptor_pool;
    VkPipelineLayout pipeline_layout;
    VkSampler sampler;
    VkPipeline mesh_pipeline;
    VkPipeline line_pipeline;
    VkPipeline text_pipeline;
    VkPipeline sky_pipeline;   // full-screen procedural space sky at the far plane
    VkPipeline atmo_pipeline;  // additive atmosphere shells around planets
    VkPipeline shadow_pipeline;  // depth-only sun shadow map pass
    GpuImage shadow_map;
    // HDR scene target and bloom chain (recreated with the swapchain).
    VkFormat hdr_format;
    GpuImage hdr;
    GpuImage bloom[BLOOM_LEVELS];
    u32 bloom_count;
    VkPipeline bloom_down_pipeline, bloom_up_pipeline, composite_pipeline;
    // GPU timestamps per pass (handoff: "GPU timestamps on every pass, shown in the perf HUD").
    VkQueryPool ts_pool;
    f64 ts_period_ns;
    bool ts_written[MAX_FRAMES_IN_FLIGHT];
    f64 gpu_ms[4];  // shadow, scene, post, total (smoothed)
    // Quality settings (tuning/graphics.cfg) and culling stats.
    bool shadows_off, bloom_off;
    u32 drawn_last, culled_last;
    VkSampler shadow_sampler;
    wchar_t shader_dir[MAX_PATH];
    u64 shader_times[SHADER_COUNT];
    u32 shader_reloads;

    MeshGpu meshes[MESH_COUNT];
    MeshGpu dyn_meshes[MESH_DYNAMIC_MAX];  // EngineApi::create_mesh (levels)
    GpuImage font_image;
    u32 line_capacity;
    u32 text_capacity;

    // Live-edit screenshots (--live): one swapchain image copied to a host buffer after a frame.
    bool capture_requested;
    bool capture_pending;  // copy recorded; done when capture_slot's fence signals
    bool capture_warned;
    bool swap_can_copy;
    u32 capture_slot;
    u32 capture_width, capture_height;
    bool capture_bgr;
    GpuBuffer capture_buffer;

    volatile long validation_errors;
    volatile long validation_warnings;
};

bool renderer_init(Renderer* r, Arena* permanent, HINSTANCE instance, HWND hwnd, bool enable_validation,
                   const wchar_t* shader_dir, u32 max_line_vertices, u32 max_text_vertices);
void renderer_shutdown(Renderer* r);

bool renderer_upload_font(Renderer* r, const FontAtlas* font);
void renderer_set_frames_in_flight(Renderer* r, u32 count);
void renderer_mark_resized(Renderer* r);
// MSAA sample count (1, 2, 4; clamped to what the GPU supports). Rebuilds pipelines and targets.
void renderer_set_msaa(Renderer* r, u32 samples);
u32 renderer_create_mesh(Renderer* r, const char* key, const f32* vertices, u32 vertex_count, const u32* indices,
                         u32 index_count);
// Recompiled SPIR-V on disk is picked up here (pipelines rebuilt; old ones kept on failure).
void renderer_check_shader_reload(Renderer* r);

// Waits for the GPU to finish this frame slot's previous frame and acquires a swapchain image.
// Call it BEFORE reading input, so the wait never ages the aim. Returns false when nothing can be
// drawn this frame (minimised, or the swapchain is being recreated).
bool renderer_begin_frame(Renderer* r, u32 width, u32 height);
// Records and submits. Does nothing unless renderer_begin_frame returned true.
void renderer_draw_frame(Renderer* r, const RenderFrame* frame, const DebugDraw* dd);
// Presents the frame submitted by renderer_draw_frame (immediate flip). Split from the submit so
// Latent Sync can hold the finished frame until the vertical blank.
void renderer_present(Renderer* r);
// Fences: the most recently submitted frame, or a given frame slot.
void renderer_wait_last_frame(Renderer* r);
bool renderer_slot_done(Renderer* r, u32 slot);
void renderer_wait_slot(Renderer* r, u32 slot);

// Live-edit screenshots: asks for the next drawn frame to be copied back (ignored while one is
// in flight). renderer_take_capture returns its pixels once the GPU is done (4 bytes per pixel,
// rows tightly packed, B,G,R,A when *bgr else R,G,B,A), or null; valid until the next request.
void renderer_request_capture(Renderer* r);
const u8* renderer_take_capture(Renderer* r, u32* width, u32* height, bool* bgr);

const char* renderer_present_mode_name(VkPresentModeKHR mode);
