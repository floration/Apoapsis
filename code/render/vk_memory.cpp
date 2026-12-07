#include <cstring>

#include "core/core_log.h"
#include "render/vk_memory.h"

void gpu_memory_init(GpuMemory* m, Arena* arena, VkPhysicalDevice phys, VkDevice device, u64 block_size) {
    memset(m, 0, sizeof(*m));
    m->device = device;
    m->arena = arena;
    m->block_size = block_size;
    vkGetPhysicalDeviceMemoryProperties(phys, &m->props);
}

void gpu_memory_shutdown(GpuMemory* m) {
    for (u32 i = 0; i < m->block_count; ++i) {
        GpuBlock* b = &m->blocks[i];
        if (!b->memory) continue;
        if (b->ranges && b->ranges->alloc_count != 0)
            LOGW("gpu memory: block %u still has %u live allocations at shutdown", i, b->ranges->alloc_count);
        if (b->mapped) vkUnmapMemory(m->device, b->memory);
        vkFreeMemory(m->device, b->memory, nullptr);
        b->memory = VK_NULL_HANDLE;
    }
    m->block_count = 0;
}

static bool gpu_find_type(const GpuMemory* m, u32 type_bits, VkMemoryPropertyFlags required, u32* out) {
    for (u32 i = 0; i < m->props.memoryTypeCount; ++i) {
        if ((type_bits & (1u << i)) && (m->props.memoryTypes[i].propertyFlags & required) == required) {
            *out = i;
            return true;
        }
    }
    return false;
}

static u32 gpu_free_block_slot(GpuMemory* m) {
    for (u32 i = 0; i < m->block_count; ++i)
        if (!m->blocks[i].memory) return i;
    if (m->block_count < GPU_MAX_BLOCKS) return m->block_count++;
    return GPU_MAX_BLOCKS;
}

static bool gpu_new_block(GpuMemory* m, u32 type_index, u64 size, bool linear, bool dedicated, u32* out_slot) {
    u32 slot = gpu_free_block_slot(m);
    if (slot == GPU_MAX_BLOCKS) {
        LOGE("gpu memory: out of block slots");
        return false;
    }
    VkMemoryAllocateInfo info = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    info.allocationSize = size;
    info.memoryTypeIndex = type_index;
    GpuBlock* b = &m->blocks[slot];
    memset(b, 0, sizeof(*b));
    if (vkAllocateMemory(m->device, &info, nullptr, &b->memory) != VK_SUCCESS) {
        b->memory = VK_NULL_HANDLE;
        LOGE("gpu memory: vkAllocateMemory(%llu bytes, type %u) failed", (unsigned long long)size, type_index);
        return false;
    }
    b->type_index = type_index;
    b->linear = linear ? 1 : 0;
    b->dedicated = dedicated ? 1 : 0;
    b->size = size;
    if (m->props.memoryTypes[type_index].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) {
        void* p = nullptr;
        vkMapMemory(m->device, b->memory, 0, VK_WHOLE_SIZE, 0, &p);
        b->mapped = (u8*)p;
    }
    if (!dedicated) {
        if (!b->ranges) b->ranges = arena_push_struct<RangeAllocator>(m->arena);
        range_init(b->ranges, size);
    }
    m->bytes_reserved += size;
    *out_slot = slot;
    return true;
}

