#pragma once
// GPU memory (T-006): a suballocator over a few large VkDeviceMemory blocks, plus a staging
// ring buffer for uploads. No Vulkan Memory Allocator.

#include "core/core_arena.h"
#include "platform/win32_include.h"
#include "render/gpu_alloc.h"

#define GPU_MAX_BLOCKS 64
#define GPU_DEDICATED_BLOCK 0xFFFFFFFFu

struct GpuAllocation {
    VkDeviceMemory memory;
    u64 offset;
    u64 size;
    u8* mapped;  // non-null for host-visible memory (persistently mapped)
    u32 block;
};

struct GpuBlock {
    VkDeviceMemory memory;
    u32 type_index;
    u32 linear;     // buffers and linear images; optimal images get separate blocks
    u32 dedicated;  // one allocation owns the whole block
    u64 size;
    u8* mapped;
    RangeAllocator* ranges;  // null for dedicated blocks
};

struct GpuMemory {
    VkDevice device;
    VkPhysicalDeviceMemoryProperties props;
    GpuBlock blocks[GPU_MAX_BLOCKS];
    u32 block_count;
    u64 block_size;
    Arena* arena;
    u64 bytes_reserved;  // total VkDeviceMemory allocated
    u64 bytes_used;      // total handed out to resources
};

struct GpuBuffer {
    VkBuffer buffer;
    GpuAllocation alloc;
    u64 size;
};

struct GpuImage {
    VkImage image;
    VkImageView view;
    GpuAllocation alloc;
    VkFormat format;
    u32 width, height;
};

void gpu_memory_init(GpuMemory* m, Arena* arena, VkPhysicalDevice phys, VkDevice device, u64 block_size);
void gpu_memory_shutdown(GpuMemory* m);
bool gpu_alloc(GpuMemory* m, const VkMemoryRequirements& req, VkMemoryPropertyFlags required, bool linear,
               GpuAllocation* out);
void gpu_free(GpuMemory* m, GpuAllocation* a);

bool gpu_create_buffer(GpuMemory* m, u64 size, VkBufferUsageFlags usage, VkMemoryPropertyFlags required,
                       GpuBuffer* out);
void gpu_destroy_buffer(GpuMemory* m, GpuBuffer* b);
bool gpu_create_image(GpuMemory* m, u32 width, u32 height, VkFormat format, VkImageUsageFlags usage,
                      VkSampleCountFlagBits samples, VkImageAspectFlags aspect, GpuImage* out);
void gpu_destroy_image(GpuMemory* m, GpuImage* img);

// Staging uploads. Data is copied into the ring now; the copy commands are recorded into the
// next frame's command buffer by uploader_record, before any rendering.
#define UPLOADER_MAX_PENDING 256

struct PendingUpload {
    u32 is_image;
    VkBuffer dst_buffer;
    u64 dst_offset;
    VkImage dst_image;
    u32 width, height;
    u64 src_offset;
    u64 size;
};

struct Uploader {
    GpuBuffer staging;
    RingAllocator ring;
    PendingUpload pending[UPLOADER_MAX_PENDING];
    u32 pending_count;
};

bool uploader_init(Uploader* u, GpuMemory* m, u64 capacity_pow2);
void uploader_shutdown(Uploader* u, GpuMemory* m);
bool upload_to_buffer(Uploader* u, VkBuffer dst, u64 dst_offset, const void* data, u64 size);
// Uploads a single-mip 2D image. The image ends up in SHADER_READ_ONLY_OPTIMAL.
bool upload_to_image(Uploader* u, VkImage dst, u32 width, u32 height, const void* data, u64 size);
void uploader_record(Uploader* u, VkCommandBuffer cmd);
