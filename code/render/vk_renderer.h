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
#define SHADER_COUNT 6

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
    VkPresentModeKHR wanted_present_mode;  // IMMEDIATE by default (lowest latency, may tear)
    u32 pending_frames_in_flight;           // F3 pressed mid-frame
    u32 frames_in_flight;                  // 1 by default: the CPU never runs ahead of the GPU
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
    wchar_t shader_dir[MAX_PATH];
    u64 shader_times[SHADER_COUNT];
    u32 shader_reloads;

    MeshGpu meshes[MESH_COUNT];
    GpuImage font_image;
    u32 line_capacity;
    u32 text_capacity;

    volatile long validation_errors;
    volatile long validation_warnings;
};

bool renderer_init(Renderer* r, Arena* permanent, HINSTANCE instance, HWND hwnd, bool enable_validation,
                   const wchar_t* shader_dir, u32 max_line_vertices, u32 max_text_vertices);
void renderer_shutdown(Renderer* r);

bool renderer_upload_font(Renderer* r, const FontAtlas* font);
// Cycles IMMEDIATE -> FIFO (vsync) -> MAILBOX.
void renderer_cycle_present_mode(Renderer* r);
void renderer_set_frames_in_flight(Renderer* r, u32 count);
void renderer_mark_resized(Renderer* r);
// Recompiled SPIR-V on disk is picked up here (pipelines rebuilt; old ones kept on failure).
void renderer_check_shader_reload(Renderer* r);

// Waits for the GPU to finish this frame slot's previous frame and acquires a swapchain image.
// Call it BEFORE reading input, so the wait never ages the aim. Returns false when nothing can be
// drawn this frame (minimised, or the swapchain is being recreated).
bool renderer_begin_frame(Renderer* r, u32 width, u32 height);
// Records, submits and presents. Does nothing unless renderer_begin_frame returned true.
void renderer_draw_frame(Renderer* r, const RenderFrame* frame, const DebugDraw* dd);

const char* renderer_present_mode_name(VkPresentModeKHR mode);