bool gpu_alloc(GpuMemory* m, const VkMemoryRequirements& req, VkMemoryPropertyFlags required, bool linear,
               GpuAllocation* out) {
    memset(out, 0, sizeof(*out));
    u32 type_index;
    if (!gpu_find_type(m, req.memoryTypeBits, required, &type_index)) {
        LOGE("gpu memory: no memory type for bits 0x%x flags 0x%x", req.memoryTypeBits, required);
        return false;
    }

    // Large resources get their own VkDeviceMemory.
    if (req.size > m->block_size / 2) {
        u32 slot;
        if (!gpu_new_block(m, type_index, req.size, linear, true, &slot)) return false;
        out->memory = m->blocks[slot].memory;
        out->offset = 0;
        out->size = req.size;
        out->mapped = m->blocks[slot].mapped;
        out->block = slot;
        m->bytes_used += req.size;
        return true;
    }

    for (u32 pass = 0; pass < 2; ++pass) {
        for (u32 i = 0; i < m->block_count; ++i) {
            GpuBlock* b = &m->blocks[i];
            if (!b->memory || b->dedicated || b->type_index != type_index || b->linear != (linear ? 1u : 0u)) continue;
            u64 offset;
            if (range_alloc(b->ranges, req.size, req.alignment, &offset)) {
                out->memory = b->memory;
                out->offset = offset;
                out->size = req.size;
                out->mapped = b->mapped ? b->mapped + offset : nullptr;
                out->block = i;
                m->bytes_used += req.size;
                return true;
            }
        }
        if (pass == 0) {
            u32 slot;
            if (!gpu_new_block(m, type_index, m->block_size, linear, false, &slot)) return false;
        }
    }
    LOGE("gpu memory: allocation of %llu bytes failed", (unsigned long long)req.size);
    return false;
}

void gpu_free(GpuMemory* m, GpuAllocation* a) {
    if (!a->memory) return;
    GpuBlock* b = &m->blocks[a->block];
    if (b->dedicated) {
        if (b->mapped) vkUnmapMemory(m->device, b->memory);
        vkFreeMemory(m->device, b->memory, nullptr);
        m->bytes_reserved -= b->size;
        memset(b, 0, sizeof(*b));
    } else {
        range_free(b->ranges, a->offset, a->size);
    }
    m->bytes_used -= a->size;
    memset(a, 0, sizeof(*a));
}

bool gpu_create_buffer(GpuMemory* m, u64 size, VkBufferUsageFlags usage, VkMemoryPropertyFlags required,
                       GpuBuffer* out) {
    memset(out, 0, sizeof(*out));
    VkBufferCreateInfo info = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(m->device, &info, nullptr, &out->buffer) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(m->device, out->buffer, &req);
    if (!gpu_alloc(m, req, required, true, &out->alloc) ||
        vkBindBufferMemory(m->device, out->buffer, out->alloc.memory, out->alloc.offset) != VK_SUCCESS) {
        gpu_destroy_buffer(m, out);
        return false;
    }
    out->size = size;
    return true;
}

void gpu_destroy_buffer(GpuMemory* m, GpuBuffer* b) {
    if (b->buffer) vkDestroyBuffer(m->device, b->buffer, nullptr);
    gpu_free(m, &b->alloc);
    memset(b, 0, sizeof(*b));
}

bool gpu_create_image(GpuMemory* m, u32 width, u32 height, VkFormat format, VkImageUsageFlags usage,
                      VkSampleCountFlagBits samples, VkImageAspectFlags aspect, GpuImage* out) {
    memset(out, 0, sizeof(*out));
    VkImageCreateInfo info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {width, height, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = samples;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(m->device, &info, nullptr, &out->image) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(m->device, out->image, &req);
    if (!gpu_alloc(m, req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false, &out->alloc) ||
        vkBindImageMemory(m->device, out->image, out->alloc.memory, out->alloc.offset) != VK_SUCCESS) {
        gpu_destroy_image(m, out);
        return false;
    }
    VkImageViewCreateInfo view = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = out->image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = format;
    view.subresourceRange = {aspect, 0, 1, 0, 1};
    if (vkCreateImageView(m->device, &view, nullptr, &out->view) != VK_SUCCESS) {
        gpu_destroy_image(m, out);
        return false;
    }
    out->format = format;
    out->width = width;
    out->height = height;
    return true;
}

void gpu_destroy_image(GpuMemory* m, GpuImage* img) {
    if (img->view) vkDestroyImageView(m->device, img->view, nullptr);
    if (img->image) vkDestroyImage(m->device, img->image, nullptr);
    gpu_free(m, &img->alloc);
    memset(img, 0, sizeof(*img));
}

// ---------------------------------------------------------------------------------------------

bool uploader_init(Uploader* u, GpuMemory* m, u64 capacity_pow2) {
    memset(u, 0, sizeof(*u));
    if (!gpu_create_buffer(m, capacity_pow2, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &u->staging))
        return false;
    ring_init(&u->ring, capacity_pow2);
    return true;
}

void uploader_shutdown(Uploader* u, GpuMemory* m) { gpu_destroy_buffer(m, &u->staging); }

static bool uploader_stage(Uploader* u, const void* data, u64 size, u64 align, u64* out_offset) {
    if (u->pending_count >= UPLOADER_MAX_PENDING) {
        LOGE("uploader: too many pending uploads this frame");
        return false;
    }
    if (!ring_alloc(&u->ring, size, align, out_offset)) {
        LOGE("uploader: staging ring full (%llu bytes requested)", (unsigned long long)size);
        return false;
    }
    memcpy(u->staging.alloc.mapped + *out_offset, data, (size_t)size);
    return true;
}

bool upload_to_buffer(Uploader* u, VkBuffer dst, u64 dst_offset, const void* data, u64 size) {
    u64 src;
    if (!uploader_stage(u, data, size, 16, &src)) return false;
    PendingUpload* p = &u->pending[u->pending_count++];
    memset(p, 0, sizeof(*p));
    p->dst_buffer = dst;
    p->dst_offset = dst_offset;
    p->src_offset = src;
    p->size = size;
    return true;
}

bool upload_to_image(Uploader* u, VkImage dst, u32 width, u32 height, const void* data, u64 size) {
    u64 src;
    if (!uploader_stage(u, data, size, 16, &src)) return false;
    PendingUpload* p = &u->pending[u->pending_count++];
    memset(p, 0, sizeof(*p));
    p->is_image = 1;
    p->dst_image = dst;
    p->width = width;
    p->height = height;
    p->src_offset = src;
    p->size = size;
    return true;
}

void uploader_record(Uploader* u, VkCommandBuffer cmd) {
    if (u->pending_count == 0) return;

    // Images: UNDEFINED -> TRANSFER_DST before the copies.
    for (u32 i = 0; i < u->pending_count; ++i) {
        PendingUpload* p = &u->pending[i];
        if (!p->is_image) continue;
        VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        b.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
        b.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        b.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = p->dst_image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkDependencyInfo dep = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.imageMemoryBarrierCount = 1;
        dep.pImageMemoryBarriers = &b;
        vkCmdPipelineBarrier2(cmd, &dep);
    }

    for (u32 i = 0; i < u->pending_count; ++i) {
        PendingUpload* p = &u->pending[i];
        if (p->is_image) {
            VkBufferImageCopy region = {};
            region.bufferOffset = p->src_offset;
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent = {p->width, p->height, 1};
            vkCmdCopyBufferToImage(cmd, u->staging.buffer, p->dst_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                   &region);
        } else {
            VkBufferCopy region = {p->src_offset, p->dst_offset, p->size};
            vkCmdCopyBuffer(cmd, u->staging.buffer, p->dst_buffer, 1, &region);
        }
    }

    // Make the copies visible to everything that reads them this frame.
    VkMemoryBarrier2 mem = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    mem.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    mem.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    mem.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                       VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    mem.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT |
                        VK_ACCESS_2_UNIFORM_READ_BIT | VK_ACCESS_2_SHADER_READ_BIT;
    VkImageMemoryBarrier2 image_barriers[UPLOADER_MAX_PENDING];
    u32 image_count = 0;
    for (u32 i = 0; i < u->pending_count; ++i) {
        PendingUpload* p = &u->pending[i];
        if (!p->is_image) continue;
        VkImageMemoryBarrier2* b = &image_barriers[image_count++];
        memset(b, 0, sizeof(*b));
        b->sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        b->srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        b->srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        b->dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        b->dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        b->oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b->newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        b->srcQueueFamilyIndex = b->dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b->image = p->dst_image;
        b->subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    }
    VkDependencyInfo dep = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers = &mem;
    dep.imageMemoryBarrierCount = image_count;
    dep.pImageMemoryBarriers = image_barriers;
    vkCmdPipelineBarrier2(cmd, &dep);
    u->pending_count = 0;
}
